// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 1.5: Data-Parallel C17 Preprocessor (Zero-Malloc Contiguous Source Arena,
// Include-Guard/#pragma-once Cache, AVX-512 Macro Filter, Iterative Prosser Hide-Set Expander,
// Full 64-bit Signed/Unsigned #if/#elif Evaluator, and Built-in Linux x86-64 C17 Predefines).
#pragma once

#include <buster/compiler/c_wavefront_base.h>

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
        if (len > 0u)
        {
            memcpy(eng->src_arena + off, data, len);
        }
        eng->src_arena[off + len] = '\0';
    }
    return off;
}

// A string token points at the opening quote. Lowering reads the preceding
// bytes for a wide prefix and its identifier boundary. Give copied literals
// their own boundary, even when reusing an arena with dirty alignment gaps.
// prefix is 0, L, u or U, or 2 for u8 (#5448).
BUSTER_WF_WARM_FE
static uint32_t wf_src_arena_copy_literal_cold(WfEngine* eng, const uint8_t* data, uint32_t len, uint8_t prefix)
{
    uint32_t result;
    const uint32_t extra = prefix == 2u ? 4u : 3u;
    const uint32_t off = wf_src_arena_alloc_cold(eng, len + extra);
    if (eng->failed)
    {
        result = 0u;
    }
    else
    {
        eng->src_arena[off] = 0u;
        const uint32_t d_off = prefix == 2u ? (off + 3u) : (off + 2u);
        if (prefix == 2u)
        {
            eng->src_arena[off + 1u] = 'u';
            eng->src_arena[off + 2u] = '8';
        }
        else
        {
            eng->src_arena[off + 1u] = prefix;
        }
        wf_copy_small_16(eng->src_arena + d_off, data, len);
        eng->src_arena[d_off + len] = 0u;
        result = d_off;
    }
    return result;
}

// The int value of a WF_TOK_SPELL literal at eng->src[off]: a leading-zero integer constant or a plain/L character
// constant, both int (#5448). The source offset keeps ordinary 32-bit literals out of the fixed i64 pool.
BUSTER_WF_COLD
static int64_t wf_pp_spell_lit_value_cold(WfEngine* eng, uint32_t off)
{
    int64_t result;
    const uint8_t* const src = eng->src;
    const uint64_t lim = eng->src_arena_cap;
    uint64_t q = off;
    if (q + 1u < lim && (src[q] == 'L' || src[q] == 'U' || src[q] == 'u') && src[q + 1u] == '\'')
    {
        q += 1u;
    }
    else if (q + 2u < lim && src[q] == 'u' && src[q + 1u] == '8' && src[q + 2u] == '\'')
    {
        q += 2u;
    }
    if (q < lim && src[q] == '\'')
    {
        // Fast path for the common one-character and simple-two-byte escapes. Multi-character, wide
        // UTF-8 and long escapes still go through wf_char_const_cold.
        if (q + 2u < lim && src[q + 1u] != '\\' && src[q + 2u] == '\'')
        {
            const uint32_t v = (uint32_t)src[q + 1u];
            result = (int64_t)(q != off ? v : (int32_t)(int8_t)v);
        }
        else if (q + 3u < lim && src[q + 1u] == '\\' && src[q + 3u] == '\'')
        {
            const uint8_t e = src[q + 2u];
            uint32_t v = 0u;
            bool simple = true;
            switch (e)
            {
                case 'n': v = '\n'; break;
                case 't': v = '\t'; break;
                case 'r': v = '\r'; break;
                case 'a': v = '\a'; break;
                case 'b': v = '\b'; break;
                case 'f': v = '\f'; break;
                case 'v': v = '\v'; break;
                case '\\': v = '\\'; break;
                case '\'': v = '\''; break;
                case '"': v = '"'; break;
                case '?': v = '?'; break;
                case '0':
                case '1':
                case '2':
                case '3':
                case '4':
                case '5':
                case '6':
                case '7': v = (uint32_t)(e - '0'); break;
                default: simple = false; break;
            }
            result = simple ? (int64_t)(int32_t)v : (int64_t)(int32_t)wf_char_const_cold(eng, src, q, lim).value;
        }
        else
        {
            const WfCharConst cc = wf_char_const_cold(eng, src, q, lim);
            result = (int64_t)(int32_t)cc.value;
        }
    }
    else
    {
        // A SPELL integer is a suffixless leading-zero decimal, hex, octal or binary constant: its spelling is
        // identifier characters only (no exponent sign or dot).
        uint64_t end = off;
        while (end < lim && wf_ident_char_lut[src[end]] != 0u)
        {
            end += 1u;
        }
        const uint32_t n = (uint32_t)(end - off);
        // An incomplete 0x/0b pp-number keeps its spelling for `#` and paste, but outside preprocessing it is
        // not an integer constant (#5448): refuse it here, where a surviving token is evaluated or lowered.
        if (n >= 2u && src[off] == '0' && (src[off + 1u] == 'x' || src[off + 1u] == 'X'))
        {
            if (n < 3u || wf_hex_lut[src[off + 2u]] == 0u)
            {
                wf_fail_cold(eng, src[off + 1u] == 'x' ? "invalid suffix 'x' on integer constant"
                                                       : "invalid suffix 'X' on integer constant");
            }
        }
        else if (n >= 2u && src[off] == '0' && (src[off + 1u] == 'b' || src[off + 1u] == 'B'))
        {
            if (n < 3u || (src[off + 2u] != '0' && src[off + 2u] != '1'))
            {
                wf_fail_cold(eng, src[off + 1u] == 'b' ? "invalid digit 'b' in octal constant"
                                                       : "invalid digit 'B' in octal constant");
            }
        }
        uint32_t fast = 0u;
        bool have = false;
        if (n == 2u && src[off] == '0' && src[off + 1u] >= '0' && src[off + 1u] <= '7')
        {
            fast = (uint32_t)(src[off + 1u] - '0');
            have = true;
        }
        else if (n >= 3u && n <= 10u && src[off] == '0' && (src[off + 1u] | 0x20u) == 'x')
        {
            uint32_t v = 0u;
            uint32_t i = 2u;
            while (i < n && wf_hex_lut[src[off + i]] != 0u)
            {
                v = (v << 4) | (uint32_t)(wf_hex_lut[src[off + i]] - 1u);
                i += 1u;
            }
            if (i == n && (v & UINT32_C(0x80000000)) == 0u)
            {
                fast = v;
                have = true;
            }
        }
        result = (int64_t)(int32_t)(have ? fast : wf_parse_int_slow(src + off, n));
    }
    return result;
}

// Puts a WF_TOK_SPELL token back to WF_TOK_INT with its decoded value before lowering (#5448).
BUSTER_WF_WARM_FE
static void wf_restore_spelled_ints_range(WfEngine* eng, uint32_t start, uint32_t end)
{
    WfTile* const tile = eng->tile;
    uint8_t* const kinds = tile->kind;
    uint32_t* const datas = tile->data;
    const __m512i vspell = _mm512_set1_epi8((char)WF_TOK_SPELL);
    for (uint32_t i = start; i < end; i += 64u)
    {
        const uint32_t rem = end - i;
        const uint64_t valid = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
        uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vspell) & valid;
        while (m != 0u)
        {
            const uint32_t b = (uint32_t)_tzcnt_u64(m);
            m &= m - 1u;
            const uint32_t off = datas[i + b];
            const int64_t val = off < eng->src_arena_cap ? wf_pp_spell_lit_value_cold(eng, off) : 0;
            kinds[i + b] = WF_TOK_INT;
            datas[i + b] = (uint32_t)val;
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_restore_spelled_ints(WfEngine* eng)
{
    if (eng->tile->count != 0u)
    {
        wf_restore_spelled_ints_range(eng, 0u, eng->tile->count);
    }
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
        if (eng->vfs_populate && rel + bytes > eng->vfs_populated)
        {
            // read() into unmapped 4 KiB pages faults once a page inside the kernel's copy. One call maps the next
            // stretch for about a quarter of that.
            const uint32_t upto = (rel + bytes + (BUSTER_WF_VFS_POPULATE_STEP - 1u)) & ~(BUSTER_WF_VFS_POPULATE_STEP - 1u);
            (void)madvise(eng->src_arena + BUSTER_WF_VFS_ARENA_BASE + eng->vfs_populated, (size_t)(upto - eng->vfs_populated),
                          BUSTER_WF_MADV_POPULATE_WRITE);
            eng->vfs_populated = upto;
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_vfs_arena_copy_str_cold(WfEngine* eng, const uint8_t* data, uint32_t len)
{
    const uint32_t off = wf_vfs_arena_alloc_cold(eng, len + 1u, 8u);
    if (off != 0u)
    {
        if (len > 0u)
        {
            memcpy(eng->src_arena + off, data, len);
        }
        eng->src_arena[off + len] = '\0';
    }
    return off;
}

// Whether directory dir_idx of the search is a system directory: from the first -isystem one on (#5301).
static inline bool wf_dep_dir_is_sys(const WfEngine* eng, uint32_t dir_idx)
{
    return dir_idx != UINT32_MAX && dir_idx >= eng->inc_sys_start && dir_idx < eng->inc_dir_count;
}

// The hdr_cache entry of the header at include frame d, -1 for the main file: a compositional replay's continuation
// frame has none of its own and names its header in inc_cont (#5368).
static inline int32_t wf_dep_frame_hdr(const WfEngine* eng, uint32_t d)
{
    return d > 0u && eng->inc_cont[d].var_plus1 != 0u ? eng->inc_cont[d].hdr_idx : eng->inc_stack[d].hdr_idx;
}

// Whether the header on top of the include stack, which includes or lists what comes now, is a system header.
static inline bool wf_dep_top_sys(const WfEngine* eng)
{
    const int32_t parent = wf_dep_frame_hdr(eng, eng->inc_depth);
    return parent >= 0 && eng->hdr_cache[parent].dep_sys;
}

// Marks hdr_cache entry idx, just created for a header not yet pushed, as a system header for -MMD when local holds
// (found in a system directory, or so a replayed variant says) or the header on top includes it from one, as clang's
// FileCharacteristic is. Only under dep_track, out of the push paths' hot code (#5301).
BUSTER_WF_COLD
static void wf_dep_mark_sys_local_cold(WfEngine* eng, uint32_t idx, bool local)
{
    eng->dep_local[idx] = local;
    eng->dep_parent[idx] = (int16_t)wf_dep_frame_hdr(eng, eng->inc_depth);
    eng->hdr_cache[idx].dep_sys = local || wf_dep_top_sys(eng);
}

// The same for a header found through dir_idx.
BUSTER_WF_COLD
static void wf_dep_mark_sys_cold(WfEngine* eng, uint32_t idx, uint32_t dir_idx)
{
    wf_dep_mark_sys_local_cold(eng, idx, wf_dep_dir_is_sys(eng, dir_idx));
}

// Records a file the depfile lists although the unit never enters it (#5301): a header `__has_include` found, or one
// skipped through the VFS because its guard was already defined. gcc and clang list both. Only under dep_track.
BUSTER_WF_COLD
static void wf_dep_note_cold(WfEngine* eng, const char* path, uint32_t len, bool local, int32_t parent)
{
    if (eng->dep_extra_count >= BUSTER_WF_MAX_DEP_EXTRA)
    {
        wf_fail_cold(eng, "depfile dependency list capacity exceeded");
    }
    else
    {
        uint32_t off = wf_vfs_arena_copy_str_cold(eng, (const uint8_t*)path, len);
        if (off == 0u)
        {
            off = wf_src_arena_copy_str_cold(eng, (const uint8_t*)path, len);
        }
        if (off != 0u)
        {
            eng->dep_extra[eng->dep_extra_count] = (WfDepExtra){
                .path_off = off,
                .path_len = len,
                .sys = local || (parent >= 0 && eng->hdr_cache[parent].dep_sys) ? 1u : 0u,
                .local = local ? 1u : 0u,
                .parent = (int16_t)parent,
            };
            eng->dep_extra_count += 1u;
        }
    }
}

// A header __has_include found (path, through dir_idx): clang's HasInclude callback classifies it by its directory
// alone (#5301).
BUSTER_WF_COLD
static void wf_dep_note_probe_cold(WfEngine* eng, const char* path, uint32_t dir_idx)
{
    wf_dep_note_cold(eng, path, (uint32_t)strlen(path), wf_dep_dir_is_sys(eng, dir_idx), -1);
}

// A header skipped through its VFS entry ve because its guard was already defined (#5301).
BUSTER_WF_COLD
static void wf_dep_note_skipped_cold(WfEngine* eng, const WfVfsEntry* ve)
{
    wf_dep_note_cold(eng, (const char*)(eng->src_arena + ve->path_off), ve->path_len, wf_dep_dir_is_sys(eng, ve->dir_idx), wf_dep_frame_hdr(eng, eng->inc_depth));
}

// A conditional header (wf_cond_hdr_try_cold) applied or skipped whole: its path is at path_off, found through
// dir_idx (#5368).
BUSTER_WF_COLD
static void wf_dep_note_cond_cold(WfEngine* eng, uint32_t path_off, uint32_t path_len, uint32_t dir_idx)
{
    wf_dep_note_cold(eng, (const char*)(eng->src_arena + path_off), path_len, wf_dep_dir_is_sys(eng, dir_idx), wf_dep_frame_hdr(eng, eng->inc_depth));
}

// A header included again and skipped through its hdr_cache entry ce (guard defined, or #pragma once), found through
// dir_idx: clang lists a file one user inclusion reaches, so a system header's entry skipped from a user file is
// listed as a user one. A recording notes every such skip, so that a replay elsewhere lists it as this would (#5368).
BUSTER_WF_COLD
static void wf_dep_note_reinclude_cold(WfEngine* eng, const WfHdrCacheEntry* ce, uint32_t dir_idx)
{
    const bool local = wf_dep_dir_is_sys(eng, dir_idx);
    const int32_t parent = wf_dep_frame_hdr(eng, eng->inc_depth);
    if (ce->path_len != 0u && (eng->hdr_rec_active || (ce->dep_sys && !local && !wf_dep_top_sys(eng))))
    {
        // Once per path and includer since the outermost recording started (dep_seen_*, keyed by the entry's path
        // offset): glibc's headers are included again and again.
        const uint32_t rec_base = eng->hdr_pool != NULL && eng->hdr_pool->rec_depth > 0u ? eng->hdr_pool->rec_stack[0].dep_extra_base : 0u;
        uint32_t slot = (ce->path_off * UINT32_C(0x9e3779b1)) >> 19;
        bool seen = false;
        bool placed = false;
        for (uint32_t probe = 0u; !seen && !placed && probe < BUSTER_WF_DEP_SEEN_SLOTS; probe += 1u)
        {
            if (eng->dep_seen_gen[slot] != eng->dep_seen_epoch)
            {
                eng->dep_seen_gen[slot] = eng->dep_seen_epoch;
                eng->dep_seen_off[slot] = ce->path_off;
                placed = true;
            }
            else if (eng->dep_seen_off[slot] == ce->path_off)
            {
                const uint32_t at = eng->dep_seen_idx[slot];
                seen = at >= rec_base && at < eng->dep_extra_count && eng->dep_extra[at].local == (local ? 1u : 0u) && eng->dep_extra[at].parent == parent;
                placed = !seen;
            }
            else
            {
                slot = (slot + 1u) & (BUSTER_WF_DEP_SEEN_SLOTS - 1u);
            }
        }
        if (!seen)
        {
            eng->dep_seen_idx[slot] = eng->dep_extra_count;
            wf_dep_note_cold(eng, (const char*)(eng->src_arena + ce->path_off), ce->path_len, local, parent);
        }
    }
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
    if (off < fr->src_start)
    {
        off = fr->src_start;
    }
    if (off > fr->src_end)
    {
        off = fr->src_end;
    }
    // Keep the logical line wide and unclamped (#5527): a clamped cache would lose how far a forward lookup moved
    // past INT32_MAX, making a later backward lookup depend on lookup order. Only the returned __LINE__ value is
    // clamped, to [1, INT32_MAX].
    if (off >= fr->line_off)
    {
        fr->line_num += (int64_t)wf_pp_count_newlines_avx512(eng->src + fr->line_off, off - fr->line_off);
    }
    else
    {
        fr->line_num -= (int64_t)wf_pp_count_newlines_avx512(eng->src + off, fr->line_off - off);
    }
    fr->line_off = off;
    const int32_t line = fr->line_num > INT32_MAX ? INT32_MAX : (fr->line_num > 0 ? (int32_t)fr->line_num : 1);
    return line;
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
        const uint8_t* const name = wf_ident_ptr(eng, id);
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
                wf_t1l_evict_zmm(eng, h);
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
            const uint8_t* const name = wf_ident_ptr(eng, id);
            const uint32_t len = (uint32_t)eng->ident_str_len[id];
            wf_caches_install_baked(eng, name, len, id, kind);
        }
    }
}

static inline uint64_t wf_pp_finish_baked(const WfEngine* eng, uint64_t res)
{
    uint64_t result;
    bool done = false;
    if (BUSTER_UNLIKELY(eng->batch_ident_persist && eng->has_macros))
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

static inline __attribute__((always_inline)) uint64_t wf_pp_intern_baked_k8(
    WfEngine* eng, uint64_t k8, uint32_t len)
{
    const uint32_t h32 = wf_t1s_hash8(k8);
    const WfT1Set8* const st = eng->t1s_sets + ((h32 >> (32u - eng->t1s_shift)) & eng->t1s_mask);
    const uint32_t m = (uint32_t)_mm256_cmpeq_epi64_mask(_mm256_load_si256((const __m256i*)st->k),
                                                         _mm256_set1_epi64x((long long)k8));
    uint64_t raw_dk;
    if (BUSTER_LIKELY(m != 0u))
    {
        raw_dk = st->dk[(uint32_t)_tzcnt_u32(m) & 3u];
    }
    else
    {
        raw_dk = wf_t1s_intern_8_cold(eng, len, k8, h32);
    }
    return wf_pp_finish_baked(eng, raw_dk & UINT64_C(0x000000ffffffffff));
}


BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint64_t wf_pp_intern_baked_ymm24(
    WfEngine* eng, __m256i vk, uint32_t len)
{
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
    uint64_t ret;
    if (BUSTER_LIKELY((m0 & m1) == 0u))
    {
        const WfT1Entry* const hit = m0 ? &st->w[1] : &st->w[0];
        ret = wf_pp_finish_baked(eng, (uint64_t)hit->data | ((uint64_t)hit->kind << 32));
    }
    else
    {
        WfT1Entry* const e = wf_t1_intern_24_entry_cold(eng, len, vk, h64);
        ret = e != NULL ? wf_pp_finish_baked(eng, (uint64_t)e->data | ((uint64_t)e->kind << 32)) : 0u;
    }
    return ret;
}

BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint64_t wf_pp_intern_baked_zmm56(
    WfEngine* eng, __m512i vk, uint32_t len)
{
    const uint32_t hash = wf_t1l_hash_zmm(vk);
    const uint32_t sl0 = hash & eng->t1l_mask;
    const WfT1LongEntry* const el0 = eng->t1_long + sl0;
    const __m512i vk_g = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)((uint64_t)eng->t1_gen << 48)));
    const __m512i vm = _mm512_setr_epi64(-1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
    uint64_t ret;
    if (BUSTER_LIKELY(_mm512_test_epi64_mask(_mm512_xor_si512(_mm512_load_si512((const void*)el0), vk_g), vm) == 0))
    {
        ret = wf_pp_finish_baked(eng, (uint64_t)el0->data | ((uint64_t)el0->kind << 32));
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
        ret = res;
    }
    return ret;
}

// Fast intern for buffers guaranteed to have >= 64B readable tail padding (eng->src, spliced stack/arena buffers).
BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint64_t wf_pp_intern_baked_padded(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    uint64_t ret = 0u;
    if (BUSTER_LIKELY(len != 0u))
    {
        if (BUSTER_LIKELY(len <= 8u))
        {
            ret = wf_pp_intern_baked_k8(eng, wf_load_key8_src(name, len), len);
        }
        else if (BUSTER_LIKELY(len <= 24u))
        {
            ret = wf_pp_intern_baked_ymm24(eng, wf_load_key24_src(name, len), len);
        }
        else if (BUSTER_LIKELY(len <= 56u))
        {
            const __m512i vk = _mm512_maskz_mov_epi8((__mmask64)((UINT64_C(1) << len) - 1u),
                                                     _mm512_loadu_si512((const void*)name));
            ret = wf_pp_intern_baked_zmm56(eng, vk, len);
        }
        else
        {
            const uint32_t hash = wf_hash_long(name, len);
            ret = wf_intern_l2(eng, name, len, hash, 1u);
        }
    }
    return ret;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_intern_baked(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    uint64_t res = 0u;
    if (len != 0u)
    {
        if (BUSTER_LIKELY(len <= 8u))
        {
            res = wf_pp_intern_baked_k8(eng, wf_load_key8_safe(name, len), len);
        }
        else if (BUSTER_LIKELY(len <= 24u))
        {
            res = wf_pp_intern_baked_ymm24(eng, wf_load_key24_safe(name, len), len);
        }
        else if (BUSTER_LIKELY(len <= 56u))
        {
            const __m512i vk = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << len) - 1u), name);
            res = wf_pp_intern_baked_zmm56(eng, vk, len);
        }
        else
        {
            const uint32_t hash = wf_hash_long(name, len);
            res = wf_intern_l2(eng, name, len, hash, 1u);
        }
    }
    return res;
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
            if (BUSTER_UNLIKELY(eng->macro_count + 1u >= eng->macro_cap))
            {
                (void)wf_grow_macro_tables_cold(eng, eng->macro_count + 2u);
            }
            if (BUSTER_UNLIKELY(eng->macro_count + 1u >= eng->macro_cap))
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
            BUSTER_UNUSED(is_new_ident);
            wf_pp_bump_macro_ver(eng, id);
            eng->is_macro_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
            eng->is_defined_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
            eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
            eng->has_macros = true;
            eng->has_defines = true;
            const bool has_line = ((mm.flags & BUSTER_WF_MAC_HAS_LINE) != 0u) ||
                                  (eng->line_ident_id != 0u && id == eng->line_ident_id);
            if (BUSTER_UNLIKELY((mm.flags & BUSTER_WF_MAC_HAS_LINE) != 0u))
            {
                eng->pp_has_line_macros = true;
            }
            if (BUSTER_UNLIKELY(eng->batch_ident_persist))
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
                if (BUSTER_LIKELY(t1e != NULL))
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
                        wf_t1l_evict_zmm(eng, hash);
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
        const uint8_t* const name = wf_ident_ptr(eng, id);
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
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        if (BUSTER_UNLIKELY(eng->hdr_rec_active))
        {
            wf_hdr_rec_mac_eff_cold(eng, id, wf_ident_ptr(eng, id), (uint32_t)eng->ident_str_len[id], 0u, 0u, 0u, 0u);
        }
        wf_note_snap_id(eng, id);
        const uint64_t bit = UINT64_C(1) << (id & 63u);
        const bool was_def = (eng->is_defined_bits[id >> 6] & bit) != 0u;
        eng->is_defined_bits[id >> 6] &= ~bit;
        if ((eng->is_macro_bits[id >> 6] & bit) != 0u)
        {
            const uint32_t old_mid = eng->macro_of_ident[id];
            if (old_mid != 0u && old_mid <= eng->pre_hwm_macro)
            {
                wf_pre_undo_undef_cold(eng, old_mid, id);
            }
            else
            {
                wf_note_mac_mut(eng, old_mid, id);
            }
            if (old_mid != 0u && old_mid < BUSTER_WF_MAX_MACROS)
            {
                eng->mac_fast[old_mid].fast_tag = 0u;
            }
            wf_pp_mac_fast_id_clear_slot(eng, id);
            eng->is_macro_bits[id >> 6] &= ~bit;
            eng->macro_of_ident[id] = 0u;
            wf_pp_bump_macro_ver(eng, id);
            wf_pp_update_ident_caches(eng, id, wf_pp_base_kind_for_id(id));
        }
        else if (BUSTER_UNLIKELY(was_def))
        {
            eng->pre_mac_dirty = true;
        }
    }
}

BUSTER_WF_WARM_FE static void wf_pp_parse_macro_body_cold(WfEngine* eng, uint32_t mid, bool allow_work_in);
BUSTER_WF_WARM_FE static void wf_pp_materialize_macro_cold(WfEngine* eng, uint32_t mid);

static inline void wf_pp_pdep_add(
    uint32_t* pdeps, uint32_t* io_n, uint64_t bloom[4], bool* io_ovf, uint32_t self_id, uint32_t id)
{
    if (id != 0u && id != self_id && id < BUSTER_WF_MAX_IDENTS && !*io_ovf)
    {
        const uint32_t bw = (id >> 6) & 3u;
        const uint64_t bbit = UINT64_C(1) << (id & 63u);
        const uint32_t n = *io_n;
        bool dup = false;
        if (BUSTER_UNLIKELY((bloom[bw] & bbit) != 0u))
        {
            const __m512i vid = _mm512_set1_epi32((int)id);
            uint32_t j = 0u;
            while (j + 16u <= n && !dup)
            {
                if (_mm512_cmpeq_epi32_mask(_mm512_loadu_si512((const void*)(pdeps + j)), vid) != 0u)
                {
                    dup = true;
                }
                j += 16u;
            }
            if (!dup && j < n)
            {
                const __mmask16 m = (__mmask16)((1u << (n - j)) - 1u);
                if (_mm512_mask_cmpeq_epi32_mask(m, _mm512_loadu_si512((const void*)(pdeps + j)), vid) != 0u)
                {
                    dup = true;
                }
            }
        }
        if (!dup)
        {
            if (n >= 255u)
            {
                *io_ovf = true;
            }
            else
            {
                bloom[bw] |= bbit;
                pdeps[n] = id;
                *io_n = n + 1u;
            }
        }
    }
}

BUSTER_WF_WARM_FE
static bool wf_pp_save_plan_deps_cold(
    WfEngine* eng, uint32_t mid, const uint32_t* dep_ids, uint32_t dep_cnt, bool overflow, bool set_dep_bits)
{
    bool ok = false;
    if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
    {
        wf_note_mac_cache_mut(eng, mid, 0u);
        if (overflow || dep_cnt > 255u)
        {
            eng->macro_pdep[mid] = UINT32_MAX;
        }
        else if (dep_cnt == 0u)
        {
            eng->macro_pdep[mid] = 0u;
            ok = true;
        }
        else if (eng->pp_plan_dep_used + dep_cnt > eng->pp_plan_dep_cap &&
                 !wf_grow_pp_plan_deps_cold(eng, eng->pp_plan_dep_used + dep_cnt))
        {
            eng->macro_pdep[mid] = UINT32_MAX;
        }
        else
        {
            const uint32_t start = eng->pp_plan_dep_used;
            const uint32_t* const vers = eng->ident_mac_ver;
            WfPlanDep* const dst = eng->pp_plan_deps + start;
            if (set_dep_bits)
            {
                uint64_t* const dbits = eng->pp_plan_dep_bits;
                for (uint32_t i = 0u; i < dep_cnt; i += 1u)
                {
                    const uint32_t id = dep_ids[i];
                    dst[i] = (WfPlanDep){ .id = id, .ver = vers[id] };
                    dbits[id >> 6] |= UINT64_C(1) << (id & 63u);
                }
            }
            else
            {
                for (uint32_t i = 0u; i < dep_cnt; i += 1u)
                {
                    const uint32_t id = dep_ids[i];
                    dst[i] = (WfPlanDep){ .id = id, .ver = vers[id] };
                }
            }
            eng->pp_plan_dep_used = start + dep_cnt;
            eng->macro_pdep[mid] = (start << 8) | dep_cnt;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_WARM_FE
static bool wf_pp_plan_revalidate_cold(WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen)
{
    bool ok = false;
    if (mac->cached_mode != 0u && mac->cached_gen != 0u && mid != 0u && mid < BUSTER_WF_MAX_MACROS)
    {
        const uint32_t sl = eng->macro_pdep[mid];
        if (sl != UINT32_MAX)
        {
            bool match = true;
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
                        match = false;
                        break;
                    }
                }
            }
            if (match)
            {
                mac->cached_gen = mac_gen;
                if (eng->mac_fast[mid].fast_tag >= 5u && mac_gen < 65535u)
                {
                    eng->mac_fast[mid].aux = (uint16_t)mac_gen;
                    wf_pp_set_mac_fast(eng, mid, mac->ident_id, eng->mac_fast[mid]);
                }
                ok = true;
            }
        }
    }
    return ok;
}

static inline __attribute__((always_inline)) bool wf_pp_plan_valid(WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen)
{
    bool ok = false;
    if (BUSTER_LIKELY(mac->cached_gen == mac_gen || mac->cached_mode == 8u))
    {
        ok = true;
    }
    else if (mac->cached_gen != 0u)
    {
        ok = wf_pp_plan_revalidate_cold(eng, mid, mac, mac_gen);
    }
    return ok;
}

static inline bool wf_pp_plan_active_disjoint(
    const WfEngine* eng, uint32_t mid, const uint32_t* active_ids, uint32_t active_cnt)
{
    bool ok = true;
    if (active_cnt != 0u)
    {
        if (mid == 0u || mid >= BUSTER_WF_MAX_MACROS)
        {
            ok = false;
        }
        else
        {
            const uint32_t sl = eng->macro_pdep[mid];
            if (sl == UINT32_MAX)
            {
                ok = false;
            }
            else if (sl != 0u)
            {
                const uint32_t s = sl >> 8;
                const uint32_t n = sl & 0xffu;
                const WfPlanDep* const deps = eng->pp_plan_deps + s;
                for (uint32_t j = 0u; j < active_cnt && ok; j += 1u)
                {
                    const uint32_t hid = active_ids[j];
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        if (deps[i].id == hid)
                        {
                            ok = false;
                            break;
                        }
                    }
                }
            }
        }
    }
    return ok;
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
            if (cnt < 64u)
            {
                eng->pp_dep_capture_mids[eng->pp_dep_capture_cnt++] = mid;
            }
            else
            {
                eng->pp_dep_capture_cnt = 65u;
            }
        }
    }
}

static inline __attribute__((always_inline)) WfMacro* wf_pp_get_macro(WfEngine* eng, uint32_t mid)
{
    WfMacro* const m = &eng->macros[mid];
    if (BUSTER_UNLIKELY(m->mac_kind == WF_MAC_LAZY))
    {
        wf_pp_materialize_macro_cold(eng, mid);
    }
    if (BUSTER_UNLIKELY((uint8_t)eng->hdr_rec_active | eng->pp_dep_capture_on))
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
        wf_note_mac_cache_mut(eng, mid, 0u);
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
                if (d == 0u || d == mid || d >= BUSTER_WF_MAX_MACROS)
                {
                    continue;
                }
                bool dup = false;
                for (uint32_t j = 0u; j < mcnt; j += 1u)
                {
                    if (merged[j] == d)
                    {
                        dup = true;
                        break;
                    }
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
                            if (sd == 0u || sd == mid)
                            {
                                continue;
                            }
                            bool sdup = false;
                            for (uint32_t j = 0u; j < mcnt; j += 1u)
                            {
                                if (merged[j] == sd)
                                {
                                    sdup = true;
                                    break;
                                }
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
                            const uint32_t dm = merged[i];
                            eng->pp_flat_deps[s + i] = dm;
                            if (BUSTER_UNLIKELY(mid <= eng->pre_hwm_macro && dm > eng->pre_hwm_macro))
                            {
                                eng->pre_mac_dirty = true;
                            }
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
            if (BUSTER_UNLIKELY(sl == UINT32_MAX))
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
                    if (dmid != 0u && dmid != mid)
                    {
                        wf_hdr_rec_use_macro_cold(eng, dmid);
                    }
                }
            }
        }
    }
}

static inline __attribute__((always_inline)) void wf_pp_replay_flat_deps(WfEngine* eng, uint32_t mid)
{
    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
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
        const uint64_t map_sz = (uint64_t)sizeof(WfHdrReplayPool) + BUSTER_WF_HUGE_PAGE;
        void* const p = mmap(NULL, map_sz, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED)
        {
            result = NULL;
        }
        else
        {
            const uintptr_t aligned = ((uintptr_t)p + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
            (void)madvise(p, map_sz, MADV_NOHUGEPAGE);
            (void)madvise((void*)aligned, BUSTER_WF_HUGE_PAGE * 2u, MADV_HUGEPAGE);
            WfHdrReplayPool* const pool = (WfHdrReplayPool*)aligned;
            pool->map_raw = p;
            pool->map_sz = map_sz;
            pool->str_used = 1u;
            eng->hdr_pool = pool;
            result = pool;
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
        if (pool->pmac_count > 0u)
        {
            memset(pool->pmac_ht, 0, sizeof(pool->pmac_ht));
        }
        if (pool->tmpl_count > 0u)
        {
            memset(pool->tmpl_ht, 0, sizeof(pool->tmpl_ht));
        }
        pool->var_count = 0u;
        pool->dep_file_used = 0u;
        pool->tok_used = 0u;
        pool->dep_used = 0u;
        pool->sym_used = 0u;
        pool->mac_used = 0u;
        pool->hdr_used = 0u;
        pool->i64_used = 0u;
        pool->f64_used = 0u;
        pool->str_used = 1u;
        pool->cond_count = 0u;
        pool->ip_used = 0u;
        pool->pmac_count = 0u;
        pool->pmac_tok_used = 0u;
        pool->tmpl_count = 0u;
        pool->tmpl_tok_used = 0u;
        pool->tmpl_bc_used = 0u;
        pool->tmpl_dep_used = 0u;
        pool->tmpl_i64_used = 0u;
        pool->tmpl_f64_used = 0u;
        pool->baked_seg_count = 0u;
        pool->baked_mac_used = 0u;
        pool->baked_bit_used = 0u;
        pool->baked_bl_used = 0u;
        pool->baked_run_used = 0u;
        pool->baked_val_seg_count = 0u;
        pool->baked_val_dw_used = 0u;
        pool->baked_val_k1_used = 0u;
        pool->baked_val_sw_used = 0u;
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_clear_tables_cold(WfHdrRecorder* rec)
{
    for (uint32_t i = 0u; i < rec->dep_count; i += 1u)
    {
        rec->dep_ht[rec->dep_ht_dirty[i]] = 0u;
    }
    for (uint32_t i = 0u; i < rec->sym_count; i += 1u)
    {
        rec->sym_ht[rec->sym_ht_dirty[i]] = 0u;
    }
    for (uint32_t i = 0u; i < rec->ldef_count; i += 1u)
    {
        rec->ldef_ht[rec->ldef_ht_dirty[i]] = 0u;
    }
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
        if (pool->var_count == rec->var_count_start)
        {
            pool->str_used = rec->str_rec_start;
        }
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
        if (len > 0u)
        {
            memcpy(pool->strs + off, name, len);
        }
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
        const uint8_t* const name = wf_ident_ptr(eng, id);
        const uint32_t len = (uint32_t)eng->ident_str_len[id];
        if (len != 0u)
        {
            const uint32_t hash = len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
            wf_hdr_rec_dep_cold(eng, name, len, hash, kind, def_hash);
        }
    }
}

// One name for wf_dep_operand_may_probe_cold: whether it is __has_include or __has_include_next; a macro not met yet
// joins work (at most 64, more counts as a probe). The preamble pool notes the name as tested and a recording depends
// on it, a macro by its definition, so a restored preamble or a replay decides the same.
BUSTER_WF_COLD
static bool wf_dep_name_may_probe_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t* work, uint32_t* io_count)
{
    const uint32_t hash = len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
    const uint32_t id = wf_lookup_ident_ro_len_hash(eng, name, len, hash);
    const bool defined = id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
    const uint32_t mid = defined && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? eng->macro_of_ident[id] : 0u;
    bool probe = id != 0u && (id == eng->has_include_id || id == eng->has_include_next_id);
    if (eng->pre_pool != NULL && (eng->inc_depth > 0u || eng->pre_capturing))
    {
        wf_pre_note_tested_cold(eng, name, len, hash);
    }
    if (eng->hdr_rec_active)
    {
        wf_hdr_rec_dep_cold(eng, name, len, hash, mid != 0u ? 1u : (defined ? 2u : 0u), mid != 0u ? eng->macro_def_hash[mid] : 0u);
    }
    if (!probe && mid != 0u)
    {
        bool seen = false;
        for (uint32_t k = 0u; k < *io_count && !seen; k += 1u)
        {
            seen = work[k] == id;
        }
        if (!seen && *io_count == 64u)
        {
            probe = true;
        }
        else if (!seen)
        {
            work[*io_count] = id;
            *io_count += 1u;
        }
    }
    return probe;
}

// Under dep_track, whether a short-circuited #if operand s[a, b) can reach __has_include, whose hits a depfile lists
// even in a dead operand (#5301): it names __has_include or __has_include_next, or a macro whose replacement does,
// directly or through the macros it names (glibc's __glibc_has_include, xxhash's XXH_HAS_INCLUDE). The flat
// evaluator skips other operands unread and refuses these lines, so wf_pp_eval_if_cold evaluates their queries
// (#5368). A name pasted together into __has_include is not seen.
BUSTER_WF_COLD
static bool wf_dep_operand_may_probe_cold(WfEngine* eng, const uint8_t* s, uint32_t a, uint32_t b)
{
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    uint32_t work[64];
    uint32_t work_count = 0u;
    bool probe = false;
    uint32_t i = a;
    while (i < b && !probe)
    {
        const uint8_t c = s[i];
        const bool word = c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (word)
        {
            uint32_t j = i + 1u;
            while (j < b && (s[j] == '_' || (s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z') || (s[j] >= '0' && s[j] <= '9')))
            {
                j += 1u;
            }
            // A number (1e5, 0x1fu) names nothing.
            if (c < '0' || c > '9')
            {
                probe = wf_dep_name_may_probe_cold(eng, s + i, j - i, work, &work_count);
            }
            i = j;
        }
        else
        {
            i += 1u;
        }
    }
    for (uint32_t k = 0u; k < work_count && !probe; k += 1u)
    {
        const uint32_t mid = eng->macro_of_ident[work[k]];
        const WfMacro* const m = &eng->macros[mid];
        // A body that is a plain integer names nothing; another waiting unparsed is parsed as wf_pp_get_macro does.
        const bool int_val = (m->flags & BUSTER_WF_MAC_HAS_INT) != 0u && m->mac_kind != WF_MAC_FUNC &&
                             (m->mac_kind != WF_MAC_SINGLE || m->single_kind == WF_TOK_INT);
        if (!int_val && m->mac_kind == WF_MAC_LAZY)
        {
            wf_pp_materialize_macro_cold(eng, mid);
        }
        if (!int_val && (m->mac_kind == WF_MAC_OBJECT || m->mac_kind == WF_MAC_FUNC))
        {
            for (uint32_t t = 0u; t < m->tok_count && !probe; t += 1u)
            {
                if (eng->pp_tok_kind[m->tok_start + t] == WF_TOK_IDENT)
                {
                    const uint32_t tid = eng->pp_tok_data[m->tok_start + t];
                    probe = wf_dep_name_may_probe_cold(eng, wf_ident_ptr(eng, tid), (uint32_t)eng->ident_str_len[tid], work, &work_count);
                }
            }
        }
        else if (!int_val && m->mac_kind == WF_MAC_SINGLE && m->single_kind == WF_TOK_IDENT)
        {
            const uint32_t tid = m->single_data;
            probe = wf_dep_name_may_probe_cold(eng, wf_ident_ptr(eng, tid), (uint32_t)eng->ident_str_len[tid], work, &work_count);
        }
    }
    return probe;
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
                        if (val_b > 0u)
                        {
                            memcpy(eng->src_arena + voff, eng->src + val_a, val_b);
                        }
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

// A system flag made relative to recording rec's includer (#5368): local, or the local flag of a header on the chain
// of includers from parent up to rec's includer, not counting it. A variant keeps such flags and a replay adds its own
// includer's, so a header included from a system header is recorded too. A chain that never meets that includer (a
// header entered before the recording) gives the flag in full.
static inline bool wf_hdr_rec_rel_sys(const WfEngine* eng, const WfHdrRecorder* rec, bool local, int32_t parent)
{
    bool sys = local;
    int32_t p = parent;
    for (uint32_t step = 0u; !sys && p >= 0 && p != rec->dep_includer && step < BUSTER_WF_MAX_INC_DEPTH; step += 1u)
    {
        sys = eng->dep_local[p];
        p = eng->dep_parent[p];
    }
    if (!sys && p >= 0 && p != rec->dep_includer)
    {
        sys = eng->hdr_cache[p].dep_sys;
    }
    return sys;
}

// Whether a variant keeps hdr_cache entry hi for depfiles (#5368): a replay's guard effects recreate only the entries
// the recording created ([hc_start, hc_end)) that have a VFS entry. So it keeps one created there without a VFS entry
// (an #include_next'd header), and one created before the recording that the recording re-entered (glibc's unguarded
// bits/wordsize.h, included again and again), the recorded header among them (bits/long-double.h). A compositional
// variant keeps only its header's own entry: its replay performs each include point's #include again, which lists
// the child itself.
static inline bool wf_hdr_rec_keeps_dep_file(const WfEngine* eng, const WfHdrRecorder* rec, uint32_t hi, uint32_t hc_start)
{
    const WfHdrCacheEntry* const ce = &eng->hdr_cache[hi];
    const bool created = hi >= hc_start;
    // The recorded header itself counts as re-entered when its entry predates the recording: an unguarded header
    // is recorded on a later inclusion (wf_pp_push_cached_hdr_cold), after its entry was made.
    const bool root = ce->dev == rec->dev && ce->ino == rec->ino;
    const bool reentered = !created && (root || eng->dep_enter_seq[hi] > rec->dep_enter_base);
    return ce->path_len != 0u && (root || !rec->compose) && ((created && ce->vfs_idx < 0) || reentered);
}

// The end in dep_extra of a recording's segment seg: the whole recording for a flat one; for a compositional one,
// where include point seg's child started (the last segment runs to the end). Segment seg starts where the child of
// include point seg - 1 was done, so what the children listed stays out (#5368).
static inline uint32_t wf_hdr_rec_dx_seg_end(const WfEngine* eng, const WfHdrRecorder* rec, uint32_t seg)
{
    return seg < rec->ip_count ? rec->ips[seg].dx_start : eng->dep_extra_count;
}

static inline uint32_t wf_hdr_rec_dx_seg_start(const WfHdrRecorder* rec, uint32_t seg)
{
    return seg == 0u ? rec->dep_extra_base : rec->ips[seg - 1u].dx_resume;
}

// The files a variant keeps for depfiles (#5368): the hdr_cache entries wf_hdr_rec_keeps_dep_file picks, and the
// files each segment of the recording listed unentered (dep_extra).
BUSTER_WF_COLD
static uint32_t wf_hdr_rec_dep_file_count_cold(const WfEngine* eng, const WfHdrRecorder* rec, uint32_t hc_start, uint32_t hc_end)
{
    uint32_t n = 0u;
    for (uint32_t hi = 0u; hi < hc_end; hi += 1u)
    {
        n += wf_hdr_rec_keeps_dep_file(eng, rec, hi, hc_start) ? 1u : 0u;
    }
    for (uint32_t seg = 0u; seg <= rec->ip_count; seg += 1u)
    {
        const uint32_t a = wf_hdr_rec_dx_seg_start(rec, seg);
        const uint32_t b = wf_hdr_rec_dx_seg_end(eng, rec, seg);
        n += b > a ? b - a : 0u;
    }
    return n;
}

// Appends one file to variant vidx's dep files, its path in the VFS arena so that later units can name it.
BUSTER_WF_COLD
static void wf_hdr_rec_put_dep_file_cold(WfEngine* eng, WfHdrReplayPool* pool, uint32_t vidx, WfDepExtra de)
{
    uint32_t off = de.path_off;
    if (off < BUSTER_WF_VFS_ARENA_BASE)
    {
        off = wf_vfs_arena_copy_str_cold(eng, eng->src_arena + de.path_off, de.path_len);
    }
    if (off != 0u)
    {
        pool->dep_files[pool->dep_file_used] = (WfDepExtra){
            .path_off = off,
            .path_len = de.path_len,
            .sys = de.sys,
            .local = 0u,
            .parent = -1,
        };
        pool->dep_file_used += 1u;
        pool->var_dep_file_count[vidx] += 1u;
    }
}

// Stores those files for variant vidx, segment by segment: the kept entries belong to segment 0, and each include
// point records where its segment ends in them (df_end), so a replay lists the files of the segments it replays.
BUSTER_WF_COLD
static void wf_hdr_rec_dep_files_cold(WfEngine* eng, WfHdrReplayPool* pool, WfHdrRecorder* rec, uint32_t vidx, uint32_t hc_start, uint32_t hc_end)
{
    for (uint32_t hi = 0u; hi < hc_end; hi += 1u)
    {
        const WfHdrCacheEntry* const ce = &eng->hdr_cache[hi];
        if (wf_hdr_rec_keeps_dep_file(eng, rec, hi, hc_start))
        {
            wf_hdr_rec_put_dep_file_cold(eng, pool, vidx, (WfDepExtra){
                .path_off = ce->path_off,
                .path_len = ce->path_len,
                .sys = wf_hdr_rec_rel_sys(eng, rec, eng->dep_local[hi], eng->dep_parent[hi]) ? 1u : 0u,
                .local = 0u,
                .parent = -1,
            });
        }
    }
    for (uint32_t seg = 0u; seg <= rec->ip_count; seg += 1u)
    {
        const uint32_t b = wf_hdr_rec_dx_seg_end(eng, rec, seg);
        for (uint32_t di = wf_hdr_rec_dx_seg_start(rec, seg); di < b; di += 1u)
        {
            const WfDepExtra de = eng->dep_extra[di];
            wf_hdr_rec_put_dep_file_cold(eng, pool, vidx, (WfDepExtra){
                .path_off = de.path_off,
                .path_len = de.path_len,
                .sys = wf_hdr_rec_rel_sys(eng, rec, de.local != 0u, de.parent) ? 1u : 0u,
                .local = 0u,
                .parent = -1,
            });
        }
        if (seg < rec->ip_count)
        {
            rec->ips[seg].df_end = pool->var_dep_file_count[vidx];
        }
    }
}

// A replay of segment seg of variant vidx under dep_track: the segment's kept files join the unit's dep_extra, system
// when recorded so or when the replay's includer is a system header (#5368).
BUSTER_WF_COLD
static void wf_dep_note_variant_cold(WfEngine* eng, const WfHdrReplayPool* pool, uint32_t vidx, uint32_t seg)
{
    const int32_t top = wf_dep_frame_hdr(eng, eng->inc_depth);
    const bool includer_sys = wf_dep_top_sys(eng);
    // A recording open around this replay keeps what it lists from its own start on, so an entry listed before the
    // outermost one started does not count as listed (#5368).
    const uint32_t rec_base = eng->hdr_pool->rec_depth > 0u ? eng->hdr_pool->rec_stack[0].dep_extra_base : UINT32_MAX;
    const WfHdrVariant* const v = &pool->vars[vidx];
    const WfHdrIncPoint* const ips = pool->ips + v->ip_start;
    const uint32_t start = pool->var_dep_file_start[vidx];
    const uint32_t count = seg < v->ip_count ? ips[seg].df_end : pool->var_dep_file_count[vidx];
    for (uint32_t i = seg == 0u ? 0u : ips[seg - 1u].df_end; i < count && !eng->failed; i += 1u)
    {
        const WfDepExtra de = pool->dep_files[start + i];
        // Each path once a unit: a header replayed many times lists its files once.
        // A repeat listed under a user includer is no system header (clang lists a file one user inclusion enters).
        const bool sys = de.sys != 0u || includer_sys;
        uint32_t slot = (de.path_off * UINT32_C(0x9e3779b1)) >> 19;
        bool seen = false;
        bool placed = false;
        for (uint32_t probe = 0u; !seen && !placed && probe < BUSTER_WF_DEP_SEEN_SLOTS; probe += 1u)
        {
            if (eng->dep_seen_gen[slot] != eng->dep_seen_epoch)
            {
                eng->dep_seen_gen[slot] = eng->dep_seen_epoch;
                eng->dep_seen_off[slot] = de.path_off;
                eng->dep_seen_idx[slot] = eng->dep_extra_count;
                placed = true;
            }
            else if (eng->dep_seen_off[slot] == de.path_off)
            {
                seen = rec_base == UINT32_MAX || eng->dep_seen_idx[slot] >= rec_base;
                if (seen && !sys)
                {
                    eng->dep_extra[eng->dep_seen_idx[slot]].sys = 0u;
                }
                if (!seen)
                {
                    eng->dep_seen_idx[slot] = eng->dep_extra_count;
                    placed = true;
                }
            }
            else
            {
                slot = (slot + 1u) & (BUSTER_WF_DEP_SEEN_SLOTS - 1u);
            }
        }
        if (seen)
        {
            // Listed already.
        }
        else if (eng->dep_extra_count >= BUSTER_WF_MAX_DEP_EXTRA)
        {
            wf_fail_cold(eng, "depfile dependency list capacity exceeded");
        }
        else
        {
            eng->dep_extra[eng->dep_extra_count] = (WfDepExtra){
                .path_off = de.path_off,
                .path_len = de.path_len,
                .sys = sys ? 1u : 0u,
                .local = de.sys,
                .parent = (int16_t)top,
            };
            eng->dep_extra_count += 1u;
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_start_cold(WfEngine* eng, uint64_t dev, uint64_t ino, uint32_t dir_idx, uint32_t hdr_cache_base)
{
    // Under dep_track a recording keeps system flags relative to the header that includes the recorded one
    // (wf_hdr_rec_rel_sys, #5368). The header's frame is on top here, its includer's below.
    const int32_t includer = eng->inc_depth >= 1u ? wf_dep_frame_hdr(eng, eng->inc_depth - 1u) : -1;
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
                if (s->dev == 0u && s->ino == 0u)
                {
                    break;
                }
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
                rec->dep_extra_base = eng->dep_extra_count;
                rec->dep_enter_base = eng->dep_enter_counter;
                rec->dep_includer = includer;
                eng->hdr_rec = rec;
                eng->hdr_rec_active = true;
            }
        }
    }
}

// A compositional recording reaches an #include in its header's own text: it keeps an include point and stops
// recording until the child is done, so the child's tokens, definitions and dependencies stay out of its variant.
BUSTER_WF_WARM_FE
static WfHdrIncPoint* wf_hdr_rec_note_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next)
{
    WfHdrIncPoint* result = NULL;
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
            ip->dx_start = eng->dep_extra_count;
            ip->dx_resume = eng->dep_extra_count;
            if (rel > 0u)
            {
                memcpy(ip->if_snap, eng->pp_if_stack + base, rel);
            }
            // A new segment: its dependencies and symbols are recorded again, since the child may change them.
            for (uint32_t i = 0u; i < rec->dep_count; i += 1u)
            {
                rec->dep_ht[rec->dep_ht_dirty[i]] = 0u;
            }
            for (uint32_t i = 0u; i < rec->sym_count; i += 1u)
            {
                rec->sym_ht[rec->sym_ht_dirty[i]] = 0u;
            }
            rec->suspend_depth = eng->inc_depth + 1u;
            eng->hdr_rec_active = false;
            result = ip;
        }
    }
    return result;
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
            if (rec->ip_count > 0u)
            {
                rec->ips[rec->ip_count - 1u].dx_resume = eng->dep_extra_count;
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_capture_tokens_cold(WfEngine* eng, uint32_t start_idx, uint32_t end_idx)
{
    bool done = false;
    if (!(!eng->hdr_rec_active || eng->hdr_pool == NULL || eng->hdr_rec == NULL || end_idx <= start_idx))
    {
        wf_restore_spelled_ints_range(eng, start_idx, end_idx);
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

                    if (BUSTER_UNLIKELY(_mm512_cmpge_epu8_mask(vk, v_bad) != 0u))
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
                        if (BUSTER_LIKELY(d >= 1u && d < 128u))
                        {
                            const uint64_t bit = UINT64_C(1) << (d & 63u);
                            const uint32_t w = d >> 6;
                            const uint64_t sk = w == 0u ? kw_skip0 : kw_skip1;
                            if ((sk & bit) == 0u)
                            {
                                rec->used_kw_mask[w] |= bit;
                            }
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
                            if (BUSTER_UNLIKELY(d == 0u || d >= BUSTER_WF_MAX_IDENTS))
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
                                    const uint8_t* const nm = wf_ident_ptr(eng, d);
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
                                if (BUSTER_UNLIKELY(sidx == UINT32_MAX))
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
                            while (BUSTER_UNLIKELY(m_lit != 0u))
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
                if (rv->used_inc_next != 0u)
                {
                    rec->used_inc_next = true;
                }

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
                        if (BUSTER_UNLIKELY(d == 0u || d >= BUSTER_WF_MAX_IDENTS))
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
                            if (BUSTER_UNLIKELY(sidx == UINT32_MAX))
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
                        if (rv->has_float != 0u)
                        {
                            rec->has_float = true;
                        }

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
                                while (BUSTER_UNLIKELY(m_i64 != 0u))
                                {
                                    const uint32_t b = (uint32_t)__builtin_ctzll(m_i64);
                                    m_i64 &= m_i64 - 1u;
                                    rtd[rel + b] = i64_base + vd[rel + b];
                                }
                                uint64_t m_f64 = (uint64_t)_mm512_cmpeq_epi8_mask(vkv, v_f64);
                                while (BUSTER_UNLIKELY(m_f64 != 0u))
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
            if (ce->dev == v->dev && ce->ino == v->ino)
            {
                have_root = true;
            }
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
                for (uint32_t i = 0u; i < v->dep_count; i += 1u)
                {
                    str_bytes += (uint32_t)src_deps[i].name_len + 1u;
                }
                for (uint32_t i = 0u; i < v->sym_count; i += 1u)
                {
                    str_bytes += (uint32_t)src_syms[i].name_len + 1u;
                }
                for (uint32_t i = 0u; i < v->mac_count; i += 1u)
                {
                    str_bytes += (uint32_t)src_macs[i].name_len + 1u;
                }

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
                                    memcpy(buf + off, src_tk, v->tok_count);
                                    off += v->tok_count;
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
                                                        if (r <= 0)
                                                        {
                                                            break;
                                                        }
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
                                                            if (roff + rsz > got)
                                                            {
                                                                valid_prev = false;
                                                                break;
                                                            }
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
                                                    if (w <= 0)
                                                    {
                                                        ok_w = false;
                                                        break;
                                                    }
                                                    wr += (size_t)w;
                                                }
                                            }
                                            if (ok_w)
                                            {
                                                size_t wr = 0u;
                                                while (wr < rec_bytes)
                                                {
                                                    const ssize_t w = write(wfd, buf + wr, rec_bytes - wr);
                                                    if (w <= 0)
                                                    {
                                                        ok_w = false;
                                                        break;
                                                    }
                                                    wr += (size_t)w;
                                                }
                                            }
                                            (void)close(wfd);
                                            if (ok_w)
                                            {
                                                if (rename(tmp_path, final_path) != 0)
                                                {
                                                    (void)unlink(tmp_path);
                                                }
                                            }
                                            else
                                            {
                                                (void)unlink(tmp_path);
                                            }
                                        }
                                        if (prev_buf != NULL)
                                        {
                                            free(prev_buf);
                                        }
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
                                    if (r <= 0)
                                    {
                                        break;
                                    }
                                    got += (size_t)r;
                                }
                                (void)close(fd);
                                if (got != fsz)
                                {
                                    if (heap_buf != NULL)
                                    {
                                        free(heap_buf);
                                    }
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
                                        if (next_off > fsz)
                                        {
                                            break;
                                        }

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
                                                if (df.pragma_once != 0u)
                                                {
                                                    n_po += 1u;
                                                }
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
                                            if (df.pragma_once != 0u)
                                            {
                                                n_po += 1u;
                                            }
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
                                            if (vfs_base == 0u)
                                            {
                                                break;
                                            }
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
                                        v->batch_tok_epoch = 0u;
                                        v->baked_seg0 = 0u;
                                        v->val_seg0 = 0u;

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
                                                if (dk[i] == WF_TOK_STR)
                                                {
                                                    dd[i] += vfs_base;
                                                }
                                            }
                                            pool->tok_used += dh.tok_count;
                                        }

                                        v->dep_start = pool->dep_used;
                                        v->dep_count = dh.dep_count;
                                        if (dh.dep_count > 0u)
                                        {
                                            memcpy(pool->deps + v->dep_start, fbuf + dep_off, (size_t)dh.dep_count * sizeof(WfHdrDep));
                                            for (uint32_t i = 0u; i < dh.dep_count; i += 1u)
                                            {
                                                pool->deps[v->dep_start + i].name_off += str_base;
                                            }
                                            pool->dep_used += dh.dep_count;
                                        }

                                        v->sym_start = pool->sym_used;
                                        v->sym_count = dh.sym_count;
                                        if (dh.sym_count > 0u)
                                        {
                                            memcpy(pool->syms + v->sym_start, fbuf + sym_off, (size_t)dh.sym_count * sizeof(WfHdrSym));
                                            for (uint32_t i = 0u; i < dh.sym_count; i += 1u)
                                            {
                                                pool->syms[v->sym_start + i].name_off += str_base;
                                            }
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
                                                if (m->eff_kind == 3u)
                                                {
                                                    m->val_a += vfs_base;
                                                }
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
                                    if (heap_buf != NULL)
                                    {
                                        free(heap_buf);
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
                    if (rec->compose && (eng->hdr_cache[hi].dev != rec->dev || eng->hdr_cache[hi].ino != rec->ino))
                    {
                        continue;
                    }
                    if (eng->hdr_cache[hi].vfs_idx >= 0)
                    {
                        n_he += 1u;
                    }
                    else if (eng->hdr_cache[hi].pragma_once)
                    {
                        hdrs_ok = false;
                        break;
                    }
                }
                // A compositional variant with include points needs its header's own entry: its continuation frame takes the
                // header's path and source from it.
                if (rec->compose && rec->ip_count > 0u && n_he == 0u)
                {
                    hdrs_ok = false;
                }
                // Under dep_track the variant also keeps the files a replay would not recreate (#5368): entries without a VFS
                // entry, and what the recording listed unentered. Without room for them it is not committed.
                const uint32_t n_df = eng->dep_track ? wf_hdr_rec_dep_file_count_cold(eng, rec, hc_start, hc_end) : 0u;
                if (pool->dep_file_used + n_df > BUSTER_WF_HR_MAX_DEP_FILES)
                {
                    hdrs_ok = false;
                }
                if (hdrs_ok && pool->hdr_used + n_he <= BUSTER_WF_HR_MAX_HDR_EFFS)
                {
                    const uint32_t vidx = pool->var_count++;
                    WfHdrVariant* const v = &pool->vars[vidx];
                    pool->var_dep_file_start[vidx] = pool->dep_file_used;
                    pool->var_dep_file_count[vidx] = 0u;
                    if (n_df != 0u)
                    {
                        wf_hdr_rec_dep_files_cold(eng, pool, rec, vidx, hc_start, hc_end);
                    }
                    v->dev = rec->dev;
                    v->ino = rec->ino;
                    v->used_kw_mask[0] = rec->used_kw_mask[0];
                    v->used_kw_mask[1] = rec->used_kw_mask[1];
                    v->dir_idx = rec->dir_idx;
                    v->batch_tok_epoch = 0u;
                    v->baked_seg0 = 0u;
                    v->val_seg0 = 0u;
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
                        if (rec->compose && (ce->dev != rec->dev || ce->ino != rec->ino))
                        {
                            continue;
                        }
                        if (ce->vfs_idx >= 0)
                        {
                            pool->hdrs[pool->hdr_used++] = (WfHdrGuardEff){
                                .dev = ce->dev,
                                .ino = ce->ino,
                                .vfs_idx = (uint32_t)ce->vfs_idx,
                                .pragma_once = ce->pragma_once ? 1u : 0u,
                                .sys = eng->dep_track && wf_hdr_rec_rel_sys(eng, rec, eng->dep_local[hi], eng->dep_parent[hi]) ? 1u : 0u,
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
                if (parent->suspend_depth == rec_inc_depth)
                {
                    parent->suspend_depth = 0u;
                }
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

// Lazily bake a header segment's validation dependencies (k0/k2 presence bitmasks + compact k1 value-dep tail)
// and must_not_be_macro symbol bitmasks into pool->baked_val_* once per batch_ident_epoch (#5273 Ideas 1 & 2).
BUSTER_WF_COLD
static uint16_t wf_hdr_bake_val_seg_cold(
    WfHdrReplayPool* pool, const WfHdrVariant* v,
    uint32_t dep_a, uint32_t dep_b, uint32_t sym_a, uint32_t sym_b, uint32_t epoch)
{
    uint16_t result = 0xffffu;
    const uint32_t ndep = dep_b > dep_a ? (dep_b - dep_a) : 0u;
    const uint32_t nsym = sym_b > sym_a ? (sym_b - sym_a) : 0u;
    if (ndep <= BUSTER_WF_HR_REC_MAX_DEPS && nsym <= BUSTER_WF_HR_REC_MAX_SYMS)
    {
        bool ok = true;
        WfBakedDepWord dw[BUSTER_WF_HR_REC_MAX_DEPS];
        WfBatchDep k1[BUSTER_WF_HR_REC_MAX_DEPS];
        WfBakedBit sw[BUSTER_WF_HR_REC_MAX_SYMS];
        uint32_t ndw = 0u;
        uint32_t nk1 = 0u;
        uint32_t nsw = 0u;

        const WfHdrDep* const deps = pool->deps + v->dep_start;
        for (uint32_t di = dep_a; di < dep_b; di += 1u)
        {
            const WfHdrDep* const d = &deps[di];
            const uint32_t id = d->batch_id;
            if (d->kind == 0u)
            {
                if (id == 0u)
                {
                    continue;
                }
                if (id >= BUSTER_WF_MAX_IDENTS)
                {
                    ok = false;
                    break;
                }
                const uint32_t w = id >> 6;
                const uint64_t bit = UINT64_C(1) << (id & 63u);
                bool found = false;
                for (uint32_t j = ndw; j > 0u; j -= 1u)
                {
                    if (dw[j - 1u].w == w)
                    {
                        dw[j - 1u].must0 |= bit;
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    dw[ndw++] = (WfBakedDepWord){
                        .must1 = 0u,
                        .must0 = bit,
                        .w = w,
                        .pad = 0u,
                    };
                }
            }
            else if (d->kind == 1u)
            {
                if (id == 0u || id >= BUSTER_WF_MAX_IDENTS)
                {
                    ok = false;
                    break;
                }
                k1[nk1++] = (WfBatchDep){
                    .dh = d->def_hash,
                    .id = id,
                    .pad = 0u,
                };
            }
            else
            {
                if (id == 0u || id >= BUSTER_WF_MAX_IDENTS)
                {
                    ok = false;
                    break;
                }
                const uint32_t w = id >> 6;
                const uint64_t bit = UINT64_C(1) << (id & 63u);
                bool found = false;
                for (uint32_t j = ndw; j > 0u; j -= 1u)
                {
                    if (dw[j - 1u].w == w)
                    {
                        dw[j - 1u].must1 |= bit;
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    dw[ndw++] = (WfBakedDepWord){
                        .must1 = bit,
                        .must0 = 0u,
                        .w = w,
                        .pad = 0u,
                    };
                }
            }
        }

        if (ok)
        {
            const WfHdrSym* const syms = pool->syms + v->sym_start;
            for (uint32_t si = sym_a; si < sym_b; si += 1u)
            {
                if (syms[si].must_not_be_macro != 0u)
                {
                    const uint32_t id = syms[si].batch_id;
                    if (id == 0u)
                    {
                        continue;
                    }
                    if (id >= BUSTER_WF_MAX_IDENTS)
                    {
                        ok = false;
                        break;
                    }
                    const uint32_t w = id >> 6;
                    const uint64_t bit = UINT64_C(1) << (id & 63u);
                    bool found = false;
                    for (uint32_t j = nsw; j > 0u; j -= 1u)
                    {
                        if (sw[j - 1u].w == w)
                        {
                            sw[j - 1u].m |= bit;
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                    {
                        sw[nsw++] = (WfBakedBit){
                            .m = bit,
                            .w = w,
                            .pad = 0u,
                        };
                    }
                }
            }
        }

        if (ok)
        {
            if (ndw == 0u && nk1 == 0u && nsw == 0u)
            {
                result = 0xfffeu;
            }
            else if (pool->baked_val_seg_count < BUSTER_WF_HR_MAX_VAL_SEGS &&
                     pool->baked_val_dw_used + ndw <= BUSTER_WF_HR_MAX_VAL_DW &&
                     pool->baked_val_k1_used + nk1 <= BUSTER_WF_HR_MAX_VAL_K1 &&
                     pool->baked_val_sw_used + nsw <= BUSTER_WF_HR_MAX_VAL_SW)
            {
                const uint32_t sidx = pool->baked_val_seg_count++;
                const uint32_t dw_off = pool->baked_val_dw_used;
                const uint32_t k1_off = pool->baked_val_k1_used;
                const uint32_t sw_off = pool->baked_val_sw_used;
                pool->baked_val_dw_used = dw_off + ndw;
                pool->baked_val_k1_used = k1_off + nk1;
                pool->baked_val_sw_used = sw_off + nsw;
                if (ndw > 0u)
                {
                    memcpy(pool->baked_val_dw + dw_off, dw, (size_t)ndw * sizeof(WfBakedDepWord));
                }
                if (nk1 > 0u)
                {
                    memcpy(pool->baked_val_k1 + k1_off, k1, (size_t)nk1 * sizeof(WfBatchDep));
                }
                if (nsw > 0u)
                {
                    memcpy(pool->baked_val_sw + sw_off, sw, (size_t)nsw * sizeof(WfBakedBit));
                }
                pool->baked_val_segs[sidx] = (WfBakedValSeg){
                    .epoch = epoch,
                    .dw_off = (uint16_t)dw_off,
                    .dw_cnt = (uint16_t)ndw,
                    .k1_off = (uint16_t)k1_off,
                    .k1_cnt = (uint16_t)nk1,
                    .sw_off = (uint16_t)sw_off,
                    .sw_cnt = (uint16_t)nsw,
                };
                result = (uint16_t)(sidx + 1u);
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_hdr_check_baked_val(
    const WfEngine* eng, const WfHdrReplayPool* pool, const WfBakedValSeg* vs)
{
    bool ok = true;
    const uint32_t ndw = vs->dw_cnt;
    if (ndw != 0u)
    {
        const WfBakedDepWord* const restrict dw = pool->baked_val_dw + vs->dw_off;
        const uint64_t* const restrict def_bits = eng->is_defined_bits;
        uint64_t bad = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
        for (uint32_t i = 0u; i < ndw; i += 1u)
        {
            const uint64_t w = def_bits[dw[i].w];
            bad |= (~w & dw[i].must1) | (w & dw[i].must0);
        }
        if (bad != 0u)
        {
            ok = false;
        }
    }
    if (ok && vs->k1_cnt != 0u)
    {
        const WfBatchDep* const restrict k1 = pool->baked_val_k1 + vs->k1_off;
        const uint32_t nk1 = vs->k1_cnt;
        const uint64_t* const restrict mac_bits = eng->is_macro_bits;
        const uint16_t* const restrict mac_of_id = eng->macro_of_ident;
        const uint64_t* const restrict def_hash_tbl = eng->macro_def_hash;
        for (uint32_t i = 0u; i < nk1; i += 1u)
        {
            const uint32_t id = k1[i].id;
            const uint32_t mid = (((mac_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? mac_of_id[id] : 0u;
            if (mid == 0u || def_hash_tbl[mid] != k1[i].dh)
            {
                ok = false;
                break;
            }
        }
    }
    if (ok && vs->sw_cnt != 0u && eng->has_macros)
    {
        const WfBakedBit* const restrict sw = pool->baked_val_sw + vs->sw_off;
        const uint32_t nsw = vs->sw_cnt;
        const uint64_t* const restrict mac_bits = eng->is_macro_bits;
        uint64_t bad = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
        for (uint32_t i = 0u; i < nsw; i += 1u)
        {
            bad |= mac_bits[sw[i].w] & sw[i].m;
        }
        if (bad != 0u)
        {
            ok = false;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_hdr_check_fast_id_scalar_cold(
    const WfEngine* eng, const WfHdrReplayPool* pool, const WfHdrVariant* v,
    uint32_t dep_a, uint32_t dep_b, uint32_t sym_a, uint32_t sym_b)
{
    bool ok = true;
    const WfHdrDep* const deps = pool->deps + v->dep_start;
    const uint64_t* const def_bits = eng->is_defined_bits;
    const uint64_t* const mac_bits = eng->is_macro_bits;
    for (uint32_t di = dep_a; di < dep_b; di += 1u)
    {
        const WfHdrDep* const d = &deps[di];
        const uint32_t id = d->batch_id;
        const bool is_def = (id != 0u) && (((def_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        if (d->kind == 0u)
        {
            if (is_def)
            {
                ok = false;
                break;
            }
        }
        else
        {
            if (!is_def)
            {
                ok = false;
                break;
            }
            if (d->kind == 1u)
            {
                const uint32_t mid = (((mac_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? eng->macro_of_ident[id] : 0u;
                if (mid == 0u || eng->macro_def_hash[mid] != d->def_hash)
                {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (ok && eng->has_macros)
    {
        const WfHdrSym* const restrict syms = pool->syms + v->sym_start;
        uint64_t bad = 0u;
        uint32_t si = sym_a;
        for (; si + 4u <= sym_b; si += 4u)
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
        for (; si < sym_b; si += 1u)
        {
            const uint32_t id = syms[si].must_not_be_macro ? syms[si].batch_id : 0u;
            bad |= (mac_bits[id >> 6] >> (id & 63u)) & 1u;
        }
        if (bad != 0u)
        {
            ok = false;
        }
    }
    return ok;
}

BUSTER_WF_COLD __attribute__((noinline))
static bool wf_hdr_check_slow_val_cold(
    const WfEngine* eng, const WfHdrReplayPool* pool, const WfHdrVariant* v,
    uint32_t dep_a, uint32_t dep_b, uint32_t sym_a, uint32_t sym_b)
{
    bool ok = true;
    const WfHdrDep* const deps = pool->deps + v->dep_start;
    for (uint32_t di = dep_a; di < dep_b; di += 1u)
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
                    ok = false;
                    break;
                }
            }
        }
        else
        {
            if (!bloom_hit)
            {
                ok = false;
                break;
            }
            const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + d->name_off, d->name_len, h);
            if (id == 0u || (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) == 0u))
            {
                ok = false;
                break;
            }
            if (d->kind == 1u)
            {
                const uint32_t mid = (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? eng->macro_of_ident[id] : 0u;
                if (mid == 0u || eng->macro_def_hash[mid] != d->def_hash)
                {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (ok && eng->has_macros)
    {
        const WfHdrSym* const syms = pool->syms + v->sym_start;
        for (uint32_t si = sym_a; si < sym_b; si += 1u)
        {
            const WfHdrSym* const s = &syms[si];
            if (s->must_not_be_macro != 0u)
            {
                const uint32_t h = s->hash;
                const uint64_t bm = wf_bloom_mask(h);
                if (BUSTER_UNLIKELY((eng->defined_bloom[wf_bloom_word(h)] & bm) == bm))
                {
                    const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + s->name_off, s->name_len, h);
                    if (id != 0u && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
                    {
                        ok = false;
                        break;
                    }
                }
            }
        }
    }
    return ok;
}

BUSTER_WF_WARM_FE
static const WfHdrVariant* wf_hdr_try_match_cold(WfEngine* eng, uint64_t dev, uint64_t ino, uint32_t dir_idx)
{
    const WfHdrVariant* result;
    bool done = false;
    if (BUSTER_UNLIKELY(eng->hdr_cache_enabled && eng->inc_depth == 0u))
    {
        wf_hdr_disk_load_cold(eng, dev, ino);
    }
    WfHdrReplayPool* const pool = eng->hdr_pool;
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
                const uint32_t vidx = (uint32_t)cur - 1u;
                const WfHdrVariant* const v = &pool->vars[vidx];
                cur = v->next_var;
                if (v->used_inc_next != 0u && v->dir_idx != dir_idx)
                {
                    continue;
                }
                if (((eng->is_macro_bits[0] & v->used_kw_mask[0]) | (eng->is_macro_bits[1] & v->used_kw_mask[1])) != 0u)
                {
                    continue;
                }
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
                        const int32_t ci = wf_hdr_ino_find(eng, hes[hi].dev, hes[hi].ino);
                        if (ci >= 0 && eng->hdr_cache[ci].pragma_once)
                        {
                            match = false;
                            break;
                        }
                    }
                }
                if (!match)
                {
                    continue;
                }

                const bool fast_id = (cur_epoch != 0u && v->batch_epoch == cur_epoch);
                if (BUSTER_LIKELY(fast_id))
                {
                    // #5273 Ideas 1 & 2: baked presence-dep and must_not_be_macro word bitmasks (1st THP, zero deps/syms/ips loads!).
                    uint16_t val_idx = pool->vars[vidx].val_seg0;
                    if (BUSTER_UNLIKELY(val_idx == 0u))
                    {
                        const uint32_t dep_n = v->ip_count != 0u ? pool->ips[v->ip_start].dep_end : v->dep_count;
                        const uint32_t sym_n = v->ip_count != 0u ? pool->ips[v->ip_start].sym_end : v->sym_count;
                        val_idx = wf_hdr_bake_val_seg_cold(pool, v, 0u, dep_n, 0u, sym_n, cur_epoch);
                        pool->vars[vidx].val_seg0 = val_idx;
                    }
                    if (val_idx == 0xfffeu)
                    {
                        match = true;
                    }
                    else if (BUSTER_LIKELY(val_idx != 0xffffu))
                    {
                        const WfBakedValSeg* const vs = &pool->baked_val_segs[val_idx - 1u];
                        if (BUSTER_LIKELY(vs->epoch == cur_epoch))
                        {
                            match = wf_hdr_check_baked_val(eng, pool, vs);
                        }
                        else
                        {
                            const uint32_t dep_n = v->ip_count != 0u ? pool->ips[v->ip_start].dep_end : v->dep_count;
                            const uint32_t sym_n = v->ip_count != 0u ? pool->ips[v->ip_start].sym_end : v->sym_count;
                            match = wf_hdr_check_fast_id_scalar_cold(eng, pool, v, 0u, dep_n, 0u, sym_n);
                        }
                    }
                    else
                    {
                        const uint32_t dep_n = v->ip_count != 0u ? pool->ips[v->ip_start].dep_end : v->dep_count;
                        const uint32_t sym_n = v->ip_count != 0u ? pool->ips[v->ip_start].sym_end : v->sym_count;
                        match = wf_hdr_check_fast_id_scalar_cold(eng, pool, v, 0u, dep_n, 0u, sym_n);
                    }
                }
                else
                {
                    const uint32_t dep_n = v->ip_count != 0u ? pool->ips[v->ip_start].dep_end : v->dep_count;
                    const uint32_t sym_n = v->ip_count != 0u ? pool->ips[v->ip_start].sym_end : v->sym_count;
                    match = wf_hdr_check_slow_val_cold(eng, pool, v, 0u, dep_n, 0u, sym_n);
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

// Lazily pre-bake a header segment's macros into contiguous memcpy-ready arrays + deduplicated bitset/bloom masks + contiguous ID runs (#5272).
BUSTER_WF_COLD
static uint16_t wf_hdr_bake_mac_seg_cold(
    WfHdrReplayPool* pool, const WfHdrMacEff* macs, uint32_t mi, uint32_t nmac, uint32_t epoch)
{
    static const uint64_t wf_always_plain_bits[4] = {
        UINT64_C(0xfffffffffffffffd),
        UINT64_C(0x0000000000000001),
        UINT64_C(0xfffffffffff38000),
        UINT64_C(0x7fffffffffffffff),
    };
    uint16_t result = 0xffffu;
    const uint32_t cnt = nmac - mi;
    if (cnt >= 2u && cnt <= 4096u && pool->baked_seg_count < BUSTER_WF_HR_MAX_BAKED_SEGS &&
        pool->baked_mac_used + cnt <= BUSTER_WF_HR_MAX_BAKED_MACS)
    {
        bool ok = true;
        WfBakedBit bb[BUSTER_WF_MAX_IDENTS / 64u];
        uint32_t nbw = 0u;
        WfBakedBit bl[512];
        uint32_t nbl = 0u;
        uint16_t bl_pos[512];
        memset(bl_pos, 0, sizeof(bl_pos));
        uint32_t min_id = UINT32_MAX;
        for (uint32_t k = 0u; k < cnt; k += 1u)
        {
            const WfHdrMacEff* const me = &macs[mi + k];
            const uint32_t id = me->batch_id;
            if (me->eff_kind == 0u || id == 0u || id >= BUSTER_WF_MAX_IDENTS)
            {
                ok = false;
                break;
            }
            if (id < min_id)
            {
                min_id = id;
            }
            const uint32_t w = id >> 6;
            const uint64_t bit = UINT64_C(1) << (id & 63u);
            bool found = false;
            for (uint32_t j = nbw; j > 0u; j -= 1u)
            {
                if (bb[j - 1u].w == w)
                {
                    if ((bb[j - 1u].m & bit) != 0u)
                    {
                        ok = false;
                    }
                    bb[j - 1u].m |= bit;
                    found = true;
                    break;
                }
            }
            if (!ok)
            {
                break;
            }
            if (!found)
            {
                bb[nbw++] = (WfBakedBit){
                    .m = bit,
                    .w = w,
                    .pad = 0u,
                };
            }
            const uint32_t h = me->hash;
            const uint32_t bloom_w = wf_bloom_word(h);
            const uint64_t bloom_m = wf_bloom_mask(h);
            if (bl_pos[bloom_w] == 0u)
            {
                bl[nbl] = (WfBakedBit){
                    .m = bloom_m,
                    .w = bloom_w,
                    .pad = 0u,
                };
                bl_pos[bloom_w] = (uint16_t)(nbl + 1u);
                nbl += 1u;
            }
            else
            {
                bl[bl_pos[bloom_w] - 1u].m |= bloom_m;
            }
        }
        if (ok && pool->baked_bit_used + nbw <= BUSTER_WF_HR_MAX_BAKED_WORDS &&
            pool->baked_bl_used + nbl <= BUSTER_WF_HR_MAX_BAKED_WORDS)
        {
            const uint32_t sidx = pool->baked_seg_count++;
            const uint32_t moff = pool->baked_mac_used;
            const uint32_t boff = pool->baked_bit_used;
            const uint32_t loff = pool->baked_bl_used;
            pool->baked_mac_used = moff + cnt;
            pool->baked_bit_used = boff + nbw;
            pool->baked_bl_used = loff + nbl;
            WfMacro* const d_mac = pool->baked_macs + moff;
            WfMacFast* const d_mf = pool->baked_mf + moff;
            uint64_t* const d_dh = pool->baked_dh + moff;
            uint32_t* const d_id = pool->baked_ids + moff;
            WfBakedRun runs[4096];
            uint32_t nruns = 0u;
            for (uint32_t k = 0u; k < cnt; k += 1u)
            {
                const WfHdrMacEff* const me = &macs[mi + k];
                const uint8_t ek = me->eff_kind;
                const uint32_t id = me->batch_id;
                uint64_t mf64 = 0u;
                if (ek == 2u)
                {
                    const uint8_t vk = (uint8_t)me->val_a;
                    const uint32_t vd = me->val_b;
                    const uint32_t ap = (uint32_t)((wf_always_plain_bits[vk >> 6] >> (vk & 63u)) & 1u);
                    const uint8_t fl = (uint8_t)((vk == WF_TOK_INT ? BUSTER_WF_MAC_HAS_INT : 0u) | (ap ? BUSTER_WF_MAC_ALWAYS_PLAIN : 0u));
                    d_mac[k] = (WfMacro){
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
                    d_mac[k] = (WfMacro){
                        .ident_id = id,
                        .mac_kind = WF_MAC_EMPTY,
                        .flags = BUSTER_WF_MAC_ALWAYS_PLAIN,
                    };
                    mf64 = 1u;
                }
                else
                {
                    d_mac[k] = (WfMacro){
                        .ident_id = id,
                        .mac_kind = WF_MAC_LAZY,
                        .tok_start = me->val_a,
                        .tok_count = me->val_b,
                    };
                }
                memcpy(&d_mf[k], &mf64, sizeof(mf64));
                d_dh[k] = me->def_hash;
                d_id[k] = id;
                if (nruns > 0u && id == runs[nruns - 1u].id0 + (uint32_t)runs[nruns - 1u].len)
                {
                    runs[nruns - 1u].len += 1u;
                }
                else
                {
                    runs[nruns++] = (WfBakedRun){
                        .id0 = id,
                        .rel_off = (uint16_t)k,
                        .len = 1u,
                    };
                }
            }
            uint32_t roff = 0u;
            uint16_t rcnt = 0u;
            if (nruns == 1u)
            {
                rcnt = 1u;
            }
            else if (cnt >= nruns + 3u && pool->baked_run_used + nruns <= BUSTER_WF_HR_MAX_BAKED_RUNS)
            {
                roff = pool->baked_run_used;
                pool->baked_run_used = roff + nruns;
                memcpy(pool->baked_runs + roff, runs, (size_t)nruns * sizeof(WfBakedRun));
                rcnt = (uint16_t)nruns;
            }
            memcpy(pool->baked_bits + boff, bb, (size_t)nbw * sizeof(WfBakedBit));
            memcpy(pool->baked_bl + loff, bl, (size_t)nbl * sizeof(WfBakedBit));
            pool->baked_segs[sidx] = (WfBakedMacSeg){
                .epoch = epoch,
                .mac_off = moff,
                .mac_cnt = cnt,
                .bit_off = boff,
                .bit_cnt = nbw,
                .bl_off = loff,
                .bl_cnt = nbl,
                .min_id = min_id,
                .run_off = roff,
                .run_cnt = rcnt,
                .pad = 0u,
            };
            result = (uint16_t)(sidx + 1u);
        }
    }
    return result;
}

static inline void wf_hdr_store_u32_ramp(uint32_t* restrict dst, uint32_t start, uint32_t len)
{
    const __m512i v_ramp = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m512i v_cur = _mm512_add_epi32(_mm512_set1_epi32((int)start), v_ramp);
    if (BUSTER_LIKELY(len <= 16u))
    {
        const __mmask16 km = (__mmask16)((1u << len) - 1u);
        _mm512_mask_storeu_epi32((void*)dst, km, v_cur);
    }
    else
    {
        const __m512i v_step = _mm512_set1_epi32(16);
        uint32_t j = 0u;
        for (; j + 16u <= len; j += 16u)
        {
            _mm512_storeu_si512((void*)(dst + j), v_cur);
            v_cur = _mm512_add_epi32(v_cur, v_step);
        }
        if (j < len)
        {
            const __mmask16 km = (__mmask16)((1u << (len - j)) - 1u);
            _mm512_mask_storeu_epi32((void*)(dst + j), km, v_cur);
        }
    }
}

static inline void wf_hdr_store_mac_run(
    uint16_t* restrict dst_moi, WfMacFast* restrict dst_mf, const WfMacFast* restrict src_mf,
    uint32_t mid_base, uint32_t len)
{
    const __m512i v_ramp = _mm512_set_epi16(
        31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16,
        15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    __m512i v_mid = _mm512_add_epi16(_mm512_set1_epi16((short)(uint16_t)mid_base), v_ramp);
    if (BUSTER_LIKELY(len <= 32u))
    {
        const __mmask32 km = (__mmask32)((UINT64_C(1) << len) - 1u);
        _mm512_mask_storeu_epi16((void*)dst_moi, km, v_mid);
    }
    else
    {
        const __m512i v_step = _mm512_set1_epi16(32);
        uint32_t j = 0u;
        for (; j + 32u <= len; j += 32u)
        {
            _mm512_storeu_si512((void*)(dst_moi + j), v_mid);
            v_mid = _mm512_add_epi16(v_mid, v_step);
        }
        if (j < len)
        {
            const __mmask32 km = (__mmask32)((UINT64_C(1) << (len - j)) - 1u);
            _mm512_mask_storeu_epi16((void*)(dst_moi + j), km, v_mid);
        }
    }
    if (BUSTER_LIKELY(len <= 8u))
    {
        const __mmask8 km = (__mmask8)((1u << len) - 1u);
        _mm512_mask_storeu_epi64((void*)dst_mf, km, _mm512_maskz_loadu_epi64(km, (const void*)src_mf));
    }
    else if (len <= 16u)
    {
        const __m512i v0 = _mm512_loadu_si512((const void*)src_mf);
        const __m512i v1 = _mm512_loadu_si512((const void*)(src_mf + len - 8u));
        _mm512_storeu_si512((void*)dst_mf, v0);
        _mm512_storeu_si512((void*)(dst_mf + len - 8u), v1);
    }
    else
    {
        memcpy(dst_mf, src_mf, (size_t)len * sizeof(WfMacFast));
    }
}

static inline void wf_hdr_bump_imv_run(uint32_t* restrict dst_imv, uint32_t len)
{
    const __m512i v_one = _mm512_set1_epi32(1);
    uint32_t j = 0u;
    for (; j + 16u <= len; j += 16u)
    {
        const __m512i cur = _mm512_loadu_si512((const void*)(dst_imv + j));
        _mm512_storeu_si512((void*)(dst_imv + j), _mm512_add_epi32(cur, v_one));
    }
    if (j < len)
    {
        const __mmask16 km = (__mmask16)((1u << (len - j)) - 1u);
        const __m512i cur = _mm512_maskz_loadu_epi32(km, (const void*)(dst_imv + j));
        _mm512_mask_storeu_epi32((void*)(dst_imv + j), km, _mm512_add_epi32(cur, v_one));
    }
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
    if (BUSTER_UNLIKELY(fast_id && v->tok_count > 0u && v->batch_tok_epoch != eng->batch_ident_epoch))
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
    uint32_t* const remap = pool->replay_remap;
    if (BUSTER_UNLIKELY(!tok_batch_ok || parent_rec))
    {
        if (BUSTER_LIKELY(fast_id))
        {
            for (uint32_t si = sg.sym_a; si < nsym; si += 1u)
            {
                remap[si] = syms[si].batch_id;
            }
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
    uint32_t mac_cnt = eng->macro_count;
    const uint32_t nmac = sg.mac_b;
    uint32_t mi = sg.mac_a;
    if (BUSTER_UNLIKELY(nmac > mi && mac_cnt + (nmac - mi) + 1u >= eng->macro_cap))
    {
        (void)wf_grow_macro_tables_cold(eng, mac_cnt + (nmac - mi) + 2u);
    }
    const WfHdrMacEff* const restrict macs = pool->macs + v->mac_start;
    WfMacro* const restrict mac_tbl = eng->macros;
    WfMacFast* const restrict mf_tbl = eng->mac_fast;
    WfMacFast* restrict mf_id_tbl = eng->mac_fast_id;
    uint16_t* restrict mac_of_id = eng->macro_of_ident;
    uint32_t* const restrict mac_id_tbl = eng->macro_ident_id;
    uint64_t* const restrict def_hash_tbl = eng->macro_def_hash;
    uint32_t* const restrict pdep_tbl = eng->macro_pdep;
    uint64_t* const restrict imb = eng->is_macro_bits;
    uint64_t* const restrict idb = eng->is_defined_bits;
    uint64_t* const restrict bloom = eng->defined_bloom;
    const bool has_pdep = (eng->pp_plan_dep_used != 0u);
    bool has_def = eng->has_defines;
    bool any_def = false;
    if (BUSTER_UNLIKELY(eng->pre_capturing && eng->pre_pool != NULL))
    {
        for (uint32_t di = sg.dep_a; di < sg.dep_b; di += 1u)
        {
            const WfHdrDep* const d = &pool->deps[v->dep_start + di];
            wf_pre_note_tested_cold(eng, pool->strs + d->name_off, d->name_len, d->hash);
        }
        for (uint32_t si = sg.sym_a; si < sg.sym_b; si += 1u)
        {
            const WfHdrSym* const sy = &pool->syms[v->sym_start + si];
            wf_pre_note_tested_cold(eng, pool->strs + sy->name_off, sy->name_len, sy->hash);
        }
    }
    // Pre-baked contiguous AVX-512 memcpy replay when all macros in the segment are fresh (~98% of musl/lua replays!).
    if (BUSTER_LIKELY(fast_id && !parent_rec && !eng->pp_has_line_macros &&
                         (nmac > mi) && (mac_cnt + (nmac - mi) < eng->macro_cap)))
    {
        if (nmac - mi == 1u && !has_pdep)
        {
            const WfHdrMacEff* const me = &macs[mi];
            const uint32_t id = me->batch_id;
            if (BUSTER_LIKELY(me->eff_kind == 1u && id != 0u && id < eng->ident_cap))
            {
                const uint64_t id_bit = UINT64_C(1) << (id & 63u);
                if (BUSTER_LIKELY((imb[id >> 6] & id_bit) == 0u))
                {
                    const uint32_t mid = ++mac_cnt;
                    mac_of_id[id] = (uint16_t)mid;
                    mac_id_tbl[mid] = id;
                    wf_note_snap_id(eng, id);
                    mac_tbl[mid] = (WfMacro){
                        .ident_id = id,
                        .mac_kind = WF_MAC_EMPTY,
                        .flags = BUSTER_WF_MAC_ALWAYS_PLAIN,
                    };
                    const uint64_t mf64 = 1u;
                    memcpy(&mf_tbl[mid], &mf64, sizeof(mf64));
                    memcpy(&mf_id_tbl[id], &mf64, sizeof(mf64));
                    def_hash_tbl[mid] = me->def_hash;
                    pdep_tbl[mid] = 0u;
                    imb[id >> 6] |= id_bit;
                    idb[id >> 6] |= id_bit;
                    bloom[wf_bloom_word(me->hash)] |= wf_bloom_mask(me->hash);
                    has_def = true;
                    any_def = true;
                    mi = nmac;
                }
            }
        }
        uint16_t* const baked_slot = (seg == 0u)
                                         ? &pool->vars[(uint32_t)(v - pool->vars)].baked_seg0
                                         : &pool->ips[v->ip_start + seg - 1u].baked_seg;
        uint16_t bidx = (mi < nmac) ? *baked_slot : 0u;
        if (BUSTER_UNLIKELY(mi < nmac && bidx == 0u && (nmac - mi) >= 2u))
        {
            bidx = wf_hdr_bake_mac_seg_cold(pool, macs, mi, nmac, eng->batch_ident_epoch);
            *baked_slot = bidx;
        }
        if (BUSTER_LIKELY(bidx != 0u && bidx != 0xffffu))
        {
            const WfBakedMacSeg* const bs = &pool->baked_segs[bidx - 1u];
            if (BUSTER_LIKELY(bs->epoch == eng->batch_ident_epoch))
            {
                // #5272 Sub-part 1: word-level bitmask-AND overlap check over baked_bits (invariant: mac_of_id[id]!=0 iff is_macro_bits[id]).
                const WfBakedBit* const restrict bb = pool->baked_bits + bs->bit_off;
                const uint32_t nbw = bs->bit_cnt;
                uint64_t any_ov = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
                for (uint32_t k = 0u; k < nbw; k += 1u)
                {
                    any_ov |= imb[bb[k].w] & bb[k].m;
                }
                if (BUSTER_LIKELY(any_ov == 0u))
                {
                    if (BUSTER_UNLIKELY(has_pdep))
                    {
                        const uint64_t* const restrict dbits = eng->pp_plan_dep_bits;
                        uint64_t dep_hit = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
                        for (uint32_t k = 0u; k < nbw; k += 1u)
                        {
                            const uint32_t w = bb[k].w;
                            const uint64_t m = bb[k].m;
                            imb[w] |= m;
                            idb[w] |= m;
                            dep_hit |= dbits[w] & m;
                        }
                        if (dep_hit != 0u)
                        {
                            eng->pp_macro_gen += 1u;
                        }
                    }
                    else
                    {
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
                        for (uint32_t k = 0u; k < nbw; k += 1u)
                        {
                            const uint32_t w = bb[k].w;
                            const uint64_t m = bb[k].m;
                            imb[w] |= m;
                            idb[w] |= m;
                        }
                    }
                    const uint32_t cnt = bs->mac_cnt;
                    const uint32_t sid_hwm = eng->snap_id_hwm;
                    if (BUSTER_UNLIKELY(bs->min_id <= sid_hwm))
                    {
                        const uint32_t* const restrict b_ids_low = pool->baked_ids + bs->mac_off;
                        for (uint32_t k = 0u; k < cnt; k += 1u)
                        {
                            if (b_ids_low[k] <= sid_hwm)
                            {
                                wf_note_snap_id(eng, b_ids_low[k]);
                            }
                        }
                    }
                    const uint32_t base = mac_cnt + 1u;
                    const WfMacFast* const restrict b_mf = pool->baked_mf + bs->mac_off;
                    memcpy(mac_tbl + base, pool->baked_macs + bs->mac_off, (size_t)cnt * sizeof(WfMacro));
                    memcpy(mf_tbl + base, b_mf, (size_t)cnt * sizeof(WfMacFast));
                    memcpy(def_hash_tbl + base, pool->baked_dh + bs->mac_off, (size_t)cnt * sizeof(uint64_t));
                    memset(pdep_tbl + base, 0, (size_t)cnt * sizeof(uint32_t));
                    // #5272 Sub-part 3: dense AVX-512 bulk copy for contiguous ID runs (0 baked_ids loads on full-contig segments).
                    const uint32_t nruns = bs->run_cnt;
                    if (BUSTER_LIKELY(nruns == 1u))
                    {
                        const uint32_t id0 = bs->min_id;
                        wf_hdr_store_u32_ramp(mac_id_tbl + base, id0, cnt);
                        wf_hdr_store_mac_run(mac_of_id + id0, mf_id_tbl + id0, b_mf, base, cnt);
                        if (BUSTER_UNLIKELY(has_pdep))
                        {
                            wf_hdr_bump_imv_run(eng->ident_mac_ver + id0, cnt);
                        }
                    }
                    else if (nruns > 1u)
                    {
                        memcpy(mac_id_tbl + base, pool->baked_ids + bs->mac_off, (size_t)cnt * sizeof(uint32_t));
                        const WfBakedRun* const restrict runs = pool->baked_runs + bs->run_off;
                        for (uint32_t r = 0u; r < nruns; r += 1u)
                        {
                            const uint32_t id0 = runs[r].id0;
                            const uint32_t rel = runs[r].rel_off;
                            const uint32_t len = runs[r].len;
                            if (len == 1u)
                            {
                                mac_of_id[id0] = (uint16_t)(base + rel);
                                mf_id_tbl[id0] = b_mf[rel];
                            }
                            else
                            {
                                wf_hdr_store_mac_run(mac_of_id + id0, mf_id_tbl + id0, b_mf + rel, base + rel, len);
                            }
                        }
                        if (BUSTER_UNLIKELY(has_pdep))
                        {
                            uint32_t* const restrict imv = eng->ident_mac_ver;
                            for (uint32_t r = 0u; r < nruns; r += 1u)
                            {
                                const uint32_t id0 = runs[r].id0;
                                const uint32_t len = runs[r].len;
                                if (len == 1u)
                                {
                                    imv[id0] += 1u;
                                }
                                else
                                {
                                    wf_hdr_bump_imv_run(imv + id0, len);
                                }
                            }
                        }
                    }
                    else
                    {
                        const uint32_t* const restrict b_ids = pool->baked_ids + bs->mac_off;
                        memcpy(mac_id_tbl + base, b_ids, (size_t)cnt * sizeof(uint32_t));
                        if (BUSTER_UNLIKELY(has_pdep))
                        {
                            uint32_t* const restrict imv = eng->ident_mac_ver;
                            for (uint32_t k = 0u; k < cnt; k += 1u)
                            {
                                const uint32_t id = b_ids[k];
                                mac_of_id[id] = (uint16_t)(base + k);
                                mf_id_tbl[id] = b_mf[k];
                                imv[id] += 1u;
                            }
                        }
                        else
                        {
                            for (uint32_t k = 0u; k < cnt; k += 1u)
                            {
                                const uint32_t id = b_ids[k];
                                mac_of_id[id] = (uint16_t)(base + k);
                                mf_id_tbl[id] = b_mf[k];
                            }
                        }
                    }
                    const WfBakedBit* const restrict bl = pool->baked_bl + bs->bl_off;
                    const uint32_t nbl = bs->bl_cnt;
                    for (uint32_t k = 0u; k < nbl; k += 1u)
                    {
                        bloom[bl[k].w] |= bl[k].m;
                    }
                    mac_cnt += cnt;
                    has_def = true;
                    any_def = true;
                    mi = nmac;
                }
            }
        }
        if (BUSTER_LIKELY(!has_pdep))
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
                }
                _mm_prefetch((const char*)(bloom + (pm->hash & 511u)), _MM_HINT_T0);
            }
            const WfHdrMacEff* const me = &macs[mi];
            const uint8_t ek = me->eff_kind;
            const uint32_t id = me->batch_id;
            if (BUSTER_UNLIKELY(ek == 0u))
            {
                if (has_def && id != 0u && (((idb[id >> 6] >> (id & 63u)) & 1u) != 0u))
                {
                    eng->macro_count = mac_cnt;
                    wf_pp_undef_id(eng, id);
                }
                continue;
            }
            if (BUSTER_UNLIKELY(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
            {
                break;
            }
            uint32_t mid = mac_of_id[id];
            if (mid == 0u)
            {
                mid = ++mac_cnt;
                mac_of_id[id] = (uint16_t)mid;
                mac_id_tbl[mid] = id;
            }
            wf_note_mac_mut(eng, mid, id);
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
            }
            memcpy(&mf_tbl[mid], &mf64, sizeof(mf64));
            memcpy(&mf_id_tbl[id], &mf64, sizeof(mf64));
            const uint32_t h = me->hash;
            def_hash_tbl[mid] = me->def_hash;
            pdep_tbl[mid] = 0u;
            const uint64_t id_bit = UINT64_C(1) << (id & 63u);
            imb[id >> 6] |= id_bit;
            idb[id >> 6] |= id_bit;
            bloom[wf_bloom_word(h)] |= wf_bloom_mask(h);
            has_def = true;
            any_def = true;
            }
        }
    }
    for (; mi < nmac; mi += 1u)
    {
        if (mi + 4u < nmac)
        {
            const WfHdrMacEff* const pm = &macs[mi + 4u];
            if (BUSTER_LIKELY(fast_id))
            {
                const uint32_t pid = pm->batch_id;
                if (pid < BUSTER_WF_MAX_IDENTS)
                {
                    _mm_prefetch((const char*)(mac_of_id + pid), _MM_HINT_T0);
                    if (has_pdep)
                    {
                        _mm_prefetch((const char*)(eng->ident_mac_ver + pid), _MM_HINT_T0);
                    }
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
        if (BUSTER_UNLIKELY(ek == 0u))
        {
            if (has_def)
            {
                if (BUSTER_LIKELY(fast_id))
                {
                    const uint32_t id = me->batch_id;
                    if (id >= 1u && id < 128u)
                    {
                        child_ldef_kw[id >> 6] |= UINT64_C(1) << (id & 63u);
                    }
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
                        if (id >= 1u && id < 128u)
                        {
                            child_ldef_kw[id >> 6] |= UINT64_C(1) << (id & 63u);
                        }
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
        if (BUSTER_LIKELY(fast_id && me->batch_id != 0u))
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
            mac_of_id = eng->macro_of_ident;
            mf_id_tbl = eng->mac_fast_id;
        }
        if (BUSTER_UNLIKELY(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
        {
            continue;
        }
        if (BUSTER_UNLIKELY(id < 128u))
        {
            child_ldef_kw[id >> 6] |= UINT64_C(1) << (id & 63u);
        }
        uint32_t mid = mac_of_id[id];
        if (mid == 0u)
        {
            if (BUSTER_UNLIKELY(mac_cnt + 1u >= eng->macro_cap))
            {
                wf_fail_cold(eng, "macro table capacity exceeded");
                continue;
            }
            mid = ++mac_cnt;
            mac_of_id[id] = (uint16_t)mid;
            mac_id_tbl[mid] = id;
        }
        wf_note_mac_mut(eng, mid, id);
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
        }
        memcpy(&mf_tbl[mid], &mf64, sizeof(mf64));
        memcpy(&mf_id_tbl[id], &mf64, sizeof(mf64));
        def_hash_tbl[mid] = me->def_hash;
        pdep_tbl[mid] = 0u;
        const uint64_t id_bit = UINT64_C(1) << (id & 63u);
        eng->is_macro_bits[id >> 6] |= id_bit;
        eng->is_defined_bits[id >> 6] |= id_bit;
        eng->defined_bloom[wf_bloom_word(h)] |= wf_bloom_mask(h);
        has_def = true;
        any_def = true;
        if (BUSTER_UNLIKELY(!fast_id || me->batch_id == 0u))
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
                t1e->kind = wf_t1_store_kind(eng, id, WF_TOK_MACRO_IDENT);
                t1e->gen = (uint16_t)(eng->t1_gen | (dyn ? 0x8000u : 0u));
            }
            else if (id <= prev_id_cnt)
            {
                wf_caches_install_baked(eng, nm, nl, id, WF_TOK_MACRO_IDENT);
            }
        }
        else if (BUSTER_UNLIKELY(eng->pp_has_line_macros && wf_id_needs_dyn_line(eng, id, WF_TOK_MACRO_IDENT)))
        {
            eng->batch_has_dyn_line_override = true;
            const uint8_t rk = id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT;
            wf_caches_install_baked(eng, pool->strs + me->name_off, me->name_len, id, rk);
        }
        if (has_pdep)
        {
            eng->ident_mac_ver[id] += 1u;
        }
        if (BUSTER_UNLIKELY(has_pdep && (((eng->pp_plan_dep_bits[id >> 6] >> (id & 63u)) & 1u) != 0u)))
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

    // 3. Replay nested hdr_cache guard/pragma_once registrations (O(1) VFS bitset fast-skip):
    const WfHdrGuardEff* const hes = pool->hdrs + v->hdr_start;
    const uint32_t nhe = seg == 0u ? v->hdr_count : 0u;
    for (uint32_t hi = 0u; hi < nhe; hi += 1u)
    {
        const WfHdrGuardEff* const he = &hes[hi];
        const uint32_t hvi = he->vfs_idx;
        if (BUSTER_LIKELY(hvi < 1024u))
        {
            const uint64_t hb = UINT64_C(1) << (hvi & 63u);
            if (BUSTER_LIKELY((eng->hdr_vfs_seen[hvi >> 6] & hb) != 0u &&
                                 (he->pragma_once == 0u || (eng->hdr_vfs_po[hvi >> 6] & hb) != 0u)))
            {
                continue;
            }
        }
        const int32_t ci = wf_hdr_ino_find(eng, he->dev, he->ino);
        if (ci >= 0)
        {
            if (he->pragma_once != 0u)
            {
                if ((uint32_t)ci < eng->pre_hwm_hdr)
                {
                    eng->pre_mut_mask |= BUSTER_WF_PMUT_HDR_CACHE;
                }
                eng->hdr_cache[ci].pragma_once = true;
                const int16_t cvi = eng->hdr_cache[ci].vfs_idx;
                if (cvi >= 0 && cvi < 1024)
                {
                    eng->hdr_vfs_po[(uint32_t)cvi >> 6] |= UINT64_C(1) << ((uint32_t)cvi & 63u);
                }
            }
            if (hvi < 1024u)
            {
                const uint64_t hb = UINT64_C(1) << (hvi & 63u);
                eng->hdr_vfs_seen[hvi >> 6] |= hb;
                if (he->pragma_once != 0u || eng->hdr_cache[ci].pragma_once)
                {
                    eng->hdr_vfs_po[hvi >> 6] |= hb;
                }
            }
        }
        else if (hvi < eng->vfs_count)
        {
            if (BUSTER_UNLIKELY(eng->hdr_cache_count >= BUSTER_WF_MAX_HDR_CACHE))
            {
                wf_fail_cold(eng, "header cache capacity exceeded");
                break;
            }
            const WfVfsEntry* const ve = &eng->vfs_entries[hvi];
            const uint32_t nidx = eng->hdr_cache_count++;
            eng->hdr_cache[nidx] = (WfHdrCacheEntry){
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
                .vfs_idx = (int16_t)hvi,
                .dir_idx = ve->dir_idx,
                .guard_id = 0u,
            };
            wf_hdr_ino_put(eng, nidx, ve->dev, ve->ino);
            if (BUSTER_UNLIKELY(eng->dep_track))
            {
                wf_dep_mark_sys_local_cold(eng, nidx, he->sys != 0u || wf_dep_dir_is_sys(eng, ve->dir_idx));
            }
            if (ve->req_angled)
            {
                wf_hdr_ang_put(eng, nidx, ve->req_hash);
            }
            if (hvi < 1024u)
            {
                const uint64_t hb = UINT64_C(1) << (hvi & 63u);
                eng->hdr_vfs_seen[hvi >> 6] |= hb;
                if (he->pragma_once != 0u)
                {
                    eng->hdr_vfs_po[hvi >> 6] |= hb;
                }
            }
        }
        else if (he->pragma_once != 0u)
        {
            if (BUSTER_UNLIKELY(eng->hdr_cache_count >= BUSTER_WF_MAX_HDR_CACHE))
            {
                wf_fail_cold(eng, "header cache capacity exceeded");
                break;
            }
            const uint32_t nidx = eng->hdr_cache_count++;
            eng->hdr_cache[nidx] = (WfHdrCacheEntry){
                .dev = he->dev,
                .ino = he->ino,
                .pragma_once = true,
                .vfs_idx = -1,
            };
            wf_hdr_ino_put(eng, nidx, he->dev, he->ino);
        }
    }

    // 3a. A unit that writes a depfile lists the files the segment's recording listed beyond these entries (#5368).
    if (BUSTER_UNLIKELY(eng->dep_track))
    {
        wf_dep_note_variant_cold(eng, pool, (uint32_t)(v - pool->vars), seg);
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
        eng->i64_src[dst] = 0u;
    }
    for (uint32_t i = 0u; i < nf64; i += 1u)
    {
        const WfHdrF64Lit flt = pool->f64s[v->f64_start + i];
        const uint32_t dst = eng->f64_count++;
        eng->f64_pool[dst] = flt.bits;
        eng->f64_is_f32[dst] = flt.is_f32;
        eng->f64_src[dst] = 0u;
    }
    if (v->has_float != 0u)
    {
        tile->saw_float = true;
    }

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
            if (BUSTER_UNLIKELY(!tok_batch_ok || has_i64 || has_f64))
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
                    if (BUSTER_UNLIKELY(has_i64))
                    {
                        uint64_t m_i64 = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_i64);
                        while (m_i64 != 0u)
                        {
                            const uint32_t b = (uint32_t)__builtin_ctzll(m_i64);
                            m_i64 &= m_i64 - 1u;
                            td[i + b] = i64_base + rd[i + b];
                        }
                    }
                    if (BUSTER_UNLIKELY(has_f64))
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
        if (BUSTER_UNLIKELY(nt > fit))
        {
            for (uint32_t i = fit; i < nt; i += 1u)
            {
                const uint8_t k = rk[i];
                uint32_t d = rd[i];
                if (!tok_batch_ok && k == WF_TOK_IDENT)
                {
                    d = remap[d];
                }
                else if (BUSTER_UNLIKELY(k == WF_TOK_INT64))
                {
                    d = i64_base + d;
                }
                else if (BUSTER_UNLIKELY(k == WF_TOK_FLOAT))
                {
                    d = f64_base + d;
                }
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
static bool wf_hdr_seg_ok_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t seg)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    bool ok = ((eng->is_macro_bits[0] & v->used_kw_mask[0]) | (eng->is_macro_bits[1] & v->used_kw_mask[1])) == 0u;
    if (BUSTER_LIKELY(ok))
    {
        const uint32_t cur_epoch = eng->batch_ident_persist ? eng->batch_ident_epoch : 0u;
        const bool fast_id = (cur_epoch != 0u && v->batch_epoch == cur_epoch);
        if (BUSTER_LIKELY(fast_id))
        {
            uint16_t* const val_slot = (seg == 0u)
                                           ? &pool->vars[(uint32_t)(v - pool->vars)].val_seg0
                                           : &pool->ips[v->ip_start + seg - 1u].val_seg;
            uint16_t val_idx = *val_slot;
            if (BUSTER_UNLIKELY(val_idx == 0u))
            {
                const WfHdrSeg sg = wf_hdr_seg_bounds(pool, v, seg);
                val_idx = wf_hdr_bake_val_seg_cold(pool, v, sg.dep_a, sg.dep_b, sg.sym_a, sg.sym_b, cur_epoch);
                *val_slot = val_idx;
            }
            if (val_idx == 0xfffeu)
            {
                ok = true;
            }
            else if (BUSTER_LIKELY(val_idx != 0xffffu))
            {
                const WfBakedValSeg* const vs = &pool->baked_val_segs[val_idx - 1u];
                if (BUSTER_LIKELY(vs->epoch == cur_epoch))
                {
                    ok = wf_hdr_check_baked_val(eng, pool, vs);
                }
                else
                {
                    const WfHdrSeg sg = wf_hdr_seg_bounds(pool, v, seg);
                    ok = wf_hdr_check_fast_id_scalar_cold(eng, pool, v, sg.dep_a, sg.dep_b, sg.sym_a, sg.sym_b);
                }
            }
            else
            {
                const WfHdrSeg sg = wf_hdr_seg_bounds(pool, v, seg);
                ok = wf_hdr_check_fast_id_scalar_cold(eng, pool, v, sg.dep_a, sg.dep_b, sg.sym_a, sg.sym_b);
            }
        }
        else
        {
            const WfHdrSeg sg = wf_hdr_seg_bounds(pool, v, seg);
            ok = wf_hdr_check_slow_val_cold(eng, pool, v, sg.dep_a, sg.dep_b, sg.sym_a, sg.sym_b);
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
        if (ip->rel_if_depth > 0u)
        {
            memcpy(eng->pp_if_stack + c->if_base, ip->if_snap, ip->rel_if_depth);
        }
        eng->pp_if_depth = depth;
        eng->cur_src_start = fr->src_start;
        eng->cur_src_end = fr->src_end;
        eng->lex_pos = ip->next;
    }
    c->var_plus1 = 0u;
}

BUSTER_WF_WARM_FE static uint64_t wf_pp_handle_include_ip_cold(WfEngine* eng, WfHdrIncPoint* ip);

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
            WfHdrIncPoint* const ip = &eng->hdr_pool->ips[v->ip_start + c->next_ip];
            c->next_ip += 1u;
            const uint64_t np = wf_pp_handle_include_ip_cold(eng, ip);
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
    const int32_t hidx = wf_hdr_ino_find(eng, v->dev, v->ino);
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
        if (BUSTER_LIKELY(m == 0u))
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
        if (p + 1u < end && src[p + 1u] == '\n')
        {
            p += 2u;
        }
        else if (p + 2u < end && src[p + 1u] == '\r' && src[p + 2u] == '\n')
        {
            p += 3u;
        }
        else
        {
            dst[w++] = src[p++];
        }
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

// The offset in eng->src where text's n bytes are spelled: src_off when they already match there, else a copy in the
// source arena. UINT32_MAX if the arena is full (#5448).
BUSTER_WF_COLD
static uint32_t wf_pp_lit_src_keep_cold(WfEngine* eng, const uint8_t* text, uint32_t n, uint32_t src_off)
{
    uint32_t result;
    if (src_off <= eng->src_arena_cap && text == eng->src + src_off)
    {
        result = src_off;
    }
    else
    {
        result = wf_lit_src_at(eng, text, src_off, n);
        if (result == UINT32_MAX)
        {
            result = wf_src_arena_copy_literal_cold(eng, text, n, 0u);
            if (eng->failed)
            {
                result = UINT32_MAX;
            }
        }
    }
    return result;
}

// A macro body's character constant token: a u or U constant is a WF_TOK_INT64 pool entry for its type, while a
// plain or L constant is WF_TOK_SPELL naming its source text so it costs no pool entry (#5448).
BUSTER_WF_COLD
static uint32_t wf_pp_macro_char_tok_cold(WfEngine* eng, WfCharConst cc, uint8_t* out_kind,
                                          const uint8_t* text, uint32_t n, uint32_t src_off)
{
    uint32_t result;
    const uint32_t off = wf_pp_lit_src_keep_cold(eng, text, n, src_off);
    if (cc.ty != 0u)
    {
        *out_kind = WF_TOK_INT64;
        if (off == UINT32_MAX)
        {
            result = 0u;
        }
        else if (BUSTER_LIKELY(eng->i64_count < BUSTER_WF_MAX_I64_POOL))
        {
            result = eng->i64_count++;
            eng->i64_pool[result] = (uint64_t)cc.value;
            eng->i64_type[result] = cc.ty;
            eng->i64_is_ll[result] = 0u;
            wf_lit_src_put(eng, eng->i64_src, result, off);
        }
        else
        {
            wf_fail_cold(eng, "64-bit integer literal pool exhausted");
            result = 0u;
        }
    }
    else
    {
        *out_kind = WF_TOK_SPELL;
        result = off == UINT32_MAX ? 0u : off;
    }
    return result;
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
        if (c == '.')
        {
            is_float = true;
            break;
        }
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
        const double dv = wf_parse_double(tmp, &endp);
        const uint32_t consumed = endp != NULL ? (uint32_t)(endp - tmp) : 0u;
        const bool valid_flt_suffix = (consumed == cl) ||
                                      (consumed + 1u == cl && (tmp[consumed] == 'f' || tmp[consumed] == 'F' || tmp[consumed] == 'l' || tmp[consumed] == 'L'));
        if (valid_flt_suffix)
        {
            if (BUSTER_UNLIKELY(eng->f64_count >= BUSTER_WF_MAX_F64_POOL))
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
                eng->f64_src[fid] = 0u;
                const uint32_t off = wf_pp_lit_src_keep_cold(eng, buf, nlen, src_off);
                if (off != UINT32_MAX)
                {
                    wf_lit_src_put(eng, eng->f64_src, fid, off);
                }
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
                if (c >= '0' && c <= '9')
                {
                    val = (val << 4) | (uint64_t)(c - '0');
                }
                else if (c >= 'a' && c <= 'f')
                {
                    val = (val << 4) | (uint64_t)(c - 'a' + 10u);
                }
                else if (c >= 'A' && c <= 'F')
                {
                    val = (val << 4) | (uint64_t)(c - 'A' + 10u);
                }
                else
                {
                    break;
                }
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
            if (c == 'u' || c == 'U')
            {
                is_u = true;
            }
            else if (c == 'l' || c == 'L')
            {
                l_cnt += 1u;
            }
            else
            {
                has_non_suffix = true;
            }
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
            if (fits_s32 && buf[0] == '0' && nlen > 1u)
            {
                // A hex, binary or octal constant spells its value differently: remember its source offset as a
                // WF_TOK_SPELL token, so `#` keeps the text at every macro level without using the i64 pool (#5448).
                const uint32_t off = wf_pp_lit_src_keep_cold(eng, buf, nlen, src_off);
                if (off != UINT32_MAX)
                {
                    t.kind = WF_TOK_SPELL;
                    t.data = off;
                    result = t;
                }
                else
                {
                    t.kind = WF_TOK_INT;
                    t.data = (uint32_t)val;
                    result = t;
                }
            }
            else if (fits_s32)
            {
                t.kind = WF_TOK_INT;
                t.data = (uint32_t)val;
                result = t;
            }
            else
            {
                uint32_t ty;
                if (is_l || val > UINT32_MAX)
                {
                    ty = wf_ty_scalar(3u, is_u || (!is_l && val > (uint64_t)INT64_MAX));
                }
                else if (is_u || (val > (uint64_t)INT32_MAX && (is_hex || buf[0] == '0')))
                {
                    ty = wf_ty_scalar(2u, true);
                }
                else
                {
                    ty = wf_ty_scalar(3u, false);
                }

                if (BUSTER_LIKELY(eng->i64_count < BUSTER_WF_MAX_I64_POOL))
                {
                    const uint32_t idx = eng->i64_count++;
                    eng->i64_pool[idx] = val;
                    eng->i64_type[idx] = ty;
                    eng->i64_is_ll[idx] = (l_cnt >= 2u) ? 1u : 0u;
                    eng->i64_src[idx] = 0u;
                    const uint32_t off = wf_pp_lit_src_keep_cold(eng, buf, nlen, src_off);
                    if (off != UINT32_MAX)
                    {
                        wf_lit_src_put(eng, eng->i64_src, idx, off);
                    }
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

// The second bytes that send a punctuator to the multi-character path: '=' (an assignment or comparison), '>' ('->'
// and the digraphs ':>' '%>'), '.' ('...'), and ':' and '%' (the digraphs '<:' '<%' '%:', #5303); all below 64.
#define BUSTER_WF_PP_SLOW_SECOND \
    ((UINT64_C(1) << '=') | (UINT64_C(1) << '>') | (UINT64_C(1) << '.') | (UINT64_C(1) << ':') | (UINT64_C(1) << '%'))

// The digraph c c1 stands for (#5303), or 0.
static inline uint8_t wf_pp_digraph_kind(uint8_t c, uint8_t c1)
{
    uint8_t k = 0u;
    if (c == '<')
    {
        k = c1 == ':' ? WF_TOK_LBRACKET : (c1 == '%' ? WF_TOK_LBRACE : 0u);
    }
    else if (c == ':')
    {
        k = c1 == '>' ? WF_TOK_RBRACKET : 0u;
    }
    else if (c == '%')
    {
        k = c1 == '>' ? WF_TOK_RBRACE : (c1 == ':' ? WF_TOK_PP_STR : 0u);
    }
    return k;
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

static inline __attribute__((always_inline)) uint32_t wf_pp_scan_ident_end_padded(
    const uint8_t* buf, uint32_t p, uint32_t len)
{
    uint32_t res = p;
    if (BUSTER_LIKELY(p < len && wf_ident_char_lut[buf[p]] != 0u))
    {
        p += 1u;
        if (p >= len || wf_ident_char_lut[buf[p]] == 0u)
        {
            res = p;
        }
        else
        {
            p += 1u;
            const __m512i v20 = _mm512_set1_epi8(0x20);
            const __m512i va = _mm512_set1_epi8('a');
            const __m512i v26 = _mm512_set1_epi8(26);
            const __m512i v0 = _mm512_set1_epi8('0');
            const __m512i v10 = _mm512_set1_epi8(10);
            const __m512i vu = _mm512_set1_epi8('_');
            const __m512i vdol = _mm512_set1_epi8('$');
            res = len;
            while (p < len)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(buf + p));
                const __mmask64 is_a = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(_mm512_or_si512(v, v20), va), v26);
                const __mmask64 is_d = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, v0), v10);
                const __mmask64 is_u = _kor_mask64(_mm512_cmpeq_epi8_mask(v, vu), _mm512_cmpeq_epi8_mask(v, vdol));
                const uint64_t stop = ~(uint64_t)(is_a | is_d | is_u);
                const uint32_t rem = len - p;
                if (BUSTER_LIKELY(stop != 0u || rem <= 64u))
                {
                    const uint32_t adv = (uint32_t)_tzcnt_u64(stop);
                    res = p + (adv < rem ? adv : rem);
                    break;
                }
                p += 64u;
            }
        }
    }
    return res;
}

// A stray byte in a directive or pasted buffer (#5450): keep its byte in the source arena as a WF_TOK_STRAY token so
// macro expansion can discard or stringize it and a surviving copy still fails with the same diagnostic.
BUSTER_WF_COLD
static uint32_t wf_pp_lex_stray_cold(WfEngine* eng, const uint8_t* buf, uint32_t p, uint32_t len, uint32_t cur_off,
                                     uint8_t fl, WfPpTok* out, uint32_t out_cap, uint32_t n)
{
    const uint8_t c = buf[p];
    uint32_t q = p + 1u;
    while (c == '\\' && q < len && (buf[q] == ' ' || buf[q] == '\t'))
    {
        q += 1u;
    }
    const bool blank_splice = c == '\\' && (q >= len || buf[q] == '\n' || (buf[q] == '\r' && (q + 1u >= len || buf[q + 1u] == '\n')));
    const bool stray = c == '@' || c == '`' || c >= 0x80u || (c == '\\' && !blank_splice);
    if (stray && n < out_cap)
    {
        const uint32_t off = wf_src_arena_copy_literal_cold(eng, buf + p, 1u, 0u);
        if (!eng->failed)
        {
            out[n++] = (WfPpTok){ .kind = WF_TOK_STRAY, .len = 1u, .flags = fl, .hs_len = 0u, .data = off, .src_off = cur_off, .hs_off = 0u };
            eng->saw_stray = true;
        }
    }
    return n;
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_lex_buffer_cold(WfEngine* eng, const uint8_t* buf, uint32_t len, uint32_t base_src_off,
                                      bool in_src_arena, WfPpTok* out, uint32_t out_cap)
{
    // Every caller gives room for a token; their capacities were all constants until #5364.
    __builtin_assume(out_cap != 0u);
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
                while (p < len && (buf[p] == ' ' || buf[p] == '\t'))
                {
                    p += 1u;
                }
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
                if (!closed)
                {
                    p = len;
                }
                continue;
            }
        }

        const uint8_t fl = had_space ? BUSTER_WF_PP_SPACE : 0u;
        const uint32_t cur_off = base_src_off + p;
        had_space = false;

        if (BUSTER_LIKELY(wf_pp_is_ident_start(c)))
        {
            if (BUSTER_UNLIKELY((c == 'L' || c == 'u' || c == 'U') && p + 1u < len))
            {
                uint32_t lit_pref = 0u;
                if (buf[p + 1u] == '"' || buf[p + 1u] == '\'')
                {
                    lit_pref = 1u;
                }
                else if (c == 'u' && p + 2u < len && buf[p + 1u] == '8' && (buf[p + 2u] == '"' || buf[p + 2u] == '\''))
                {
                    lit_pref = 2u;
                }
                if (lit_pref != 0u)
                {
                    const uint32_t qpos = p + lit_pref;
                    if (buf[qpos] == '"')
                    {
                        const uint32_t q = (uint32_t)wf_scan_string(buf, (uint64_t)qpos, (uint64_t)len);
                        const uint32_t slen = q - qpos;
                        uint32_t soff = in_src_arena ? (base_src_off + qpos)
                                                     : wf_src_arena_copy_literal_cold(eng, buf + qpos, slen, lit_pref == 1u ? c : 2u);
                        out[n++] = (WfPpTok){ .kind = WF_TOK_STR, .len = (uint8_t)(slen < 255u ? slen : 255u), .flags = fl, .hs_len = 0u, .data = soff, .src_off = cur_off, .hs_off = 0u };
                        p = q;
                        continue;
                    }
                    // A prefixed constant is decoded with its prefix, which gives u and U their types (#5419).
                    uint32_t cval = 0u;
                    const uint64_t endq = wf_char_tok_tagged_cold(eng, buf, qpos, len, &cval, p, cur_off);
                    out[n++] = (WfPpTok){ .kind = WF_TOK_INT, .len = (uint8_t)(endq - qpos), .flags = fl, .hs_len = 0u, .data = cval, .src_off = cur_off, .hs_off = 0u };
                    if (BUSTER_UNLIKELY((int32_t)cval < 0))
                    {
                        out[n - 1u].kind = WF_TOK_INT64;
                        out[n - 1u].data = cval & 0x7fffffffu;
                    }
                    p = (uint32_t)endq;
                    continue;
                }
            }
            const uint32_t s = p;
            p = wf_pp_scan_ident_end_padded(buf, p + 1u, len);
            const uint32_t ilen = p - s;
            const uint64_t baked = wf_pp_intern_baked_padded(eng, buf + s, ilen);
            const uint32_t id = (uint32_t)baked;
            const uint8_t k = (uint8_t)(baked >> 32);
            out[n++] = (WfPpTok){ .kind = k, .len = (uint8_t)(ilen < 255u ? ilen : 255u), .flags = fl, .hs_len = 0u, .data = id, .src_off = cur_off, .hs_off = 0u };
            continue;
        }

        if ((uint8_t)(c - '0') <= 9u)
        {
            const uint32_t s = p;
            p += 1u;
            if (BUSTER_LIKELY(p >= len || (wf_ident_char_lut[buf[p]] == 0u && buf[p] != '.' && buf[p] != '$')))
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
                else
                {
                    break;
                }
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
                if (wf_ident_char_lut[ch] != 0u || ch == '.' || ch == '$')
                {
                    p += 1u;
                }
                else if ((ch == '+' || ch == '-') && p > s &&
                    (buf[p - 1u] == 'e' || buf[p - 1u] == 'E' || buf[p - 1u] == 'p' || buf[p - 1u] == 'P'))
                {
                    p += 1u;
                }
                else
                {
                    break;
                }
            }
            out[n++] = wf_pp_parse_num_tok_cold(eng, buf + s, p - s, cur_off, fl);
            continue;
        }

        if (BUSTER_UNLIKELY(c == '"' || c == '\''))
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
            const uint64_t endq = wf_scan_char(eng, buf, p, len, &cval);
            out[n++] = (WfPpTok){ .kind = WF_TOK_INT, .len = (uint8_t)(endq - p), .flags = fl, .hs_len = 0u, .data = cval, .src_off = cur_off, .hs_off = 0u };
            if (BUSTER_UNLIKELY((int32_t)cval < 0))
            {
                // '\377' is -1, and an INT token's value is below 2^31 (#5419).
                const WfCharConst cc = { .end = endq, .value = cval, .ty = 0u };
                out[n - 1u].data = wf_char_const_tok_src_cold(eng, cc, WF_TOK_INT, &out[n - 1u].kind, wf_lit_src_at(eng, buf + p, cur_off, (uint32_t)(endq - p)));
            }

            p = (uint32_t)endq;
            continue;
        }

        // Punctuators: O(1) LUT fast path (~85% of punctuators) + multi-char fallback:
        const uint8_t c1 = (p + 1u < len) ? buf[p + 1u] : 0u;
        // A second byte in BUSTER_WF_PP_SLOW_SECOND, or a doubled byte, takes the multi-character path.
        if (BUSTER_LIKELY(!(c1 < 64u && ((BUSTER_WF_PP_SLOW_SECOND >> c1) & 1u) != 0u) && c1 != c))
        {
            const uint8_t k = wf_pp_single_tok[c];
            if (k != 0u)
            {
                out[n++] = (WfPpTok){ .kind = k, .len = 1u, .flags = fl, .hs_len = 0u, .data = cur_off, .src_off = cur_off, .hs_off = 0u };
            }
            else
            {
                n = wf_pp_lex_stray_cold(eng, buf, p, len, cur_off, fl, out, out_cap, n);
            }
            p += 1u;
            continue;
        }

        const uint8_t c2 = (p + 2u < len) ? buf[p + 2u] : 0u;
        uint8_t k = wf_pp_single_tok[c];
        uint32_t step = 1u;
        // Digraphs (#5303): '<:' '<%' ':>' '%>' '%:' '%:%:' are '[' '{' ']' '}' '#' '##'. Their len, 2 (4), keeps
        // their spelling for # (wf_pp_spell_tok_cold).
        const uint8_t dk = wf_pp_digraph_kind(c, c1);
        if (BUSTER_UNLIKELY(dk != 0u))
        {
            const bool paste = dk == WF_TOK_PP_STR && c2 == '%' && p + 3u < len && buf[p + 3u] == ':';
            const uint32_t dstep = paste ? 4u : 2u;
            out[n++] = (WfPpTok){ .kind = paste ? WF_TOK_PP_PASTE : dk, .len = (uint8_t)dstep, .flags = fl, .hs_len = 0u, .data = cur_off, .src_off = cur_off, .hs_off = 0u };
            p += dstep;
            continue;
        }
        if (c == '.' && c1 == '.' && c2 == '.')
        {
            for (uint32_t di = 0u; di < 3u && n < out_cap; di += 1u)
            {
                out[n++] = (WfPpTok){ .kind = WF_TOK_DOT, .len = 1u, .flags = di == 0u ? fl : 0u, .hs_len = 0u, .data = cur_off + di, .src_off = cur_off + di, .hs_off = 0u };
            }
            p += 3u;
            continue;
        }
        if (c < 128u)
        {
            if (c1 == '=')
            {
                const uint8_t ek = wf_pp_eq_tok[c];
                if (ek != 0u)
                {
                    k = ek;
                    step = 2u;
                }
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
        else
        {
            n = wf_pp_lex_stray_cold(eng, buf, p, len, cur_off, fl, out, out_cap, n);
        }
        p += step;
    }
    return n;
}

// Finds a WF_TOK_STRAY that survived a directive's macro expansion (#5450), fails with its byte's diagnostic, and
// returns whether one was found. Cold, called only after saw_stray was set.
BUSTER_WF_COLD
static bool wf_pp_reject_stray_tokens_cold(WfEngine* eng, const WfPpTok* toks, uint32_t n)
{
    uint32_t i = 0u;
    while (i < n && toks[i].kind != WF_TOK_STRAY)
    {
        i += 1u;
    }
    const bool found = i < n;
    if (found)
    {
        const uint32_t off = toks[i].data;
        const uint8_t c = off < eng->src_arena_cap ? eng->src[off] : (uint8_t)'?';
        wf_fail_cold(eng, wf_stray_reason(c));
    }
    return found;
}

// ---------------------------------------------------------------------------
// 4. Token Spelling, # Stringification, and ## Token Pasting
// ---------------------------------------------------------------------------

// The spelling of the literal that starts at eng->src[off], copied to dst (#5448): a character constant, prefix and
// escapes included, or a pp-number (C17 6.4.8), whose exponent may take a sign. Returns its length, at most cap.
BUSTER_WF_COLD
static uint32_t wf_pp_lit_src_spell_cold(const WfEngine* eng, uint32_t off, uint8_t* dst, uint32_t cap)
{
    const uint8_t* const src = eng->src;
    const uint64_t lim = eng->src_arena_cap;
    uint64_t q = off;
    if (q + 1u < lim && (src[q] == 'L' || src[q] == 'U' || src[q] == 'u') && src[q + 1u] == '\'')
    {
        q += 1u;
    }
    else if (q + 2u < lim && src[q] == 'u' && src[q + 1u] == '8' && src[q + 2u] == '\'')
    {
        q += 2u;
    }
    uint64_t end = off;
    if (q < lim && src[q] == '\'')
    {
        end = q + 1u;
        while (end < lim && src[end] != '\'' && src[end] != '\n')
        {
            end += src[end] == '\\' && end + 1u < lim ? 2u : 1u;
        }
        end = end < lim && src[end] == '\'' ? end + 1u : end;
    }
    else
    {
        while (end < lim && (wf_ident_char_lut[src[end]] != 0u || src[end] == '.' ||
                             ((src[end] == '+' || src[end] == '-') && end > off &&
                              (src[end - 1u] == 'e' || src[end - 1u] == 'E' || src[end - 1u] == 'p' || src[end - 1u] == 'P'))))
        {
            end += 1u;
        }
    }
    const uint64_t n = end - off;
    const uint32_t cp = n < cap ? (uint32_t)n : cap;
    wf_copy_small_16(dst, src + off, cp);
    return cp;
}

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
                wf_copy_small_16(dst, wf_ident_ptr(eng, id), cp);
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
                for (uint32_t i = 0u; i < cp; i += 1u)
                {
                    dst[i] = rev[rn - 1u - i];
                }
                result = cp;
            }
            else
            {
                uint32_t lit_off = 0u;
                if (k == WF_TOK_SPELL)
                {
                    result = t->data < eng->src_arena_cap ? wf_pp_lit_src_spell_cold(eng, t->data, dst, cap) : 0u;
                }
                else if (k == WF_TOK_INT64 && t->data < eng->i64_count && wf_lit_src_get(eng, eng->i64_src, t->data, &lit_off))
                {
                    result = wf_pp_lit_src_spell_cold(eng, lit_off, dst, cap);
                }
                else if (k == WF_TOK_FLOAT && t->data < eng->f64_count && wf_lit_src_get(eng, eng->f64_src, t->data, &lit_off))
                {
                    result = wf_pp_lit_src_spell_cold(eng, lit_off, dst, cap);
                }
                else if (k == WF_TOK_INT64 && t->data < eng->i64_count)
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
                        if (k == WF_TOK_STRAY)
                        {
                            if (cap != 0u && t->data < eng->src_arena_cap)
                            {
                                dst[0] = eng->src[t->data];
                                result = 1u;
                            }
                            else
                            {
                                result = 0u;
                            }
                        }
                        else if (k == WF_TOK_STR)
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
                            const char* s;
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
                            // A digraph keeps its spelling (C17 6.4.6p3, #5303): a token the PP lexer read from
                            // one has its length, and a token of the tile its source bytes.
                            const bool bracket = k == WF_TOK_LBRACKET || k == WF_TOK_RBRACKET || k == WF_TOK_LBRACE || k == WF_TOK_RBRACE;
                            if ((bracket || k == WF_TOK_PP_STR) &&
                                (t->len == 2u || (t->len == 0u && bracket && eng->src[t->data] != (uint8_t)s[0])))
                            {
                                s = k == WF_TOK_LBRACKET ? "<:" : (k == WF_TOK_RBRACKET ? ":>" : (k == WF_TOK_LBRACE ? "<%" : (k == WF_TOK_RBRACE ? "%>" : "%:")));
                            }
                            else if (k == WF_TOK_PP_PASTE && t->len == 4u)
                            {
                                s = "%:%:";
                            }
                            uint32_t cp = 0u;
                            while (cp < cap && s[cp] != '\0')
                            {
                                dst[cp] = (uint8_t)s[cp];
                                cp += 1u;
                            }
                            result = cp;
                        }
                    }
                }
            }
        }
    }
    return result;
}

// The encoding prefix of the string literal whose opening quote is at eng->src[soff], copied to dst: `#` keeps a
// string literal's spelling, prefix included (C17 6.10.3.2; #5448). The lexer drops the prefix token, so it is read
// back from the bytes before the quote, as wf_str_lit_prefix reads it (an arena copy keeps the prefix byte there with a
// 0 before it). Returns the prefix's length: 0, 1 (L, u, U) or 2 (u8).
BUSTER_WF_COLD
static uint32_t wf_pp_str_prefix_cold(const WfEngine* eng, uint32_t soff, uint8_t* dst)
{
    uint32_t result = 0u;
    const uint8_t* const src = eng->src;
    if (soff >= 3u)
    {
        const uint8_t c1 = src[soff - 1u];
        const uint8_t c2 = src[soff - 2u];
        const uint8_t c3 = src[soff - 3u];
        const bool id2 = (c2 >= 'a' && c2 <= 'z') || (c2 >= 'A' && c2 <= 'Z') || (c2 >= '0' && c2 <= '9') || c2 == '_';
        const bool id3 = (c3 >= 'a' && c3 <= 'z') || (c3 >= 'A' && c3 <= 'Z') || (c3 >= '0' && c3 <= '9') || c3 == '_';
        if ((c1 == 'L' || c1 == 'U' || c1 == 'u') && !id2)
        {
            dst[0] = c1;
            result = 1u;
        }
        else if (c1 == '8' && c2 == 'u' && !id3)
        {
            dst[0] = 'u';
            dst[1] = '8';
            result = 2u;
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
        if (toks[i].kind == WF_TOK_PP_PLACEMARKER)
        {
            continue;
        }
        if (i > 0u && (toks[i].flags & BUSTER_WF_PP_SPACE) != 0u && w > 1u && buf[w - 1u] != ' ')
        {
            buf[w++] = ' ';
        }
        uint8_t sp[1024];
        const uint32_t sl = wf_pp_spell_tok_cold(eng, &toks[i], sp, (uint32_t)sizeof(sp) - 1u);
        if (toks[i].kind == WF_TOK_STR || toks[i].kind == WF_TOK_INT64 || toks[i].kind == WF_TOK_SPELL ||
            toks[i].kind == WF_TOK_STRAY)
        {
            if (toks[i].kind == WF_TOK_STR)
            {
                w += wf_pp_str_prefix_cold(eng, toks[i].data, buf + w);
            }
            for (uint32_t j = 0u; j < sl && w + 4u < sizeof(buf); j += 1u)
            {
                if (sp[j] == '\\' || sp[j] == '"')
                {
                    buf[w++] = '\\';
                }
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
            if (BUSTER_UNLIKELY(lk == WF_TOK_STRAY || rk == WF_TOK_STRAY))
            {
                const WfPpTok* const st = lk == WF_TOK_STRAY ? lhs : rhs;
                const uint32_t off = st->data;
                const uint8_t c = off < eng->src_arena_cap ? eng->src[off] : (uint8_t)'?';
                wf_fail_cold(eng, wf_stray_reason(c));
                result = *st;
                done = true;
            }
            const bool lhs_id = (lk == WF_TOK_IDENT || lk == WF_TOK_MACRO_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST));
            const bool rhs_id = (rk == WF_TOK_IDENT || rk == WF_TOK_MACRO_IDENT || rk == WF_TOK_PP_NUMBER || (rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST));
            if (!done && BUSTER_LIKELY(lhs_id && (rhs_id || rk == WF_TOK_INT) && lhs->data < BUSTER_WF_MAX_IDENTS))
            {
                uint8_t buf[256];
                const uint32_t l1 = (uint32_t)eng->ident_str_len[lhs->data];
                if (BUSTER_LIKELY(l1 <= 120u))
                {
                    memcpy(buf, wf_ident_ptr(eng, lhs->data), l1);
                    uint32_t l2 = 0u;
                    bool ok = false;
                    if (rhs_id && rhs->data < BUSTER_WF_MAX_IDENTS)
                    {
                        l2 = (uint32_t)eng->ident_str_len[rhs->data];
                        if (l2 <= 120u)
                        {
                            memcpy(buf + l1, wf_ident_ptr(eng, rhs->data), l2);
                            ok = true;
                        }
                    }
                    else if (rk == WF_TOK_INT)
                    {
                        uint32_t v = rhs->data;
                        uint8_t rev[16];
                        uint32_t rn = 0u;
                        do
                        {
                            rev[rn++] = (uint8_t)('0' + (v % 10u));
                            v /= 10u;
                        } while (v != 0u);
                        for (uint32_t i = 0u; i < rn; i += 1u)
                        {
                            buf[l1 + i] = rev[rn - 1u - i];
                        }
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

// A hide set is a run of distinct identifiers in pp_hs_pool, named by a token's hs_off and hs_len. A run of fewer
// than 255 starts at hs_off and holds hs_len identifiers; hs_len 0 is the empty set, whatever hs_off holds. A longer
// run has hs_len 255, and hs_off names its descriptor, two words holding its start and its length. Runs grow from
// the bottom of the pool and descriptors from its top, below the last word, which holds the lowest descriptor's
// offset. A set that adds identifiers to a run ending at the pool's top extends that run in place, so a nested
// expansion shares the hide set around it and a chain of any depth costs a word a level (#5372).
#define BUSTER_WF_HS_LONG 255u

static inline void wf_pp_hs_reset(WfEngine* eng)
{
    eng->pp_hs_used = 0u;
    eng->pp_hs_pool[eng->pp_hs_cap - 1u] = eng->pp_hs_cap - 1u;
}

// Words free between the runs and the descriptors.
static inline uint32_t wf_pp_hs_room(const WfEngine* eng)
{
    const uint32_t low = eng->pp_hs_pool[eng->pp_hs_cap - 1u];
    return low > eng->pp_hs_used ? low - eng->pp_hs_used : 0u;
}

// The run of set (off, len): its start, and its length in *n.
static inline uint32_t wf_pp_hs_run(const WfEngine* eng, uint32_t off, uint8_t len, uint32_t* n)
{
    uint32_t start = off;
    uint32_t count = len;
    if (len == BUSTER_WF_HS_LONG)
    {
        start = eng->pp_hs_pool[off];
        count = eng->pp_hs_pool[off + 1u];
        count = start <= eng->pp_hs_cap && count <= eng->pp_hs_cap - start ? count : 0u;
    }
    *n = count;
    return start;
}

// Names run (start, n) as a set, with a descriptor from 255 identifiers. Returns false when the pool is full.
static inline bool wf_pp_hs_name(WfEngine* eng, uint32_t start, uint32_t n, uint32_t* out_off, uint8_t* out_len)
{
    bool ok = true;
    if (BUSTER_LIKELY(n < BUSTER_WF_HS_LONG))
    {
        *out_off = start;
        *out_len = (uint8_t)n;
    }
    else
    {
        ok = wf_pp_hs_room(eng) >= 2u;
        if (ok)
        {
            const uint32_t d = eng->pp_hs_pool[eng->pp_hs_cap - 1u] - 2u;
            eng->pp_hs_pool[d] = start;
            eng->pp_hs_pool[d + 1u] = n;
            eng->pp_hs_pool[eng->pp_hs_cap - 1u] = d;
            *out_off = d;
            *out_len = (uint8_t)BUSTER_WF_HS_LONG;
        }
    }
    return ok;
}

static inline bool wf_pp_hs_scan(const uint32_t* ids, uint32_t n, uint32_t id)
{
    bool found = false;
    for (uint32_t i = 0u; i < n && !found; i += 1u)
    {
        found = ids[i] == id;
    }
    return found;
}

// Whether id is among ids[0..n), 16 at a time with masked loads.
static inline bool wf_pp_hs_ids_have(const uint32_t* ids, uint32_t n, uint32_t id)
{
    const __m512i v = _mm512_set1_epi32((int)id);
    bool found = false;
    for (uint32_t i = 0u; i < n && !found; i += 16u)
    {
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, n - i);
        found = _mm512_mask_cmpeq_epi32_mask(live, _mm512_maskz_loadu_epi32(live, ids + i), v) != 0u;
    }
    return found;
}

static inline bool wf_pp_hs_contains(const WfEngine* eng, const WfPpTok* t, uint32_t id)
{
    uint32_t n = 0u;
    const uint32_t start = wf_pp_hs_run(eng, t->hs_off, t->hs_len, &n);
    return wf_pp_hs_scan(eng->pp_hs_pool + start, n, id);
}

BUSTER_WF_WARM_FE
static void wf_pp_hs_union_add(WfEngine* eng, uint32_t base_off, uint8_t base_len, uint32_t add_id,
                               uint32_t* out_off, uint8_t* out_len)
{
    uint32_t n = 0u;
    const uint32_t start = wf_pp_hs_run(eng, base_off, base_len, &n);
    *out_off = base_off;
    *out_len = base_len;
    if (!wf_pp_hs_scan(eng->pp_hs_pool + start, n, add_id))
    {
        const uint32_t used = eng->pp_hs_used;
        const bool in_place = start + n == used;
        const uint32_t need = in_place ? 1u : n + 1u;
        bool ok = wf_pp_hs_room(eng) >= need;
        if (ok)
        {
            const uint32_t nstart = in_place ? start : used;
            if (!in_place)
            {
                memcpy(eng->pp_hs_pool + used, eng->pp_hs_pool + start, (size_t)n * sizeof(uint32_t));
            }
            eng->pp_hs_pool[used + need - 1u] = add_id;
            eng->pp_hs_used = used + need;
            ok = wf_pp_hs_name(eng, nstart, n + 1u, out_off, out_len);
        }
        if (BUSTER_UNLIKELY(!ok))
        {
            wf_fail_cold(eng, "macro hide-set pool exhausted");
            *out_off = base_off;
            *out_len = base_len;
        }
    }
}

static inline __attribute__((always_inline)) void wf_pp_hs_union_add_fast(
    WfEngine* eng, uint32_t base_off, uint8_t base_len, uint32_t add_id, uint32_t* out_off, uint8_t* out_len)
{
    if (BUSTER_LIKELY(base_len == 0u && wf_pp_hs_room(eng) >= 1u))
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

// The union of two sets: the identifiers of the smaller that the larger lacks, added to the larger's run (in place
// when it ends at the pool's top, else on a copy). When there are none the larger set is the union.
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
            uint32_t na = 0u;
            uint32_t nb = 0u;
            const uint32_t ra = wf_pp_hs_run(eng, a_off, a_len, &na);
            const uint32_t rb = wf_pp_hs_run(eng, b_off, b_len, &nb);
            const bool b_big = nb > na;
            const uint32_t big = b_big ? rb : ra;
            const uint32_t nbig = b_big ? nb : na;
            const uint32_t small = b_big ? ra : rb;
            const uint32_t nsmall = b_big ? na : nb;
            *out_off = b_big ? b_off : a_off;
            *out_len = b_big ? b_len : a_len;
            const uint32_t used = eng->pp_hs_used;
            const uint32_t room = wf_pp_hs_room(eng);
            const bool in_place = big + nbig == used;
            const uint32_t at = in_place ? 0u : nbig;
            uint32_t m = 0u;
            bool ok = true;
            for (uint32_t i = 0u; i < nsmall && ok; i += 1u)
            {
                const uint32_t id = eng->pp_hs_pool[small + i];
                if (!wf_pp_hs_ids_have(eng->pp_hs_pool + big, nbig, id))
                {
                    ok = at + m + 1u <= room;
                    if (ok)
                    {
                        eng->pp_hs_pool[used + at + m] = id;
                        m += 1u;
                    }
                }
            }
            if (ok && m != 0u)
            {
                const uint32_t nstart = in_place ? big : used;
                if (!in_place)
                {
                    memcpy(eng->pp_hs_pool + used, eng->pp_hs_pool + big, (size_t)nbig * sizeof(uint32_t));
                }
                eng->pp_hs_used = used + at + m;
                ok = wf_pp_hs_name(eng, nstart, nbig + m, out_off, out_len);
            }
            if (BUSTER_UNLIKELY(!ok))
            {
                wf_fail_cold(eng, "macro hide-set pool exhausted");
                *out_off = a_off;
                *out_len = a_len;
            }
        }
    }
}

// (a ∩ b) ∪ {add_id}, the hide set of a function-like expansion (C17 Prosser). Runs with the same start are
// prefixes of each other, so the shorter is the intersection; otherwise a's identifiers that b holds are written at
// the pool's top.
BUSTER_WF_WARM_FE
static void wf_pp_hs_intersect_add(WfEngine* eng, uint32_t a_off, uint8_t a_len, uint32_t b_off, uint8_t b_len,
                                   uint32_t add_id, uint32_t* out_off, uint8_t* out_len)
{
    uint32_t na = 0u;
    uint32_t nb = 0u;
    const uint32_t ra = wf_pp_hs_run(eng, a_off, a_len, &na);
    const uint32_t rb = wf_pp_hs_run(eng, b_off, b_len, &nb);
    if (ra == rb)
    {
        const bool a_short = na <= nb;
        wf_pp_hs_union_add(eng, a_short ? a_off : b_off, a_short ? a_len : b_len, add_id, out_off, out_len);
    }
    else
    {
        const uint32_t used = eng->pp_hs_used;
        const uint32_t room = wf_pp_hs_room(eng);
        uint32_t m = 0u;
        bool ok = true;
        for (uint32_t i = 0u; i < na && ok; i += 1u)
        {
            const uint32_t id = eng->pp_hs_pool[ra + i];
            if (id != add_id && wf_pp_hs_ids_have(eng->pp_hs_pool + rb, nb, id))
            {
                ok = m + 1u <= room;
                if (ok)
                {
                    eng->pp_hs_pool[used + m] = id;
                    m += 1u;
                }
            }
        }
        ok = ok && m + 1u <= room;
        if (ok)
        {
            eng->pp_hs_pool[used + m] = add_id;
            m += 1u;
            eng->pp_hs_used = used + m;
            ok = wf_pp_hs_name(eng, used, m, out_off, out_len);
        }
        if (BUSTER_UNLIKELY(!ok))
        {
            wf_fail_cold(eng, "macro hide-set pool exhausted");
            *out_off = 0u;
            *out_len = 0u;
        }
    }
}

static inline __attribute__((always_inline)) void wf_pp_hs_intersect_add_fast(
    WfEngine* eng, uint32_t a_off, uint8_t a_len, uint32_t b_off, uint8_t b_len,
    uint32_t add_id, uint32_t* out_off, uint8_t* out_len)
{
    if (BUSTER_LIKELY((a_len == 0u || b_len == 0u) && wf_pp_hs_room(eng) >= 1u))
    {
        const uint32_t noff = eng->pp_hs_used;
        eng->pp_hs_pool[noff] = add_id;
        eng->pp_hs_used = noff + 1u;
        *out_off = noff;
        *out_len = 1u;
    }
    else
    {
        if (BUSTER_LIKELY(a_off == b_off && a_len == b_len))
        {
            wf_pp_hs_union_add(eng, a_off, a_len, add_id, out_off, out_len);
        }
        else
        {
            if (a_len == 1u && b_len == 1u && wf_pp_hs_room(eng) >= 2u)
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

// Fast token-paste for common IDENT##IDENT, IDENT##INT, and INT##(U|L|UL|LL|ULL) pairs!
// Uses register-only u64 shift-or (<=8B) and AVX512VBMI vpermi2b (<=24B YMM / <=56B ZMM) to eliminate STLF stalls!
BUSTER_WF_WARM_FE
static __attribute__((noinline)) bool wf_pp_paste_pair_fast(
    WfEngine* eng, uint8_t ck, uint8_t cl, uint32_t cd, uint8_t rk, uint8_t rl, uint32_t rd,
    uint8_t* out_k, uint8_t* out_l, uint32_t* out_d)
{
    BUSTER_UNUSED(cl);
    BUSTER_UNUSED(rl);
    const bool l_id = (ck == WF_TOK_IDENT || ck == WF_TOK_MACRO_IDENT || (ck >= WF_TOK_KW_FIRST && ck <= WF_TOK_KW_LAST));
    const bool r_id = (rk == WF_TOK_IDENT || rk == WF_TOK_MACRO_IDENT || (rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST));
    bool ok = false;
    if (BUSTER_LIKELY(l_id && cd < BUSTER_WF_MAX_IDENTS))
    {
        if (BUSTER_LIKELY(r_id && rd < BUSTER_WF_MAX_IDENTS))
        {
            const uint32_t l1 = (uint32_t)eng->ident_str_len[cd];
            const uint32_t l2 = (uint32_t)eng->ident_str_len[rd];
            const uint32_t tot = l1 + l2;
            const uint8_t* const p1 = wf_ident_ptr(eng, cd);
            const uint8_t* const p2 = wf_ident_ptr(eng, rd);
            if (BUSTER_LIKELY(tot <= 24u && l1 > 0u && l2 > 0u))
            {
                uint64_t bk;
                static const uint8_t wf_pp_iota64[64] __attribute__((aligned(64))) = {
                    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
                    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
                    48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
                };
                if (tot <= 8u)
                {
                    const uint64_t w1 = wf_load_key8_src(p1, l1);
                    const uint64_t w2 = wf_load_key8_src(p2, l2);
                    const uint64_t k8 = w1 | (w2 << (l1 << 3));
                    bk = wf_pp_intern_baked_k8(eng, k8, tot);
                }
                else
                {
                    const __m256i v1 = _mm256_loadu_si256((const __m256i*)p1);
                    const __m256i v2 = _mm256_loadu_si256((const __m256i*)p2);
                    const __m256i vbase = _mm256_load_si256((const __m256i*)wf_pp_iota64);
                    const __mmask32 is_r = (__mmask32)(~((UINT32_C(1) << l1) - 1u));
                    const __m256i vidx = _mm256_mask_add_epi8(vbase, is_r, vbase, _mm256_set1_epi8((char)(32u - l1)));
                    const __mmask32 km = (__mmask32)((UINT32_C(1) << tot) - 1u);
                    const __m256i vk = _mm256_maskz_permutex2var_epi8(km, v1, vidx, v2);
                    bk = wf_pp_intern_baked_ymm24(eng, vk, tot);
                }
                *out_d = (uint32_t)bk;
                *out_k = (uint8_t)(bk >> 32);
                *out_l = (uint8_t)tot;
                ok = true;
            }
            else if (BUSTER_LIKELY(tot <= 56u && l1 > 0u && l2 > 0u))
            {
                static const uint8_t wf_pp_iota64_z[64] __attribute__((aligned(64))) = {
                    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
                    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
                    48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
                };
                const __m512i v1 = _mm512_loadu_si512((const void*)p1);
                const __m512i v2 = _mm512_loadu_si512((const void*)p2);
                const __m512i vbase = _mm512_load_si512((const void*)wf_pp_iota64_z);
                const __mmask64 is_r = (__mmask64)(~((UINT64_C(1) << l1) - 1u));
                const __m512i vidx = _mm512_mask_add_epi8(vbase, is_r, vbase, _mm512_set1_epi8((char)(64u - l1)));
                const __mmask64 km = (__mmask64)((UINT64_C(1) << tot) - 1u);
                const __m512i vk = _mm512_maskz_permutex2var_epi8(km, v1, vidx, v2);
                const uint64_t bk = wf_pp_intern_baked_zmm56(eng, vk, tot);
                *out_d = (uint32_t)bk;
                *out_k = (uint8_t)(bk >> 32);
                *out_l = (uint8_t)tot;
                ok = true;
            }
            else if (tot <= 128u)
            {
                uint8_t buf[128 + 64];
                memcpy(buf, p1, l1);
                memcpy(buf + l1, p2, l2);
                const uint64_t bk = wf_pp_intern_baked_padded(eng, buf, tot);
                *out_d = (uint32_t)bk;
                *out_k = (uint8_t)(bk >> 32);
                *out_l = (uint8_t)tot;
                ok = true;
            }
        }
        else if (rk == WF_TOK_INT)
        {
            const uint32_t l1 = (uint32_t)eng->ident_str_len[cd];
            if (l1 <= 112u)
            {
                uint8_t buf[128 + 64];
                memcpy(buf, wf_ident_ptr(eng, cd), l1);
                uint8_t dig[12];
                uint32_t nd = 0u;
                uint32_t v = rd;
                do
                {
                    dig[nd++] = (uint8_t)('0' + (v % 10u));
                    v /= 10u;
                } while (v != 0u);
                for (uint32_t j = 0u; j < nd; j += 1u)
                {
                    buf[l1 + j] = dig[nd - 1u - j];
                }
                const uint32_t tot = l1 + nd;
                const uint64_t bk = wf_pp_intern_baked_padded(eng, buf, tot);
                *out_d = (uint32_t)bk;
                *out_k = (uint8_t)(bk >> 32);
                *out_l = (uint8_t)tot;
                ok = true;
            }
        }
    }
    else if (ck == WF_TOK_INT && r_id && rd < BUSTER_WF_MAX_IDENTS)
    {
        const uint32_t l2 = (uint32_t)eng->ident_str_len[rd];
        if (l2 >= 1u && l2 <= 3u)
        {
            const uint8_t* const sp = wf_ident_ptr(eng, rd);
            uint32_t u_cnt = 0u;
            uint32_t l_cnt = 0u;
            bool ok_suf = true;
            for (uint32_t j = 0u; j < l2; j += 1u)
            {
                const uint8_t ch = sp[j];
                if (ch == 'u' || ch == 'U')
                {
                    u_cnt += 1u;
                }
                else if (ch == 'l' || ch == 'L')
                {
                    l_cnt += 1u;
                }
                else
                {
                    ok_suf = false;
                    break;
                }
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
                eng->i64_src[idx] = 0u;
                // Keep the pasted spelling for `#` (#5448): the decimal lhs plus the suffix text.
                uint8_t sbuf[32];
                uint32_t sw = 0u;
                uint8_t dig[12];
                uint32_t nd = 0u;
                uint32_t sv = cd;
                do
                {
                    dig[nd++] = (uint8_t)('0' + (sv % 10u));
                    sv /= 10u;
                } while (sv != 0u);
                for (uint32_t j = 0u; j < nd; j += 1u)
                {
                    sbuf[sw++] = dig[nd - 1u - j];
                }
                memcpy(sbuf + sw, sp, l2);
                sw += l2;
                const uint32_t loff = wf_src_arena_copy_literal_cold(eng, sbuf, sw, 0u);
                if (!eng->failed)
                {
                    wf_lit_src_put(eng, eng->i64_src, idx, loff);
                }
                *out_k = WF_TOK_INT64;
                *out_l = (uint8_t)(cl + l2);
                *out_d = idx;
                ok = true;
            }
        }
    }
    return ok;
}

static inline bool wf_pp_mac_has_va_paste(const WfEngine* eng, const WfMacro* mac)
{
    bool result;
    bool done = false;
    if (BUSTER_LIKELY((mac->flags & (BUSTER_WF_MAC_HAS_PASTE | BUSTER_WF_MAC_VARIADIC)) !=
                             (BUSTER_WF_MAC_HAS_PASTE | BUSTER_WF_MAC_VARIADIC)))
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
        if (p[i] == '\\' || p[i] == '"')
        {
            buf[w++] = '\\';
        }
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
    if (BUSTER_UNLIKELY(fr->quoted_file_len == 0u || fr->quoted_file_virt_off != fr->virt_file_off ||
                             fr->quoted_file_virt_len != fr->virt_file_len))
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
    else if (m->dyn_kind == 7u)
    {
        // _Pragma (#5303): its operand follows in the tile; the end of this PP step takes them.
        eng->pp_pragma_pending = true;
        eng->pp_dyn_unit_bound = true;
        out.kind = WF_TOK_PRAGMA_OP;
        out.data = inv->src_off;
        out.len = 7u;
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
    // Parameters whose argument this call has already prescanned, and where that expansion lies in scratch: a
    // parameter used again copies it, since an argument is macro-replaced once (C17 6.10.3.1) and a second
    // expansion would take new __COUNTER__ values (#5332).
    uint64_t pre_done;
    uint32_t pre_param;
    uint32_t pre_start[64];
    uint32_t pre_len[64];
    bool is_prescan;
};

// The Prosser expander, instantiated twice (#5378): wf_pp_expand_stream_local runs it on
// BUSTER_WF_PP_EXP_FRAMES_LOCAL frames of its own stack, wf_pp_expand_stream_deep_cold on the engine's
// BUSTER_WF_PP_EXP_FRAMES_CAP. frame_cap is a constant in each. A prescan that needs a frame past the local ones still
// copies its argument unexpanded, but frame 0's output count becomes UINT32_MAX, so frame 0 writes nothing more and
// the run returns UINT32_MAX for wf_pp_expand_stream_cold to run the expansion again on the engine's frames: the local
// instance gains one store on a path it already took. Only the deep one checks for a full scratch or token stack, or
// fails past its last frame: nesting fills the scratch only hundreds of calls deep.
// Overlap-safe inline copy for short 1..4 WfPpTok runs (loads all inputs before storing; memmove past 64 B).
static inline void wf_copy_pp_toks_small(WfPpTok* dst, const WfPpTok* src, uint32_t n)
{
    _Static_assert(sizeof(WfPpTok) == 16u, "WfPpTok must be 16 bytes");
    if (n == 1u)
    {
        _mm_storeu_si128((__m128i*)dst, _mm_loadu_si128((const __m128i*)src));
    }
    else if (n <= 4u)
    {
        const __m256i lo = _mm256_loadu_si256((const __m256i*)src);
        const __m256i hi = _mm256_loadu_si256((const __m256i*)(src + n - 2u));
        _mm256_storeu_si256((__m256i*)dst, lo);
        _mm256_storeu_si256((__m256i*)(dst + n - 2u), hi);
    }
    else
    {
        memmove(dst, src, (size_t)n * sizeof(WfPpTok));
    }
}

static inline __attribute__((always_inline)) uint32_t wf_pp_expand_stream_run(
    WfEngine* eng, const WfPpTok* in_toks, uint32_t in_count,
    WfPpTok* out_toks, uint32_t out_cap, bool allow_defer, uint32_t* out_deferred_stk_cnt,
    bool* out_truncated, WfPpExpFrame* frames, uint32_t frame_cap)
{
    const bool deep = frame_cap != BUSTER_WF_PP_EXP_FRAMES_LOCAL;
    if (out_deferred_stk_cnt != NULL)
    {
        *out_deferred_stk_cnt = 0u;
    }
    if (out_truncated != NULL)
    {
        *out_truncated = false;
    }
    uint32_t result = 0u;
    if (in_count != 0u)
    {
        WfPpTok* const stk = eng->pp_work_in;
        const uint32_t stk_cap = eng->pp_work_cap;
        WfPpTok* const scratch = eng->pp_work_out;
        const uint32_t scr_cap = eng->pp_work_cap;

        // Reset transient hide-set pool per top-level expansion call.
        wf_pp_hs_reset(eng);
        eng->pp_stream_saw_dynamic = false;
        eng->pp_stream_saw_paste = false;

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
        frames[0].pre_done = 0u;
        frames[0].pre_param = 0u;
        frames[0].is_prescan = false;

        uint32_t scr_used = 0u;
        uint64_t work = 0u;
        const uint64_t work_limit = (uint64_t)eng->pp_work_cap * 32u;
        bool overflow = false;
        bool truncated = false;

        for (;;)
        {
            if (BUSTER_UNLIKELY(eng->failed))
            {
                break;
            }
            // A full scratch or token stack has dropped tokens: fail instead of compiling what is left. The work
            // budget stops exponential expansions before they spend seconds copying tokens toward that capacity
            // (arguments nested d deep hold about 2*d*d tokens). Output truncation is reported to the caller, which
            // regrows its buffer or fails.
            work += 1u;
            if (BUSTER_UNLIKELY(overflow || work > work_limit || scr_used >= scr_cap || frames[fp].in_sp >= stk_cap))
            {
                wf_fail_cold(eng, "macro expansion capacity exceeded");
                break;
            }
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
                const uint32_t body_i_start = fr->cur_body_i;
                uint32_t cur_bi = fr->cur_body_i;
                uint32_t su = scr_used;
                bool paused_for_prescan = false;

                while (cur_bi < bcount && frames[0].out_cnt != UINT32_MAX)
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
                                wf_copy_pp_toks_small(scratch + su, scratch + as, cp);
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
                            const bool pre_cached = pi < 64u && ((fr->pre_done >> pi) & 1u) != 0u;
                            if (pre_cached)
                            {
                                const uint32_t pl = fr->pre_len[pi];
                                const uint32_t cp = (su + pl <= scr_cap) ? pl : (scr_cap - su);
                                if (cp > 0u)
                                {
                                    wf_copy_pp_toks_small(scratch + su, scratch + fr->pre_start[pi], cp);
                                    scratch[su].flags = (uint8_t)((scratch[su].flags & ~BUSTER_WF_PP_SPACE) | (tfl & BUSTER_WF_PP_SPACE));
                                    su += cp;
                                }
                            }
                            else if (al > 0u)
                            {
                                bool has_mac = false;
                                for (uint32_t k = 0u; k < al; k += 1u)
                                {
                                    if (scratch[as + k].kind == WF_TOK_MACRO_IDENT)
                                    {
                                        has_mac = true;
                                        break;
                                    }
                                }
                                if (!has_mac || fp + 1u >= frame_cap)
                                {
                                    if (has_mac)
                                    {
                                        // Left unexpanded, the argument would be painted by the rescan: run the
                                        // expansion again on the engine's frames, or fail past them.
                                        if (deep)
                                        {
                                            wf_fail_cold(eng, "macro arguments nested too deeply");
                                        }
                                        else
                                        {
                                            frames[0].out_cnt = UINT32_MAX;
                                        }
                                    }
                                    const uint32_t cp = (su + al <= scr_cap) ? al : (scr_cap - su);
                                    if (cp > 0u)
                                    {
                                        wf_copy_pp_toks_small(scratch + su, scratch + as, cp);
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
                                        frames[fp].pre_done = 0u;
                                        frames[fp].pre_param = 0u;
                                        frames[fp].is_prescan = true;
                                        fr->pre_param = pi;
                                        paused_for_prescan = true;
                                        break;
                                    }
                                    wf_fail_cold(eng, "macro argument expansion capacity exceeded");
                                }
                            }
                        }
                        continue;
                    }

                    // Non-param body token (including WF_TOK_PP_PASTE):
                    if (BUSTER_LIKELY(su < scr_cap))
                    {
                        uint8_t out_k = tk;
                        if (BUSTER_LIKELY(!kw_mac))
                        {
                            const uint32_t safe_id = (tk == WF_TOK_IDENT && td < BUSTER_WF_MAX_IDENTS) ? td : 0u;
                            if (((mac_bits[safe_id >> 6] >> (safe_id & 63u)) & 1u) != 0u)
                            {
                                out_k = WF_TOK_MACRO_IDENT;
                            }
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
                if (frames[0].out_cnt == UINT32_MAX)
                {
                    break;
                }
                work += (uint64_t)(cur_bi - body_i_start);
                if (BUSTER_UNLIKELY(work > work_limit))
                {
                    wf_fail_cold(eng, "macro expansion capacity exceeded");
                    break;
                }

                if (paused_for_prescan)
                {
                    continue;
                }

                // Body substitution complete! Only run ## pasting pass when macro actually uses ##!
                uint32_t w = scr_used;
                if (BUSTER_UNLIKELY((m->flags & BUSTER_WF_MAC_HAS_PASTE) != 0u))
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
                            if (cur.kind != WF_TOK_PP_PLACEMARKER)
                            {
                                scratch[w++] = cur;
                            }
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
                    work += (uint64_t)sub_cnt;
                    if (BUSTER_UNLIKELY(work > work_limit))
                    {
                        wf_fail_cold(eng, "macro expansion capacity exceeded");
                        break;
                    }
                    scratch[fr->subst_base].flags = (uint8_t)((scratch[fr->subst_base].flags & ~BUSTER_WF_PP_SPACE) | (fr->inv_flags & BUSTER_WF_PP_SPACE));
                    bool any_live = false;
                    const uint32_t sb = fr->subst_base;
                    if (!fr->is_prescan)
                    {
                        for (uint32_t k = 0u; k < sub_cnt; k += 1u)
                        {
                            if (scratch[sb + k].kind == WF_TOK_MACRO_IDENT)
                            {
                                any_live = true;
                                break;
                            }
                        }
                        if (!any_live)
                        {
                            const uint32_t avail = fr->out_cnt < out_cap ? (out_cap - fr->out_cnt) : 0u;
                            const uint32_t cp = sub_cnt < avail ? sub_cnt : avail;
                            if (cp > 0u)
                            {
                                wf_copy_pp_toks_small(out_toks + fr->out_cnt, scratch + sb, cp);
                                fr->out_cnt += cp;
                            }
                            if (cp < sub_cnt)
                            {
                                truncated = true;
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
                            if (sk == WF_TOK_MACRO_IDENT || sk == WF_TOK_RPAREN)
                            {
                                any_live = true;
                                break;
                            }
                        }
                        if (!any_live)
                        {
                            const uint32_t dst_off = fr->out_base + fr->out_cnt;
                            const uint32_t avail = dst_off < scr_cap ? (scr_cap - dst_off) : 0u;
                            const uint32_t cp = sub_cnt < avail ? sub_cnt : avail;
                            if (cp > 0u)
                            {
                                wf_copy_pp_toks_small(scratch + dst_off, scratch + sb, cp);
                                fr->out_cnt += cp;
                            }
                            if (cp < sub_cnt)
                            {
                                overflow = true;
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
                    if (push_n < sub_cnt)
                    {
                        overflow = true;
                    }
                    uint32_t last_in_off = UINT32_MAX;
                    uint8_t last_in_len = 0u;
                    uint32_t last_u_off = 0u;
                    uint8_t last_u_len = 0u;
                    for (uint32_t k = 0u; k < push_n; k += 1u)
                    {
                        const WfPpTok* const src_t = &scratch[sb + sub_cnt - 1u - k];
                        const uint8_t shl = src_t->hs_len;
                        const uint8_t sk = src_t->kind;
                        if (BUSTER_LIKELY(shl == 0u || (sk != WF_TOK_MACRO_IDENT && sk != WF_TOK_RPAREN)))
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
                            if (BUSTER_LIKELY(st.hs_off == last_in_off && st.hs_len == last_in_len))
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
                        if (BUSTER_LIKELY(oc < out_cap))
                        {
                            _mm_storeu_si128((__m128i*)(out_toks + oc), _mm_loadu_si128((const __m128i*)(stk + sp)));
                            oc += 1u;
                        }
                        else
                        {
                            truncated = true;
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
                        if (BUSTER_LIKELY(oc < scr_cap))
                        {
                            _mm_storeu_si128((__m128i*)(scratch + oc), _mm_loadu_si128((const __m128i*)(stk + sp)));
                            oc += 1u;
                        }
                    }
                    fr->out_cnt = oc - fr->out_base;
                    if (oc > scr_used)
                    {
                        scr_used = oc;
                    }
                }
                fr->in_sp = sp;
            }

            // Main token loop for current frame fr:
            if (fr->in_sp <= fr->in_base)
            {
                if (fp == 0u)
                {
                    break;
                }
                // Finish prescan child frame: its output is already sitting at scratch[fr->out_base .. fr->out_base + fr->out_cnt)!
                if (fr->out_cnt > 0u)
                {
                    scratch[fr->out_base].flags = (uint8_t)((scratch[fr->out_base].flags & ~BUSTER_WF_PP_SPACE) | (fr->inv_flags & BUSTER_WF_PP_SPACE));
                }
                scr_used = fr->out_base + fr->out_cnt;
                WfPpExpFrame* const parent = &frames[fp - 1u];
                const uint32_t pp = parent->pre_param;
                parent->pre_start[pp & 63u] = fr->out_base;
                parent->pre_len[pp & 63u] = fr->out_cnt;
                parent->pre_done |= pp < 64u ? UINT64_C(1) << pp : UINT64_C(0);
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
                        if (fr->out_cnt < out_cap)
                        {
                            out_toks[fr->out_cnt++] = tok;
                        }
                        else
                        {
                            truncated = true;
                        }
                    }
                    continue;
                }

                WfMacro* const m = wf_pp_get_macro(eng, mid);
                if (m->mac_kind == WF_MAC_EMPTY)
                {
                    continue;
                }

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
                        if (fr->out_cnt < out_cap)
                        {
                            out_toks[fr->out_cnt++] = dt;
                        }
                        else
                        {
                            truncated = true;
                        }
                    }
                    continue;
                }

                if (m->mac_kind == WF_MAC_SINGLE)
                {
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
                            if (fr->in_sp < stk_cap)
                            {
                                stk[fr->in_sp++] = st;
                            }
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
                        if (fr->out_cnt < out_cap)
                        {
                            out_toks[fr->out_cnt++] = st;
                        }
                        else
                        {
                            truncated = true;
                        }
                    }
                    continue;
                }

                if (m->mac_kind == WF_MAC_OBJECT)
                {
                    const uint32_t bstart = m->tok_start;
                    const uint32_t bcount = m->tok_count;
                    work += (uint64_t)bcount;
                    if (BUSTER_UNLIKELY(work > work_limit))
                    {
                        wf_fail_cold(eng, "macro expansion capacity exceeded");
                        break;
                    }
                    if ((m->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u)
                    {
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
                            if (fr->in_sp < stk_cap)
                            {
                                stk[fr->in_sp++] = bt;
                            }
                        }
                    }
                    else
                    {
                        uint32_t nhs_off = 0u;
                        uint8_t nhs_len = 0u;
                        wf_pp_hs_union_add_fast(eng, tok.hs_off, tok.hs_len, id, &nhs_off, &nhs_len);
                        // Object-like macro containing ##: reuse the body substitution + paste phase!
                        if (fr->is_prescan && scr_used < fr->out_base + fr->out_cnt)
                        {
                            scr_used = fr->out_base + fr->out_cnt;
                        }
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
                            if (fr->in_sp < stk_cap)
                            {
                                stk[fr->in_sp++] = tok;
                            }
                            if (out_deferred_stk_cnt != NULL)
                            {
                                *out_deferred_stk_cnt = fr->in_sp;
                            }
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
                            if (fr->out_cnt < out_cap)
                            {
                                out_toks[fr->out_cnt++] = tok;
                            }
                            else
                            {
                                truncated = true;
                            }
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
                            if (fr->out_cnt < out_cap)
                            {
                                out_toks[fr->out_cnt++] = tok;
                            }
                            else
                            {
                                truncated = true;
                            }
                        }
                        continue;
                    }

                    // Collect balanced arguments up to matching `)`:
                    if (fr->is_prescan && scr_used < fr->out_base + fr->out_cnt)
                    {
                        scr_used = fr->out_base + fr->out_cnt;
                    }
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
                    const uint32_t arg_scan_start = sp_a;
                    while (sp_a > ib_a)
                    {
                        sp_a -= 1u;
                        const WfPpTok* const ap = stk + sp_a;
                        const uint8_t ak = ap->kind;
                        if (BUSTER_LIKELY(ak != WF_TOK_LPAREN && ak != WF_TOK_RPAREN && ak != WF_TOK_COMMA))
                        {
                            saw_any_arg_tok = true;
                            if (BUSTER_LIKELY(scr_used < scr_cap))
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
                            if (arg_idx < 64u)
                            {
                                fr->arg_len[arg_idx] = scr_used - fr->arg_start[arg_idx];
                            }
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
                    work += (uint64_t)(arg_scan_start - sp_a);
                    if (BUSTER_UNLIKELY(work > work_limit))
                    {
                        wf_fail_cold(eng, "macro expansion capacity exceeded");
                        break;
                    }

                    if (!closed)
                    {
                        // Unclosed macro invocation at non-EOF tile boundary -> defer!
                        scr_used = saved_scr;
                        fr->in_sp = saved_sp;
                        if (fp == 0u && allow_defer)
                        {
                            if (fr->in_sp < stk_cap)
                            {
                                stk[fr->in_sp++] = tok;
                            }
                            if (out_deferred_stk_cnt != NULL)
                            {
                                *out_deferred_stk_cnt = fr->in_sp;
                            }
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
                            if (fr->out_cnt < out_cap)
                            {
                                out_toks[fr->out_cnt++] = tok;
                            }
                            else
                            {
                                truncated = true;
                            }
                        }
                        continue;
                    }

                    if (m->tok_count == 0u)
                    {
                        scr_used = saved_scr;
                        continue;
                    }

                    if (arg_idx < 64u)
                    {
                        fr->arg_len[arg_idx] = scr_used - fr->arg_start[arg_idx];
                    }
                    const uint32_t raw_args = (saw_any_arg_tok || arg_idx > 0u) ? (arg_idx + 1u) : 0u;
                    uint32_t total_args = raw_args;
                    // Pad missing trailing variadic/empty args cleanly with empty ranges.
                    while (total_args < nparams && total_args < 64u)
                    {
                        fr->arg_start[total_args] = scr_used;
                        fr->arg_len[total_args] = 0u;
                        total_args += 1u;
                    }

                    uint32_t nhs_off = 0u;
                    uint8_t nhs_len = 0u;
                    wf_pp_hs_intersect_add_fast(eng, tok.hs_off, tok.hs_len, rparen_tok.hs_off, rparen_tok.hs_len, id, &nhs_off, &nhs_len);

                    fr->arg_count = (uint16_t)total_args;
                    fr->pre_done = 0u;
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
                if (fr->out_cnt < out_cap)
                {
                    out_toks[fr->out_cnt++] = tok;
                }
                else
                {
                    truncated = true;
                }
            }
        }
        if (overflow || scr_used >= scr_cap || frames[fp].in_sp >= stk_cap)
        {
            wf_fail_cold(eng, "macro expansion capacity exceeded");
        }
        if (out_truncated != NULL)
        {
            *out_truncated = truncated;
        }
        result = frames[0].out_cnt;
    }
    return result;
}

// The expander on BUSTER_WF_PP_EXP_FRAMES_LOCAL frames of its own stack; UINT32_MAX when a prescan needs more.
BUSTER_WF_COLD
static uint32_t wf_pp_expand_stream_local(
    WfEngine* eng, const WfPpTok* in_toks, uint32_t in_count,
    WfPpTok* out_toks, uint32_t out_cap, bool allow_defer, uint32_t* out_deferred_stk_cnt,
    bool* out_truncated)
{
    WfPpExpFrame frames[BUSTER_WF_PP_EXP_FRAMES_LOCAL];
    return wf_pp_expand_stream_run(eng, in_toks, in_count, out_toks, out_cap, allow_defer, out_deferred_stk_cnt, out_truncated, frames, BUSTER_WF_PP_EXP_FRAMES_LOCAL);
}

// Runs the expansion stream eng->pp_stream_args again from its start on the engine's frames, reserved once and paged
// in as they fill, after its run on the local frames found a prescan nested past them (#5378). The __COUNTER__ values
// the first run took are given back, so each expansion takes the values it would have.
BUSTER_WF_COLD
static uint32_t wf_pp_expand_stream_deep_cold(WfEngine* eng, bool* out_truncated)
{
    uint32_t result = 0u;
    const WfPpStreamArgs a = eng->pp_stream_args;
    eng->pp_counter = a.counter;
    if (eng->pp_exp_frames == NULL)
    {
        void* const map = mmap(NULL, (size_t)BUSTER_WF_PP_EXP_FRAMES_CAP * sizeof(WfPpExpFrame), PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (map != MAP_FAILED)
        {
            eng->pp_exp_frames = (WfPpExpFrame*)map;
        }
    }
    if (eng->pp_exp_frames == NULL)
    {
        wf_fail_cold(eng, "macro expander frame allocation failed");
    }
    else
    {
        result = wf_pp_expand_stream_run(eng, a.in_toks, a.in_count, a.out_toks, a.out_cap, a.allow_defer, a.out_deferred_stk_cnt, out_truncated, eng->pp_exp_frames, BUSTER_WF_PP_EXP_FRAMES_CAP);
    }
    return result;
}

// Macro-expands in_toks into out_toks (at most out_cap tokens) and returns the count. It keeps its arguments in the
// engine and runs the expander on the local frames; deep nesting (#5378) runs it again on the engine's. The loop
// stays a function of its own, so deep nesting leaves it, and the callers, as they were.
BUSTER_WF_COLD
static uint32_t wf_pp_expand_stream_cold(
    WfEngine* eng, const WfPpTok* in_toks, uint32_t in_count,
    WfPpTok* out_toks, uint32_t out_cap, bool allow_defer, uint32_t* out_deferred_stk_cnt,
    bool* out_truncated)
{
    WfPpStreamArgs* const a = &eng->pp_stream_args;
    a->in_toks = in_toks;
    a->out_toks = out_toks;
    a->out_deferred_stk_cnt = out_deferred_stk_cnt;
    a->in_count = in_count;
    a->out_cap = out_cap;
    a->counter = eng->pp_counter;
    a->allow_defer = allow_defer;
    uint32_t result = wf_pp_expand_stream_local(eng, in_toks, in_count, out_toks, out_cap, allow_defer, out_deferred_stk_cnt, out_truncated);
    if (__builtin_expect(result == UINT32_MAX, 0))
    {
        result = wf_pp_expand_stream_deep_cold(eng, out_truncated);
    }
    return result;
}

// ---------------------------------------------------------------------------
// 6. Full #define / #undef / #pragma / #line Handlers
// ---------------------------------------------------------------------------

static inline uint32_t wf_batch_mac_hash(uint32_t id, uint64_t dh)
{
    uint64_t h = (dh ^ ((uint64_t)id * UINT64_C(0x9e3779b97f4a7c15))) * UINT64_C(0xbf58476d1ce4e5b9);
    return (uint32_t)(h ^ (h >> 32));
}

BUSTER_WF_COLD
static bool wf_pp_batch_pmac_lookup_cold(WfEngine* eng, uint32_t mid, uint32_t id, uint64_t dh)
{
    bool hit = false;
    WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint32_t epoch = eng->batch_ident_epoch;
    if (pool != NULL && dh != 0u && epoch != 0u)
    {
        uint32_t s = wf_batch_mac_hash(id, dh) & (BUSTER_WF_HR_PMAC_HT - 1u);
        for (uint32_t pr = 0u; pr < 16u; pr += 1u)
        {
            const uint16_t e = pool->pmac_ht[s];
            if (e == 0u)
            {
                break;
            }
            const WfBatchParsedMac* const pm = &pool->pmacs[e - 1u];
            if (pm->epoch == epoch && pm->ident_id == id && pm->def_hash == dh)
            {
                const uint32_t nt = pm->tok_count;
                if (BUSTER_UNLIKELY(nt > 0u && eng->pp_tok_used + nt > eng->pp_tok_cap))
                {
                    (void)wf_grow_pp_toks_cold(eng, eng->pp_tok_used + nt);
                }
                if (nt == 0u || eng->pp_tok_used + nt <= eng->pp_tok_cap)
                {
                    WfMacro m = pm->mac;
                    if (nt > 0u)
                    {
                        const uint32_t dst_off = eng->pp_tok_used;
                        const WfBatchTok* const src = pool->pmac_toks + pm->tok_off;
                        uint8_t* const dk = eng->pp_tok_kind + dst_off;
                        uint8_t* const dl = eng->pp_tok_len + dst_off;
                        uint8_t* const df = eng->pp_tok_flags + dst_off;
                        uint32_t* const dd = eng->pp_tok_data + dst_off;
                        for (uint32_t i = 0u; i < nt; i += 1u)
                        {
                            dk[i] = src[i].kind;
                            dl[i] = src[i].len;
                            df[i] = src[i].flags;
                            dd[i] = src[i].data;
                        }
                        eng->pp_tok_used = dst_off + nt;
                        m.tok_start = dst_off;
                    }
                    eng->macros[mid] = m;
                    wf_pp_sync_mac_fast_cache(eng, mid, &eng->macros[mid]);
                    hit = true;
                }
                break;
            }
            s = (s + 1u) & (BUSTER_WF_HR_PMAC_HT - 1u);
        }
    }
    return hit;
}

BUSTER_WF_COLD
static void wf_pp_batch_pmac_store_cold(WfEngine* eng, const WfMacro* m, uint64_t dh)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint32_t epoch = eng->batch_ident_epoch;
    if (pool != NULL && dh != 0u && epoch != 0u && (m->flags & BUSTER_WF_MAC_HAS_LINE) == 0u &&
        pool->pmac_count < BUSTER_WF_HR_MAX_PMACS)
    {
        bool ok = false;
        uint32_t ntok = 0u;
        if (m->mac_kind == WF_MAC_EMPTY)
        {
            ok = true;
        }
        else if (m->mac_kind == WF_MAC_SINGLE)
        {
            const uint8_t sk = m->single_kind;
            if (sk == WF_TOK_STR)
            {
                ok = (m->single_data >= BUSTER_WF_VFS_ARENA_BASE && m->single_data < BUSTER_WF_VFS_ARENA_BASE + eng->vfs_used);
            }
            else
            {
                ok = (sk != WF_TOK_INT64 && sk != WF_TOK_FLOAT && sk != WF_TOK_PP_NUMBER && sk != WF_TOK_SPELL &&
                      sk != WF_TOK_STRAY);
            }
        }
        else if (m->mac_kind == WF_MAC_OBJECT || m->mac_kind == WF_MAC_FUNC)
        {
            ntok = m->tok_count;
            if (ntok <= 256u && pool->pmac_tok_used + ntok <= BUSTER_WF_HR_MAX_PMAC_TOKS)
            {
                ok = true;
                const uint8_t* const ks = eng->pp_tok_kind + m->tok_start;
                const uint32_t* const ds = eng->pp_tok_data + m->tok_start;
                for (uint32_t i = 0u; i < ntok; i += 1u)
                {
                    const uint8_t k = ks[i];
                    if (k == WF_TOK_STR)
                    {
                        if (ds[i] < BUSTER_WF_VFS_ARENA_BASE || ds[i] >= BUSTER_WF_VFS_ARENA_BASE + eng->vfs_used)
                        {
                            ok = false;
                            break;
                        }
                    }
                    else if (k == WF_TOK_INT64 || k == WF_TOK_FLOAT || k == WF_TOK_PP_NUMBER || k == WF_TOK_SPELL ||
                             k == WF_TOK_OTHER || k == WF_TOK_PP_EMPTY || k == WF_TOK_PP_PLACEMARKER ||
                             k == WF_TOK_STRAY)
                    {
                        ok = false;
                        break;
                    }
                }
            }
        }
        if (ok)
        {
            uint32_t s = wf_batch_mac_hash(m->ident_id, dh) & (BUSTER_WF_HR_PMAC_HT - 1u);
            for (uint32_t pr = 0u; pr < 16u; pr += 1u)
            {
                const uint16_t e = pool->pmac_ht[s];
                if (e == 0u || pool->pmacs[e - 1u].epoch != epoch)
                {
                    const uint32_t idx = pool->pmac_count++;
                    uint32_t toff = 0u;
                    if (ntok > 0u)
                    {
                        toff = pool->pmac_tok_used;
                        pool->pmac_tok_used = toff + ntok;
                        const uint8_t* const sk = eng->pp_tok_kind + m->tok_start;
                        const uint8_t* const sln = eng->pp_tok_len + m->tok_start;
                        const uint8_t* const sf = eng->pp_tok_flags + m->tok_start;
                        const uint32_t* const sd = eng->pp_tok_data + m->tok_start;
                        WfBatchTok* const dt = pool->pmac_toks + toff;
                        for (uint32_t i = 0u; i < ntok; i += 1u)
                        {
                            dt[i] = (WfBatchTok){
                                .data = sd[i],
                                .kind = sk[i],
                                .len = sln[i],
                                .flags = sf[i],
                                .pad = 0u,
                            };
                        }
                    }
                    WfMacro cm = *m;
                    cm.cached_gen = 0u;
                    cm.cached_mode = 0u;
                    cm.cached_need = 0u;
                    cm.cached_has_flt = 0u;
                    cm.cached_pad = 0u;
                    cm.param_start = 0u;
                    pool->pmacs[idx] = (WfBatchParsedMac){
                        .def_hash = dh,
                        .epoch = epoch,
                        .ident_id = m->ident_id,
                        .tok_off = toff,
                        .tok_count = ntok,
                        .mac = cm,
                    };
                    pool->pmac_ht[s] = (uint16_t)(idx + 1u);
                    break;
                }
                const WfBatchParsedMac* const pm = &pool->pmacs[e - 1u];
                if (pm->epoch == epoch && pm->ident_id == m->ident_id && pm->def_hash == dh)
                {
                    break;
                }
                s = (s + 1u) & (BUSTER_WF_HR_PMAC_HT - 1u);
            }
        }
    }
}

// A byte of a used macro's replacement list that begins no token (#5450): '@', '`', a '\' that splices nothing or a
// non-ASCII byte stays as WF_TOK_STRAY with its byte copied to the source arena, so an argument that discards or
// stringizes it keeps clang's behavior and one that survives reaches the diagnostic. Other bytes (control characters,
// a '\' followed by blanks to the end of the line) are skipped as before. Appends the token to the macro body pool
// and advances *io_tw; true when the pool or arena is exhausted and the body parse must abort.
BUSTER_WF_PRESERVE_COLD
static bool wf_pp_body_stray_cold(WfEngine* eng, const uint8_t* bp, uint32_t p, uint32_t body_bytes, uint32_t* io_tw,
                                  uint32_t tok_cap, uint8_t fl)
{
    const uint8_t c = bp[p];
    uint32_t q = p + 1u;
    while (c == '\\' && q < body_bytes && (bp[q] == ' ' || bp[q] == '\t'))
    {
        q += 1u;
    }
    const bool blank_splice = c == '\\' && (q >= body_bytes || bp[q] == '\n' || bp[q] == '\r');
    const bool stray = c == '@' || c == '`' || c >= 0x80u || (c == '\\' && !blank_splice);
    const uint32_t tw = *io_tw;
    bool aborted = false;
    if (stray)
    {
        if (BUSTER_UNLIKELY(tw >= tok_cap))
        {
            wf_fail_cold(eng, "macro token pool exhausted");
            aborted = true;
        }
        else
        {
            const uint32_t off = wf_src_arena_copy_literal_cold(eng, bp + p, 1u, 0u);
            if (eng->failed)
            {
                aborted = true;
            }
            else
            {
                eng->pp_tok_kind[tw] = WF_TOK_STRAY;
                eng->pp_tok_len[tw] = 1u;
                eng->pp_tok_flags[tw] = fl;
                eng->pp_tok_data[tw] = off;
                *io_tw = tw + 1u;
                eng->saw_stray = true;
            }
        }
    }
    return aborted;
}

BUSTER_WF_WARM_FE
static void wf_pp_parse_macro_body_cold(WfEngine* eng, uint32_t mid, bool allow_work_in)
{
    BUSTER_UNUSED(allow_work_in);
    WfMacro* const slot = &eng->macros[mid];
    const uint32_t id = slot->ident_id;
    const uint64_t def_hash = (eng->batch_ident_persist && eng->hdr_pool != NULL && mid < BUSTER_WF_MAX_MACROS)
                                  ? eng->macro_def_hash[mid]
                                  : 0u;
    bool aborted = false;
    if (def_hash != 0u && wf_pp_batch_pmac_lookup_cold(eng, mid, id, def_hash))
    {
        aborted = true;
    }
    const uint64_t after_name = (uint64_t)slot->tok_start;
    const uint64_t raw_len = (uint64_t)slot->tok_count;
    const uint64_t line_end = after_name + raw_len;
    const uint8_t* const src = eng->src;

    // Zero-copy fast path when no backslash exists on the directive line!
    uint8_t stack_buf[512 + 64];
    const uint8_t* work = src + after_name;
    uint32_t wlen = (uint32_t)raw_len;
    if (!aborted && raw_len > 0u && wf_pp_has_backslash_avx512(work, (uint32_t)raw_len))
    {
        uint8_t* dst = stack_buf;
        uint32_t work_cap = 512u;
        if (raw_len + 16u > work_cap)
        {
            const uint32_t aoff = wf_src_arena_alloc_cold(eng, (uint32_t)raw_len + 80u);
            if (eng->failed)
            {
                aborted = true;
            }
            else
            {
                dst = eng->src_arena + aoff;
                work_cap = (uint32_t)raw_len + 16u;
            }
        }
        if (!aborted)
        {
            wlen = wf_pp_copy_spliced_cold(src, after_name, line_end, dst, work_cap);
            // The body's scans load 64 bytes at a time up to its end (wf_scan_string): the 64 bytes after the spliced
            // copy are zeros, not the stack's or an earlier body's bytes, which MemorySanitizer read as uninitialised
            // (#5467). Both buffers hold them: the stack's 576 bytes for a copy of at most 510, the arena's 80 more.
            _mm512_storeu_si512((void*)(dst + wlen), _mm512_setzero_si512());
            work = dst;
        }
    }

    if (!aborted)
    {
        bool is_func = false;
        bool is_variadic = false;
        bool gnu_va = false;
        bool has_long_param = false;
        int32_t va_param_idx = -1;
        uint64_t param_k8[16];
        uint32_t param_off[64];
        uint16_t param_len[64];
        uint32_t param_count = 0u;
        uint32_t body_p = 0u;

        // Function-like macro iff '(' immediately follows macro name with ZERO whitespace!
        // Parameter names are NOT interned into T1/str_pool: <=8B params match via 1-cycle ZMM vpcmpeqq!
        if (wlen > 0u && work[0] == '(')
        {
            is_func = true;
            uint32_t p = 1u;
            while (p < wlen)
            {
                while (p < wlen && (work[p] == ' ' || work[p] == '\t' || work[p] == '\r' || work[p] == '\n'))
                {
                    p += 1u;
                }
                if (p < wlen && work[p] == '/' && p + 1u < wlen && work[p + 1u] == '*')
                {
                    p += 2u;
                    while (p + 1u < wlen && !(work[p] == '*' && work[p + 1u] == '/'))
                    {
                        p += 1u;
                    }
                    p = (p + 1u < wlen) ? (p + 2u) : wlen;
                    continue;
                }
                if (p >= wlen)
                {
                    break;
                }
                if (work[p] == ')')
                {
                    p += 1u;
                    break;
                }
                if (work[p] == '.' && p + 2u < wlen && work[p + 1u] == '.' && work[p + 2u] == '.')
                {
                    is_variadic = true;
                    if (param_count < 64u)
                    {
                        va_param_idx = (int32_t)param_count;
                        if (param_count < 16u)
                        {
                            param_k8[param_count] = 0u;
                        }
                        param_off[param_count] = 0u;
                        param_len[param_count] = 0u;
                        param_count += 1u;
                        has_long_param = true;
                    }
                    p += 3u;
                    while (p < wlen && work[p] != ')')
                    {
                        p += 1u;
                    }
                    if (p < wlen)
                    {
                        p += 1u;
                    }
                    break;
                }
                if (wf_pp_is_ident_start(work[p]))
                {
                    const uint32_t ps = p;
                    p += 1u;
                    while (p < wlen && wf_pp_is_ident_cont(work[p]))
                    {
                        p += 1u;
                    }
                    const uint32_t plen = p - ps;
                    while (p < wlen && (work[p] == ' ' || work[p] == '\t'))
                    {
                        p += 1u;
                    }
                    const bool is_gnu_va = (p + 2u < wlen && work[p] == '.' && work[p + 1u] == '.' && work[p + 2u] == '.');
                    if (param_count < 64u)
                    {
                        param_off[param_count] = ps;
                        param_len[param_count] = (uint16_t)plen;
                        if (plen <= 8u && param_count < 16u)
                        {
                            param_k8[param_count] = wf_load_key8_src(work + ps, plen);
                        }
                        else
                        {
                            if (param_count < 16u)
                            {
                                param_k8[param_count] = 0u;
                            }
                            has_long_param = true;
                        }
                        param_count += 1u;
                    }
                    if (is_gnu_va)
                    {
                        is_variadic = true;
                        gnu_va = true;
                        p += 3u;
                        while (p < wlen && work[p] != ')')
                        {
                            p += 1u;
                        }
                        if (p < wlen)
                        {
                            p += 1u;
                        }
                        break;
                    }
                    if (p < wlen && work[p] == ',')
                    {
                        p += 1u;
                    }
                    continue;
                }
                p += 1u;
            }
            body_p = p;
        }

        WfMacro m;
        memset(&m, 0, sizeof(m));
        m.ident_id = id;
        if (is_func)
        {
            m.param_count = (uint16_t)param_count;
        }
        if (is_variadic)
        {
            m.flags |= BUSTER_WF_MAC_VARIADIC;
        }
        if (gnu_va)
        {
            m.flags |= BUSTER_WF_MAC_GNU_VA;
        }

        __m512i vpk0 = _mm512_setzero_si512();
        __m512i vpk1 = _mm512_setzero_si512();
        __mmask8 pmask0 = 0u;
        __mmask8 pmask1 = 0u;
        if (is_func && param_count > 0u)
        {
            const uint32_t n16 = param_count < 16u ? param_count : 16u;
            if (n16 < 16u)
            {
                memset(param_k8 + n16, 0, (16u - n16) * sizeof(uint64_t));
            }
            vpk0 = _mm512_loadu_si512((const void*)param_k8);
            pmask0 = (__mmask8)((1u << (n16 < 8u ? n16 : 8u)) - 1u);
            if (n16 > 8u)
            {
                vpk1 = _mm512_loadu_si512((const void*)(param_k8 + 8u));
                pmask1 = (__mmask8)((1u << (n16 - 8u)) - 1u);
            }
        }

        const uint8_t* const bp = work + body_p;
        const uint32_t body_bytes = wlen - body_p;
        if (BUSTER_UNLIKELY(eng->pp_tok_used + body_bytes + 64u > eng->pp_tok_cap))
        {
            (void)wf_grow_pp_toks_cold(eng, eng->pp_tok_used + body_bytes + 64u);
        }
        // Fused single-pass direct-to-SoA replacement-list lexer + parameter binder!
        uint8_t* const tk = eng->pp_tok_kind;
        uint8_t* const tl = eng->pp_tok_len;
        uint8_t* const tfl = eng->pp_tok_flags;
        uint32_t* const td = eng->pp_tok_data;
        const uint32_t tok_cap = eng->pp_tok_cap;
        const uint32_t tstart = eng->pp_tok_used;
        uint32_t tw = tstart;
        bool body_has_line = false;

        const uint32_t base_off = (uint32_t)(after_name + body_p);
        uint32_t p = 0u;
        bool had_space = false;

        while (p < body_bytes)
        {
            const uint8_t c = bp[p];
            if (c <= ' ')
            {
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v')
                {
                    had_space = true;
                    p += 1u;
                    if (p < body_bytes && (bp[p] == ' ' || bp[p] == '\t'))
                    {
                        const __m512i vsp = _mm512_set1_epi8(' ');
                        const __m512i vtb = _mm512_set1_epi8('\t');
                        while (p < body_bytes)
                        {
                            const uint32_t rem = body_bytes - p;
                            const uint64_t lim = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                            const __m512i v = _mm512_loadu_si512((const void*)(bp + p));
                            const uint64_t non_ws = ~(uint64_t)(_mm512_cmpeq_epi8_mask(v, vsp) | _mm512_cmpeq_epi8_mask(v, vtb)) & lim;
                            if (non_ws != 0u)
                            {
                                p += (uint32_t)_tzcnt_u64(non_ws);
                                break;
                            }
                            p += rem >= 64u ? 64u : rem;
                        }
                    }
                    continue;
                }
            }
            if (c == '/' && p + 1u < body_bytes)
            {
                const uint8_t c_next = bp[p + 1u];
                if (c_next == '/')
                {
                    had_space = true;
                    p += 2u;
                    const uint8_t* const nl = (const uint8_t*)memchr(bp + p, '\n', body_bytes - p);
                    p = nl != NULL ? (uint32_t)(nl - bp) : body_bytes;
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
                    while (p < body_bytes)
                    {
                        const uint32_t rem = body_bytes - p;
                        const uint64_t lim = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                        const __m512i v = _mm512_loadu_si512((const void*)(bp + p));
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
                    if (!closed)
                    {
                        p = body_bytes;
                    }
                    continue;
                }
            }

            const uint8_t fl = (had_space && tw > tstart) ? BUSTER_WF_PP_SPACE : 0u;
            const uint32_t cur_off = base_off + p;
            had_space = false;

            if (BUSTER_LIKELY(wf_pp_is_ident_start(c)))
            {
                if (BUSTER_UNLIKELY((c == 'L' || c == 'u' || c == 'U') && p + 1u < body_bytes))
                {
                    uint32_t lit_pref = 0u;
                    if (bp[p + 1u] == '"' || bp[p + 1u] == '\'')
                    {
                        lit_pref = 1u;
                    }
                    else if (c == 'u' && p + 2u < body_bytes && bp[p + 1u] == '8' && (bp[p + 2u] == '"' || bp[p + 2u] == '\''))
                    {
                        lit_pref = 2u;
                    }
                    if (lit_pref != 0u)
                    {
                        if (BUSTER_UNLIKELY(tw >= tok_cap))
                        {
                            wf_fail_cold(eng, "macro token pool exhausted");
                            aborted = true;
                            break;
                        }
                        const uint32_t qpos = p + lit_pref;
                        if (bp[qpos] == '"')
                        {
                            const uint32_t q = (uint32_t)wf_scan_string(bp, (uint64_t)qpos, (uint64_t)body_bytes);
                            const uint32_t slen = q - qpos;
                            const uint32_t soff = wf_src_arena_copy_literal_cold(eng, bp + qpos, slen, lit_pref == 1u ? c : 2u);
                            tk[tw] = WF_TOK_STR;
                            tl[tw] = (uint8_t)(slen < 255u ? slen : 255u);
                            tfl[tw] = fl;
                            td[tw] = soff;
                            tw += 1u;
                            p = q;
                            continue;
                        }
                        // A prefixed constant is decoded with its prefix, which gives u and U their types (#5419),
                        // and keeps its source spelling for `#` (#5448).
                        const WfCharConst cc = wf_char_const_cold(eng, bp, (uint64_t)qpos, (uint64_t)body_bytes);
                        uint8_t ck = WF_TOK_INT;
                        const uint32_t clen = (uint32_t)(cc.end - p);
                        const uint32_t cd = wf_pp_macro_char_tok_cold(eng, cc, &ck, bp + p, clen, cur_off);
                        tk[tw] = ck;
                        tl[tw] = (uint8_t)(clen < 255u ? clen : 255u);
                        tfl[tw] = fl;
                        td[tw] = cd;
                        tw += 1u;
                        p = (uint32_t)cc.end;
                        continue;
                    }
                }

                const uint32_t s = p;
                p = wf_pp_scan_ident_end_padded(bp, p + 1u, body_bytes);
                const uint32_t ilen = p - s;
                int32_t pmatch = -1;
                uint64_t k8 = 0u;
                if (ilen <= 8u)
                {
                    k8 = wf_load_key8_src(bp + s, ilen);
                    if (pmask0 != 0u)
                    {
                        const __m512i vq = _mm512_set1_epi64((long long)k8);
                        const uint32_t pm0 = (uint32_t)_mm512_mask_cmpeq_epi64_mask(pmask0, vpk0, vq);
                        if (pm0 != 0u)
                        {
                            pmatch = (int32_t)__builtin_ctz(pm0);
                        }
                        else if (pmask1 != 0u)
                        {
                            const uint32_t pm1 = (uint32_t)_mm512_mask_cmpeq_epi64_mask(pmask1, vpk1, vq);
                            if (pm1 != 0u)
                            {
                                pmatch = 8 + (int32_t)__builtin_ctz(pm1);
                            }
                        }
                        if (pmatch < 0 && BUSTER_UNLIKELY(param_count > 16u))
                        {
                            for (uint32_t pi = 16u; pi < param_count; pi += 1u)
                            {
                                if (param_len[pi] == ilen && memcmp(work + param_off[pi], bp + s, ilen) == 0)
                                {
                                    pmatch = (int32_t)pi;
                                    break;
                                }
                            }
                        }
                    }
                }
                else if (BUSTER_UNLIKELY(has_long_param))
                {
                    if (va_param_idx >= 0 && ilen == 11u && memcmp(bp + s, "__VA_ARGS__", 11u) == 0)
                    {
                        pmatch = va_param_idx;
                    }
                    else
                    {
                        for (uint32_t pi = 0u; pi < param_count; pi += 1u)
                        {
                            if (param_len[pi] == ilen && memcmp(work + param_off[pi], bp + s, ilen) == 0)
                            {
                                pmatch = (int32_t)pi;
                                break;
                            }
                        }
                    }
                }

                if (pmatch >= 0)
                {
                    m.flags |= BUSTER_WF_MAC_USES_PARAMS;
                    if (tw > tstart && tk[tw - 1u] == WF_TOK_PP_STR)
                    {
                        tk[tw - 1u] = WF_TOK_PP_PARAM;
                        tl[tw - 1u] = 0u;
                        tfl[tw - 1u] |= BUSTER_WF_PP_PARAM_STR;
                        td[tw - 1u] = (uint32_t)pmatch;
                    }
                    else
                    {
                        if (BUSTER_UNLIKELY(tw >= tok_cap))
                        {
                            wf_fail_cold(eng, "macro token pool exhausted");
                            aborted = true;
                            break;
                        }
                        const bool prev_paste = (tw > tstart && tk[tw - 1u] == WF_TOK_PP_PASTE);
                        tk[tw] = WF_TOK_PP_PARAM;
                        tl[tw] = 0u;
                        tfl[tw] = (uint8_t)(fl | (prev_paste ? BUSTER_WF_PP_PARAM_RAW : 0u));
                        td[tw] = (uint32_t)pmatch;
                        tw += 1u;
                    }
                    continue;
                }

                if (BUSTER_UNLIKELY(tw >= tok_cap))
                {
                    wf_fail_cold(eng, "macro token pool exhausted");
                    aborted = true;
                    break;
                }
                const uint64_t baked = (ilen <= 8u) ? wf_pp_intern_baked_k8(eng, k8, ilen)
                                                    : wf_pp_intern_baked_padded(eng, bp + s, ilen);
                const uint32_t iid = (uint32_t)baked;
                uint8_t k = (uint8_t)(baked >> 32);
                if (BUSTER_UNLIKELY(k == WF_TOK_MACRO_IDENT))
                {
                    if (iid < BUSTER_WF_MAX_IDENTS)
                    {
                        if (eng->line_ident_id != 0u && iid == eng->line_ident_id)
                        {
                            body_has_line = true;
                        }
                        else if (eng->pp_has_line_macros)
                        {
                            const uint32_t smid = eng->macro_of_ident[iid];
                            if (smid != 0u && (eng->macros[smid].flags & BUSTER_WF_MAC_HAS_LINE) != 0u)
                            {
                                body_has_line = true;
                            }
                        }
                    }
                    k = wf_pp_base_kind_for_id(iid);
                }
                tk[tw] = k;
                tl[tw] = (uint8_t)(ilen < 255u ? ilen : 255u);
                tfl[tw] = fl;
                td[tw] = iid;
                tw += 1u;
                continue;
            }

            if ((uint8_t)(c - '0') <= 9u)
            {
                if (BUSTER_UNLIKELY(tw >= tok_cap))
                {
                    wf_fail_cold(eng, "macro token pool exhausted");
                    aborted = true;
                    break;
                }
                const uint32_t s = p;
                p += 1u;
                if (BUSTER_LIKELY(p >= body_bytes || (wf_ident_char_lut[bp[p]] == 0u && bp[p] != '.' && bp[p] != '$')))
                {
                    tk[tw] = WF_TOK_INT;
                    tl[tw] = 1u;
                    tfl[tw] = fl;
                    td[tw] = (uint32_t)(c - '0');
                    tw += 1u;
                    continue;
                }
                if (c != '0' && (uint8_t)(bp[p] - '0') <= 9u &&
                    (p + 1u >= body_bytes || (wf_ident_char_lut[bp[p + 1u]] == 0u && bp[p + 1u] != '.' && bp[p + 1u] != '$')))
                {
                    const uint32_t val2 = (uint32_t)(c - '0') * 10u + (uint32_t)(bp[p] - '0');
                    p += 1u;
                    tk[tw] = WF_TOK_INT;
                    tl[tw] = 2u;
                    tfl[tw] = fl;
                    td[tw] = val2;
                    tw += 1u;
                    continue;
                }
                while (p < body_bytes)
                {
                    const uint8_t ch = bp[p];
                    if (wf_ident_char_lut[ch] != 0u || ch == '.' || ch == '$')
                    {
                        p += 1u;
                    }
                    else if ((ch == '+' || ch == '-') && p > s &&
                        (bp[p - 1u] == 'e' || bp[p - 1u] == 'E' || bp[p - 1u] == 'p' || bp[p - 1u] == 'P'))
                    {
                        p += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
                const WfPpTok nt = wf_pp_parse_num_tok_cold(eng, bp + s, p - s, cur_off, fl);
                tk[tw] = nt.kind;
                tl[tw] = nt.len;
                tfl[tw] = fl;
                td[tw] = nt.data;
                tw += 1u;
                continue;
            }

            if (c == '.' && p + 1u < body_bytes && (uint8_t)(bp[p + 1u] - '0') <= 9u)
            {
                if (BUSTER_UNLIKELY(tw >= tok_cap))
                {
                    wf_fail_cold(eng, "macro token pool exhausted");
                    aborted = true;
                    break;
                }
                const uint32_t s = p;
                p += 1u;
                while (p < body_bytes)
                {
                    const uint8_t ch = bp[p];
                    if (wf_ident_char_lut[ch] != 0u || ch == '.' || ch == '$')
                    {
                        p += 1u;
                    }
                    else if ((ch == '+' || ch == '-') && p > s &&
                        (bp[p - 1u] == 'e' || bp[p - 1u] == 'E' || bp[p - 1u] == 'p' || bp[p - 1u] == 'P'))
                    {
                        p += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
                const WfPpTok nt = wf_pp_parse_num_tok_cold(eng, bp + s, p - s, cur_off, fl);
                tk[tw] = nt.kind;
                tl[tw] = nt.len;
                tfl[tw] = fl;
                td[tw] = nt.data;
                tw += 1u;
                continue;
            }

            if (BUSTER_UNLIKELY(c == '"' || c == '\''))
            {
                if (BUSTER_UNLIKELY(tw >= tok_cap))
                {
                    wf_fail_cold(eng, "macro token pool exhausted");
                    aborted = true;
                    break;
                }
                if (c == '"')
                {
                    const uint32_t q = (uint32_t)wf_scan_string(bp, (uint64_t)p, (uint64_t)body_bytes);
                    const uint32_t slen = q - p;
                    const uint32_t soff = wf_src_arena_copy_literal_cold(eng, bp + p, slen, 0u);
                    tk[tw] = WF_TOK_STR;
                    tl[tw] = (uint8_t)(slen < 255u ? slen : 255u);
                    tfl[tw] = fl;
                    td[tw] = soff;
                    tw += 1u;
                    p = q;
                    continue;
                }
                uint32_t cval = 0u;
                const uint64_t endq = wf_scan_char(eng, bp, p, body_bytes, &cval);
                const WfCharConst cc = { .end = endq, .value = cval, .ty = 0u };
                uint8_t ck = WF_TOK_INT;
                const uint32_t clen = (uint32_t)(endq - p);
                const uint32_t cd = wf_pp_macro_char_tok_cold(eng, cc, &ck, bp + p, clen, cur_off);
                tk[tw] = ck;
                tl[tw] = (uint8_t)(clen < 255u ? clen : 255u);
                tfl[tw] = fl;
                td[tw] = cd;
                tw += 1u;
                p = (uint32_t)endq;
                continue;
            }

            const uint8_t c1 = (p + 1u < body_bytes) ? bp[p + 1u] : 0u;
            // A second byte in BUSTER_WF_PP_SLOW_SECOND (a digraph's among them, #5303), or a doubled byte, takes the
            // multi-character path below.
            if (BUSTER_LIKELY(!(c1 < 64u && ((BUSTER_WF_PP_SLOW_SECOND >> c1) & 1u) != 0u) && c1 != c))
            {
                const uint8_t k = wf_pp_single_tok[c];
                if (k != 0u)
                {
                    if (BUSTER_UNLIKELY(tw >= tok_cap))
                    {
                        wf_fail_cold(eng, "macro token pool exhausted");
                        aborted = true;
                        break;
                    }
                    tk[tw] = k;
                    tl[tw] = 1u;
                    tfl[tw] = fl;
                    td[tw] = cur_off;
                    tw += 1u;
                }
                else
                {
                    if (wf_pp_body_stray_cold(eng, bp, p, body_bytes, &tw, tok_cap, fl))
                    {
                        aborted = true;
                        break;
                    }
                }
                p += 1u;
                continue;
            }

            const uint8_t c2 = (p + 2u < body_bytes) ? bp[p + 2u] : 0u;
            if (c == '.' && c1 == '.' && c2 == '.')
            {
                if (BUSTER_UNLIKELY(tw + 3u > tok_cap))
                {
                    wf_fail_cold(eng, "macro token pool exhausted");
                    aborted = true;
                    break;
                }
                for (uint32_t di = 0u; di < 3u; di += 1u)
                {
                    tk[tw] = WF_TOK_DOT;
                    tl[tw] = 1u;
                    tfl[tw] = di == 0u ? fl : 0u;
                    td[tw] = cur_off + di;
                    tw += 1u;
                }
                p += 3u;
                continue;
            }

            uint8_t k = wf_pp_single_tok[c];
            uint32_t step = 1u;
            const uint8_t dk = wf_pp_digraph_kind(c, c1);
            if (dk != 0u)
            {
                const bool paste = dk == WF_TOK_PP_STR && c2 == '%' && p + 3u < body_bytes && bp[p + 3u] == ':';
                k = paste ? WF_TOK_PP_PASTE : dk;
                step = paste ? 4u : 2u;
            }
            else if (c < 128u)
            {
                if (c1 == '=')
                {
                    const uint8_t ek = wf_pp_eq_tok[c];
                    if (ek != 0u)
                    {
                        k = ek;
                        step = 2u;
                    }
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
                if (BUSTER_UNLIKELY(tw >= tok_cap))
                {
                    wf_fail_cold(eng, "macro token pool exhausted");
                    aborted = true;
                    break;
                }
                if (k == WF_TOK_PP_PASTE)
                {
                    m.flags |= BUSTER_WF_MAC_HAS_PASTE;
                    if (tw > tstart && tk[tw - 1u] == WF_TOK_PP_PARAM && (tfl[tw - 1u] & BUSTER_WF_PP_PARAM_STR) == 0u)
                    {
                        tfl[tw - 1u] |= BUSTER_WF_PP_PARAM_RAW;
                    }
                }
                tk[tw] = k;
                tl[tw] = (uint8_t)step;
                tfl[tw] = fl;
                td[tw] = cur_off;
                tw += 1u;
            }
            else
            {
                if (wf_pp_body_stray_cold(eng, bp, p, body_bytes, &tw, tok_cap, fl))
                {
                    aborted = true;
                    break;
                }
            }
            p += step;
        }

        if (!aborted && is_func)
        {
            for (uint32_t i = tstart; i < tw; i += 1u)
            {
                if (tk[i] == WF_TOK_PP_STR)
                {
                    wf_fail_cold(eng, "function-like macro '#' is not followed by a macro parameter");
                    aborted = true;
                    break;
                }
            }
        }

        if (!aborted)
        {
            const uint32_t ntok = tw - tstart;
            bool specialized = false;
            if (!is_func && ntok == 0u)
            {
                m.mac_kind = WF_MAC_EMPTY;
                m.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
                specialized = true;
            }
            else if (!is_func && ntok == 1u)
            {
                const uint8_t sk = tk[tstart];
                if (sk != WF_TOK_PP_PASTE && sk != WF_TOK_PP_STR &&
                    sk != WF_TOK_OTHER && sk != WF_TOK_PP_EMPTY &&
                    sk != WF_TOK_PP_PLACEMARKER && sk != WF_TOK_PP_NUMBER)
                {
                    const uint32_t sd = td[tstart];
                    const bool is_id_or_kw = (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST));
                    if (!is_id_or_kw || sd != id)
                    {
                        m.mac_kind = WF_MAC_SINGLE;
                        m.single_kind = sk;
                        m.single_data = sd;
                        m.single_len = tl[tstart];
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
                        specialized = true;
                    }
                }
            }

            if (!specialized)
            {
                if (body_has_line)
                {
                    m.flags |= BUSTER_WF_MAC_HAS_LINE;
                    eng->pp_has_line_macros = true;
                    wf_pp_evict_ident_caches_cold(eng, m.ident_id);
                }

                eng->pp_tok_used = tw;
                m.mac_kind = is_func ? WF_MAC_FUNC : WF_MAC_OBJECT;
                m.tok_start = tstart;
                m.tok_count = ntok;

                // An INT token's value is an int ('\377' is -1, #5451).
                if (!is_func && ntok == 2u && tk[tstart] == WF_TOK_MINUS && tk[tstart + 1u] == WF_TOK_INT)
                {
                    m.flags |= BUSTER_WF_MAC_HAS_INT;
                    m.const_int_val = -(int64_t)(int32_t)td[tstart + 1u];
                }
                else if (!is_func && ntok == 3u && tk[tstart] == WF_TOK_LPAREN &&
                         tk[tstart + 1u] == WF_TOK_INT && tk[tstart + 2u] == WF_TOK_RPAREN)
                {
                    m.flags |= BUSTER_WF_MAC_HAS_INT;
                    m.const_int_val = (int64_t)(int32_t)td[tstart + 1u];
                }
            }

            *slot = m;
            wf_pp_sync_mac_fast_cache(eng, mid, slot);
            if (eng->batch_ident_persist && eng->hdr_pool != NULL && def_hash != 0u)
            {
                wf_pp_batch_pmac_store_cold(eng, slot, def_hash);
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_materialize_macro_cold(WfEngine* eng, uint32_t mid)
{
    wf_note_mac_cache_mut(eng, mid, 0u);
    const uint32_t saved_src_used = eng->src_arena_used;
    const bool saved_has_line = eng->pp_has_line_macros;
    wf_pp_parse_macro_body_cold(eng, mid, false);
    if (BUSTER_UNLIKELY(mid <= eng->pre_hwm_macro))
    {
        wf_pre_note_mat_macro_cold(eng, saved_src_used, saved_has_line);
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_define_full_cold(WfEngine* eng, uint64_t name_start, uint32_t name_len, uint64_t after_name, uint64_t line_end)
{
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    if (name_len != 0u)
    {
        const uint8_t* const src = eng->src;
        const uint8_t* const np = src + name_start;
        const uint32_t prev_id_cnt = eng->ident_count;
        uint32_t hash = 0u;
        WfT1Entry* t1e = NULL;
        bool t1_tagged = false;
        const uint32_t id = wf_define_intern_fast(eng, np, name_len, false, &hash, &t1e, &t1_tagged);
        BUSTER_UNUSED(t1_tagged);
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
                if (BUSTER_UNLIKELY(eng->batch_mode || eng->hdr_cache_enabled))
                {
                    const uint32_t mid = eng->macro_of_ident[id];
                    const uint64_t dh = UINT64_C(0x1111111111111111);
                    if (mid != 0u)
                    {
                        eng->macro_def_hash[mid] = dh;
                    }
                    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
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
                        if (BUSTER_UNLIKELY(cand != 0u))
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
                    if (e > p && src[e - 1u] == '\n')
                    {
                        e -= 1u;
                    }
                    if (e > p && src[e - 1u] == '\r')
                    {
                        e -= 1u;
                    }
                    while (p < e && (src[p] == ' ' || src[p] == '\t'))
                    {
                        p += 1u;
                    }
                    // #5490 M3a: dead wf_pp_tail_is_ws_or_comment check removed (0/44,904 hits across all 7 corpora;
                    // any comment-only >64B body stays WF_MAC_LAZY and parses to WF_MAC_EMPTY lazily on expansion).
                    if (p == e)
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
                            while (p < e && (src[p] == ' ' || src[p] == '\t'))
                            {
                                p += 1u;
                            }
                        }
                        bool neg = false;
                        if (p < e && src[p] == '-')
                        {
                            neg = true;
                            p += 1u;
                            while (p < e && (src[p] == ' ' || src[p] == '\t'))
                            {
                                p += 1u;
                            }
                        }
                        if (p < e && (uint8_t)(src[p] - '0') <= 9u)
                        {
                            const uint64_t ds = p;
                            while (p < e && wf_ident_char_lut[src[p]] != 0u)
                            {
                                p += 1u;
                            }
                            const uint32_t orig_dlen = (uint32_t)(p - ds);
                            uint32_t dlen = orig_dlen;
                            bool has_u = false;
                            while (dlen > 1u)
                            {
                                const uint8_t lc = src[ds + dlen - 1u];
                                if (lc == 'L' || lc == 'l')
                                {
                                    dlen -= 1u;
                                    continue;
                                }
                                if (lc == 'U' || lc == 'u')
                                {
                                    has_u = true;
                                    break;
                                }
                                break;
                            }
                            if (!has_u && dlen >= 1u && dlen <= 10u)
                            {
                                uint64_t q2 = p;
                                bool ok = true;
                                if (par)
                                {
                                    while (q2 < e && (src[q2] == ' ' || src[q2] == '\t'))
                                    {
                                        q2 += 1u;
                                    }
                                    if (q2 >= e || src[q2] != ')')
                                    {
                                        ok = false;
                                    }
                                    else
                                    {
                                        q2 += 1u;
                                    }
                                }
                                if (ok && wf_pp_tail_is_ws_or_comment(src, q2, e))
                                {
                                    uint64_t val = 0u;
                                    uint32_t u32 = 0u;
                                    if (dlen == 1u)
                                    {
                                        val = (uint64_t)(src[ds] - '0');
                                    }
                                    else if (dlen == 2u && src[ds] != '0' && (uint8_t)(src[ds + 1u] - '0') <= 9u)
                                    {
                                        val = (uint64_t)(src[ds] - '0') * 10u + (uint64_t)(src[ds + 1u] - '0');
                                    }
                                    else if (dlen >= 3u && wf_parse_int_3p_fast(src + ds, dlen, &u32))
                                    {
                                        val = (uint64_t)u32;
                                    }
                                    else if (dlen >= 9u && dlen <= 10u && src[ds] != '0')
                                    {
                                        for (uint32_t k = 0u; k < dlen; k += 1u)
                                        {
                                            const uint32_t d = (uint32_t)(src[ds + k] - '0');
                                            if (d > 9u)
                                            {
                                                ok = false;
                                                break;
                                            }
                                            val = val * 10u + (uint64_t)d;
                                        }
                                    }
                                    else
                                    {
                                        ok = false;
                                    }
                                    if (ok && val <= UINT64_C(0x7fffffff))
                                    {
                                        m.flags |= BUSTER_WF_MAC_HAS_INT;
                                        m.const_int_val = neg ? -(int64_t)val : (int64_t)val;
                                        if (!par && !neg && orig_dlen == dlen && (dlen == 1u || src[ds] != '0'))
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
                if (BUSTER_UNLIKELY(eng->batch_mode || eng->hdr_cache_enabled))
                {
                    const uint64_t dh = wf_hash_bytes64(src + after_name, (uint32_t)raw_len);
                    if (mid != 0u)
                    {
                        eng->macro_def_hash[mid] = dh;
                    }
                    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                    {
                        wf_hdr_rec_mac_eff_cold(eng, id, np, name_len, 3u, (uint32_t)after_name, (uint32_t)raw_len, dh);
                    }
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
    if (BUSTER_LIKELY(len <= 64u))
    {
        const __mmask64 km = len == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << len) - 1u));
        result = wf_t1l_hash_zmm(_mm512_maskz_loadu_epi8(km, (const uint8_t*)s));
    }
    else
    {
        if (BUSTER_LIKELY(len <= 128u))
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
// "/usr/lib/clang/VERSION/include", without glibc's formatter: every unit with an #include asks for it.
static void wf_pp_clang_include_dir(char* out, uint32_t capacity, uint32_t version)
{
    char digits[10];
    const uint32_t digit_count = wf_str_u32(digits, version);
    uint32_t used = wf_str_put(out, capacity, 0u, "/usr/lib/clang/", 15u);
    used = wf_str_put(out, capacity, used, digits, digit_count);
    (void)wf_str_put(out, capacity, used, "/include", 8u);
}

static void wf_pp_init_sys_dirs_cold(WfEngine* eng)
{
    if (!eng->pp_sys_dirs_inited)
    {
        eng->pp_sys_dirs_inited = true;
        // The `-idirafter` directories come after the system ones: set them aside while those are appended.
        const char* after_dirs[BUSTER_WF_MAX_INC_DIRS];
        const uint32_t after_count = eng->inc_after_count <= eng->inc_dir_count ? eng->inc_after_count : eng->inc_dir_count;
        const uint32_t user_end = eng->inc_dir_count - after_count;
        for (uint32_t i = 0u; i < after_count; i += 1u)
        {
            after_dirs[i] = eng->inc_dirs[user_end + i];
        }
        eng->inc_dir_count = user_end;
        eng->inc_sys_start = eng->inc_isystem_count <= user_end ? user_end - eng->inc_isystem_count : 0u;

        if (!eng->pp_nostdinc)
        {
            uint32_t sbuf_i = 0u;
            bool found_clang_inc = false;
#ifdef __clang_major__
            wf_pp_clang_include_dir(eng->sys_inc_buf[sbuf_i], (uint32_t)sizeof(eng->sys_inc_buf[0]), (uint32_t)__clang_major__);
            if (access(eng->sys_inc_buf[sbuf_i], R_OK | X_OK) == 0)
            {
                if (eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                {
                    eng->inc_dirs[eng->inc_dir_count++] = eng->sys_inc_buf[sbuf_i++];
                }
                found_clang_inc = true;
            }
#endif
            if (!found_clang_inc)
            {
                // Probe Clang builtin include dir (highest installed version first) for stddef/stdarg/stdint/limits/float/stdbool.
                for (int ver = 25; ver >= 14; ver -= 1)
                {
                    wf_pp_clang_include_dir(eng->sys_inc_buf[sbuf_i], (uint32_t)sizeof(eng->sys_inc_buf[0]), (uint32_t)ver);
                    if (access(eng->sys_inc_buf[sbuf_i], R_OK | X_OK) == 0)
                    {
                        if (eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                        {
                            eng->inc_dirs[eng->inc_dir_count++] = eng->sys_inc_buf[sbuf_i++];
                        }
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
        for (uint32_t i = 0u; i < after_count; i += 1u)
        {
            if (eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
            {
                eng->inc_dirs[eng->inc_dir_count++] = after_dirs[i];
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
            if (nread < 0)
            {
                break;
            }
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
                if (de->d_reclen == 0u)
                {
                    break;
                }
                bpos += (long)de->d_reclen;
            }
        }
        if (reached_eof)
        {
            if (entries == 0u)
            {
                eng->inc_dir_empty[d] = true;
            }
            else
            {
                eng->inc_dir_has_bloom[d] = true;
            }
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

static inline void wf_pp_join_slash_path(const char* cp, uint32_t slash, const char* name, uint32_t nlen, char* out, uint32_t cap)
{
    if (slash + nlen + 1u <= cap)
    {
        if (slash > 0u)
        {
            memcpy(out, cp, slash);
        }
        memcpy(out + slash, name, nlen + 1u);
    }
    else if (slash > 0u)
    {
        snprintf(out, cap, "%.*s%s", (int)slash, cp, name);
    }
    else
    {
        snprintf(out, cap, "%s", name);
    }
}

static inline uint64_t wf_pp_cur_dir_hash(const char* dir, uint32_t len)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        h = (h ^ (uint8_t)dir[i]) * UINT64_C(0x100000001b3);
    }
    return h != 0u ? h : UINT64_C(1);
}

static inline int32_t wf_pp_cur_dir_find_slot(WfEngine* eng, const char* dir, uint32_t len, uint64_t h)
{
    int32_t slot_out = -1;
    if (len > 0u && len < BUSTER_WF_CUR_DIR_PATH_MAX)
    {
        WfCurDirBloom* const bs = eng->cur_dir_blooms;
        const char* const paths = eng->cur_dir_paths;
        const uint32_t mask = BUSTER_WF_CUR_DIR_SLOTS - 1u;
        uint32_t sl = (uint32_t)(h ^ (h >> 32)) & mask;
        for (uint32_t pr = 0u; pr < 16u; pr += 1u)
        {
            const WfCurDirBloom* const b = &bs[sl];
            if (b->state == 0u ||
                (b->path_hash == h && (uint32_t)b->path_len == len &&
                 memcmp(paths + (size_t)sl * BUSTER_WF_CUR_DIR_PATH_MAX, dir, len) == 0))
            {
                slot_out = (int32_t)sl;
                break;
            }
            sl = (sl + 1u) & mask;
        }
    }
    return slot_out;
}

BUSTER_WF_COLD
static void wf_pp_cur_dir_init_slot_cold(WfEngine* eng, int32_t slot, const char* dir, uint32_t len, uint64_t h)
{
    if (slot >= 0 && len > 0u && len < BUSTER_WF_CUR_DIR_PATH_MAX)
    {
        WfCurDirBloom* const b = &eng->cur_dir_blooms[slot];
        if (b->state == 0u)
        {
            char* const dst = eng->cur_dir_paths + (size_t)(uint32_t)slot * BUSTER_WF_CUR_DIR_PATH_MAX;
            b->path_hash = h;
            b->dev = 0u;
            b->ino = 0u;
            b->canon_id = 0u;
            b->dfd = -2;
            b->path_len = (uint16_t)len;
            b->state = 4u;
            b->misses = 0u;
            b->opens = 0u;
            memcpy(dst, dir, len);
            dst[len] = '\0';
        }
    }
}

// Kernel-verified canonical directory identity via fstat(dfd) (dev, ino): lazily activated when an interior `/..`
// directory path appears, so clean trees pay zero extra fstat(dfd) syscalls while never textually collapsing symlinks (#5247).
BUSTER_WF_COLD
static void wf_pp_cur_dir_assign_canon_cold(WfEngine* eng, WfCurDirBloom* b, int dfd)
{
    if (eng->cur_dir_has_dotdot && b != NULL && b->canon_id == 0u && dfd >= 0)
    {
        struct stat st;
        if (fstat(dfd, &st) == 0)
        {
            const uint64_t dev = (uint64_t)st.st_dev;
            const uint64_t ino = (uint64_t)st.st_ino;
            uint32_t cid = 0u;
            const WfCurDirBloom* const bs = eng->cur_dir_blooms;
            for (uint32_t i = 0u; i < BUSTER_WF_CUR_DIR_SLOTS; i += 1u)
            {
                if (bs[i].state != 0u && bs[i].canon_id != 0u && bs[i].dev == dev && bs[i].ino == ino)
                {
                    cid = bs[i].canon_id;
                    break;
                }
            }
            if (cid == 0u)
            {
                eng->cur_dir_canon_next += 1u;
                cid = eng->cur_dir_canon_next;
            }
            b->dev = dev;
            b->ino = ino;
            b->canon_id = cid;
        }
    }
}

BUSTER_WF_COLD
static void wf_pp_cur_dir_enable_canon_cold(WfEngine* eng)
{
    if (!eng->cur_dir_has_dotdot)
    {
        eng->cur_dir_has_dotdot = true;
        for (uint32_t i = 0u; i < BUSTER_WF_CUR_DIR_SLOTS; i += 1u)
        {
            WfCurDirBloom* const b = &eng->cur_dir_blooms[i];
            if (b->state != 0u && b->canon_id == 0u && b->dfd >= 0)
            {
                wf_pp_cur_dir_assign_canon_cold(eng, b, b->dfd);
            }
        }
    }
}

BUSTER_WF_COLD
static int wf_pp_cur_dir_borrow_fd_cold(const WfEngine* eng, const char* dir, uint32_t len, int32_t* out_inc_idx)
{
    int dfd = -1;
    int32_t inc_idx = -1;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        if (eng->src_dir_fd[i] > 0 && (uint32_t)eng->src_dir_len[i] == len &&
            memcmp(eng->src_dir_path[i], dir, len) == 0)
        {
            dfd = eng->src_dir_fd[i];
            break;
        }
    }
    if (dfd < 0 && eng->pp_sys_dirs_inited)
    {
        for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
        {
            if (eng->inc_dir_fds[d] >= 0 && eng->inc_dirs[d] != NULL &&
                strncmp(eng->inc_dirs[d], dir, len) == 0 && eng->inc_dirs[d][len] == '\0')
            {
                dfd = eng->inc_dir_fds[d];
                inc_idx = (int32_t)d;
                break;
            }
        }
    }
    if (out_inc_idx != NULL)
    {
        *out_inc_idx = inc_idx;
    }
    return dfd;
}

static inline bool wf_path_has_interior_dotdot(const char* s)
{
    while (s[0] == '.' && s[1] == '.' && s[2] == '/')
    {
        s += 3;
    }
    return strstr(s, "/..") != NULL;
}

BUSTER_WF_COLD
static int wf_pp_cur_dir_get_fd_cold(WfEngine* eng, int32_t slot, const char* dir, uint32_t len, uint64_t h, bool force_open)
{
    int dfd = -1;
    if (slot >= 0 && eng->cur_dir_blooms[slot].state != 0u && eng->cur_dir_blooms[slot].dfd >= 0)
    {
        dfd = eng->cur_dir_blooms[slot].dfd;
    }
    else
    {
        const int borrowed = wf_pp_cur_dir_borrow_fd_cold(eng, dir, len, NULL);
        if (borrowed >= 0)
        {
            dfd = borrowed;
            if (slot >= 0)
            {
                wf_pp_cur_dir_init_slot_cold(eng, slot, dir, len, h);
            }
        }
        else if (slot >= 0 && len > 0u && len < BUSTER_WF_CUR_DIR_PATH_MAX)
        {
            wf_pp_cur_dir_init_slot_cold(eng, slot, dir, len, h);
            WfCurDirBloom* const b = &eng->cur_dir_blooms[slot];
            if (b->opens < 255u)
            {
                b->opens += 1u;
            }
            if (b->dfd == -2)
            {
                const char* const dst = eng->cur_dir_paths + (size_t)(uint32_t)slot * BUSTER_WF_CUR_DIR_PATH_MAX;
                const bool has_interior_dotdot = wf_path_has_interior_dotdot(dst);
                if (has_interior_dotdot)
                {
                    wf_pp_cur_dir_enable_canon_cold(eng);
                }
                if (force_open || b->opens >= 3u || has_interior_dotdot)
                {
                    b->dfd = open(dst, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                    if (b->dfd >= 0 && eng->cur_dir_has_dotdot)
                    {
                        wf_pp_cur_dir_assign_canon_cold(eng, b, b->dfd);
                    }
                }
            }
            if (b->dfd >= 0)
            {
                dfd = b->dfd;
            }
        }
    }
    return dfd;
}

BUSTER_WF_COLD
static void wf_pp_cur_dir_scan_bloom_cold(WfCurDirBloom* b, int dfd)
{
    memset(b->bloom, 0, sizeof(b->bloom));
    uint8_t dbuf[32768];
    uint32_t entries = 0u;
    bool reached_eof = false;
    for (uint32_t pass = 0u; pass < 8u; pass += 1u)
    {
        const long nread = syscall(SYS_getdents64, dfd, dbuf, (size_t)sizeof(dbuf));
        if (nread < 0)
        {
            break;
        }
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
                wf_pp_dir_bloom_add(b->bloom, dn, (uint32_t)strlen(dn));
                entries += 1u;
            }
            if (de->d_reclen == 0u)
            {
                break;
            }
            bpos += (long)de->d_reclen;
        }
    }
    if (reached_eof)
    {
        b->state = entries == 0u ? 2u : 1u;
    }
    else
    {
        b->state = 3u;
    }
}

BUSTER_WF_COLD
static void wf_pp_cur_dir_note_miss_cold(WfEngine* eng, int32_t slot, const char* dir, uint32_t len, uint64_t h)
{
    if (slot >= 0 && len > 0u && len < BUSTER_WF_CUR_DIR_PATH_MAX)
    {
        wf_pp_cur_dir_init_slot_cold(eng, slot, dir, len, h);
        WfCurDirBloom* const b = &eng->cur_dir_blooms[slot];
        if (b->state == 4u)
        {
            if (b->misses < 255u)
            {
                b->misses += 1u;
            }
            const uint8_t thresh = (eng->is_unity || eng->batch_mode) ? 2u : 4u;
            if (b->misses >= thresh)
            {
                int32_t inc_idx = -1;
                const int borrowed = wf_pp_cur_dir_borrow_fd_cold(eng, dir, len, &inc_idx);
                if (inc_idx >= 0)
                {
                    const uint32_t d = (uint32_t)inc_idx;
                    wf_pp_cur_dir_assign_canon_cold(eng, b, borrowed);
                    wf_pp_build_dir_bloom_cold(eng, d);
                    if (eng->inc_dir_empty[d])
                    {
                        b->state = 2u;
                    }
                    else if (eng->inc_dir_has_bloom[d])
                    {
                        memcpy(b->bloom, eng->inc_dir_bloom[d], sizeof(b->bloom));
                        b->state = 1u;
                    }
                    else
                    {
                        b->state = 3u;
                    }
                }
                else if (borrowed >= 0)
                {
                    wf_pp_cur_dir_assign_canon_cold(eng, b, borrowed);
                    wf_pp_cur_dir_scan_bloom_cold(b, borrowed);
                }
                else
                {
                    const int dfd = wf_pp_cur_dir_get_fd_cold(eng, slot, dir, len, h, true);
                    if (dfd < 0)
                    {
                        b->state = 3u;
                    }
                    else
                    {
                        wf_pp_cur_dir_scan_bloom_cold(b, dfd);
                    }
                }
            }
        }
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
            (void)wf_str_put(out_path, out_cap, 0u, name, (uint32_t)strlen(name));
            if (out_dir_idx != NULL)
            {
                *out_dir_idx = UINT32_MAX;
            }
            result = true;
        }
        else
        {
            result = false;
        }
    }
    else
    {
        uint32_t comp_len = 0u;
        while (name[comp_len] != '\0' && name[comp_len] != '/')
        {
            comp_len += 1u;
        }
        const WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
        if (!is_angled && !is_next && cur->file_path_len > 0u)
        {
            // Search relative to current file's directory before initializing system include dirs!
            const char* const cp = (const char*)(eng->src_arena + cur->file_path_off);
            uint32_t slash = cur->file_path_len;
            while (slash > 0u && cp[slash - 1u] != '/')
            {
                slash -= 1u;
            }
            const char* const dir_ptr = slash > 0u ? cp : ".";
            const uint32_t dir_len = slash > 0u ? (slash > 1u ? slash - 1u : 1u) : 1u;
            const uint64_t dh = wf_pp_cur_dir_hash(dir_ptr, dir_len);
            const int32_t cd_slot = wf_pp_cur_dir_find_slot(eng, dir_ptr, dir_len, dh);
            bool skip_cur = false;
            if (name[0] != '.' && cd_slot >= 0)
            {
                const WfCurDirBloom* const b = &eng->cur_dir_blooms[cd_slot];
                if (b->state == 2u || (b->state == 1u && !wf_pp_dir_bloom_has(b->bloom, name, comp_len)))
                {
                    skip_cur = true;
                }
            }
            if (!skip_cur)
            {
                const int dfd = slash == 0u ? AT_FDCWD : wf_pp_cur_dir_get_fd_cold(eng, cd_slot, dir_ptr, dir_len, dh, false);
                (void)wf_str_put(out_path, out_cap, wf_str_put(out_path, out_cap, 0u, cp, slash), name, (uint32_t)strlen(name));
                const int acc = (dfd >= 0 || dfd == AT_FDCWD) ? faccessat(dfd, name, R_OK, 0) : access(out_path, R_OK);
                if (acc == 0)
                {
                    if (out_dir_idx != NULL)
                    {
                        *out_dir_idx = UINT32_MAX;
                    }
                    result = true;
                    done = true;
                }
                else if (name[0] != '.' && cd_slot >= 0)
                {
                    const uint8_t st = eng->cur_dir_blooms[cd_slot].state;
                    if (st == 0u || st == 4u)
                    {
                        wf_pp_cur_dir_note_miss_cold(eng, cd_slot, dir_ptr, dir_len, dh);
                    }
                }
            }
        }
        if (!done)
        {
            wf_pp_init_sys_dirs_cold(eng);
            // `#include <...>` skips the `-iquote` directories (#5301).
            const uint32_t next_d = is_next ? (cur->dir_idx == UINT32_MAX ? 0u : cur->dir_idx + 1u) : 0u;
            const uint32_t start_d = is_angled && next_d < eng->inc_quote_count ? eng->inc_quote_count : next_d;
            for (uint32_t d = start_d; d < eng->inc_dir_count; d += 1u)
            {
                if (eng->inc_dir_empty[d])
                {
                    continue;
                }
                if (eng->inc_dir_has_bloom[d] && !wf_pp_dir_bloom_has(eng->inc_dir_bloom[d], name, comp_len))
                {
                    continue;
                }
                const int dfd = eng->inc_dir_fds[d] == -2 ? wf_pp_ensure_dir_fd_cold(eng, d) : eng->inc_dir_fds[d];
                if (dfd >= 0)
                {
                    if (faccessat(dfd, name, R_OK, 0) == 0)
                    {
                        wf_pp_join_dir_path(eng->inc_dirs[d], name, out_path, out_cap);
                        if (out_dir_idx != NULL)
                        {
                            *out_dir_idx = d;
                        }
                        result = true;
                        done = true;
                        break;
                    }
                    if (!eng->inc_dir_has_bloom[d])
                    {
                        eng->inc_dir_misses[d] += 1u;
                        const uint32_t thresh = eng->is_unity ? 1u : (eng->batch_mode ? 2u : ((eng->src_len < 65536u && d < eng->inc_sys_start) ? 8u : 4u));
                        if (eng->inc_dir_misses[d] == thresh && d + 1u < eng->inc_dir_count)
                        {
                            wf_pp_build_dir_bloom_cold(eng, d);
                        }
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
static int wf_pp_open_in_inc_dirs_cold(WfEngine* eng, const char* name, uint32_t comp_len, uint32_t start_d,
                                       char* out_path, uint32_t out_cap, uint32_t* out_dir_idx)
{
    int result = -1;
    wf_pp_init_sys_dirs_cold(eng);
    for (uint32_t d = start_d; d < eng->inc_dir_count; d += 1u)
    {
        if (eng->inc_dir_empty[d])
        {
            continue;
        }
        if (eng->inc_dir_has_bloom[d] && !wf_pp_dir_bloom_has(eng->inc_dir_bloom[d], name, comp_len))
        {
            continue;
        }
        const int dfd = eng->inc_dir_fds[d] == -2 ? wf_pp_ensure_dir_fd_cold(eng, d) : eng->inc_dir_fds[d];
        if (dfd >= 0)
        {
            const int fd = openat(dfd, name, O_RDONLY);
            if (fd >= 0)
            {
                wf_pp_join_dir_path(eng->inc_dirs[d], name, out_path, out_cap);
                if (out_dir_idx != NULL)
                {
                    *out_dir_idx = d;
                }
                result = fd;
                break;
            }
            if (!eng->inc_dir_has_bloom[d])
            {
                eng->inc_dir_misses[d] += 1u;
                const uint32_t thresh = eng->is_unity ? 1u : (eng->batch_mode ? 2u : ((eng->src_len < 65536u && d < eng->inc_sys_start) ? 8u : 4u));
                if (eng->inc_dir_misses[d] == thresh && d + 1u < eng->inc_dir_count)
                {
                    wf_pp_build_dir_bloom_cold(eng, d);
                }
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
        if (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n')
        {
            p += 1u;
            continue;
        }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '/')
        {
            p = wf_guard_skip_line(src, p + 2u, end);
            continue;
        }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '*')
        {
            p = wf_guard_skip_bc(src, p + 2u, end);
            continue;
        }
        break;
    }
    return p;
}

// Check only the opening `#ifndef GUARD` + `#define GUARD` prefix (~50 bytes).
BUSTER_WF_COLD
static uint32_t wf_pp_detect_guard_prefix_cold(const uint8_t* src, uint32_t start, uint32_t end, uint32_t* out_off, uint32_t* out_after)
{
    uint32_t result = 0u;
    uint32_t p = wf_guard_skip_ws_cmt(src, start, end);
    if (p < end && src[p] == '#')
    {
        p += 1u;
        while (p < end && (src[p] == ' ' || src[p] == '\t'))
        {
            p += 1u;
        }
        if (p + 6u <= end && memcmp(src + p, "ifndef", 6u) == 0 && (p + 6u == end || !wf_pp_is_ident_cont(src[p + 6u])))
        {
            p += 6u;
            while (p < end && (src[p] == ' ' || src[p] == '\t'))
            {
                p += 1u;
            }
            const uint32_t gs = p;
            while (p < end && wf_pp_is_ident_cont(src[p]))
            {
                p += 1u;
            }
            const uint32_t glen = p - gs;
            if (glen > 0u)
            {
                p = wf_guard_skip_line(src, p, end);
                p = wf_guard_skip_ws_cmt(src, p, end);
                if (p < end && src[p] == '#')
                {
                    p += 1u;
                    while (p < end && (src[p] == ' ' || src[p] == '\t'))
                    {
                        p += 1u;
                    }
                    if (p + 6u <= end && memcmp(src + p, "define", 6u) == 0 && (p + 6u == end || !wf_pp_is_ident_cont(src[p + 6u])))
                    {
                        p += 6u;
                        while (p < end && (src[p] == ' ' || src[p] == '\t'))
                        {
                            p += 1u;
                        }
                        if (p + glen <= end && memcmp(src + p, src + gs, glen) == 0 && (p + glen == end || !wf_pp_is_ident_cont(src[p + glen])))
                        {
                            *out_off = gs;
                            *out_after = wf_guard_skip_line(src, p + glen, end);
                            result = glen;
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Detect classic MI include guard (`#ifndef GUARD` + `#define GUARD` ... matching `#endif` at EOF).
BUSTER_WF_WARM_FE
static uint32_t wf_pp_detect_guard_cold(const WfEngine* eng, uint32_t start, uint32_t end, uint32_t* out_off)
{
    uint32_t result = 0u;
    bool done = false;
    const uint8_t* const src = eng->src;
    uint32_t gs = 0u;
    uint32_t p = 0u;
    const uint32_t glen = wf_pp_detect_guard_prefix_cold(src, start, end, &gs, &p);
    if (glen > 0u)
    {
        if (true)
        {
            if (true)
            {
                if (true)
                {
                    if (true)
                    {
                        if (true)
                        {
                            // Verify the opening `#ifndef` stays at depth >= 1 all the way to the final `#endif` (no trailing tokens after it!).
                            uint32_t depth = 1u;
                            WfSkipLine skip_line = BUSTER_WF_SKIP_LINE_AT(p);
                            bool in_bc = false;

                            const __m512i v_nl = _mm512_set1_epi8('\n');
                            const __m512i v_bs = _mm512_set1_epi8('\\');

                            // Keep in_bc on the fast path (zero slow-path exits across multiline /*...*/ comments!).
                            while (!done && p + 65u <= end && depth > 0u)
                            {
                                const __m512i cur = _mm512_loadu_si512((const void*)(src + p));
                                const __m512i next = _mm512_loadu_si512((const void*)(src + p + 1u));
                                const __m512i flags = wf_skip_events(cur, next);
                                const uint64_t opens = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(1));
                                const uint64_t closes = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(2));
                                const uint64_t pairs = opens | closes;
                                const uint64_t stops = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(4 | 8 | 16 | 32));
                                const uint64_t overlaps = pairs & ((pairs >> 1) | (UINT64_C(1) << 63));
                                const uint64_t active_mask = UINT64_C(0) - (uint64_t)(((uint32_t)in_bc ^ 1u) | (closes != 0u));
                                if (BUSTER_LIKELY((overlaps | (active_mask & stops)) == 0u))
                                {
                                    in_bc = pairs != 0u ? opens > closes : in_bc;
                                    p += 64u;
                                    continue;
                                }

                                const uint64_t line_stops = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(4 | 16));
                                const uint64_t events = opens | stops;
                                uint64_t remaining = UINT64_MAX;
                                bool jumped = false;
                                while (depth > 0u)
                                {
                                    const uint64_t ev = (in_bc ? closes : events) & remaining;
                                    if (ev == 0u)
                                    {
                                        break;
                                    }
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
                                                    if (nb == 63u)
                                                    {
                                                        p += 64u;
                                                        jumped = true;
                                                        break;
                                                    }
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
                                            if (src[qp] == '\\' && qp + 1u < end)
                                            {
                                                qp += 2u;
                                                continue;
                                            }
                                            if (src[qp] == '\'')
                                            {
                                                qp += 1u;
                                                break;
                                            }
                                            if (src[qp] == '\n')
                                            {
                                                break;
                                            }
                                            qp += 1u;
                                        }
                                        p = qp;
                                        jumped = true;
                                        break;
                                    }
                                    remaining = ev & (ev - 1u);
                                    uint32_t q = hpos + 1u;
                                    uint8_t c0 = src[q];
                                    if (BUSTER_UNLIKELY(c0 != 'e' && c0 != 'i'))
                                    {
                                        if (c0 != ' ' && c0 != '\t')
                                        {
                                            if (c0 == ':' && src[hpos] == '%')
                                            {
                                                // A '%:' directive (#5303): the header is read in full, not taken for a
                                                // guarded one.
                                                result = 0u;
                                                done = true;
                                                break;
                                            }
                                            continue;
                                        }
                                        while (q < end && (src[q] == ' ' || src[q] == '\t'))
                                        {
                                            q += 1u;
                                        }
                                        if (q >= end)
                                        {
                                            break;
                                        }
                                        c0 = src[q];
                                        if (c0 != 'e' && c0 != 'i')
                                        {
                                            continue;
                                        }
                                    }
                                    if (!wf_skip_hash_line_start(src, start, hpos, &skip_line))
                                    {
                                        continue;
                                    }
                                    uint16_t d2 = 0u;
                                    if (q + 1u < end)
                                    {
                                        memcpy(&d2, src + q, 2u);
                                    }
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
                                    if (c == '/' && p + 1u < end && src[p + 1u] == '*')
                                    {
                                        p = wf_guard_skip_bc(src, p + 2u, end);
                                        continue;
                                    }
                                    if (c == '/' && p + 1u < end && src[p + 1u] == '/')
                                    {
                                        p = wf_guard_skip_line(src, p + 2u, end);
                                        continue;
                                    }
                                    if (c == '"' || c == '\'')
                                    {
                                        const uint8_t q = c;
                                        p += 1u;
                                        while (p < end)
                                        {
                                            if (src[p] == '\\' && p + 1u < end)
                                            {
                                                p += 2u;
                                                continue;
                                            }
                                            if (src[p] == q)
                                            {
                                                p += 1u;
                                                break;
                                            }
                                            if (src[p] == '\n')
                                            {
                                                break;
                                            }
                                            p += 1u;
                                        }
                                        continue;
                                    }
                                    if (c == '%' && p + 1u < end && src[p + 1u] == ':')
                                    {
                                        result = 0u;
                                        done = true;
                                        break;
                                    }
                                    if (c == '#' && wf_skip_hash_line_start(src, start, p, &skip_line))
                                    {
                                        uint32_t q = p + 1u;
                                        while (q < end && (src[q] == ' ' || src[q] == '\t'))
                                        {
                                            q += 1u;
                                        }
                                        const uint32_t ds = q;
                                        while (q < end && wf_pp_is_ident_cont(src[q]))
                                        {
                                            q += 1u;
                                        }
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
                                            if (depth == 0u)
                                            {
                                                break;
                                            }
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
    while (p < e && (*p == ' ' || *p == '\t'))
    {
        p += 1u;
    }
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
                while (p < e && wf_pp_is_ident_cont(*p))
                {
                    p += 1u;
                }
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
            while (p < le && wf_pp_is_ident_cont(*p))
            {
                p += 1u;
            }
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
                    while (p < src_end_p && *p != '\n')
                    {
                        p += 1u;
                    }
                    if (p < src_end_p)
                    {
                        p += 1u;
                    }
                    const uint8_t* const le = p;
                    const uint8_t* q = wf_cond_skip_hws(ls, le);
                    if (BUSTER_UNLIKELY(q + 1u < le && q[0] == '%' && q[1] == ':'))
                    {
                        // A '%:' directive (#5303): no conditional-dispatch header, the header is read in full.
                        ok = false;
                        break;
                    }
                    if (q < le && *q == '#')
                    {
                        q = wf_cond_skip_hws(q + 1u, le);
                        const uint8_t* const kw = q;
                        while (q < le && wf_pp_is_ident_cont(*q))
                        {
                            q += 1u;
                        }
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
                            if (depth == 0u)
                            {
                                ok = false;
                            }
                            else if (in_cond)
                            {
                                in_cond = false;
                            }
                            else if (in_wrap && depth != 1u)
                            {
                                in_wrap = false;
                            }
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
                                            if (ok)
                                            {
                                                raw[item_count++] = (WfCondRawItem){ .start = span_start, .end = wrap_start, .kind = BUSTER_WF_CH_SPAN };
                                            }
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
                                            if (ok)
                                            {
                                                raw[item_count++] = (WfCondRawItem){ .start = span_start, .end = cond_start, .kind = BUSTER_WF_CH_SPAN };
                                            }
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
                    if (ok)
                    {
                        raw[item_count++] = (WfCondRawItem){ .start = span_start, .end = len, .kind = BUSTER_WF_CH_SPAN };
                    }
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
                        if (raw[i].kind != BUSTER_WF_CH_SPAN)
                        {
                            continue;
                        }
                        const uint8_t* sp = src + raw[i].start;
                        const uint8_t* const se = src + raw[i].end;
                        while (pure_du && sp < se)
                        {
                            const uint8_t* const sls = sp;
                            while (sp < se && *sp != '\n')
                            {
                                sp += 1u;
                            }
                            if (sp < se)
                            {
                                sp += 1u;
                            }
                            const uint8_t* const sle = sp;
                            const uint8_t* sq = wf_cond_skip_hws(sls, sle);
                            if (sq >= sle || *sq == '\n' || *sq == '\r')
                            {
                                continue;
                            }
                            if (*sq != '#')
                            {
                                pure_du = false;
                                break;
                            }
                            sq = wf_cond_skip_hws(sq + 1u, sle);
                            const uint8_t* const kw = sq;
                            while (sq < sle && wf_pp_is_ident_cont(*sq))
                            {
                                sq += 1u;
                            }
                            const uint32_t kwl = (uint32_t)(sq - kw);
                            const bool is_du = (kwl == 6u && memcmp(kw, "define", 6u) == 0) || (kwl == 5u && memcmp(kw, "undef", 5u) == 0);
                            sq = wf_cond_skip_hws(sq, sle);
                            const uint8_t* const nm = sq;
                            if (!is_du || sq >= sle || !wf_pp_is_ident_start(*sq))
                            {
                                pure_du = false;
                                break;
                            }
                            while (sq < sle && wf_pp_is_ident_cont(*sq))
                            {
                                sq += 1u;
                            }
                            const uint32_t nml = (uint32_t)(sq - nm);
                            if (!wf_cond_valid_name(nm, nml))
                            {
                                pure_du = false;
                                break;
                            }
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
                    if (!pure_du)
                    {
                        du_count = 0u;
                    }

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
                        if (raw[i].kind == BUSTER_WF_CH_SPAN)
                        {
                            ch->span_mask[i >> 6] |= UINT64_C(1) << (i & 63u);
                        }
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
                        ch->guards[bi] = (WfCondGuard){
                            .pos_word = (uint16_t)(pid >> 6),
                            .neg_word = (uint16_t)(nid >> 6),
                            .pos_shift = (uint8_t)(pid & 63u),
                            .neg_shift = (uint8_t)(nid & 63u),
                            .item_slot = rg->item_slot,
                            .pad = 0u,
                        };
                    }
                    if (!done)
                    {
                        bool du_ok = du_count > 0u;
                        for (uint32_t di = 0u; du_ok && di < du_count; di += 1u)
                        {
                            const uint32_t did = wf_pp_intern_raw(eng, src + du_offs[di], du_lens[di]);
                            if (did == 0u || did >= BUSTER_WF_MAX_IDENTS)
                            {
                                du_ok = false;
                            }
                            else
                            {
                                ch->du_ids[di] = did;
                            }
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
            if (s->dev == dev && s->ino == ino)
            {
                target = s;
                break;
            }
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
                        if (BUSTER_UNLIKELY(ch->batch_epoch != eng->batch_ident_epoch))
                        {
                            result = false;
                        }
                        else
                        {
                            const uint64_t* const def_bits = eng->is_defined_bits;
                            const uint32_t ccount = ch->cond_count;
                            uint64_t active_items[4] = { 0u, 0u, 0u, 0u };
                            bool any_cond = false;

                            if (BUSTER_LIKELY(!eng->hdr_rec_active))
                            {
                                // Branchless scalar L1D bitset probe with precomputed (neg_word, neg_shift) (#5490 M4b):
                                // vectorize(disable) prevents Clang from emitting Zen 5 microcoded vpgatherqq;
                                // nid == 0 maps to (0, 0) where is_defined_bits[0] bit 0 is invariantly 0 (valid IDs >= 1).
                                const WfCondGuard* const guards = ch->guards;
                                for (uint32_t base = 0u; base < ccount; base += 64u)
                                {
                                    const uint32_t end = (base + 64u < ccount) ? (base + 64u) : ccount;
                                    uint64_t hit = 0u;
#pragma clang loop vectorize(disable)
                                    for (uint32_t bi = base; bi < end; bi += 1u)
                                    {
                                        const WfCondGuard g = guards[bi];
                                        const uint64_t ok =
                                            ((def_bits[g.pos_word] >> g.pos_shift) & ~(def_bits[g.neg_word] >> g.neg_shift)) & 1u;
                                        hit |= ok << (bi - base);
                                    }
                                    if (BUSTER_UNLIKELY(hit != 0u))
                                    {
                                        any_cond = true;
                                        do
                                        {
                                            const uint32_t idx = base + (uint32_t)__builtin_ctzll(hit);
                                            hit &= hit - 1u;
                                            const uint32_t islot = guards[idx].item_slot;
                                            active_items[islot >> 6] |= UINT64_C(1) << (islot & 63u);
                                        }
                                        while (hit != 0u);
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
                                                const uint32_t islot = ch->guards[bi].item_slot;
                                                active_items[islot >> 6] |= UINT64_C(1) << (islot & 63u);
                                                any_cond = true;
                                            }
                                        }
                                        else
                                        {
                                            const uint32_t islot = ch->guards[bi].item_slot;
                                            active_items[islot >> 6] |= UINT64_C(1) << (islot & 63u);
                                            any_cond = true;
                                        }
                                    }
                                }
                            }
                            if (BUSTER_UNLIKELY(eng->pre_capturing && eng->pre_pool != NULL))
                            {
                                for (uint32_t bi = 0u; bi < ccount; bi += 1u)
                                {
                                    wf_pre_note_id_cold(eng, ch->pos_id[bi], true);
                                    if (ch->neg_id[bi] != 0u)
                                    {
                                        wf_pre_note_id_cold(eng, ch->neg_id[bi], true);
                                    }
                                }
                                for (uint32_t di = 0u; di < (uint32_t)ch->du_count; di += 1u)
                                {
                                    wf_pre_note_id_cold(eng, ch->du_ids[di], false);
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
                                    if (is_def != was_def)
                                    {
                                        noop_skip = false;
                                        break;
                                    }
                                    if (is_def)
                                    {
                                        const uint32_t mid = (((eng->is_macro_bits[did >> 6] >> (did & 63u)) & 1u) != 0u) ? eng->macro_of_ident[did] : 0u;
                                        const uint64_t dh = mid != 0u ? eng->macro_def_hash[mid] : 0u;
                                        if (dh != eng->cond_ran_du_hash[cidx][di])
                                        {
                                            noop_skip = false;
                                            break;
                                        }
                                    }
                                }
                                if (noop_skip)
                                {
                                    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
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
                                // Splice active items contiguously into per-TU src_arena via set-bit scan (avoids Zen 5 VPGATHERDQ auto-vec!).
                                const uint32_t nwords = ((uint32_t)ch->item_count + 63u) >> 6;
                                uint64_t live[4];
                                uint32_t total_bytes = 0u;
                                for (uint32_t w = 0u; w < nwords; w += 1u)
                                {
                                    uint64_t m = active_items[w] | ch->span_mask[w];
                                    live[w] = m;
                                    const uint32_t base = w << 6;
                                    while (m != 0u)
                                    {
                                        const uint32_t i = base + (uint32_t)__builtin_ctzll(m);
                                        m &= m - 1u;
                                        const WfCondItem* const it = &ch->items[i];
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
                                            uint8_t* const restrict dst_a = eng->src_arena;
                                            const uint8_t* const restrict src_a = eng->src;
                                            for (uint32_t w = 0u; w < nwords; w += 1u)
                                            {
                                                uint64_t m = live[w];
                                                const uint32_t base = w << 6;
                                                while (m != 0u)
                                                {
                                                    const uint32_t i = base + (uint32_t)__builtin_ctzll(m);
                                                    m &= m - 1u;
                                                    const WfCondItem* const it = &ch->items[i];
                                                    const uint32_t slen = it->src_end - it->src_start;
                                                    if (slen > 0u)
                                                    {
                                                        memcpy(dst_a + cur, src_a + it->src_start, slen);
                                                        cur += slen;
                                                        if (dst_a[cur - 1u] != '\n')
                                                        {
                                                            dst_a[cur++] = '\n';
                                                        }
                                                    }
                                                }
                                            }
                                            memset(dst_a + cur, 0, BUSTER_WF_SRC_PAD);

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
    if (BUSTER_UNLIKELY(result && eng->dep_track))
    {
        // The header was applied or skipped whole without an hdr_cache entry: a depfile still lists it (#5368).
        wf_dep_note_cond_cold(eng, path_off, path_len, dir_idx);
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_push_cached_hdr_cold(WfEngine* eng, int32_t hit, uint32_t dir_idx, uint64_t resume_pos, bool allow_replay)
{
    uint64_t result;
    bool done = false;
    WfHdrCacheEntry* const ce = &eng->hdr_cache[hit];
    if (BUSTER_UNLIKELY(eng->dep_track))
    {
        eng->dep_enter_counter += 1u;
        eng->dep_enter_seq[hit] = eng->dep_enter_counter;
    }
    if (!ce->pragma_once && !ce->guard_checked)
    {
        if ((uint32_t)hit < eng->pre_hwm_hdr && !eng->batch_ident_persist)
        {
            eng->pre_mut_mask |= BUSTER_WF_PMUT_HDR_CACHE;
        }
        const uint32_t gep = ce->guard_endif_pos;
        ce->guard_checked = true;
        uint32_t goff = 0u;
        uint32_t glen = 0u;
        if (ce->vfs_idx >= 0)
        {
            const WfVfsEntry* const ve = &eng->vfs_entries[ce->vfs_idx];
            const WfVfsEntry* const bve = &eng->vfs_entries[wf_vfs_base_vidx(ve)];
            if (ve->guard_checked)
            {
                goff = ve->guard_off;
                glen = ve->guard_len;
            }
            else if (bve->guard_checked)
            {
                goff = bve->guard_off;
                glen = bve->guard_len;
                WfVfsEntry* const wve = &eng->vfs_entries[ce->vfs_idx];
                wve->guard_checked = true;
                wve->guard_off = goff;
                wve->guard_len = (uint16_t)glen;
            }
        }
        if (ce->vfs_idx < 0 || !eng->vfs_entries[ce->vfs_idx].guard_checked)
        {
            if (gep == UINT32_MAX)
            {
                glen = 0u;
            }
            else if (gep != 0u)
            {
                uint32_t after_def = 0u;
                const uint32_t pglen = wf_pp_detect_guard_prefix_cold(eng->src, ce->src_start, ce->src_end, &goff, &after_def);
                if (pglen > 0u && gep >= after_def &&
                    wf_guard_skip_ws_cmt(eng->src, gep, ce->src_end) >= ce->src_end)
                {
                    glen = pglen;
                }
            }
            else
            {
                glen = wf_pp_detect_guard_cold(eng, ce->src_start, ce->src_end, &goff);
            }
            if (ce->vfs_idx >= 0)
            {
                WfVfsEntry* const ve = &eng->vfs_entries[ce->vfs_idx];
                const uint32_t go = glen > 0u ? goff : 0u;
                const uint16_t gl = (uint16_t)(glen < 65535u ? glen : 0u);
                ve->guard_checked = true;
                ve->guard_off = go;
                ve->guard_len = gl;
                WfVfsEntry* const bve = &eng->vfs_entries[wf_vfs_base_vidx(ve)];
                bve->guard_checked = true;
                bve->guard_off = go;
                bve->guard_len = gl;
            }
        }
        ce->guard_id = glen > 0u ? wf_pp_intern_raw(eng, eng->src + goff, glen) : 0u;
    }
    if (ce->pragma_once)
    {
        if (BUSTER_UNLIKELY(eng->dep_track))
        {
            wf_dep_note_reinclude_cold(eng, ce, dir_idx);
        }
        if (BUSTER_UNLIKELY(eng->hdr_rec_active))
        {
            wf_hdr_rec_abort_cold(eng);
        }
        result = resume_pos;
    }
    else
    {
        if (ce->guard_id != 0u)
        {
            if (wf_pp_id_is_defined(eng, ce->guard_id))
            {
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_dep_id_cold(eng, ce->guard_id, 2u, 0u);
                }
                if (BUSTER_UNLIKELY(eng->dep_track))
                {
                    wf_dep_note_reinclude_cold(eng, ce, dir_idx);
                }
                result = resume_pos;
                done = true;
            }
            else
            {
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_dep_id_cold(eng, ce->guard_id, 0u, 0u);
                }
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
                if (eng->hdr_rec_active && ce->src_start < BUSTER_WF_VFS_ARENA_BASE)
                {
                    wf_hdr_rec_abort_cold(eng);
                }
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

#define BUSTER_WF_HDR_FDS_KEPT 2048u

// A header's descriptor is done with. A process that compiles one unit leaves them open, up to half its descriptor
// limit and 2,048: the kernel closes them at exit for less than close() costs here (0.047 M cycles for 75 files on
// the 9700X, #4961). Not with a limit under 512, in a batch, or in the pipe driver.
BUSTER_WF_WARM_FE
static void wf_hdr_fd_done(WfEngine* eng, int fd)
{
    if (!eng->hdr_fd_checked)
    {
        struct rlimit limit;
        eng->hdr_fd_checked = true;
        if (!eng->batch_mode && !eng->pipe_mode && syscall(SYS_prlimit64, 0, RLIMIT_NOFILE, NULL, &limit) == 0 && limit.rlim_cur >= 512u)
        {
            eng->hdr_fd_keep = limit.rlim_cur / 2u < BUSTER_WF_HDR_FDS_KEPT ? (uint32_t)(limit.rlim_cur / 2u) : BUSTER_WF_HDR_FDS_KEPT;
        }
    }
    if (eng->hdr_fd_kept < eng->hdr_fd_keep)
    {
        eng->hdr_fd_kept += 1u;
    }
    else
    {
        (void)close(fd);
    }
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_push_fd_cold(
    WfEngine* eng, int fd, const char* full_path, uint32_t dir_idx, uint64_t resume_pos, bool allow_replay, int32_t* out_hdr_idx)
{
    uint64_t result;
    bool done = false;
    int32_t pushed_idx = -1;
    if (BUSTER_UNLIKELY(eng->inc_depth + 1u >= BUSTER_WF_MAX_INC_DEPTH))
    {
        wf_fail_cold(eng, "include nesting depth exceeded");
        wf_hdr_fd_done(eng, fd);
        result = resume_pos;
    }
    else
    {
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size < 0)
        {
            wf_hdr_fd_done(eng, fd);
            result = resume_pos;
        }
        else
        {
            // Look up in current-TU (dev, ino) header cache in O(1):
            const int32_t hit = wf_hdr_ino_find(eng, (uint64_t)st.st_dev, (uint64_t)st.st_ino);

            if (hit >= 0)
            {
                pushed_idx = hit;
                wf_hdr_fd_done(eng, fd);
                result = wf_pp_push_cached_hdr_cold(eng, hit, dir_idx, resume_pos, allow_replay);
            }
            else
            {
                if (allow_replay && wf_hdr_replay_on(eng) && !eng->pp_deferred_macro)
                {
                    const WfHdrVariant* const rv = wf_hdr_try_match_cold(eng, (uint64_t)st.st_dev, (uint64_t)st.st_ino, dir_idx);
                    if (rv != NULL)
                    {
                        wf_hdr_fd_done(eng, fd);
                        eng->hdr_replay_var = rv;
                        eng->lex_stopped_at_dir = true;
                        result = resume_pos;
                        done = true;
                    }
                }
                if (!done)
                {
                    // Check if persistent VFS already holds this exact (dev, ino) file bytes in O(1):
                    uint32_t start = 0u;
                    uint32_t got = 0u;
                    uint32_t poff = 0u;
                    uint32_t plen = 0u;
                    bool reused_vfs = false;
                    int16_t found_vidx = -1;
                    const int32_t vhit = wf_vfs_ino_find(eng, (uint64_t)st.st_dev, (uint64_t)st.st_ino);
                    if (vhit >= 0)
                    {
                        const WfVfsEntry* const ve = &eng->vfs_entries[vhit];
                        start = ve->src_start;
                        got = ve->src_end - ve->src_start;
                        poff = ve->path_off;
                        plen = ve->path_len;
                        found_vidx = (int16_t)vhit;
                        reused_vfs = true;
                        wf_hdr_fd_done(eng, fd);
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
                                    wf_hdr_fd_done(eng, fd);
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
                                wf_hdr_fd_done(eng, fd);
                                result = resume_pos;
                                done = true;
                            }
                            else
                            {
                                while (got < fsz)
                                {
                                    const long r = wf_sys_read_raw(fd, eng->src_arena + start + got, (size_t)(fsz - got));
                                    if (r == -EINTR)
                                    {
                                        continue;
                                    }
                                    if (r <= 0)
                                    {
                                        break;
                                    }
                                    got += (uint32_t)r;
                                }
                                wf_hdr_fd_done(eng, fd);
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
                        if (BUSTER_LIKELY(eng->hdr_cache_count < BUSTER_WF_MAX_HDR_CACHE))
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
                            wf_hdr_ino_put(eng, (uint32_t)cidx, (uint64_t)st.st_dev, (uint64_t)st.st_ino);
                            if (BUSTER_UNLIKELY(eng->dep_track))
                            {
                                wf_dep_mark_sys_cold(eng, (uint32_t)cidx, dir_idx);
                            }
                        }
                        else
                        {
                            wf_fail_cold(eng, "header cache capacity exceeded");
                        }
                        pushed_idx = cidx;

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
    if (out_hdr_idx != NULL)
    {
        *out_hdr_idx = pushed_idx;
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
        result = wf_pp_push_fd_cold(eng, fd, full_path, dir_idx, resume_pos, false, NULL);
    }
    return result;
}

static inline uint32_t wf_vfs_key_hash(uint8_t mode, uint32_t dir_key, uint32_t cdh, uint32_t nhash)
{
    uint32_t h = nhash;
    if (mode == BUSTER_WF_VFS_MODE_QUOTE_DIR)
    {
        h ^= cdh * UINT32_C(0x9e3779b1);
    }
    else if (mode == BUSTER_WF_VFS_MODE_ANGLED)
    {
        h ^= UINT32_C(0x55555555);
    }
    else if (mode == BUSTER_WF_VFS_MODE_QUOTE_INC)
    {
        h ^= UINT32_C(0x22222222);
    }
    else if (mode == BUSTER_WF_VFS_MODE_NEXT)
    {
        h ^= (dir_key * UINT32_C(0x9e3779b1)) ^ UINT32_C(0x33333333);
    }
    else if (mode == BUSTER_WF_VFS_MODE_QUOTE_CANON)
    {
        h ^= (dir_key * UINT32_C(0x9e3779b1)) ^ UINT32_C(0x11111111);
    }
    else
    {
        h ^= UINT32_C(0x44444444);
    }
    return h;
}

BUSTER_WF_COLD
static int32_t wf_vfs_ht_find_cold(
    const WfEngine* eng, uint8_t mode, uint32_t dir_key, const char* cdp, uint32_t cdlen, uint32_t cdh,
    const char* name, uint32_t nlen, uint32_t nhash, uint32_t* out_slot)
{
    int32_t hit = -1;
    uint32_t empty_slot = UINT32_MAX;
    uint32_t vslot = wf_vfs_key_hash(mode, dir_key, cdh, nhash) & (BUSTER_WF_VFS_HT_SIZE - 1u);
    const uint16_t* const ht = eng->vfs_ht;
    const WfVfsEntry* const entries = eng->vfs_entries;
    const uint8_t* const sa = eng->src_arena;
    for (uint32_t pr = 0u; pr < 64u; pr += 1u)
    {
        const uint16_t eidx = ht[vslot];
        if (eidx == 0u)
        {
            empty_slot = vslot;
            break;
        }
        const WfVfsEntry* const ve = &entries[eidx - 1u];
        if (wf_vfs_key_mode(ve) == mode && ve->req_hash == nhash && (uint32_t)ve->req_len == nlen)
        {
            bool dir_match = true;
            if (mode == BUSTER_WF_VFS_MODE_QUOTE_DIR)
            {
                dir_match = ve->cur_dir_hash == cdh && (uint32_t)ve->cur_dir_len == cdlen &&
                            (cdlen == 0u || memcmp(sa + ve->cur_dir_off, cdp, cdlen) == 0);
            }
            else if (mode == BUSTER_WF_VFS_MODE_QUOTE_CANON || mode == BUSTER_WF_VFS_MODE_NEXT)
            {
                dir_match = ve->cur_dir_off == dir_key;
            }
            if (dir_match && memcmp(sa + ve->req_off, name, nlen) == 0)
            {
                hit = (int32_t)(eidx - 1u);
                break;
            }
        }
        vslot = (vslot + 1u) & (BUSTER_WF_VFS_HT_SIZE - 1u);
    }
    if (out_slot != NULL)
    {
        *out_slot = empty_slot;
    }
    return hit;
}

BUSTER_WF_COLD
static int32_t wf_vfs_ht_put_cold(
    WfEngine* eng, uint8_t mode, uint32_t dir_key, const char* cdp, uint32_t cdlen, uint32_t cdh,
    const char* name, uint32_t nlen, uint32_t nhash, uint64_t dev, uint64_t ino,
    uint32_t src_start, uint32_t src_end, uint32_t path_off, uint32_t path_len, uint32_t dir_idx)
{
    uint32_t slot = UINT32_MAX;
    int32_t result = wf_vfs_ht_find_cold(eng, mode, dir_key, cdp, cdlen, cdh, name, nlen, nhash, &slot);
    if (result < 0 && slot != UINT32_MAX && eng->vfs_count < BUSTER_WF_MAX_VFS_HDRS &&
        src_start >= BUSTER_WF_VFS_ARENA_BASE && path_off >= BUSTER_WF_VFS_ARENA_BASE &&
        nlen < 65535u && cdlen < 65535u && path_len < 65535u)
    {
        const bool need_dir_str = (mode == BUSTER_WF_VFS_MODE_QUOTE_DIR && cdlen > 0u);
        const uint32_t vreq_off = wf_vfs_arena_copy_str_cold(eng, (const uint8_t*)name, nlen);
        const uint32_t vcd_off = need_dir_str ? wf_vfs_arena_copy_str_cold(eng, (const uint8_t*)cdp, cdlen) : 0u;
        if (vreq_off != 0u && (!need_dir_str || vcd_off != 0u))
        {
            const int32_t bvi = wf_vfs_ino_find(eng, dev, ino);
            const uint32_t vidx = eng->vfs_count++;
            const uint32_t base_vidx = bvi >= 0 ? (uint32_t)bvi : vidx;
            const bool prev_gc = bvi >= 0 ? eng->vfs_entries[bvi].guard_checked : false;
            const uint32_t prev_go = prev_gc ? eng->vfs_entries[bvi].guard_off : 0u;
            const uint16_t prev_gl = prev_gc ? eng->vfs_entries[bvi].guard_len : 0u;
            eng->vfs_entries[vidx] = (WfVfsEntry){
                .dev = dev,
                .ino = ino,
                .src_start = src_start,
                .src_end = src_end,
                .path_off = path_off,
                .req_off = vreq_off,
                .req_hash = nhash,
                .cur_dir_off = mode == BUSTER_WF_VFS_MODE_QUOTE_DIR ? vcd_off : dir_key,
                .cur_dir_hash = mode == BUSTER_WF_VFS_MODE_QUOTE_DIR ? cdh : 0u,
                .dir_idx = dir_idx,
                .guard_off = prev_go,
                .path_len = (uint16_t)path_len,
                .req_len = (uint16_t)nlen,
                .cur_dir_len = mode == BUSTER_WF_VFS_MODE_QUOTE_DIR ? (uint16_t)cdlen : 0u,
                .guard_len = prev_gl,
                .base_vidx_mode = wf_vfs_pack_base_mode(base_vidx, mode),
                .req_angled = mode == BUSTER_WF_VFS_MODE_ANGLED,
                .guard_checked = prev_gc,
            };
            eng->vfs_ht[slot] = (uint16_t)(vidx + 1u);
            wf_vfs_ino_put(eng, vidx, dev, ino);
            result = (int32_t)vidx;
        }
    }
    return result;
}

// Cold miss path for `#include`: checks canonical `/..` dir cache (`QUOTE_CANON`), cur_dir Bloom + `-I` cache
// (`QUOTE_INC`, also seeding `QUOTE_DIR` so later TUs in the same subdir hit inline), then opens via cached dirfd.
BUSTER_WF_WARM_FE
static int wf_pp_open_or_vfs_cold(
    WfEngine* eng, bool is_abs, bool is_quoted_rel, uint32_t start_d, const char* cp, uint32_t slash,
    const char* dir_ptr, uint32_t dir_len, uint32_t cdh, const char* name, uint32_t nlen, uint32_t nhash,
    char* resolved, uint32_t resolved_cap, uint32_t* out_dir_idx, uint32_t* out_canon_id, int32_t* out_vhit)
{
    int fd = -1;
    int32_t vhit = -1;
    uint32_t dir_idx = UINT32_MAX;
    uint32_t canon_id = 0u;
    uint32_t comp_len = 0u;
    while (name[comp_len] != '\0' && name[comp_len] != '/')
    {
        comp_len += 1u;
    }
    if (is_abs)
    {
        fd = open(name, O_RDONLY);
        if (fd >= 0)
        {
            (void)wf_str_put(resolved, resolved_cap, 0u, name, nlen);
            dir_idx = UINT32_MAX;
        }
    }
    else if (is_quoted_rel && cp != NULL)
    {
        const uint64_t dh = wf_pp_cur_dir_hash(dir_ptr, dir_len);
        const int32_t cd_slot = wf_pp_cur_dir_find_slot(eng, dir_ptr, dir_len, dh);
        if (eng->cur_dir_has_dotdot && cd_slot >= 0 && eng->cur_dir_blooms[cd_slot].state != 0u)
        {
            canon_id = eng->cur_dir_blooms[cd_slot].canon_id;
            if (canon_id != 0u)
            {
                vhit = wf_vfs_ht_find_cold(eng, BUSTER_WF_VFS_MODE_QUOTE_CANON, canon_id, NULL, 0u, 0u, name, nlen, nhash, NULL);
            }
        }
        bool skip_cur = false;
        if (vhit < 0 && name[0] != '.' && cd_slot >= 0)
        {
            const WfCurDirBloom* const b = &eng->cur_dir_blooms[cd_slot];
            if (b->state == 2u || (b->state == 1u && !wf_pp_dir_bloom_has(b->bloom, name, comp_len)))
            {
                skip_cur = true;
            }
        }
        if (vhit < 0 && skip_cur)
        {
            const int32_t qhit = wf_vfs_ht_find_cold(eng, BUSTER_WF_VFS_MODE_QUOTE_INC, 0u, NULL, 0u, 0u, name, nlen, nhash, NULL);
            if (qhit >= 0)
            {
                const WfVfsEntry* const qve = &eng->vfs_entries[qhit];
                (void)wf_vfs_ht_put_cold(
                    eng, BUSTER_WF_VFS_MODE_QUOTE_DIR, 0u, dir_ptr, dir_len, cdh, name, nlen, nhash,
                    qve->dev, qve->ino, qve->src_start, qve->src_end, qve->path_off, qve->path_len, qve->dir_idx);
                vhit = qhit;
            }
        }
        else if (vhit < 0)
        {
            const int dfd = slash == 0u ? AT_FDCWD : wf_pp_cur_dir_get_fd_cold(eng, cd_slot, dir_ptr, dir_len, dh, false);
            if (eng->cur_dir_has_dotdot && cd_slot >= 0 && canon_id == 0u &&
                eng->cur_dir_blooms[cd_slot].state != 0u && eng->cur_dir_blooms[cd_slot].canon_id != 0u)
            {
                canon_id = eng->cur_dir_blooms[cd_slot].canon_id;
                vhit = wf_vfs_ht_find_cold(eng, BUSTER_WF_VFS_MODE_QUOTE_CANON, canon_id, NULL, 0u, 0u, name, nlen, nhash, NULL);
            }
            if (vhit < 0)
            {
                wf_pp_join_slash_path(cp, slash, name, nlen, resolved, resolved_cap);
                fd = (dfd >= 0 || dfd == AT_FDCWD) ? openat(dfd, name, O_RDONLY) : open(resolved, O_RDONLY);
                if (fd >= 0)
                {
                    dir_idx = UINT32_MAX;
                }
                else
                {
                    if (name[0] != '.' && cd_slot >= 0)
                    {
                        const uint8_t st = eng->cur_dir_blooms[cd_slot].state;
                        if (st == 0u || st == 4u)
                        {
                            wf_pp_cur_dir_note_miss_cold(eng, cd_slot, dir_ptr, dir_len, dh);
                        }
                        if (canon_id == 0u && eng->cur_dir_blooms[cd_slot].state != 0u)
                        {
                            canon_id = eng->cur_dir_blooms[cd_slot].canon_id;
                        }
                    }
                    const int32_t qhit = wf_vfs_ht_find_cold(eng, BUSTER_WF_VFS_MODE_QUOTE_INC, 0u, NULL, 0u, 0u, name, nlen, nhash, NULL);
                    if (qhit >= 0)
                    {
                        const WfVfsEntry* const qve = &eng->vfs_entries[qhit];
                        (void)wf_vfs_ht_put_cold(
                            eng, BUSTER_WF_VFS_MODE_QUOTE_DIR, 0u, dir_ptr, dir_len, cdh, name, nlen, nhash,
                            qve->dev, qve->ino, qve->src_start, qve->src_end, qve->path_off, qve->path_len, qve->dir_idx);
                        vhit = qhit;
                    }
                }
            }
        }
        if (vhit < 0 && fd < 0)
        {
            fd = wf_pp_open_in_inc_dirs_cold(eng, name, comp_len, 0u, resolved, resolved_cap, &dir_idx);
        }
    }
    else
    {
        fd = wf_pp_open_in_inc_dirs_cold(eng, name, comp_len, start_d, resolved, resolved_cap, &dir_idx);
    }
    *out_dir_idx = dir_idx;
    *out_canon_id = canon_id;
    *out_vhit = vhit;
    return fd;
}

static inline void wf_hdr_ip_cache_store(
    const WfEngine* eng, WfHdrIncPoint* ip, uint32_t vidx, uint32_t nhash, bool is_angled, uint32_t parent_path_off)
{
    if (ip != NULL && ip->cached_vidx_plus1 == 0u && vidx < BUSTER_WF_MAX_VFS_HDRS && eng->vfs_inc_hash != 0u)
    {
        ip->cached_vidx_plus1 = (uint16_t)(vidx + 1u);
        ip->cached_is_angled = is_angled ? 1u : 0u;
        ip->cached_nhash = nhash;
        ip->parent_path_off = parent_path_off;
        ip->vfs_inc_hash = eng->vfs_inc_hash;
    }
}

BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline))
static bool wf_pp_scan_long_inc_name_cold(
    WfEngine* eng, const uint8_t* src, uint64_t p, uint64_t next, bool is_angled,
    char* name, uint32_t name_cap, uint32_t* out_nlen, uint32_t* out_nhash)
{
    bool ok = true;
    const uint8_t close_ch = is_angled ? '>' : '"';
    const __m512i vclose = _mm512_set1_epi8((char)close_ch);
    const __m512i vnl = _mm512_set1_epi8('\n');
    uint32_t w = 0u;
    bool closed = false;
    while (p < next && w + 1u < name_cap)
    {
        const uint64_t rem = next - p;
        const uint32_t room = name_cap - 1u - w;
        uint32_t chunk = rem < 64u ? (uint32_t)rem : 64u;
        if (chunk > room)
        {
            chunk = room;
        }
        const __m512i vc = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t ms = (uint64_t)_mm512_cmpeq_epi8_mask(vc, vclose) |
                            (uint64_t)_mm512_cmpeq_epi8_mask(vc, vnl);
        const uint64_t vm = chunk == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << chunk) - 1u);
        const uint64_t ch_hit = ms & vm;
        if (ch_hit != 0u)
        {
            const uint32_t off = (uint32_t)__builtin_ctzll(ch_hit);
            if (off > 0u)
            {
                memcpy(name + w, src + p, off);
                w += off;
                p += off;
            }
            closed = src[p] == close_ch;
            break;
        }
        memcpy(name + w, src + p, chunk);
        w += chunk;
        p += chunk;
    }
    name[w] = '\0';
    if (!closed && (p >= next || src[p] == '\n'))
    {
        wf_fail_cold(eng, is_angled ? "expected '>'" : "expected \"FILENAME\" or <FILENAME>");
        ok = false;
    }
    else
    {
        *out_nlen = w;
        *out_nhash = w > 0u ? wf_pp_hash_name(name, w) : 0u;
    }
    return ok;
}

BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline))
static bool wf_pp_parse_computed_inc_cold(
    WfEngine* eng, const uint8_t* src, uint64_t p, uint64_t next,
    char* name, uint32_t name_cap, bool* out_angled, uint32_t* out_nlen, uint32_t* out_nhash)
{
    bool ok = true;
    uint8_t sbuf[1024 + 64];
    const uint32_t sl = wf_pp_copy_spliced_cold(src, p, next, sbuf, 1024u);
    WfPpTok raw[128];
    WfPpTok exp[128];
    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)p, false, raw, 128u);
    const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 128u, false, NULL, NULL);
    if (ne == 0u)
    {
        wf_fail_cold(eng, "expected \"FILENAME\" or <FILENAME>");
        ok = false;
    }
    else if (exp[0].kind == WF_TOK_STR)
    {
        *out_angled = false;
        const uint32_t soff = exp[0].data;
        const uint64_t send = wf_scan_string(eng->src, soff, eng->src_arena_cap);
        const uint32_t inner = send > soff + 2u ? (uint32_t)(send - soff - 2u) : 0u;
        const uint32_t cp = inner + 1u < name_cap ? inner : name_cap - 1u;
        memcpy(name, eng->src + soff + 1u, cp);
        name[cp] = '\0';
        *out_nlen = cp;
        *out_nhash = cp > 0u ? wf_pp_hash_name(name, cp) : 0u;
    }
    else if (exp[0].kind == WF_TOK_LT)
    {
        *out_angled = true;
        uint32_t w = 0u;
        uint32_t i = 1u;
        while (i < ne && exp[i].kind != WF_TOK_GT && w + 16u < name_cap)
        {
            w += wf_pp_spell_tok_cold(eng, &exp[i], (uint8_t*)(name + w), name_cap - 1u - w);
            i += 1u;
        }
        name[w] = '\0';
        if (__builtin_expect(i >= ne, 0))
        {
            // The expansion ends before its '>' (#5347).
            wf_fail_cold(eng, "expected '>'");
            ok = false;
        }
        else
        {
            *out_nlen = w;
            *out_nhash = w > 0u ? wf_pp_hash_name(name, w) : 0u;
        }
    }
    else
    {
        // The expansion starts with neither a string literal nor '<' (#5347).
        wf_fail_cold(eng, "expected \"FILENAME\" or <FILENAME>");
        ok = false;
    }
    return ok;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_handle_include_impl_cold(
    WfEngine* eng, uint64_t q, uint64_t next, bool is_next, WfHdrIncPoint* ip_cache)
{
    uint64_t result = next;
    bool done = false;
    if (BUSTER_UNLIKELY(eng->hdr_rec_active && is_next && eng->hdr_rec != NULL))
    {
        eng->hdr_rec->used_inc_next = true;
    }
    const WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
    bool is_angled = false;
    bool is_literal_inc = false;
    uint32_t nlen = 0u;
    uint32_t nhash = 0u;
    const char* name_ptr = NULL;
    char name[512];
    int32_t vhit = -1;
    bool cached_ip_hit = false;

    // #5490 M4a: Cached WfHdrIncPoint resolution skips filename scan, hash, and VFS HT probe on replay.
    if (ip_cache != NULL && !is_next && ip_cache->cached_vidx_plus1 != 0u &&
        ip_cache->vfs_inc_hash == eng->vfs_inc_hash)
    {
        const uint32_t cvidx = (uint32_t)ip_cache->cached_vidx_plus1 - 1u;
        if (BUSTER_LIKELY(cvidx < eng->vfs_count &&
                          (ip_cache->cached_is_angled != 0u || cur->file_path_off == ip_cache->parent_path_off)))
        {
            vhit = (int32_t)cvidx;
            nhash = ip_cache->cached_nhash;
            is_angled = ip_cache->cached_is_angled != 0u;
            cached_ip_hit = true;
        }
    }

    if (!cached_ip_hit)
    {
        const uint8_t* const src = eng->src;
        uint64_t p = wf_pp_skip_ws(src, q, next);
        if (p >= next)
        {
            // An operand that isn't a header name fails, as under clang (#5347); a skipped group never gets here.
            wf_fail_cold(eng, "expected \"FILENAME\" or <FILENAME>");
            result = next;
            done = true;
        }
        else if (src[p] == '"' || src[p] == '<')
        {
            is_literal_inc = true;
            is_angled = (src[p] == '<');
            const uint8_t close_ch = is_angled ? '>' : '"';
            p += 1u;
            const uint64_t avail = next - p;
            if (BUSTER_LIKELY(avail > 0u))
            {
                const __m512i vclose = _mm512_set1_epi8((char)close_ch);
                const __m512i vnl = _mm512_set1_epi8('\n');
                const __m512i v0 = _mm512_loadu_si512((const void*)(src + p));
                const uint64_t m_stop = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vclose) |
                                        (uint64_t)_mm512_cmpeq_epi8_mask(v0, vnl);
                const uint64_t lim = avail < 64u ? avail : 64u;
                const uint64_t valid = lim == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << lim) - 1u);
                const uint64_t hit = m_stop & valid;
                if (BUSTER_LIKELY(hit != 0u))
                {
                    const uint32_t w = (uint32_t)__builtin_ctzll(hit);
                    if (BUSTER_UNLIKELY(src[p + w] == '\n'))
                    {
                        wf_fail_cold(eng, is_angled ? "expected '>'" : "expected \"FILENAME\" or <FILENAME>");
                        result = next;
                        done = true;
                    }
                    else
                    {
                        name_ptr = (const char*)(src + p);
                        nlen = w;
                        if (BUSTER_LIKELY(w > 0u))
                        {
                            const __mmask64 km = (__mmask64)((UINT64_C(1) << w) - 1u);
                            nhash = wf_t1l_hash_zmm(_mm512_maskz_mov_epi8(km, v0));
                        }
                    }
                }
                else
                {
                    if (wf_pp_scan_long_inc_name_cold(eng, src, p, next, is_angled, name, (uint32_t)sizeof(name), &nlen, &nhash))
                    {
                        name_ptr = name;
                    }
                    else
                    {
                        result = next;
                        done = true;
                    }
                }
            }
            else
            {
                wf_fail_cold(eng, is_angled ? "expected '>'" : "expected \"FILENAME\" or <FILENAME>");
                result = next;
                done = true;
            }
        }
        else
        {
            // Computed `#include MACRO`: macro-expand the rest of the line in a cold helper (keeps hot frame small).
            if (wf_pp_parse_computed_inc_cold(
                    eng, src, p, next, name, (uint32_t)sizeof(name), &is_angled, &nlen, &nhash))
            {
                name_ptr = name;
            }
            else
            {
                result = next;
                done = true;
            }
        }
        if (!done && nlen == 0u)
        {
            wf_fail_cold(eng, "empty filename");
            result = next;
            done = true;
        }
    }

    if (!done)
    {
        const bool is_abs = !cached_ip_hit && name_ptr[0] == '/';
        if (!cached_ip_hit && is_angled && !is_next && !is_abs)
        {
            // Zero-syscall O(1) fast-path cache lookup for repeat `#include <...>` headers in this TU!
            const int32_t ahit = wf_hdr_ang_find(eng, name_ptr, nlen, nhash);
            if (ahit >= 0)
            {
                if (ip_cache != NULL && is_literal_inc && ip_cache->cached_vidx_plus1 == 0u)
                {
                    const int16_t avidx = eng->hdr_cache[ahit].vfs_idx;
                    if (avidx >= 0 && (uint32_t)avidx < eng->vfs_count)
                    {
                        const WfVfsEntry* const ave = &eng->vfs_entries[avidx];
                        if (ave->req_hash == nhash && (uint32_t)ave->req_len == nlen &&
                            memcmp(eng->src_arena + ave->req_off, name_ptr, nlen) == 0)
                        {
                            wf_hdr_ip_cache_store(eng, ip_cache, (uint32_t)avidx, nhash, true, cur->file_path_off);
                        }
                    }
                }
                result = wf_pp_push_cached_hdr_cold(eng, ahit, eng->hdr_cache[ahit].dir_idx, next, true);
                done = true;
            }
        }
        if (!done)
        {
            const bool is_quoted_rel = !cached_ip_hit && !is_angled && !is_next && !is_abs;
            const char* cp = NULL;
            uint32_t slash = 0u;
            const char* dir_ptr = NULL;
            uint32_t dir_len = 0u;
            uint32_t cdh = 0u;
            uint32_t start_d = 0u;
            uint8_t primary_mode = BUSTER_WF_VFS_MODE_ABS;
            uint32_t primary_dir_key = 0u;

            if (!cached_ip_hit)
            {
                if (BUSTER_LIKELY(!is_abs && !is_next))
                {
                    if (is_angled)
                    {
                        start_d = eng->inc_quote_count;
                        primary_mode = BUSTER_WF_VFS_MODE_ANGLED;
                    }
                    else if (cur->file_path_len > 0u)
                    {
                        primary_mode = BUSTER_WF_VFS_MODE_QUOTE_DIR;
                        cp = (const char*)(eng->src_arena + cur->file_path_off);
                        slash = cur->file_path_len;
                        while (slash > 0u && cp[slash - 1u] != '/')
                        {
                            slash -= 1u;
                        }
                        dir_ptr = slash > 0u ? cp : ".";
                        dir_len = slash > 0u ? (slash > 1u ? slash - 1u : 1u) : 1u;
                        cdh = wf_pp_hash_name(dir_ptr, dir_len);
                    }
                    else
                    {
                        primary_mode = BUSTER_WF_VFS_MODE_QUOTE_INC;
                    }
                    // Inline fast VFS probe for the common QUOTE_DIR / ANGLED cases (zero call overhead on hit).
                    const uint32_t vkey = is_angled ? (nhash ^ UINT32_C(0x55555555))
                                                    : (cur->file_path_len > 0u ? (nhash ^ (cdh * UINT32_C(0x9e3779b1)))
                                                                               : (nhash ^ UINT32_C(0x22222222)));
                    uint32_t vslot = vkey & (BUSTER_WF_VFS_HT_SIZE - 1u);
                    const uint16_t* const ht = eng->vfs_ht;
                    const WfVfsEntry* const entries = eng->vfs_entries;
                    const uint8_t* const sa = eng->src_arena;
                    for (uint32_t pr = 0u; pr < 32u; pr += 1u)
                    {
                        const uint16_t eidx = ht[vslot];
                        if (eidx == 0u)
                        {
                            break;
                        }
                        const WfVfsEntry* const ve = &entries[eidx - 1u];
                        if (wf_vfs_key_mode(ve) == primary_mode && ve->req_hash == nhash && (uint32_t)ve->req_len == nlen &&
                            ve->cur_dir_hash == cdh && (uint32_t)ve->cur_dir_len == dir_len &&
                            memcmp(sa + ve->req_off, name_ptr, nlen) == 0 &&
                            (dir_len == 0u || memcmp(sa + ve->cur_dir_off, dir_ptr, dir_len) == 0))
                        {
                            vhit = (int32_t)(eidx - 1u);
                            break;
                        }
                        vslot = (vslot + 1u) & (BUSTER_WF_VFS_HT_SIZE - 1u);
                    }
                }
                else if (is_abs)
                {
                    primary_mode = BUSTER_WF_VFS_MODE_ABS;
                    vhit = wf_vfs_ht_find_cold(eng, BUSTER_WF_VFS_MODE_ABS, 0u, NULL, 0u, 0u, name_ptr, nlen, nhash, NULL);
                }
                else
                {
                    const uint32_t next_d = cur->dir_idx == UINT32_MAX ? 0u : cur->dir_idx + 1u;
                    start_d = is_angled && next_d < eng->inc_quote_count ? eng->inc_quote_count : next_d;
                    primary_mode = BUSTER_WF_VFS_MODE_NEXT;
                    primary_dir_key = start_d;
                    vhit = wf_vfs_ht_find_cold(eng, BUSTER_WF_VFS_MODE_NEXT, start_d, NULL, 0u, 0u, name_ptr, nlen, nhash, NULL);
                }
            }

            char resolved[1024];
            uint32_t dir_idx = UINT32_MAX;
            uint32_t canon_id = 0u;
            int fd = -1;
            if (BUSTER_UNLIKELY(vhit < 0))
            {
                if (name_ptr != name)
                {
                    memcpy(name, name_ptr, nlen);
                    name[nlen] = '\0';
                }
                fd = wf_pp_open_or_vfs_cold(
                    eng, is_abs, is_quoted_rel, start_d, cp, slash, dir_ptr, dir_len, cdh, name, nlen, nhash,
                    resolved, (uint32_t)sizeof(resolved), &dir_idx, &canon_id, &vhit);
            }

            if (vhit >= 0)
            {
                const uint32_t vidx = (uint32_t)vhit;
                if (!cached_ip_hit && is_literal_inc && !is_next)
                {
                    wf_hdr_ip_cache_store(eng, ip_cache, vidx, nhash, is_angled, cur->file_path_off);
                }
                const WfVfsEntry* const ve = &eng->vfs_entries[vidx];
                if (BUSTER_UNLIKELY(eng->inc_depth + 1u >= BUSTER_WF_MAX_INC_DEPTH))
                {
                    wf_fail_cold(eng, "include nesting depth exceeded");
                    result = next;
                    done = true;
                }
                if (!done)
                {
                    const int32_t hhit = wf_hdr_ino_find(eng, ve->dev, ve->ino);
                    if (hhit >= 0)
                    {
                        result = wf_pp_push_cached_hdr_cold(eng, hhit, ve->dir_idx, next, !is_next);
                        done = true;
                    }
                }
                if (!done)
                {
                    const WfVfsEntry* gve = ve;
                    if (!ve->guard_checked)
                    {
                        const uint32_t bvidx = wf_vfs_base_vidx(ve);
                        if (bvidx != vidx)
                        {
                            gve = &eng->vfs_entries[bvidx];
                        }
                    }
                    if (gve->guard_checked && gve->guard_len > 0u &&
                        wf_is_macro_defined_src(eng, eng->src + gve->guard_off, gve->guard_len))
                    {
                        // Skipped unread: its guard is already defined, so the unit never enters it.
                        // gcc and clang open it and list it.
                        if (BUSTER_UNLIKELY(eng->dep_track))
                        {
                            wf_dep_note_skipped_cold(eng, ve);
                        }
                        result = next;
                        done = true;
                    }
                }
                if (!done && !is_next && wf_hdr_replay_on(eng) && !eng->pp_deferred_macro)
                {
                    uint64_t cpos = 0u;
                    if (wf_cond_hdr_try_cold(eng, ve->dev, ve->ino, ve->src_start, ve->src_end, ve->path_off, ve->path_len, ve->dir_idx, next, false, &cpos))
                    {
                        result = cpos;
                        done = true;
                    }
                    else
                    {
                        const WfHdrVariant* const rv = wf_hdr_try_match_cold(eng, ve->dev, ve->ino, ve->dir_idx);
                        if (rv != NULL)
                        {
                            eng->hdr_replay_var = rv;
                            eng->lex_stopped_at_dir = true;
                            result = next;
                            done = true;
                        }
                        else if (wf_cond_hdr_try_cold(eng, ve->dev, ve->ino, ve->src_start, ve->src_end, ve->path_off, ve->path_len, ve->dir_idx, next, true, &cpos))
                        {
                            result = cpos;
                            done = true;
                        }
                    }
                }
                if (!done)
                {
                    const bool store_angled = is_angled && !is_next;
                    const uint32_t hc_base = eng->hdr_cache_count;
                    int32_t cidx = -1;
                    if (BUSTER_LIKELY(eng->hdr_cache_count < BUSTER_WF_MAX_HDR_CACHE))
                    {
                        const uint32_t bvidx = wf_vfs_base_vidx(ve);
                        const uint32_t ce_vidx = eng->vfs_entries[bvidx].dir_idx == ve->dir_idx ? bvidx : vidx;
                        cidx = (int32_t)eng->hdr_cache_count++;
                        eng->hdr_cache[cidx] = (WfHdrCacheEntry){
                            .dev = ve->dev,
                            .ino = ve->ino,
                            .src_start = ve->src_start,
                            .src_end = ve->src_end,
                            .path_off = ve->path_off,
                            .path_len = ve->path_len,
                            .req_off = store_angled ? ve->req_off : 0u,
                            .req_hash = store_angled ? nhash : 0u,
                            .req_len = store_angled ? ve->req_len : 0u,
                            .req_angled = store_angled,
                            .pragma_once = false,
                            .guard_checked = false,
                            .vfs_idx = (int16_t)ce_vidx,
                            .dir_idx = ve->dir_idx,
                            .guard_id = 0u,
                        };
                        wf_hdr_ino_put(eng, (uint32_t)cidx, ve->dev, ve->ino);
                        if (BUSTER_UNLIKELY(eng->dep_track))
                        {
                            wf_dep_mark_sys_cold(eng, (uint32_t)cidx, ve->dir_idx);
                        }
                        if (store_angled)
                        {
                            wf_hdr_ang_put(eng, (uint32_t)cidx, nhash);
                        }
                        if (ce_vidx < 1024u)
                        {
                            eng->hdr_vfs_seen[ce_vidx >> 6] |= UINT64_C(1) << (ce_vidx & 63u);
                        }
                        if (vidx != ce_vidx && vidx < 1024u)
                        {
                            eng->hdr_vfs_seen[vidx >> 6] |= UINT64_C(1) << (vidx & 63u);
                        }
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
                    if (!is_next && wf_hdr_replay_on(eng) && eng->inc_depth >= 1u && eng->inc_depth <= BUSTER_WF_HR_REC_STACK &&
                        !eng->pp_deferred_macro && ve->src_start >= BUSTER_WF_VFS_ARENA_BASE)
                    {
                        wf_hdr_rec_start_cold(eng, ve->dev, ve->ino, ve->dir_idx, hc_base);
                    }
                    result = (uint64_t)ve->src_start;
                    done = true;
                }
            }

            if (!done)
            {
                if (fd < 0)
                {
                    // An active `#include`/`#include_next` that finds no file is an input that couldn't be
                    // read: stop the compile and name it (#5316). `__has_include` resolves elsewhere.
                    wf_fail_named_cold(eng, name, " file not found");
                    result = next;
                }
                else
                {
                    const uint32_t prev_cnt = eng->hdr_cache_count;
                    const uint32_t prev_depth = eng->inc_depth;
                    int32_t pushed_hdr_idx = -1;
                    const uint64_t rpos = wf_pp_push_fd_cold(eng, fd, resolved, dir_idx, next, !is_next, &pushed_hdr_idx);
                    if (eng->hdr_rec_active && eng->inc_depth > prev_depth && eng->cur_src_start < BUSTER_WF_VFS_ARENA_BASE)
                    {
                        wf_hdr_rec_abort_cold(eng);
                    }
                    if (is_quoted_rel)
                    {
                        if (cur->file_path_len == 0u)
                        {
                            primary_mode = BUSTER_WF_VFS_MODE_QUOTE_INC;
                            primary_dir_key = 0u;
                        }
                        else if (canon_id != 0u)
                        {
                            primary_mode = BUSTER_WF_VFS_MODE_QUOTE_CANON;
                            primary_dir_key = canon_id;
                        }
                        else
                        {
                            primary_mode = BUSTER_WF_VFS_MODE_QUOTE_DIR;
                            primary_dir_key = 0u;
                        }
                    }
                    uint64_t vdev = 0u;
                    uint64_t vino = 0u;
                    uint32_t vstart = 0u;
                    uint32_t vend = 0u;
                    uint32_t vpoff = 0u;
                    uint32_t vplen = 0u;
                    bool have_vfs_meta = false;
                    if (eng->hdr_replay_var != NULL)
                    {
                        const WfHdrVariant* const rv = eng->hdr_replay_var;
                        const int32_t bvi = wf_vfs_ino_find(eng, rv->dev, rv->ino);
                        if (bvi >= 0)
                        {
                            const WfVfsEntry* const bve = &eng->vfs_entries[bvi];
                            vdev = bve->dev;
                            vino = bve->ino;
                            vstart = bve->src_start;
                            vend = bve->src_end;
                            vpoff = bve->path_off;
                            vplen = bve->path_len;
                            have_vfs_meta = true;
                        }
                    }
                    else if (pushed_hdr_idx >= 0)
                    {
                        WfHdrCacheEntry* const ce = &eng->hdr_cache[pushed_hdr_idx];
                        if (is_angled && !is_next && !is_abs && (eng->hdr_cache_count > prev_cnt || !ce->req_angled))
                        {
                            ce->req_off = wf_src_arena_copy_str_cold(eng, (const uint8_t*)name, nlen);
                            ce->req_hash = nhash;
                            ce->req_len = (uint16_t)(nlen < 65535u ? nlen : 65535u);
                            ce->req_angled = true;
                            wf_hdr_ang_put(eng, (uint32_t)pushed_hdr_idx, nhash);
                        }
                        vdev = ce->dev;
                        vino = ce->ino;
                        vstart = ce->src_start;
                        vend = ce->src_end;
                        vpoff = ce->path_off;
                        vplen = ce->path_len;
                        have_vfs_meta = true;
                    }
                    if (have_vfs_meta)
                    {
                        int32_t nvidx = -1;
                        if (is_quoted_rel && dir_idx != UINT32_MAX && primary_mode != BUSTER_WF_VFS_MODE_QUOTE_INC)
                        {
                            nvidx = wf_vfs_ht_put_cold(
                                eng, BUSTER_WF_VFS_MODE_QUOTE_INC, 0u, NULL, 0u, 0u, name, nlen, nhash,
                                vdev, vino, vstart, vend, vpoff, vplen, dir_idx);
                        }
                        const int32_t pvidx = wf_vfs_ht_put_cold(
                            eng, primary_mode, primary_dir_key, dir_ptr, dir_len, cdh, name, nlen, nhash,
                            vdev, vino, vstart, vend, vpoff, vplen, dir_idx);
                        if (pvidx >= 0 && is_literal_inc && !is_next)
                        {
                            wf_hdr_ip_cache_store(eng, ip_cache, (uint32_t)pvidx, nhash, is_angled, cur->file_path_off);
                        }
                        if (nvidx < 0)
                        {
                            nvidx = pvidx;
                        }
                        if (eng->hdr_cache_count > prev_cnt && pushed_hdr_idx >= 0)
                        {
                            WfHdrCacheEntry* const ce = &eng->hdr_cache[pushed_hdr_idx];
                            if (ce->vfs_idx < 0 && nvidx >= 0)
                            {
                                const WfVfsEntry* const nve = &eng->vfs_entries[nvidx];
                                const uint32_t bvidx = wf_vfs_base_vidx(nve);
                                const uint32_t ce_vidx = eng->vfs_entries[bvidx].dir_idx == nve->dir_idx ? bvidx : (uint32_t)nvidx;
                                ce->vfs_idx = (int16_t)ce_vidx;
                            }
                            if (ce->vfs_idx >= 0 && ce->vfs_idx < 1024)
                            {
                                const uint32_t uvi = (uint32_t)ce->vfs_idx;
                                const uint64_t vb = UINT64_C(1) << (uvi & 63u);
                                eng->hdr_vfs_seen[uvi >> 6] |= vb;
                                if (ce->pragma_once)
                                {
                                    eng->hdr_vfs_po[uvi >> 6] |= vb;
                                }
                            }
                        }
                    }
                    if (!is_next && eng->hdr_cache_count > prev_cnt && pushed_hdr_idx >= 0)
                    {
                        const WfHdrCacheEntry* const ce = &eng->hdr_cache[pushed_hdr_idx];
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
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_handle_include_ip_cold(WfEngine* eng, WfHdrIncPoint* ip)
{
    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
    {
        (void)wf_hdr_rec_note_include_cold(eng, ip->q, ip->next, ip->is_next != 0u);
    }
    const uint64_t r = wf_pp_handle_include_impl_cold(eng, ip->q, ip->next, ip->is_next != 0u, ip);
    wf_hdr_rec_resume_check(eng);
    return r;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_handle_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next)
{
    WfHdrIncPoint* const ip = wf_hdr_rec_note_include_cold(eng, q, next, is_next);
    const uint64_t r = wf_pp_handle_include_impl_cold(eng, q, next, is_next, ip);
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
        if (BUSTER_UNLIKELY(eng->cond_active_cidx < BUSTER_WF_CH_MAX &&
                             eng->inc_depth == (uint32_t)eng->cond_active_inc_depth))
        {
            const uint32_t cidx = eng->cond_active_cidx;
            if (eng->hdr_pool != NULL && cidx < eng->hdr_pool->cond_count)
            {
                const WfCondHeader* const ch = &eng->hdr_pool->conds[cidx];
                if (BUSTER_UNLIKELY(eng->last_pre_ent != NULL && eng->pre_pool != NULL &&
                                    (eng->pre_pool->sticky.hwm.cond_ran_mask & (UINT32_C(1) << cidx)) != 0u))
                {
                    eng->pre_sticky_tainted = true;
                }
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
        if (__builtin_expect(eng->pp_if_depth != eng->inc_stack[eng->inc_depth].if_depth_base, 0))
        {
            // The file ends inside a conditional it opened (#5294); failing first keeps its recording from committing.
            wf_fail_cold(eng, "unterminated conditional directive");
        }
        if (eng->hdr_pool != NULL && eng->hdr_pool->rec_depth > 0u &&
            eng->hdr_pool->rec_stack[eng->hdr_pool->rec_depth - 1u].inc_depth == eng->inc_depth)
        {
            wf_hdr_rec_finish_cold(eng);
        }
        const WfIncFrame* const pop_fr = &eng->inc_stack[eng->inc_depth];
        if (BUSTER_UNLIKELY(eng->pp_if_depth != pop_fr->if_depth_base))
        {
            wf_hdr_guard_note_cold(eng, 0u, true, true);
        }
        else if (pop_fr->hdr_idx >= 0 && (uint32_t)pop_fr->hdr_idx < eng->hdr_cache_count)
        {
            WfHdrCacheEntry* const pce = &eng->hdr_cache[pop_fr->hdr_idx];
            if (!pce->guard_checked && pce->guard_endif_pos == 0u)
            {
                pce->guard_endif_pos = UINT32_MAX;
            }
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

// `#pragma pack`'s operand, from p just after `pack` to next: its WF_TOK_PRAGMA_PACK code (op << 16 | value), or
// UINT32_MAX when there is no `(`. Shared by the directive and the _Pragma operator (#5303).
BUSTER_WF_WARM_FE
static uint32_t wf_pp_pragma_pack_code_cold(WfEngine* eng, uint64_t p, uint64_t next)
{
    const uint8_t* const src = eng->src;
    uint32_t code = UINT32_MAX;
    p = wf_pp_skip_ws(src, p, next);
    if (!(p >= next || src[p] != '('))
    {
        p += 1u;
        uint64_t end_p = p;
        while (end_p < next && src[end_p] != ')' && src[end_p] != '\n')
        {
            end_p += 1u;
        }
        WfPpTok raw[16];
        WfPpTok exp[16];
        const uint32_t nr = wf_pp_lex_buffer_cold(eng, src + p, (uint32_t)(end_p - p), (uint32_t)p, false, raw, 16u);
        const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 16u, false, NULL, NULL);
        uint32_t op = 0u;
        uint32_t val = 0u;
        if (ne > 0u)
        {
            uint32_t idx = 0u;
            if (exp[0].kind == WF_TOK_IDENT && exp[0].data < BUSTER_WF_MAX_IDENTS)
            {
                const uint32_t sl = eng->ident_str_len[exp[0].data];
                const uint8_t* const sp = wf_ident_ptr(eng, exp[0].data);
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
        code = (op << 16) | (val & 0xffffu);
    }
    return code;
}

// Pragmas that change the object (#5303), with the keyword at kw_s (kw_len bytes) and its operands from p to next.
// `weak NAME` returns a WF_TOK_PRAGMA_PACK coded BUSTER_WF_PRAGMA_WEAK_BIT | id; `GCC visibility push(v)` and `pop`
// return BUSTER_WF_PRAGMA_VIS_BIT | op | v (op 1 push, 2 pop; v STV_DEFAULT, STV_HIDDEN or STV_PROTECTED; clang maps
// `internal` to STV_HIDDEN). Lowering takes both in token order where it takes a pack. Clang's result for a weak NAME
// depends on what of NAME was emitted before the pragma, so lowering takes it only before any declaration of NAME and
// fails the compile otherwise; `weak NAME = ALIAS` fails too. `redefine_extname`, `ms_struct on`, `clang section` and
// `clang attribute` fail the compile, naming the pragma. Returns 0 for every pragma ignored here.
BUSTER_WF_COLD
static uint32_t wf_pp_pragma_object_cold(WfEngine* eng, uint64_t kw_s, uint32_t kw_len, uint64_t p, uint64_t next)
{
    const uint8_t* const src = eng->src;
    uint32_t code = 0u;
    p = wf_pp_skip_ws(src, p, next);
    const uint64_t ns = p;
    while (p < next && wf_pp_is_ident_cont(src[p]))
    {
        p += 1u;
    }
    const uint32_t nlen = (uint32_t)(p - ns);
    const uint64_t after = wf_pp_skip_ws(src, p, next);
    if (kw_len == 4u && memcmp(src + kw_s, "weak", 4u) == 0)
    {
        if (nlen == 0u)
        {
            wf_fail_cold(eng, "#pragma weak takes a name");
        }
        else if (after < next && src[after] == '=')
        {
            wf_fail_cold(eng, "#pragma weak NAME = ALIAS is not supported");
        }
        else
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_hdr_rec_abort_cold(eng);
            }
            eng->pp_dyn_unit_bound = true;
            code = BUSTER_WF_PRAGMA_WEAK_BIT | wf_pp_intern_raw(eng, src + ns, nlen);
        }
    }
    else if (kw_len == 3u && memcmp(src + kw_s, "GCC", 3u) == 0 && nlen == 10u && memcmp(src + ns, "visibility", 10u) == 0)
    {
        uint64_t v = after;
        const uint64_t vs = v;
        while (v < next && wf_pp_is_ident_cont(src[v]))
        {
            v += 1u;
        }
        const uint32_t vlen = (uint32_t)(v - vs);
        if (vlen == 3u && memcmp(src + vs, "pop", 3u) == 0)
        {
            if (wf_pp_skip_ws(src, v, next) == next)
            {
                code = BUSTER_WF_PRAGMA_VIS_BIT | (BUSTER_WF_PRAGMA_VIS_POP << 16);
            }
        }
        else if (vlen == 4u && memcmp(src + vs, "push", 4u) == 0)
        {
            uint64_t a = wf_pp_skip_ws(src, v, next);
            if (a < next && src[a] == '(')
            {
                a = wf_pp_skip_ws(src, a + 1u, next);
                const uint64_t is = a;
                while (a < next && wf_pp_is_ident_cont(src[a]))
                {
                    a += 1u;
                }
                const uint32_t ilen = (uint32_t)(a - is);
                uint8_t vis = 0u;
                bool known = true;
                if (ilen == 7u && memcmp(src + is, "default", 7u) == 0)
                {
                    vis = STV_DEFAULT;
                }
                else if ((ilen == 6u && memcmp(src + is, "hidden", 6u) == 0) ||
                         (ilen == 8u && memcmp(src + is, "internal", 8u) == 0))
                {
                    vis = STV_HIDDEN;
                }
                else if (ilen == 9u && memcmp(src + is, "protected", 9u) == 0)
                {
                    vis = STV_PROTECTED;
                }
                else
                {
                    known = false;
                }
                const uint64_t close = wf_pp_skip_ws(src, a, next);
                // Clang ignores a visibility pragma missing ')', naming an unknown visibility, or trailing tokens.
                if (known && close < next && src[close] == ')' && wf_pp_skip_ws(src, close + 1u, next) == next)
                {
                    code = BUSTER_WF_PRAGMA_VIS_BIT | (BUSTER_WF_PRAGMA_VIS_PUSH << 16) | (uint32_t)vis;
                }
            }
        }
    }
    else if (kw_len == 16u && memcmp(src + kw_s, "redefine_extname", 16u) == 0)
    {
        wf_fail_cold(eng, "#pragma redefine_extname is not supported");
    }
    else if (kw_len == 9u && memcmp(src + kw_s, "ms_struct", 9u) == 0 && !(nlen == 3u && memcmp(src + ns, "off", 3u) == 0) &&
             !(nlen == 5u && memcmp(src + ns, "reset", 5u) == 0))
    {
        wf_fail_cold(eng, "#pragma ms_struct is not supported");
    }
    else if (kw_len == 5u && memcmp(src + kw_s, "clang", 5u) == 0 &&
             ((nlen == 7u && memcmp(src + ns, "section", 7u) == 0) || (nlen == 9u && memcmp(src + ns, "attribute", 9u) == 0)))
    {
        wf_fail_cold(eng, "#pragma clang section and #pragma clang attribute are not supported");
    }
    return code;
}

// The _Pragma operator's operand (#5303): the string literal at src offset d is destringized (C17 6.10.9: the prefix and
// quotes dropped, \" and \\ turned into " and \) and taken as a #pragma line. Returns a pack's WF_TOK_PRAGMA_PACK code,
// else UINT32_MAX. prev_kind is the token before the _Pragma: a pack takes effect where #pragma pack can, between
// declarations and statements. A pragma that acts on the preprocessor itself (once, push_macro, pop_macro) would act
// after this step's text was expanded, so it fails the compile; any other is ignored, as #pragma ignores it.
BUSTER_WF_COLD
static uint32_t wf_pp_pragma_operand_cold(WfEngine* eng, uint32_t d, uint8_t prev_kind, uint8_t* out_kind)
{
    uint32_t code = UINT32_MAX;
    *out_kind = WF_TOK_PRAGMA_PACK;
    const uint8_t* src = eng->src;
    while (src[d] != '"')
    {
        d += 1u;
    }
    const uint32_t end = (uint32_t)wf_scan_string(src, d, eng->src_arena_cap);
    uint8_t buf[1024];
    uint32_t n = 0u;
    uint32_t i = d + 1u;
    const uint32_t last = end > d + 1u ? end - 1u : d + 1u;
    while (i < last && n < sizeof(buf))
    {
        const bool esc = src[i] == '\\' && i + 1u < last && (src[i + 1u] == '"' || src[i + 1u] == '\\');
        buf[n] = src[i + (esc ? 1u : 0u)];
        n += 1u;
        i += esc ? 2u : 1u;
    }
    if (i < last)
    {
        wf_fail_cold(eng, "_Pragma operand longer than 1024 bytes");
    }
    else
    {
        const uint64_t q = wf_src_arena_copy_literal_cold(eng, buf, n, 0u);
        src = eng->src;
        const uint64_t qe = q + n;
        uint64_t k = wf_pp_skip_ws(src, q, qe);
        const uint64_t kw_s = k;
        while (k < qe && wf_pp_is_ident_cont(src[k]))
        {
            k += 1u;
        }
        const uint32_t kw_len = (uint32_t)(k - kw_s);
        if (kw_len == 4u && memcmp(src + kw_s, "pack", 4u) == 0)
        {
            code = wf_pp_pragma_pack_code_cold(eng, k, qe);
            if (code != UINT32_MAX && !(prev_kind == WF_TOK_SEMI || prev_kind == WF_TOK_LBRACE ||
                                        prev_kind == WF_TOK_RBRACE || prev_kind == WF_TOK_PRAGMA_PACK))
            {
                wf_fail_cold(eng, "_Pragma(\"pack\") inside a declaration or expression is not supported");
            }
        }
        else if ((kw_len == 4u && memcmp(src + kw_s, "once", 4u) == 0) ||
                 (kw_len == 10u && memcmp(src + kw_s, "push_macro", 10u) == 0) ||
                 (kw_len == 9u && memcmp(src + kw_s, "pop_macro", 9u) == 0))
        {
            wf_fail_cold(eng, "_Pragma(\"once\"), _Pragma(\"push_macro\") and _Pragma(\"pop_macro\") are not supported");
        }
        else
        {
            const uint32_t object_code = wf_pp_pragma_object_cold(eng, kw_s, kw_len, k, qe);
            if (object_code != 0u)
            {
                code = object_code;
                if (!(prev_kind == WF_TOK_SEMI || prev_kind == WF_TOK_LBRACE || prev_kind == WF_TOK_RBRACE ||
                      prev_kind == WF_TOK_PRAGMA_PACK))
                {
                    wf_fail_cold(eng, "_Pragma pragma that changes the object inside a declaration or expression is not supported");
                }
            }
        }
    }
    return code;
}

// The end of a PP step after a _Pragma expanded (#5303; pp_pragma_pending, tested once a step): each
// `WF_TOK_PRAGMA_OP ( string-literal )` in the tile's expanded part is taken out wherever it sits, so the text around it
// reads as if it weren't there, and a pack leaves its WF_TOK_PRAGMA_PACK in its place, in token order. One whose operand
// hasn't been lexed yet stays until a later step, and one still waiting at the unit's end fails there
// (wf_cond_check_eof). Returns r less the tokens taken out before it.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_pp_pragma_ops_cold(WfEngine* eng, uint32_t r)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const uint32_t limit = (eng->pp_deferred_macro && eng->pp_deferred_pos < count) ? eng->pp_deferred_pos : count;
    uint8_t* const k = tile->kind;
    uint32_t* const d = tile->data;
    uint8_t* const l = tile->tok_len;
    bool pending = false;
    uint32_t w = 0u;
    uint32_t r_out = r;
    uint32_t i = 0u;
    while (i < count)
    {
        uint32_t take = 0u;
        if (i < limit && k[i] == WF_TOK_PRAGMA_OP)
        {
            static const uint8_t want[3] = { WF_TOK_LPAREN, WF_TOK_STR, WF_TOK_RPAREN };
            uint32_t have = 0u;
            while (have < 3u && i + 1u + have < limit && k[i + 1u + have] == want[have])
            {
                have += 1u;
            }
            if (have == 3u)
            {
                uint8_t ok_kind = 0u;
                const uint32_t code = wf_pp_pragma_operand_cold(eng, d[i + 2u], w > 0u ? k[w - 1u] : WF_TOK_SEMI, &ok_kind);
                take = 4u;
                if (code != UINT32_MAX)
                {
                    k[w] = ok_kind;
                    d[w] = code;
                    l[w] = 0u;
                    w += 1u;
                    take = 3u;
                    i += 1u;
                }
            }
            else if (i + 1u + have < limit)
            {
                wf_fail_cold(eng, "_Pragma takes a parenthesized string literal");
            }
            else
            {
                pending = true;
            }
        }
        if (take != 0u)
        {
            r_out -= (i < r) ? take : 0u;
            i += take;
        }
        else
        {
            k[w] = k[i];
            d[w] = d[i];
            l[w] = l[i];
            w += 1u;
            i += 1u;
        }
    }
    const uint32_t removed = count - w;
    tile->count = w;
    memset(k + w, 0, BUSTER_WF_TILE_PAD);
    if (eng->pp_deferred_macro && eng->pp_deferred_pos >= limit)
    {
        eng->pp_deferred_pos -= removed;
    }
    eng->pp_pragma_pending = pending;
    return r_out;
}

BUSTER_WF_WARM_FE
static void wf_pp_handle_pragma_cold(WfEngine* eng, uint64_t q, uint64_t next)
{
    const uint8_t* const src = eng->src;
    uint64_t p = wf_pp_skip_ws(src, q, next);
    const uint64_t kw_s = p;
    while (p < next && wf_pp_is_ident_cont(src[p]))
    {
        p += 1u;
    }
    const uint32_t kw_len = (uint32_t)(p - kw_s);

    if (kw_len == 4u && memcmp(src + kw_s, "once", 4u) == 0)
    {
        const int32_t hidx = eng->inc_stack[eng->inc_depth].hdr_idx;
        if (hidx >= 0 && (uint32_t)hidx < eng->hdr_cache_count)
        {
            if ((uint32_t)hidx < eng->pre_hwm_hdr)
            {
                eng->pre_mut_mask |= BUSTER_WF_PMUT_HDR_CACHE;
            }
            eng->hdr_cache[hidx].pragma_once = true;
            const int16_t vi = eng->hdr_cache[hidx].vfs_idx;
            if (vi >= 0 && vi < 1024)
            {
                eng->hdr_vfs_po[(uint32_t)vi >> 6] |= UINT64_C(1) << ((uint32_t)vi & 63u);
            }
        }
    }
    else
    {
        if ((kw_len == 10u && memcmp(src + kw_s, "push_macro", 10u) == 0) ||
            (kw_len == 9u && memcmp(src + kw_s, "pop_macro", 9u) == 0))
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_hdr_rec_abort_cold(eng);
            }
            const bool is_push = (kw_len == 10u);
            while (p < next && src[p] != '"')
            {
                p += 1u;
            }
            if (p < next)
            {
                p += 1u;
                const uint64_t ns = p;
                while (p < next && src[p] != '"' && src[p] != '\n')
                {
                    p += 1u;
                }
                const uint32_t nlen = (uint32_t)(p - ns);
                if (nlen != 0u)
                {
                    const uint32_t id = wf_pp_intern_raw(eng, src + ns, nlen);
                    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
                    {
                        if (is_push)
                        {
                            if (BUSTER_LIKELY(eng->pp_macro_sp < BUSTER_WF_MAX_PUSH_MACROS))
                            {
                                WfMacroSaved sv;
                                memset(&sv, 0, sizeof(sv));
                                sv.ident_id = id;
                                sv.was_defined = wf_pp_id_is_defined(eng, id);
                                const uint32_t mid = eng->macro_of_ident[id];
                                if (sv.was_defined && mid != 0u)
                                {
                                    sv.saved = eng->macros[mid];
                                }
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
                                    if (sv.was_defined)
                                    {
                                        wf_pp_install_macro_struct(eng, id, &sv.saved, false);
                                    }
                                    else
                                    {
                                        wf_pp_undef_id(eng, id);
                                    }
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
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_abort_cold(eng);
                }
                const uint32_t code = wf_pp_pragma_pack_code_cold(eng, p, next);
                if (code != UINT32_MAX)
                {
                    if (BUSTER_LIKELY(eng->tile != NULL && eng->tile->count < BUSTER_WF_TILE_MAX))
                    {
                        const uint32_t ti = eng->tile->count++;
                        eng->tile->kind[ti] = WF_TOK_PRAGMA_PACK;
                        eng->tile->tok_len[ti] = 0u;
                        eng->tile->data[ti] = code;
                    }
                    else if (eng->tile != NULL)
                    {
                        wf_fail_cold(eng, "tile token capacity exceeded at pragma pack");
                    }
                }
            }
            else
            {
#if BUSTER_WF_OPT
                if (kw_len == 4u && memcmp(src + kw_s, "STDC", 4u) == 0)
                {
                    const uint32_t scode = wf_opt_pragma_stdc_code_cold(eng, p, next);
                    if (scode != 0u && eng->tile != NULL)
                    {
                        if (BUSTER_LIKELY(eng->tile->count < BUSTER_WF_TILE_MAX))
                        {
                            const uint32_t ti = eng->tile->count++;
                            eng->tile->kind[ti] = WF_TOK_PRAGMA_PACK;
                            eng->tile->tok_len[ti] = 0u;
                            eng->tile->data[ti] = scode;
                        }
                        else
                        {
                            wf_fail_cold(eng, "tile token capacity exceeded at pragma STDC");
                        }
                    }
                }
                else
#endif
                {
                    const uint32_t code = wf_pp_pragma_object_cold(eng, kw_s, kw_len, p, next);
                    if (code != 0u)
                    {
                        if (BUSTER_LIKELY(eng->tile != NULL && eng->tile->count < BUSTER_WF_TILE_MAX))
                        {
                            const uint32_t ti = eng->tile->count++;
                            eng->tile->kind[ti] = WF_TOK_PRAGMA_PACK;
                            eng->tile->tok_len[ti] = 0u;
                            eng->tile->data[ti] = code;
                        }
                        else if (eng->tile != NULL)
                        {
                            wf_fail_cold(eng, "tile token capacity exceeded at pragma object");
                        }
                    }
                }
            }
        }
    }
}

// Parses text[0..len) as a nonempty decimal digit sequence into *out (#5448).
BUSTER_WF_COLD
static bool wf_pp_line_digits_cold(const uint8_t* text, uint32_t len, int32_t* out)
{
    bool ok = len != 0u;
    uint64_t val = 0u;
    for (uint32_t i = 0u; ok && i < len; i += 1u)
    {
        if ((uint8_t)(text[i] - '0') > 9u)
        {
            ok = false;
        }
        else
        {
            val = val * 10u + (uint64_t)(text[i] - '0');
            if (val > (uint64_t)INT32_MAX)
            {
                val = (uint64_t)INT32_MAX;
            }
        }
    }
    if (ok)
    {
        *out = (int32_t)val;
    }
    return ok;
}

// A C #line operand is a decimal digit sequence, not a C integer constant (#5448): validate and parse the expanded
// token's whole spelling, including long leading-zero spellings that do not fit a small scratch buffer.
BUSTER_WF_COLD
static bool wf_pp_line_number_cold(WfEngine* eng, const WfPpTok* t, int32_t* out)
{
    bool ok = false;
    if (t->kind == WF_TOK_SPELL)
    {
        const uint8_t* const src = eng->src;
        const uint64_t lim = eng->src_arena_cap;
        if (t->data < lim)
        {
            uint64_t p = t->data;
            while (p < lim && (uint8_t)(src[p] - '0') <= 9u)
            {
                p += 1u;
            }
            const uint32_t len = (uint32_t)(p - t->data);
            const bool whole = p >= lim || (wf_ident_char_lut[src[p]] == 0u && src[p] != '.' && src[p] != '$');
            ok = whole && wf_pp_line_digits_cold(src + t->data, len, out);
        }
    }
    else if (t->kind == WF_TOK_PP_NUMBER)
    {
        const uint32_t id = t->data;
        if (id != 0u && id < BUSTER_WF_MAX_IDENTS)
        {
            ok = wf_pp_line_digits_cold(wf_ident_ptr(eng, id), (uint32_t)eng->ident_str_len[id], out);
        }
    }
    else if (t->kind == WF_TOK_INT || t->kind == WF_TOK_INT64)
    {
        uint8_t sp[64];
        const uint32_t sl = wf_pp_spell_tok_cold(eng, t, sp, (uint32_t)sizeof(sp) - 1u);
        ok = sl != 0u && sl < sizeof(sp) - 1u && wf_pp_line_digits_cold(sp, sl, out);
    }
    return ok;
}

BUSTER_WF_WARM_FE
static void wf_pp_handle_line_cold(WfEngine* eng, uint64_t q, uint64_t next)
{
    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
    {
        wf_hdr_rec_abort_cold(eng);
    }
    uint8_t sbuf[1024 + 64];
    const uint32_t sl = wf_pp_copy_spliced_cold(eng->src, q, next, sbuf, 1024u);
    WfPpTok raw[64];
    WfPpTok exp[64];
    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)q, false, raw, 64u);
    const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 64u, false, NULL, NULL);
    const bool stray = BUSTER_UNLIKELY(eng->saw_stray) && wf_pp_reject_stray_tokens_cold(eng, exp, ne);
    if (!stray && ne != 0u)
    {
        WfIncFrame* const fr = &eng->inc_stack[eng->inc_depth];
        int32_t line_num = 0;
        if (wf_pp_line_number_cold(eng, &exp[0], &line_num))
        {
            fr->line_off = (uint32_t)next;
            fr->line_num = line_num;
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
            if (BUSTER_UNLIKELY(eng->hdr_rec_active && is_next && eng->hdr_rec != NULL))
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
                uint32_t dir_idx = UINT32_MAX;
                result = wf_pp_resolve_include_cold(eng, name, is_angled, is_next, resolved, (uint32_t)sizeof(resolved), &dir_idx) ? 1 : 0;
                if (BUSTER_UNLIKELY(result != 0 && eng->dep_track))
                {
                    wf_dep_note_probe_cold(eng, resolved, dir_idx);
                }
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
    __builtin_assume(cap != 0u);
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
            if (q < nin && in[q].kind == WF_TOK_LPAREN)
            {
                parens = true;
                q += 1u;
            }
            int64_t val = 0;
            if (q < nin && (in[q].kind == WF_TOK_IDENT || in[q].kind == WF_TOK_MACRO_IDENT ||
                            (in[q].kind >= WF_TOK_KW_FIRST && in[q].kind <= WF_TOK_KW_LAST)))
            {
                val = wf_pp_id_is_defined(eng, in[q].data) ? 1 : 0;
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_dep_id_cold(eng, in[q].data, val != 0 ? 2u : 0u, 0u);
                }
                q += 1u;
            }
            if (parens && q < nin && in[q].kind == WF_TOK_RPAREN)
            {
                q += 1u;
            }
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
                if (in[q].kind == WF_TOK_LPAREN)
                {
                    dp += 1u;
                }
                else if (in[q].kind == WF_TOK_RPAREN)
                {
                    dp -= 1u;
                    if (dp == 0u)
                    {
                        break;
                    }
                }
                q += 1u;
            }
            const int64_t val = wf_pp_eval_has_query_cold(eng, d, in, as, q);
            if (q < nin && in[q].kind == WF_TOK_RPAREN)
            {
                q += 1u;
            }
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
            if (op == 20u)
            {
                a.v = (a.v == 0) ? 1 : 0;
                a.uns = false;
            }
            else if (op == 21u)
            {
                a.v = ~a.v;
            }
            else if (op == 22u)
            {
                a.v = (int64_t)(-(uint64_t)a.v);
            }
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
                    case 1u:
                        r.v = (a.v != 0 || b.v != 0) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 2u:
                        r.v = (a.v != 0 && b.v != 0) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 3u:  r.v = a.v | b.v; break;
                    case 4u:  r.v = a.v ^ b.v; break;
                    case 5u:  r.v = a.v & b.v; break;
                    case 6u:
                        r.v = (a.v == b.v) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 7u:
                        r.v = (a.v != b.v) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 8u:
                        r.v = (u ? ((uint64_t)a.v < (uint64_t)b.v) : (a.v < b.v)) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 9u:
                        r.v = (u ? ((uint64_t)a.v <= (uint64_t)b.v) : (a.v <= b.v)) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 10u:
                        r.v = (u ? ((uint64_t)a.v > (uint64_t)b.v) : (a.v > b.v)) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 11u:
                        r.v = (u ? ((uint64_t)a.v >= (uint64_t)b.v) : (a.v >= b.v)) ? 1 : 0;
                        r.uns = false;
                        break;
                    case 12u:
                        r.v = (int64_t)((uint64_t)a.v << ((uint32_t)b.v & 63u));
                        r.uns = a.uns;
                        break;
                    case 13u:
                        r.v = a.uns ? (int64_t)((uint64_t)a.v >> ((uint32_t)b.v & 63u)) : (a.v >> ((uint32_t)b.v & 63u));
                        r.uns = a.uns;
                        break;
                    case 14u: r.v = (int64_t)((uint64_t)a.v + (uint64_t)b.v); break;
                    case 15u: r.v = (int64_t)((uint64_t)a.v - (uint64_t)b.v); break;
                    case 16u: r.v = (int64_t)((uint64_t)a.v * (uint64_t)b.v); break;
                    case 17u:
                        if (b.v == 0)
                        {
                            r.v = 0;
                        }
                        else if (u)
                        {
                            r.v = (int64_t)((uint64_t)a.v / (uint64_t)b.v);
                        }
                        else if (a.v == INT64_MIN && b.v == -1)
                        {
                            r.v = INT64_MIN;
                        }
                        else
                        {
                            r.v = a.v / b.v;
                        }
                        break;
                    case 19u:
                        if (b.v == 0)
                        {
                            r.v = 0;
                        }
                        else if (u)
                        {
                            r.v = (int64_t)((uint64_t)a.v % (uint64_t)b.v);
                        }
                        else if (a.v == INT64_MIN && b.v == -1)
                        {
                            r.v = 0;
                        }
                        else
                        {
                            r.v = a.v % b.v;
                        }
                        break;
                    default: break;
                }
                vs[vsp - 2u] = r;
                *vsp_io = vsp - 1u;
            }
        }
    }
}

// Tokens wf_pp_eval_if_cold holds in its stack buffers, and the depth of its operator and value stacks. A line of fewer
// bytes has fewer tokens and is evaluated there; a longer one in buffers mapped for it, a token per byte, so no part of
// it is dropped however long it is (#5364).
#define BUSTER_WF_IF_EVAL_TOKS 512u

typedef struct WfPpIfBufs WfPpIfBufs;
struct WfPpIfBufs
{
    uint8_t* sbuf;
    uint32_t scap;
    uint32_t cap;
    WfPpTok* raw;
    WfPpTok* pre;
    WfPpTok* exp;
    WfPpTok* fin;
    WfPpVal* vs;
    uint16_t* ops;
};

// The line [p, end) as tokens with its queries rewritten, in b's buffers; *out_m when a macro remains to expand.
static inline __attribute__((always_inline)) const WfPpTok* wf_pp_eval_if_lex(WfEngine* eng, uint64_t p, uint64_t end, const WfPpIfBufs* b,
                                                                             uint32_t* out_n, bool* out_m)
{
    const uint64_t raw_len = end > p ? (end - p) : 0u;
    WfPpTok* const raw = b->raw;
    WfPpTok* const pre = b->pre;
    const uint8_t* sptr = eng->src + p;
    uint32_t sl = (uint32_t)raw_len;
    if (raw_len > 0u && wf_pp_has_backslash_avx512(sptr, (uint32_t)raw_len))
    {
        sl = wf_pp_copy_spliced_cold(eng->src, p, end, b->sbuf, b->scap);
        sptr = b->sbuf;
    }

    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sptr, sl, (uint32_t)p, false, raw, b->cap);
    bool has_q = false;
    bool has_m = false;
    for (uint32_t i = 0u; i < nr; i += 1u)
    {
        const uint8_t k = raw[i].kind;
        if (k == WF_TOK_MACRO_IDENT)
        {
            has_m = true;
        }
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
        np = wf_pp_rewrite_if_queries_cold(eng, raw, nr, pre, b->cap);
        pre_ptr = pre;
        has_m = false;
        for (uint32_t i = 0u; i < np; i += 1u)
        {
            if (pre[i].kind == WF_TOK_MACRO_IDENT)
            {
                has_m = true;
                break;
            }
        }
    }
    if (BUSTER_UNLIKELY(eng->hdr_rec_active))
    {
        for (uint32_t i = 0u; i < np; i += 1u)
        {
            const uint8_t k = pre_ptr[i].kind;
            if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
            {
                const uint32_t d = pre_ptr[i].data;
                const bool is_mac = d < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[d >> 6] >> (d & 63u)) & 1u) != 0u);
                const uint32_t mid = is_mac ? eng->macro_of_ident[d] : 0u;
                if (mid != 0u)
                {
                    wf_hdr_rec_use_macro_cold(eng, mid);
                }
                else
                {
                    wf_hdr_rec_dep_id_cold(eng, d, 0u, 0u);
                }
            }
        }
    }
    *out_n = np;
    *out_m = has_m;
    return pre_ptr;
}

// Operator-precedence evaluation of n tokens; each push takes a token, so stacks of b->cap entries, as long as the
// token buffers, never overflow however deeply the line nests (#5374).
static inline __attribute__((always_inline)) int64_t wf_pp_eval_if_stacks(WfEngine* eng, const WfPpTok* fin, uint32_t nf, const WfPpIfBufs* b)
{
    WfPpVal* const vs = b->vs;
    uint16_t* const ops = b->ops;
    const uint32_t cap = b->cap;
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
                if (osp < cap)
                {
                    ops[osp++] = 0u; // lparen prec=0
                }
                continue;
            }
            if (k == WF_TOK_LNOT || k == WF_TOK_BITNOT || k == WF_TOK_MINUS || k == WF_TOK_PLUS)
            {
                const uint8_t uop = k == WF_TOK_LNOT ? 20u : (k == WF_TOK_BITNOT ? 21u : (k == WF_TOK_MINUS ? 22u : 23u));
                if (osp < cap)
                {
                    ops[osp++] = (uint16_t)((13u << 8) | uop);
                }
                continue;
            }
            WfPpVal v = { .v = 0, .uns = false };
            if (k == WF_TOK_INT)
            {
                // An int: a negative character constant of a macro body is an INT token (#5451).
                v.v = (int64_t)(int32_t)fin[i].data;
            }
            else if (k == WF_TOK_INT64 && fin[i].data < eng->i64_count)
            {
                v.v = (int64_t)eng->i64_pool[fin[i].data];
                v.uns = (eng->i64_type[fin[i].data] & BUSTER_WF_TY_UNSIGNED) != 0u;
            }
            else if (k == WF_TOK_SPELL)
            {
                v.v = wf_pp_spell_lit_value_cold(eng, fin[i].data);
            }
            // Any remaining identifier (undefined macro) evaluates to 0 per C17 6.10.1!
            if (vsp < cap)
            {
                vs[vsp++] = v;
            }
            want_val = false;
            continue;
        }

        if (k == WF_TOK_RPAREN)
        {
            while (osp > 0u && ops[osp - 1u] != 0u)
            {
                wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
            }
            if (osp > 0u)
            {
                osp -= 1u;
            }
            continue;
        }
        if (k == WF_TOK_QUESTION)
        {
            while (osp > 0u && (ops[osp - 1u] >> 8) > 2u)
            {
                wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
            }
            if (osp < cap)
            {
                ops[osp++] = (uint16_t)((2u << 8) | 18u); // ternary '?' marker
            }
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
            if (vsp > 0u)
            {
                vsp -= 1u;
            }
            want_val = true;
            continue;
        }

        uint8_t bop = 0u;
        uint8_t prec = 0u;
        switch (k)
        {
            case WF_TOK_LOR:
                bop = 1u;
                prec = 3u;
                break;
            case WF_TOK_LAND:
                bop = 2u;
                prec = 4u;
                break;
            case WF_TOK_BITOR:
                bop = 3u;
                prec = 5u;
                break;
            case WF_TOK_BITXOR:
                bop = 4u;
                prec = 6u;
                break;
            case WF_TOK_AMP:
                bop = 5u;
                prec = 7u;
                break;
            case WF_TOK_EQ:
                bop = 6u;
                prec = 8u;
                break;
            case WF_TOK_NE:
                bop = 7u;
                prec = 8u;
                break;
            case WF_TOK_LT:
                bop = 8u;
                prec = 9u;
                break;
            case WF_TOK_LE:
                bop = 9u;
                prec = 9u;
                break;
            case WF_TOK_GT:
                bop = 10u;
                prec = 9u;
                break;
            case WF_TOK_GE:
                bop = 11u;
                prec = 9u;
                break;
            case WF_TOK_SHL:
                bop = 12u;
                prec = 10u;
                break;
            case WF_TOK_SHR:
                bop = 13u;
                prec = 10u;
                break;
            case WF_TOK_PLUS:
                bop = 14u;
                prec = 11u;
                break;
            case WF_TOK_MINUS:
                bop = 15u;
                prec = 11u;
                break;
            case WF_TOK_STAR:
                bop = 16u;
                prec = 12u;
                break;
            case WF_TOK_SLASH:
                bop = 17u;
                prec = 12u;
                break;
            case WF_TOK_PERCENT:
                bop = 19u;
                prec = 12u;
                break;
            default: break;
        }
        if (bop == 0u)
        {
            break;
        }
        while (osp > 0u && (ops[osp - 1u] >> 8) >= prec)
        {
            wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
        }
        if (osp < cap)
        {
            ops[osp++] = (uint16_t)((prec << 8) | bop);
        }
        want_val = true;
    }

    while (osp > 0u)
    {
        const uint8_t op = (uint8_t)(ops[--osp] & 0xffu);
        if (op != 0u)
        {
            wf_pp_eval_apply_cold(vs, &vsp, op);
        }
    }
    return vsp > 0u ? vs[0].v : 0;
}

static int64_t wf_pp_eval_if_regrown_cold(WfEngine* eng, const WfPpTok* toks, uint32_t n, uint32_t counter);

// Expands the line's tokens when has_m and evaluates them. An expansion that fills b's buffers is expanded again
// into buffers as long as the expander's own when regrow (wf_pp_eval_if_regrown_cold), and fails the compile
// otherwise, as does a line longer than the expander takes when check_n: never a truncated condition (#5364).
static inline __attribute__((always_inline)) int64_t wf_pp_eval_if_expanded(WfEngine* eng, const WfPpTok* toks, uint32_t n, bool has_m,
                                                                           const WfPpIfBufs* b, bool regrow, bool check_n)
{
    const WfPpTok* fin = toks;
    uint32_t nf = n;
    bool regrown = false;
    int64_t result = 0;
    if (has_m)
    {
        const uint32_t counter = eng->pp_counter;
        const bool too_long = check_n && n > eng->pp_work_cap;
        const uint32_t ne = too_long ? 0u : wf_pp_expand_stream_cold(eng, toks, n, b->exp, b->cap, false, NULL, NULL);
        if (BUSTER_UNLIKELY(too_long || ne >= b->cap))
        {
            if (regrow && !too_long)
            {
                regrown = true;
                result = wf_pp_eval_if_regrown_cold(eng, toks, n, counter);
            }
            else
            {
                wf_fail_cold(eng, "#if line's macro expansion exceeds the preprocessor's token capacity");
            }
        }
        if (!regrown)
        {
            nf = wf_pp_rewrite_if_queries_cold(eng, b->exp, ne, b->fin, b->cap);
            fin = b->fin;
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                for (uint32_t i = 0u; i < nf; i += 1u)
                {
                    const uint8_t k = fin[i].kind;
                    if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
                    {
                        const uint32_t d = fin[i].data;
                        const bool is_mac = d < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[d >> 6] >> (d & 63u)) & 1u) != 0u);
                        const uint32_t mid = is_mac ? eng->macro_of_ident[d] : 0u;
                        if (mid != 0u)
                        {
                            wf_hdr_rec_use_macro_cold(eng, mid);
                        }
                        else
                        {
                            wf_hdr_rec_dep_id_cold(eng, d, 0u, 0u);
                        }
                    }
                }
            }
        }
    }
    if (!regrown)
    {
        if (BUSTER_UNLIKELY(eng->saw_stray && wf_pp_reject_stray_tokens_cold(eng, fin, nf)))
        {
            result = 0;
        }
        else
        {
            result = wf_pp_eval_if_stacks(eng, fin, nf, b);
        }
    }
    return result;
}

// An expansion that filled the stack buffers or a long line's: __COUNTER__ goes back to before it, and the tokens
// are expanded again into buffers of the expander's capacity and evaluated there.
BUSTER_WF_WARM_FE
static int64_t wf_pp_eval_if_regrown_cold(WfEngine* eng, const WfPpTok* toks, uint32_t n, uint32_t counter)
{
    int64_t result = 0;
    const size_t slots = (size_t)eng->pp_work_cap + 1u;
    const size_t map_len = slots * (2u * sizeof(WfPpTok) + sizeof(WfPpVal) + sizeof(uint16_t));
    void* const m = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED)
    {
        wf_fail_cold(eng, "no memory to evaluate a long #if line");
    }
    else
    {
        WfPpIfBufs b;
        b.sbuf = NULL;
        b.scap = 0u;
        b.cap = (uint32_t)slots;
        b.raw = NULL;
        b.pre = NULL;
        b.exp = (WfPpTok*)m;
        b.fin = b.exp + slots;
        b.vs = (WfPpVal*)(b.fin + slots);
        b.ops = (uint16_t*)(b.vs + slots);
        eng->pp_counter = counter;
        result = wf_pp_eval_if_expanded(eng, toks, n, true, &b, false, false);
        munmap(m, map_len);
    }
    return result;
}

// A line of BUSTER_WF_IF_EVAL_TOKS bytes or more, in buffers mapped for it: a token per byte, which no line can
// exceed, since splices only remove bytes and every token takes at least one (#5364).
BUSTER_WF_WARM_FE
static int64_t wf_pp_eval_if_long_cold(WfEngine* eng, uint64_t p, uint64_t end)
{
    int64_t result = 0;
    const uint64_t raw_len = end - p;
    const size_t slots = (size_t)raw_len + 1u;
    const size_t sbytes = (size_t)raw_len + 67u;
    const size_t map_len = slots * (4u * sizeof(WfPpTok) + sizeof(WfPpVal) + sizeof(uint16_t)) + sbytes + 64u;
    void* const m = raw_len < UINT32_MAX - 67u
                        ? mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0)
                        : MAP_FAILED;
    if (m == MAP_FAILED)
    {
        wf_fail_cold(eng, "no memory to evaluate a long #if line");
    }
    else
    {
        WfPpIfBufs b;
        b.cap = (uint32_t)slots;
        b.raw = (WfPpTok*)m;
        b.pre = b.raw + slots;
        b.exp = b.pre + slots;
        b.fin = b.exp + slots;
        b.vs = (WfPpVal*)(b.fin + slots);
        b.ops = (uint16_t*)(b.vs + slots);
        b.sbuf = (uint8_t*)(b.ops + slots);
        b.scap = (uint32_t)sbytes;
        uint32_t n = 0u;
        bool has_m = false;
        const WfPpTok* const toks = wf_pp_eval_if_lex(eng, p, end, &b, &n, &has_m);
        result = wf_pp_eval_if_expanded(eng, toks, n, has_m, &b, true, true);
        munmap(m, map_len);
    }
    return result;
}

// __COUNTER__ read by #if or #elif (#5317). Its value counts every expansion above the directive in source order, as
// clang's does, but the lexer evaluates a directive before the text it lexed ahead of it in the tile is expanded. So a
// directive that reads the counter while such text waits undoes its read, gives 0 and sets pp_if_counter_stop: its
// caller stops the lex at the directive's '#', as #define does, the text is expanded, and the directive is evaluated
// again first in the next lex, where nothing waits. Text alone, and a directive with nothing lexed before it, count
// as they did. The flat evaluator (wf_try_eval_if_flat) refuses dynamic macros, so every read comes here.
BUSTER_WF_WARM_FE
static int64_t wf_pp_eval_if_cold(WfEngine* eng, uint64_t p, uint64_t end)
{
    const uint32_t counter = eng->pp_counter;
    int64_t result = 0;
    if (BUSTER_UNLIKELY(end > p && end - p >= BUSTER_WF_IF_EVAL_TOKS))
    {
        result = wf_pp_eval_if_long_cold(eng, p, end);
    }
    else
    {
        // Fewer bytes than BUSTER_WF_IF_EVAL_TOKS: fewer tokens than the stack buffers hold.
        uint8_t sbuf[4096 + 64];
        WfPpTok raw[BUSTER_WF_IF_EVAL_TOKS];
        WfPpTok pre[BUSTER_WF_IF_EVAL_TOKS];
        WfPpTok exp[BUSTER_WF_IF_EVAL_TOKS];
        WfPpTok fin_buf[BUSTER_WF_IF_EVAL_TOKS];
        WfPpVal vs[BUSTER_WF_IF_EVAL_TOKS];
        uint16_t ops[BUSTER_WF_IF_EVAL_TOKS];
        WfPpIfBufs b;
        b.sbuf = sbuf;
        b.scap = 4096u;
        b.cap = BUSTER_WF_IF_EVAL_TOKS;
        b.raw = raw;
        b.pre = pre;
        b.exp = exp;
        b.fin = fin_buf;
        b.vs = vs;
        b.ops = ops;
        uint32_t n = 0u;
        bool has_m = false;
        const WfPpTok* const toks = wf_pp_eval_if_lex(eng, p, end, &b, &n, &has_m);
        result = wf_pp_eval_if_expanded(eng, toks, n, has_m, &b, true, false);
    }
    if (BUSTER_UNLIKELY(eng->pp_counter != counter) && eng->tile->count > eng->lex_start_count)
    {
        eng->pp_counter = counter;
        eng->pp_if_counter_stop = true;
        result = 0;
    }
    return result;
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
    if (t->tok == WF_IFX_SP_TABLE)
    {
        p = wf_ident_ptr(x->eng, t->id);
    }
    else if (t->tok == WF_IFX_SP_PASTE)
    {
        p = x->pbuf + t->u.s.off;
    }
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
static bool wf_ifx_from_pp(WfEngine* eng, uint8_t k, uint8_t fl, uint32_t d, WfIfxTok* o)
{
    bool ok = true;
    *o = wf_ifx_num(0, false);
    if (k == WF_TOK_INT)
    {
        // An INT token's value is an int: a negative character constant of a macro body is one (#5451).
        o->u.val = (int64_t)(int32_t)d;
    }
    else if (k == WF_TOK_SPELL)
    {
        o->u.val = wf_pp_spell_lit_value_cold(eng, d);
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
    for (uint32_t i = 0u; i < x->nhide; i += 1u)
    {
        h = h || x->hide[i] == mid;
    }
    return h;
}

static inline bool wf_ifx_push(WfIfxTok* out, uint32_t* n, const WfIfxTok* t)
{
    const bool ok = *n < BUSTER_WF_IFX_MAX_TOKS;
    if (ok)
    {
        out[(*n)++] = *t;
    }
    return ok;
}

static bool wf_ifx_expand(WfIfx* x, const WfIfxTok* toks, uint32_t n, WfIfxTok* out, uint32_t* nout, bool keep_fn_names, uint32_t depth);

// `defined` at toks[i]: writes 0 or 1 and the index after its operand. False to refuse.
static bool wf_ifx_defined(WfIfx* x, const WfIfxTok* toks, uint32_t n, uint32_t i, int64_t* val, uint32_t* next)
{
    WfEngine* const eng = x->eng;
    uint32_t j = i + 1u;
    const bool parens = j < n && toks[j].kind == WF_IFX_OP && toks[j].tok == WF_TOK_LPAREN;
    if (parens)
    {
        j += 1u;
    }
    bool ok = j < n && toks[j].kind == WF_IFX_ID;
    if (ok)
    {
        const WfIfxTok* const t = &toks[j];
        if (t->tok == WF_IFX_SP_TABLE)
        {
            const bool d = wf_pp_id_is_defined(eng, t->id);
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_hdr_rec_dep_id_cold(eng, t->id, d ? 2u : 0u, 0u);
            }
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
        if (t->kind == WF_IFX_OP && t->tok == WF_TOK_LPAREN)
        {
            pd += 1u;
        }
        else if (t->kind == WF_IFX_OP && t->tok == WF_TOK_RPAREN && pd > 0u)
        {
            pd -= 1u;
        }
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
    if (ok && closed && m->param_count == 0u && na == 1u && as[0] == ae[0])
    {
        na = 0u;
    }
    ok = ok && closed && na == (uint32_t)m->param_count;
    if (BUSTER_UNLIKELY(ok && eng->hdr_rec_active))
    {
        wf_hdr_rec_use_macro_cold(eng, mid);
    }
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
                    for (uint32_t k = as[pi]; ok && k < ae[pi]; k += 1u)
                    {
                        ok = wf_ifx_push(sub, &ns, &toks[k]);
                    }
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
    if (sub != NULL)
    {
        wf_ifx_give(x, BUSTER_WF_IFX_MAX_TOKS);
    }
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
            if (hash == 0u)
            {
                hash = t.u.s.len <= 24u ? wf_hash_24_u32(name, t.u.s.len) : wf_hash_long(name, t.u.s.len);
            }
        }
        ok = id == 0u || (id != eng->has_builtin_id && id != eng->has_attribute_id && id != eng->has_feature_id &&
                          id != eng->has_extension_id && id != eng->has_include_id && id != eng->has_include_next_id &&
                          id != eng->defined_ident_id);
        if (!ok)
        {
            break;
        }
        const bool is_mac = id != 0u && id < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        const uint32_t mid = is_mac ? eng->macro_of_ident[id] : 0u;
        WfIfxTok zero = wf_ifx_num(0, false);
        if (mid == 0u)
        {
            // Not a macro: 0, unless defined some other way (a builtin name), which the general evaluator decides.
            ok = !wf_pp_id_is_defined(eng, id);
            if (BUSTER_UNLIKELY(eng->pre_pool != NULL && (eng->inc_depth > 0u || eng->pre_capturing)))
            {
                if (by_name)
                {
                    wf_pre_note_tested_cold(eng, name, t.u.s.len, hash);
                }
                else
                {
                    wf_pre_note_id_cold(eng, id, true);
                }
            }
            if (ok && BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                if (by_name)
                {
                    wf_hdr_rec_dep_cold(eng, name, t.u.s.len, hash, 0u, 0u);
                }
                else
                {
                    wf_hdr_rec_dep_id_cold(eng, id, 0u, 0u);
                }
            }
            ok = ok && wf_ifx_push(out, nout, &zero);
            i += 1u;
            continue;
        }
        WfMacro* const m = &eng->macros[mid];
        if (wf_ifx_hidden(x, mid))
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_hdr_rec_use_macro_cold(eng, mid);
            }
            ok = wf_ifx_push(out, nout, &zero);
            i += 1u;
            continue;
        }
        // An object-like macro whose body is a plain integer carries its value (BUSTER_WF_MAC_HAS_INT), even while
        // its body waits unparsed (WF_MAC_LAZY); other lazy macros are parsed as wf_pp_get_macro does.
        const bool int_val = (m->flags & BUSTER_WF_MAC_HAS_INT) != 0u && m->mac_kind != WF_MAC_FUNC &&
                             (m->mac_kind != WF_MAC_SINGLE || m->single_kind == WF_TOK_INT);
        if (!int_val && m->mac_kind == WF_MAC_LAZY)
        {
            wf_pp_materialize_macro_cold(eng, mid);
        }
        if (int_val || m->mac_kind == WF_MAC_SINGLE)
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                if (int_val && by_name)
                {
                    wf_hdr_rec_dep_cold(eng, name, t.u.s.len, hash, 1u, eng->macro_def_hash[mid]);
                }
                else
                {
                    wf_hdr_rec_use_macro_cold(eng, mid);
                }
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
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_hdr_rec_use_macro_cold(eng, mid);
            }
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
            if (body != NULL)
            {
                wf_ifx_give(x, m->tok_count);
            }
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
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_use_macro_cold(eng, mid);
                }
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
            while (k + 1u < n && !(s[k] == '*' && s[k + 1u] == '/'))
            {
                k += 1u;
            }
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
                while (d > i + 1u && (s[d - 1u] == 'l' || s[d - 1u] == 'L'))
                {
                    d -= 1u;
                }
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
                    if ((uint8_t)(ch - '0') <= 9u)
                    {
                        dv = (uint32_t)(ch - '0');
                    }
                    else if (base == 16u && (uint8_t)((ch | 0x20u) - 'a') <= 5u)
                    {
                        dv = (uint32_t)((ch | 0x20u) - 'a') + 10u;
                    }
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
            case '!':
                if (c1 == '=')
                {
                    t.tok = WF_TOK_NE;
                    w = 2u;
                }
                else
                {
                    t.tok = WF_TOK_LNOT;
                }
                break;
            case '=':
                if (c1 == '=')
                {
                    t.tok = WF_TOK_EQ;
                    w = 2u;
                }
                break;
            case '<':
                if (c1 == '<')
                {
                    t.tok = WF_TOK_SHL;
                    w = 2u;
                }
                else if (c1 == '=')
                {
                    t.tok = WF_TOK_LE;
                    w = 2u;
                }
                else
                {
                    t.tok = WF_TOK_LT;
                }
                break;
            case '>':
                if (c1 == '>')
                {
                    t.tok = WF_TOK_SHR;
                    w = 2u;
                }
                else if (c1 == '=')
                {
                    t.tok = WF_TOK_GE;
                    w = 2u;
                }
                else
                {
                    t.tok = WF_TOK_GT;
                }
                break;
            case '&':
                if (c1 == '&')
                {
                    t.tok = WF_TOK_LAND;
                    w = 2u;
                }
                else
                {
                    t.tok = WF_TOK_AMP;
                }
                break;
            case '|':
                if (c1 == '|')
                {
                    t.tok = WF_TOK_LOR;
                    w = 2u;
                }
                else
                {
                    t.tok = WF_TOK_BITOR;
                }
                break;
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
        case WF_TOK_LOR:
            op = 1u;
            p = 3u;
            break;
        case WF_TOK_LAND:
            op = 2u;
            p = 4u;
            break;
        case WF_TOK_BITOR:
            op = 3u;
            p = 5u;
            break;
        case WF_TOK_BITXOR:
            op = 4u;
            p = 6u;
            break;
        case WF_TOK_AMP:
            op = 5u;
            p = 7u;
            break;
        case WF_TOK_EQ:
            op = 6u;
            p = 8u;
            break;
        case WF_TOK_NE:
            op = 7u;
            p = 8u;
            break;
        case WF_TOK_LT:
            op = 8u;
            p = 9u;
            break;
        case WF_TOK_LE:
            op = 9u;
            p = 9u;
            break;
        case WF_TOK_GT:
            op = 10u;
            p = 9u;
            break;
        case WF_TOK_GE:
            op = 11u;
            p = 9u;
            break;
        case WF_TOK_SHL:
            op = 12u;
            p = 10u;
            break;
        case WF_TOK_SHR:
            op = 13u;
            p = 10u;
            break;
        case WF_TOK_PLUS:
            op = 14u;
            p = 11u;
            break;
        case WF_TOK_MINUS:
            op = 15u;
            p = 11u;
            break;
        case WF_TOK_STAR:
            op = 16u;
            p = 12u;
            break;
        case WF_TOK_SLASH:
            op = 17u;
            p = 12u;
            break;
        case WF_TOK_PERCENT:
            op = 19u;
            p = 12u;
            break;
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
            if (!int_val && m->mac_kind == WF_MAC_LAZY)
            {
                wf_pp_materialize_macro_cold(eng, mid);
            }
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
                    if (c == '(')
                    {
                        pd += 1u;
                    }
                    else if (c == ')')
                    {
                        pd -= 1u;
                        closed = pd == 0u;
                    }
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
        while (i < count && kinds[i] != WF_TOK_MACRO_IDENT)
        {
            i += 1u;
        }
        result = i;
    }
    return result;
}

BUSTER_WF_PRESERVE_WARM_FE
static uint32_t wf_pp_skip_balanced_parens(
    const uint8_t* kinds, uint32_t lparen_pos, uint32_t count)
{
    uint32_t q = lparen_pos + 1u;
    uint32_t pd = 1u;
    uint32_t res = UINT32_MAX;
    const __m512i v_lp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i v_rp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    while (q + 64u <= count && pd > 0u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(kinds + q));
        uint64_t mlp = (uint64_t)_mm512_cmpeq_epi8_mask(v, v_lp);
        uint64_t mrp = (uint64_t)_mm512_cmpeq_epi8_mask(v, v_rp);
        uint64_t both = mlp | mrp;
        while (both != 0u && pd > 0u)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(both);
            both &= both - 1u;
            if ((mlp >> b) & 1u)
            {
                pd += 1u;
            }
            else
            {
                pd -= 1u;
            }
            if (pd == 0u)
            {
                res = q + b + 1u;
            }
        }
        if (pd > 0u)
        {
            q += 64u;
        }
    }
    if (pd > 0u)
    {
        while (q < count && pd > 0u)
        {
            const uint8_t k = kinds[q++];
            if (k == WF_TOK_LPAREN)
            {
                pd += 1u;
            }
            else if (k == WF_TOK_RPAREN)
            {
                pd -= 1u;
            }
        }
        if (pd == 0u)
        {
            res = q;
        }
    }
    return res;
}

static inline __attribute__((always_inline)) uint32_t wf_pp_skip_balanced_parens_fast(
    const uint8_t* kinds, uint32_t lparen_pos, uint32_t count)
{
    const uint32_t q = lparen_pos + 1u;
    uint32_t res = UINT32_MAX;
    bool fast_hit = false;
    if (BUSTER_LIKELY(q < count))
    {
        const uint32_t rem = count - q;
        const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
        const __m512i v = _mm512_loadu_si512((const void*)(kinds + q));
        const uint64_t mrp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, v, _mm512_set1_epi8((char)WF_TOK_RPAREN));
        const uint64_t mlp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, v, _mm512_set1_epi8((char)WF_TOK_LPAREN));
        if (BUSTER_LIKELY(mrp != 0u))
        {
            const uint32_t rp = (uint32_t)__builtin_ctzll(mrp);
            if (BUSTER_LIKELY((mlp & ((UINT64_C(1) << rp) - 1u)) == 0u))
            {
                res = q + rp + 1u;
                fast_hit = true;
            }
        }
    }
    if (!fast_hit)
    {
        res = wf_pp_skip_balanced_parens(kinds, lparen_pos, count);
    }
    return res;
}

static inline uint8_t wf_pp_space_flag_at(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t ti)
{
    const uint8_t ck = kinds[ti];
    const uint8_t pk = kinds[ti - 1u];
    const uint32_t cur = datas[ti];
    const bool cur_stray = ck == WF_TOK_STRAY;
    const bool cur_off = cur_stray ? (cur > 0u && cur < eng->src_arena_used)
                                   : ((ck == WF_TOK_STR || (ck >= WF_TOK_LPAREN && ck <= WF_TOK_INC)) &&
                                      cur > eng->cur_src_start && cur < eng->cur_src_end);
    const uint32_t prev_pos = datas[ti - 1u];
    uint32_t prev_len = 0u;
    bool prev_off = false;
    if (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)
    {
        prev_len = wf_punct_tok_len(pk);
        prev_off = prev_len != 0u && prev_pos >= eng->cur_src_start && prev_pos < eng->cur_src_end &&
                   prev_pos + prev_len < eng->cur_src_end;
    }
    else if (pk == WF_TOK_STRAY)
    {
        prev_len = 1u;
        prev_off = prev_pos < eng->src_arena_used && prev_pos + 1u <= eng->src_arena_used;
    }
    else if (pk == WF_TOK_STR && prev_pos >= eng->cur_src_start && prev_pos < eng->cur_src_end)
    {
        prev_len = (uint32_t)(wf_scan_string(eng->src, prev_pos, eng->cur_src_end) - prev_pos);
        prev_off = prev_len != 0u && prev_pos + prev_len < eng->cur_src_end;
    }
    uint8_t res = BUSTER_WF_PP_SPACE;
    if (cur_off && prev_off)
    {
        res = (prev_pos + prev_len != cur) ? BUSTER_WF_PP_SPACE : 0u;
    }
    else if (cur_off)
    {
        const uint8_t b = eng->src[cur - 1u];
        res = (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') ? BUSTER_WF_PP_SPACE : 0u;
    }
    else if (prev_off)
    {
        const uint8_t b = eng->src[prev_pos + prev_len];
        res = (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') ? BUSTER_WF_PP_SPACE : 0u;
    }
    return res;
}

// wf_pp_space_flag_at for string literal token ti, whose spelling starts at its encoding prefix, before the quote its
// data names (#5448): `f(L"x")` stringizes as "f(L\"x\")" and `x L"y"` keeps its space.
BUSTER_WF_COLD
static uint8_t wf_pp_str_space_flag_cold(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t ti)
{
    uint8_t pre[2];
    const uint32_t plen = wf_pp_str_prefix_cold(eng, datas[ti], pre);
    uint8_t res = BUSTER_WF_PP_SPACE;
    if (plen == 0u)
    {
        res = wf_pp_space_flag_at(eng, kinds, datas, ti);
    }
    else
    {
        const uint32_t cur = datas[ti] - plen;
        const uint8_t pk = kinds[ti - 1u];
        const bool cur_off = cur > eng->cur_src_start && datas[ti] < eng->cur_src_end;
        uint32_t prev_len = 0u;
        bool prev_off = false;
        if (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)
        {
            prev_len = wf_punct_tok_len(pk);
            prev_off = prev_len != 0u && datas[ti - 1u] >= eng->cur_src_start && datas[ti - 1u] < eng->cur_src_end &&
                       datas[ti - 1u] + prev_len < eng->cur_src_end;
        }
        else if (pk == WF_TOK_STRAY)
        {
            prev_len = 1u;
            prev_off = datas[ti - 1u] < eng->src_arena_used && datas[ti - 1u] + 1u <= eng->src_arena_used;
        }
        else if (pk == WF_TOK_STR && datas[ti - 1u] >= eng->cur_src_start && datas[ti - 1u] < eng->cur_src_end)
        {
            prev_len = (uint32_t)(wf_scan_string(eng->src, datas[ti - 1u], eng->cur_src_end) - datas[ti - 1u]);
            prev_off = prev_len != 0u && datas[ti - 1u] + prev_len < eng->cur_src_end;
        }
        if (cur_off && prev_off)
        {
            res = (datas[ti - 1u] + prev_len != cur) ? BUSTER_WF_PP_SPACE : 0u;
        }
        else if (cur_off)
        {
            const uint8_t b = eng->src[cur - 1u];
            res = (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') ? BUSTER_WF_PP_SPACE : 0u;
        }
        else if (prev_off)
        {
            const uint8_t b = eng->src[datas[ti - 1u] + prev_len];
            res = (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') ? BUSTER_WF_PP_SPACE : 0u;
        }
    }
    return res;
}

// Out-of-line bulk 64-token AVX-512 SoA copy (keeps wf_pp_expand_subtile_cold compact in L1I!).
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

// Branchless inline AVX-512 SoA token copy for 1..64 tokens (exact masked stores, overlap-safe for dst < src).
static inline __attribute__((always_inline)) void wf_soa_copy_le64(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    if (BUSTER_LIKELY(n <= 16u))
    {
        if (BUSTER_LIKELY(n != 0u))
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
    if (BUSTER_LIKELY(n <= 64u))
    {
        wf_soa_copy_le64(dst_k, dst_d, src_k, src_d, n);
    }
    else
    {
        wf_soa_copy_large(dst_k, dst_d, src_k, src_d, n);
    }
}

BUSTER_WF_PRESERVE_WARM_FE
static void wf_soa_copy_warm(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    wf_soa_copy(dst_k, dst_d, src_k, src_d, n);
}

// The spelling of the integer constant at src[p] that starts with 0 (hex, binary or octal, C17 6.4.4.1), copied to
// dst, when it has no suffix and its value is val; else 0 (#5448). An INT token holds only the value, which spells
// such a constant differently: 0x10 is 16, 07 is 7.
BUSTER_WF_COLD
static uint32_t wf_pp_spell_int_src_cold(const uint8_t* src, uint64_t p, uint64_t hi, uint32_t val, uint8_t* dst, uint32_t cap)
{
    uint64_t end = p;
    while (end < hi && wf_ident_char_lut[src[end]] != 0u)
    {
        end += 1u;
    }
    uint32_t base = 8u;
    uint64_t i = p + 1u;
    if (src[p + 1u] == 'x' || src[p + 1u] == 'X')
    {
        base = 16u;
        i = p + 2u;
    }
    else if (src[p + 1u] == 'b' || src[p + 1u] == 'B')
    {
        base = 2u;
        i = p + 2u;
    }
    uint64_t v = 0u;
    bool ok = i < end && end < hi && src[end] != '.';
    for (; ok && i < end; i += 1u)
    {
        const uint8_t c = src[i];
        const uint32_t d = c >= '0' && c <= '9' ? (uint32_t)(c - '0') : (c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10u) : (c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10u) : 99u));
        ok = d < base && v <= UINT32_MAX;
        v = v * base + d;
    }
    uint32_t result = 0u;
    if (ok && v == (uint64_t)val && end - p <= cap)
    {
        memcpy(dst, src + p, (size_t)(end - p));
        result = (uint32_t)(end - p);
    }
    return result;
}

// The stringized spelling of WF_TOK_INT token ti when it is a character constant written in the current file right after
// the punctuator before it (#5448): `#` keeps its exact spelling, prefix and escapes included, with a `\` before each
// `\` and `"` (C17 6.10.3.2), where the token alone holds only the value. Returns 0 when that source text isn't a
// character constant of the token's value (a number, or a constant that came from elsewhere), and the caller spells
// the value as before. Runs only while stringizing an integer token (WF_TOK_INT, or WF_TOK_INT64 for a u, U or negative
// constant, #5419).
BUSTER_WF_COLD
static uint32_t wf_pp_spell_char_src_cold(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t ti,
                                          uint8_t* dst, uint32_t cap)
{
    uint32_t result = 0u;
    const uint32_t plen = ti > 0u ? wf_punct_tok_len(kinds[ti - 1u]) : 0u;
    const uint64_t hi = eng->cur_src_end;
    if (plen != 0u && datas[ti - 1u] >= eng->cur_src_start && (uint64_t)datas[ti - 1u] + plen < hi)
    {
        const uint8_t* const src = eng->src;
        uint64_t p = (uint64_t)datas[ti - 1u] + plen;
        bool skipping = true;
        while (skipping && p < hi)
        {
            const uint8_t c = src[p];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v')
            {
                p += 1u;
            }
            else if (c == '/' && p + 1u < hi && src[p + 1u] == '*')
            {
                p += 2u;
                while (p + 1u < hi && !(src[p] == '*' && src[p + 1u] == '/'))
                {
                    p += 1u;
                }
                p += 2u;
            }
            else
            {
                skipping = false;
            }
        }
        uint64_t q = p;
        if (q + 1u < hi && (src[q] == 'L' || src[q] == 'U' || src[q] == 'u') && src[q + 1u] == '\'')
        {
            q += 1u;
        }
        else if (q + 2u < hi && src[q] == 'u' && src[q + 1u] == '8' && src[q + 2u] == '\'')
        {
            q += 2u;
        }
        if (kinds[ti] == WF_TOK_INT && p + 1u < hi && src[p] == '0' && wf_ident_char_lut[src[p + 1u]] != 0u)
        {
            result = wf_pp_spell_int_src_cold(src, p, hi, datas[ti], dst, cap);
        }
        else if (q < hi && src[q] == '\'')
        {
            uint32_t cval = 0u;
            const uint64_t end = wf_scan_char(eng, src, q, hi, &cval);
            // A u or U constant, or a negative one, is a WF_TOK_INT64 whose pool entry holds the value (#5419).
            const bool pooled = kinds[ti] == WF_TOK_INT64;
            const uint32_t want = pooled ? (datas[ti] < eng->i64_count ? (uint32_t)eng->i64_pool[datas[ti]] : ~cval) : datas[ti];
            if (cval == want && end > q + 2u && src[end - 1u] == '\'')
            {
                uint32_t w = 0u;
                for (uint64_t j = p; j < end && w + 2u <= cap; j += 1u)
                {
                    if (src[j] == '\\' || src[j] == '"')
                    {
                        dst[w++] = '\\';
                    }
                    dst[w++] = src[j];
                }
                result = w;
            }
        }
    }
    return result;
}

// Direct SoA `#param` stringifier (matches wf_pp_stringify_cold byte-for-byte without WfPpTok AoS round-trip!).
BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint32_t wf_pp_stringify_soa_cold(
    WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t as, uint32_t ae, bool src_is_body)
{
    uint32_t res = UINT32_MAX;
    if (BUSTER_LIKELY(!(src_is_body && kinds != eng->pp_tok_kind && ae > as + 1u)))
    {
        uint8_t buf[4096];
        uint32_t w = 0u;
        buf[w++] = '"';
        for (uint32_t ti = as; ti < ae && w + 8u < sizeof(buf); ti += 1u)
        {
            const uint8_t k = kinds[ti];
            if (k == WF_TOK_PP_PLACEMARKER)
            {
                continue;
            }
            if (ti > as && w > 1u && buf[w - 1u] != ' ')
            {
                uint8_t sp_fl = 0u;
                if (src_is_body)
                {
                    sp_fl = eng->pp_tok_flags[ti] & BUSTER_WF_PP_SPACE;
                }
                else if (BUSTER_UNLIKELY(k == WF_TOK_STR))
                {
                    sp_fl = wf_pp_str_space_flag_cold(eng, kinds, datas, ti);
                }
                else
                {
                    sp_fl = wf_pp_space_flag_at(eng, kinds, datas, ti);
                }
                if (sp_fl != 0u)
                {
                    buf[w++] = ' ';
                }
            }
            const uint32_t rem = (uint32_t)sizeof(buf) - 4u - w;
            const uint8_t* direct_src = NULL;
            uint32_t direct_len = 0u;
            bool handled_direct = false;
            if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
            {
                const uint32_t id = datas[ti];
                handled_direct = true;
                if (id != 0u && id < BUSTER_WF_MAX_IDENTS)
                {
                    direct_src = wf_ident_ptr(eng, id);
                    direct_len = (uint32_t)eng->ident_str_len[id];
                }
            }
            else if (!src_is_body && k == WF_TOK_PP_NUMBER && datas[ti] < eng->src_arena_used)
            {
                handled_direct = true;
                direct_src = eng->src + datas[ti];
                direct_len = wf_pp_num_len_from_src(eng->src, datas[ti], eng->src_arena_used);
            }
            if (handled_direct)
            {
                const uint32_t dcap = rem < 1023u ? rem : 1023u;
                const uint32_t cp = direct_len < dcap ? direct_len : dcap;
                if (cp > 0u)
                {
                    wf_copy_small_16(buf + w, direct_src, cp);
                    w += cp;
                }
            }
            else
            {
                uint8_t sp[1024];
                uint32_t sl = 0u;
                // An INT64 spelled from its literal (#5448) may be a character constant, whose \ and " take a \.
                bool lit_raw = false;
                if (BUSTER_UNLIKELY(k == WF_TOK_INT || k == WF_TOK_INT64))
                {
                    sl = wf_pp_spell_char_src_cold(eng, kinds, datas, ti, sp, (uint32_t)sizeof(sp) - 1u);
                }
                if (sl == 0u)
                {
                    WfPpTok tmp = { .kind = k, .len = 0u, .flags = 0u, .hs_len = 0u, .data = datas[ti], .src_off = 0u, .hs_off = 0u };
                    sl = wf_pp_spell_tok_cold(eng, &tmp, sp, (uint32_t)sizeof(sp) - 1u);
                    lit_raw = k == WF_TOK_INT64 || k == WF_TOK_SPELL || k == WF_TOK_STRAY;
                }
                if (k == WF_TOK_STR || lit_raw)
                {
                    if (k == WF_TOK_STR)
                    {
                        w += wf_pp_str_prefix_cold(eng, datas[ti], buf + w);
                    }
                    for (uint32_t j = 0u; j < sl && w + 4u < sizeof(buf); j += 1u)
                    {
                        if (sp[j] == '\\' || sp[j] == '"')
                        {
                            buf[w++] = '\\';
                        }
                        buf[w++] = sp[j];
                    }
                }
                else
                {
                    const uint32_t cp = sl < rem ? sl : rem;
                    if (cp > 0u)
                    {
                        wf_copy_small_16(buf + w, sp, cp);
                        w += cp;
                    }
                }
            }
        }
        buf[w++] = '"';
        res = wf_src_arena_copy_literal_cold(eng, buf, w, 0u);
    }
    return res;
}

static inline uint32_t wf_pp_resolve_inv_soff(
    const WfEngine* eng, const WfTile* tile, uint32_t start_count,
    const uint8_t* out_k, const uint32_t* out_d, uint32_t out_n,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t src_base,
    uint32_t in_i, uint32_t src_end, uint32_t* dl_cursor, uint32_t* last_soff)
{
    const uint32_t orig_i = src_base + in_i;
    uint32_t res = *last_soff;
    bool found = false;
    while (*dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[*dl_cursor] < orig_i)
    {
        *dl_cursor += 1u;
    }
    if (*dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[*dl_cursor] == orig_i)
    {
        const uint32_t d_off = tile->dyn_line_off[*dl_cursor];
        if (d_off > *last_soff)
        {
            *last_soff = d_off;
        }
        res = d_off;
        found = true;
    }
    if (!found && in_i + 1u < src_end)
    {
        const uint8_t nk1 = src_k[in_i + 1u];
        const uint32_t nd1 = src_d[in_i + 1u];
        if ((nk1 == WF_TOK_STR || (nk1 >= WF_TOK_LPAREN && nk1 <= WF_TOK_INC)) &&
            nd1 >= eng->cur_src_start && nd1 < eng->cur_src_end)
        {
            if (nd1 > *last_soff)
            {
                *last_soff = nd1;
            }
            res = nd1;
            found = true;
        }
    }
    if (!found && out_n > start_count)
    {
        const uint32_t lb = (out_n > start_count + 16u) ? (out_n - 16u) : start_count;
        for (uint32_t bi = out_n; bi > lb; bi -= 1u)
        {
            const uint8_t pk = out_k[bi - 1u];
            const uint32_t pd = out_d[bi - 1u];
            if ((pk == WF_TOK_STR || (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)) &&
                pd >= eng->cur_src_start && pd < eng->cur_src_end)
            {
                if (pd > *last_soff)
                {
                    *last_soff = pd;
                }
                res = *last_soff;
                found = true;
                break;
            }
        }
    }
    if (!found)
    {
        res = *last_soff;
    }
    return res;
}

BUSTER_WF_WARM_FE
static const WfMacro* wf_pp_resolve_single_chain_cold(WfEngine* eng, const WfMacro* mac)
{
    uint32_t seen[8];
    uint32_t nseen = 0u;
    const WfMacro* cur = mac;
    const WfMacro* res = NULL;
    bool done = false;
    while (!done)
    {
        if (cur->mac_kind == WF_MAC_EMPTY || wf_pp_single_is_plain(eng, cur))
        {
            res = cur;
            done = true;
        }
        else if (cur->mac_kind != WF_MAC_SINGLE)
        {
            done = true;
        }
        else
        {
            const uint32_t next_id = cur->single_data;
            bool cyc = false;
            for (uint32_t si = 0u; si < nseen; si += 1u)
            {
                if (seen[si] == next_id)
                {
                    cyc = true;
                    break;
                }
            }
            if (cyc || nseen >= 8u)
            {
                done = true;
            }
            else
            {
                seen[nseen++] = cur->ident_id;
                const uint32_t nmid = eng->macro_of_ident[next_id];
                if (nmid == 0u)
                {
                    done = true;
                }
                else
                {
                    cur = wf_pp_get_macro(eng, nmid);
                }
            }
        }
    }
    return res;
}

static inline __attribute__((always_inline)) const WfMacro* wf_pp_resolve_single_fast(WfEngine* eng, const WfMacro* mac)
{
    const WfMacro* res = NULL;
    if (BUSTER_LIKELY(mac->mac_kind == WF_MAC_EMPTY || wf_pp_single_is_plain(eng, mac)))
    {
        res = mac;
    }
    else if (mac->mac_kind == WF_MAC_SINGLE)
    {
        res = wf_pp_resolve_single_chain_cold(eng, mac);
    }
    return res;
}

static inline void wf_pp_emit_dyn_soa(
    WfEngine* eng, uint8_t dyn_kind, uint32_t inv_soff, uint8_t* out_k, uint32_t* out_d, uint32_t out_n)
{
    WfMacro dm;
    dm.dyn_kind = dyn_kind;
    WfPpTok inv;
    memset(&inv, 0, sizeof(inv));
    inv.src_off = inv_soff;
    const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, &dm, &inv);
    out_k[out_n] = dt.kind;
    out_d[out_n] = dt.data;
}

BUSTER_WF_WARM_FE
static __attribute__((noinline)) bool wf_pp_fold_paste_flat(
    WfEngine* eng, WfFlatTok* buf, uint32_t n, uint32_t* out_n, bool* out_changed, bool* out_has_rt_paste, bool mark_raw_params)
{
    uint32_t w = 0u;
    uint32_t i = 0u;
    bool ok = true;
    while (i < n && ok)
    {
        if (i + 1u < n && buf[i + 1u].kind == WF_TOK_PP_PASTE)
        {
            uint32_t chain[32];
            uint32_t cn = 0u;
            chain[cn++] = i;
            uint32_t j = i + 1u;
            while (j + 1u < n && buf[j].kind == WF_TOK_PP_PASTE)
            {
                if (cn >= 32u)
                {
                    ok = false;
                    break;
                }
                chain[cn++] = j + 1u;
                j += 2u;
            }
            WfFlatTok acc[32];
            uint32_t an = 0u;
            for (uint32_t c = 0u; c < cn && ok; c += 1u)
            {
                WfFlatTok cur = buf[chain[c]];
                if (cur.kind == WF_TOK_PP_PLACEMARKER)
                {
                    continue;
                }
                if (cur.kind == WF_TOK_MACRO_IDENT && cur.pad == 0xffu)
                {
                    ok = false;
                    break;
                }
                if (an == 0u)
                {
                    acc[an++] = cur;
                    continue;
                }
                WfFlatTok* const prev = &acc[an - 1u];
                if (prev->kind != WF_TOK_PP_PARAM && prev->kind != WF_TOK_MACRO_IDENT &&
                    cur.kind != WF_TOK_PP_PARAM && cur.kind != WF_TOK_MACRO_IDENT)
                {
                    uint8_t pk = 0u;
                    uint8_t pl = 0u;
                    uint32_t pd = 0u;
                    if (!wf_pp_paste_pair_fast(eng, prev->kind, prev->len, prev->data,
                                               cur.kind, cur.len, cur.data, &pk, &pl, &pd))
                    {
                        WfPpTok tl = { .kind = prev->kind, .len = prev->len, .flags = 0u, .hs_len = 0u, .data = prev->data, .src_off = 0u, .hs_off = 0u };
                        WfPpTok tr = { .kind = cur.kind, .len = cur.len, .flags = 0u, .hs_len = 0u, .data = cur.data, .src_off = 0u, .hs_off = 0u };
                        const WfPpTok tp = wf_pp_paste_pair_cold(eng, &tl, &tr);
                        pk = tp.kind;
                        pl = tp.len;
                        pd = tp.data;
                    }
                    if (pk == WF_TOK_PP_PLACEMARKER)
                    {
                        an -= 1u;
                        *out_changed = true;
                        continue;
                    }
                    if (pk == WF_TOK_OTHER || pk == WF_TOK_PP_EMPTY || pk == WF_TOK_PP_NUMBER)
                    {
                        ok = false;
                        break;
                    }
                    if (pk == WF_TOK_MACRO_IDENT)
                    {
                        pk = wf_pp_base_kind_for_id(pd);
                    }
                    prev->kind = pk;
                    prev->len = pl;
                    prev->data = pd;
                    prev->hs_mask |= cur.hs_mask;
                    *out_changed = true;
                }
                else
                {
                    if (mark_raw_params)
                    {
                        if (prev->kind == WF_TOK_PP_PARAM)
                        {
                            prev->flags |= BUSTER_WF_PP_PARAM_RAW;
                        }
                        if (cur.kind == WF_TOK_PP_PARAM)
                        {
                            cur.flags |= BUSTER_WF_PP_PARAM_RAW;
                        }
                    }
                    acc[an++] = cur;
                }
            }
            if (ok)
            {
                if (an > 1u)
                {
                    *out_has_rt_paste = true;
                }
                for (uint32_t c = 0u; c < an; c += 1u)
                {
                    if (c > 0u)
                    {
                        buf[w++] = (WfFlatTok){ .kind = WF_TOK_PP_PASTE, .len = 2u, .flags = 0u, .pad = 0u, .hs_mask = 0u, .data = 0u };
                    }
                    buf[w++] = acc[c];
                }
                i = j;
            }
            continue;
        }
        if (buf[i].kind != WF_TOK_PP_PLACEMARKER && buf[i].kind != WF_TOK_PP_PASTE)
        {
            buf[w++] = buf[i];
        }
        i += 1u;
    }
    if (ok)
    {
        *out_n = w;
    }
    return ok;
}

// The whole hide set fits in two registers. Mask unused slots after combining
// the two match vectors so the 16th and 32nd insertions need no special case.
static inline uint32_t wf_pp_exp_matches(const uint32_t* exp_ids, uint32_t nexp, uint32_t sid)
{
    const __m512i id = _mm512_set1_epi32((int)sid);
    const uint32_t lo = _mm512_cmpeq_epi32_mask(_mm512_load_si512(exp_ids), id);
    const uint32_t hi = _mm512_cmpeq_epi32_mask(_mm512_load_si512(exp_ids + 16u), id);
    return _bzhi_u32(lo | (hi << 16), nexp);
}

// A pass only visits names. Extract the low byte of each three-dword record with two
// register permutes per 16 tokens. Both halves of pp_tmpl_buf hold 1024 records, so
// the last group can be read in full. At most i slots have been written before a
// group starting at i, leaving room for the unmasked store even on the last group.
BUSTER_WF_WARM_FE
static uint32_t wf_pp_flat_names(const WfFlatTok* cur, uint32_t n, uint32_t* positions)
{
    _Static_assert(sizeof(WfFlatTok) == 12 && offsetof(WfFlatTok, kind) == 0, "flat token layout");
    const __m512i stride = _mm512_setr_epi32(0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 42, 45);
    __m512i indices = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < n; i += 16u)
    {
        const uint8_t* const p = (const uint8_t*)(cur + i);
        const __m512i ab = _mm512_permutex2var_epi32(_mm512_load_si512(p), stride, _mm512_load_si512(p + 64u));
        const __m512i all = _mm512_mask_permutexvar_epi32(ab, 0xf800u, stride, _mm512_load_si512(p + 128u));
        const __m512i kinds = _mm512_and_si512(all, _mm512_set1_epi32(255));
        const __m512i offsets = _mm512_sub_epi32(kinds, _mm512_set1_epi32(WF_TOK_KW_FIRST));
        const __mmask16 keywords = _mm512_cmple_epu32_mask(offsets, _mm512_set1_epi32(WF_TOK_KW_LAST - WF_TOK_KW_FIRST));
        const __mmask16 names = keywords | _mm512_cmpeq_epi32_mask(kinds, _mm512_set1_epi32(WF_TOK_IDENT));
        const __mmask16 active = names & _mm512_cmplt_epu32_mask(indices, _mm512_set1_epi32((int)n));
        _mm512_storeu_si512(positions + count, _mm512_maskz_compress_epi32(active, indices));
        count += (uint32_t)__builtin_popcount(active);
        indices = _mm512_add_epi32(indices, _mm512_set1_epi32(16));
    }
    return count;
}

#define BUSTER_WF_CF_BLUE_PAINT 16u
#define BUSTER_WF_CF_VA_SPEC 32u

typedef struct WfPpVaDir WfPpVaDir;
struct WfPpVaDir
{
    uint32_t pdep_slot[8];
    uint32_t gen[8];
    uint16_t tmpl_idx[8];
    uint8_t cf_flags[8];
    uint8_t pad[8];
};
_Static_assert(sizeof(WfPpVaDir) == 3u * sizeof(WfPpTmpl), "WfPpVaDir must occupy 3 WfPpTmpl slots");

BUSTER_WF_COLD
static __attribute__((noinline)) uint32_t wf_pp_save_va_deps_cold(
    WfEngine* eng, const uint32_t* dep_ids, uint32_t dep_cnt, bool overflow, bool set_dep_bits)
{
    uint32_t slot = UINT32_MAX;
    if (!overflow && dep_cnt <= 255u)
    {
        if (dep_cnt == 0u)
        {
            slot = 0u;
        }
        else if (eng->pp_plan_dep_used + dep_cnt <= eng->pp_plan_dep_cap ||
                 wf_grow_pp_plan_deps_cold(eng, eng->pp_plan_dep_used + dep_cnt))
        {
            const uint32_t start = eng->pp_plan_dep_used;
            const uint32_t* const vers = eng->ident_mac_ver;
            WfPlanDep* const dst = eng->pp_plan_deps + start;
            if (set_dep_bits)
            {
                uint64_t* const dbits = eng->pp_plan_dep_bits;
                for (uint32_t i = 0u; i < dep_cnt; i += 1u)
                {
                    const uint32_t id = dep_ids[i];
                    dst[i] = (WfPlanDep){
                        .id = id,
                        .ver = vers[id],
                    };
                    dbits[id >> 6] |= UINT64_C(1) << (id & 63u);
                }
            }
            else
            {
                for (uint32_t i = 0u; i < dep_cnt; i += 1u)
                {
                    const uint32_t id = dep_ids[i];
                    dst[i] = (WfPlanDep){
                        .id = id,
                        .ver = vers[id],
                    };
                }
            }
            eng->pp_plan_dep_used = start + dep_cnt;
            slot = (start << 8) | dep_cnt;
        }
    }
    return slot;
}

BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_va_pdep_valid_cold(const WfEngine* eng, uint32_t pdep_slot)
{
    bool match = false;
    if (pdep_slot != UINT32_MAX)
    {
        match = true;
        if (pdep_slot != 0u)
        {
            const uint32_t s = pdep_slot >> 8;
            const uint32_t n = pdep_slot & 0xffu;
            const WfPlanDep* const deps = eng->pp_plan_deps + s;
            const uint32_t* const vers = eng->ident_mac_ver;
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                if (vers[deps[i].id] != deps[i].ver)
                {
                    match = false;
                    break;
                }
            }
        }
    }
    return match;
}

BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_va_pdep_disjoint_cold(
    const WfEngine* eng, uint32_t pdep_slot, const uint32_t* active_ids, uint32_t active_cnt)
{
    bool ok = true;
    if (active_cnt != 0u)
    {
        if (pdep_slot == UINT32_MAX)
        {
            ok = false;
        }
        else if (pdep_slot != 0u)
        {
            const uint32_t s = pdep_slot >> 8;
            const uint32_t n = pdep_slot & 0xffu;
            const WfPlanDep* const deps = eng->pp_plan_deps + s;
            for (uint32_t j = 0u; j < active_cnt && ok; j += 1u)
            {
                const uint32_t hid = active_ids[j];
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    if (deps[i].id == hid)
                    {
                        ok = false;
                        break;
                    }
                }
            }
        }
    }
    return ok;
}

BUSTER_WF_COLD
static __attribute__((noinline)) void wf_pp_replay_va_deps_cold(WfEngine* eng, uint32_t mid, uint32_t pdep_slot)
{
    if (pdep_slot == UINT32_MAX)
    {
        wf_hdr_rec_abort_cold(eng);
    }
    else if (pdep_slot != 0u)
    {
        const uint32_t s = pdep_slot >> 8;
        const uint32_t n = pdep_slot & 0xffu;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            const uint32_t did = eng->pp_plan_deps[s + i].id;
            if (wf_pp_id_is_macro_bit(eng, did))
            {
                const uint32_t dmid = eng->macro_of_ident[did];
                if (dmid != 0u && dmid != mid)
                {
                    wf_hdr_rec_use_macro_cold(eng, dmid);
                }
            }
            else
            {
                wf_hdr_rec_dep_id_cold(eng, did, 0u, 0u);
            }
        }
    }
}

typedef struct WfVaSpecOut WfVaSpecOut;
struct WfVaSpecOut
{
    uint32_t va_argc;
    uint32_t pdep_slot;
    uint16_t tmpl_idx;
    uint16_t nested_call_pmask;
    uint8_t cf_flags;
    uint8_t pad[3];
};

BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_classify_blue_paint_cold(
    const WfEngine* eng, const WfMacro* sm, uint32_t sid, const WfFlatTok* cur, uint32_t i, uint32_t n,
    bool has_rt_paste, bool* io_has_blue_paint)
{
    bool keep = false;
    const bool is_self_id = (sm->mac_kind == WF_MAC_SINGLE) &&
                            (sm->single_kind == WF_TOK_IDENT ||
                             (sm->single_kind >= WF_TOK_KW_FIRST && sm->single_kind <= WF_TOK_KW_LAST)) &&
                            (sm->single_data == sid);
    bool is_inert_func = false;
    if (!is_self_id && sm->mac_kind == WF_MAC_FUNC && i + 1u < n)
    {
        const uint8_t nk = cur[i + 1u].kind;
        is_inert_func = (nk != WF_TOK_LPAREN) && (nk != WF_TOK_PP_PARAM) && (nk != WF_TOK_MACRO_IDENT) &&
                        !((nk == WF_TOK_IDENT || (nk >= WF_TOK_KW_FIRST && nk <= WF_TOK_KW_LAST)) &&
                          wf_pp_id_is_macro_bit(eng, cur[i + 1u].data));
    }
    if (is_self_id || is_inert_func)
    {
        keep = true;
    }
    else if (!has_rt_paste)
    {
        *io_has_blue_paint = true;
        keep = true;
    }
    return keep;
}

BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_va_mark_nested_params_cold(
    const WfFlatTok* cur, uint32_t start, uint32_t end, WfVaSpecOut* va_out)
{
    bool marked = false;
    for (uint32_t k = start; k < end; k += 1u)
    {
        if (cur[k].kind == WF_TOK_PP_PARAM &&
            (cur[k].flags & (BUSTER_WF_PP_PARAM_STR | BUSTER_WF_PP_PARAM_STR_EXP)) == 0u)
        {
            marked = true;
            va_out->nested_call_pmask |= (uint16_t)(1u << cur[k].data);
        }
    }
    return marked;
}

BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_va_spec_init_body_cold(
    WfEngine* eng, const WfMacro* mac, uint32_t va_argc,
    WfFlatTok* cur, uint32_t* out_n, uint32_t* pdeps, uint32_t* io_npdeps, uint64_t* pdep_bloom, bool* io_pdep_ovf)
{
    bool ok = true;
    uint32_t wn = 0u;
    const uint32_t fixed_params = mac->param_count > 0u ? (uint32_t)(mac->param_count - 1u) : 0u;
    const uint32_t eff_np = fixed_params + va_argc;
    if (mac->mac_kind != WF_MAC_FUNC || (mac->flags & BUSTER_WF_MAC_VARIADIC) == 0u || mac->param_count == 0u ||
        va_argc > 8u || eff_np > 16u || wf_pp_mac_has_va_paste(eng, mac))
    {
        ok = false;
    }
    else
    {
        const uint32_t self_id = mac->ident_id;
        const uint32_t bs0 = mac->tok_start;
        const uint32_t bn0 = mac->tok_count;
        const uint32_t va_pid = fixed_params;
        for (uint32_t i = 0u; i < bn0; i += 1u)
        {
            const uint8_t bk = eng->pp_tok_kind[bs0 + i];
            const uint8_t bfl = eng->pp_tok_flags[bs0 + i];
            const uint32_t bd = eng->pp_tok_data[bs0 + i];
            if (bk == WF_TOK_MACRO_IDENT || bk == WF_TOK_OTHER || bk == WF_TOK_PP_EMPTY ||
                bk == WF_TOK_PP_STR || bk == WF_TOK_PP_NUMBER ||
                (bk == WF_TOK_PP_PARAM && bd >= mac->param_count))
            {
                ok = false;
                break;
            }
            if (bk == WF_TOK_PP_PARAM && bd == va_pid)
            {
                if ((bfl & (BUSTER_WF_PP_PARAM_RAW | BUSTER_WF_PP_PARAM_STR)) != 0u ||
                    wn + (2u * va_argc - 1u) > 1024u)
                {
                    ok = false;
                    break;
                }
                for (uint32_t vi = 0u; vi < va_argc; vi += 1u)
                {
                    if (vi > 0u)
                    {
                        cur[wn++] = (WfFlatTok){
                            .kind = WF_TOK_COMMA,
                            .len = 1u,
                            .flags = 0u,
                            .pad = 0u,
                            .hs_mask = 1u,
                            .data = 0u,
                        };
                    }
                    cur[wn++] = (WfFlatTok){
                        .kind = WF_TOK_PP_PARAM,
                        .len = 0u,
                        .flags = (uint8_t)(vi == 0u ? (bfl & BUSTER_WF_PP_SPACE) : 0u),
                        .pad = 0u,
                        .hs_mask = 1u,
                        .data = va_pid + vi,
                    };
                }
                continue;
            }
            if (wn >= 1024u)
            {
                ok = false;
                break;
            }
            if (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
            {
                wf_pp_pdep_add(pdeps, io_npdeps, pdep_bloom, io_pdep_ovf, self_id, bd);
            }
            cur[wn++] = (WfFlatTok){
                .kind = bk,
                .len = eng->pp_tok_len[bs0 + i],
                .flags = bfl,
                .pad = 0u,
                .hs_mask = 1u,
                .data = bd,
            };
        }
    }
    *out_n = wn;
    return ok;
}

// Complex fixed-point template bytecode compiler (bodies with ##, nested macros, WF_MAC_SINGLE chains,
// and arity-specialized variadic macros when va_out != NULL with va_argc in 1..8).
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_pp_compile_tmpl_complex_cold(
    WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen, WfVaSpecOut* va_out)
{
    const bool is_func = (mac->mac_kind == WF_MAC_FUNC);
    WfFlatTok* cur = eng->pp_tmpl_buf;
    WfFlatTok* nxt = eng->pp_tmpl_buf + 1024u;
    uint32_t n = 0u;
    uint32_t pdeps[272];
    uint32_t npdeps = 0u;
    uint64_t pdep_bloom[4] = { 0u, 0u, 0u, 0u };
    bool pdep_ovf = false;
    bool ok = true;
    const uint32_t self_id = mac->ident_id;

    if (BUSTER_UNLIKELY(va_out != NULL))
    {
        va_out->nested_call_pmask = 0u;
        ok = wf_pp_va_spec_init_body_cold(eng, mac, va_out->va_argc, cur, &n,
                                          pdeps, &npdeps, pdep_bloom, &pdep_ovf);
    }
    else if (mac->mac_kind == WF_MAC_SINGLE)
    {
        const uint8_t sk = mac->single_kind;
        if (sk == WF_TOK_MACRO_IDENT || sk == WF_TOK_OTHER || sk == WF_TOK_PP_EMPTY ||
            sk == WF_TOK_PP_PLACEMARKER || sk == WF_TOK_PP_NUMBER)
        {
            ok = false;
        }
        else
        {
            cur[0] = (WfFlatTok){
                .kind = sk,
                .len = mac->single_len,
                .flags = 0u,
                .pad = 0u,
                .hs_mask = 1u,
                .data = mac->single_data,
            };
            n = 1u;
            if (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST))
            {
                wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, mac->single_data);
            }
        }
    }
    else
    {
        const uint32_t bs0 = mac->tok_start;
        const uint32_t bn0 = mac->tok_count;
        for (uint32_t i = 0u; i < bn0; i += 1u)
        {
            const uint8_t bk = eng->pp_tok_kind[bs0 + i];
            const uint8_t bfl = eng->pp_tok_flags[bs0 + i];
            const uint32_t bd = eng->pp_tok_data[bs0 + i];
            if (bk == WF_TOK_MACRO_IDENT || bk == WF_TOK_OTHER || bk == WF_TOK_PP_EMPTY ||
                bk == WF_TOK_PP_STR || bk == WF_TOK_PP_NUMBER ||
                (bk == WF_TOK_PP_PARAM && (!is_func || bd >= mac->param_count)))
            {
                ok = false;
                break;
            }
            if (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
            {
                wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, bd);
            }
            cur[i] = (WfFlatTok){
                .kind = bk,
                .len = eng->pp_tok_len[bs0 + i],
                .flags = bfl,
                .pad = 0u,
                .hs_mask = 1u,
                .data = bd,
            };
        }
        n = bn0;
    }

    bool any_changed = (va_out != NULL);
    bool has_rt_paste = false;
    bool has_dyn = false;
    bool has_call_obj = false;
    bool used_param_in_nested_call = false;
    bool has_blue_paint = false;
    if (ok && (mac->flags & BUSTER_WF_MAC_HAS_PASTE) != 0u)
    {
        ok = wf_pp_fold_paste_flat(eng, cur, n, &n, &any_changed, &has_rt_paste, true);
    }

    uint32_t exp_ids[32] __attribute__((aligned(64))) = { 0u };
    uint32_t flat_mids[64];
    exp_ids[0] = mac->ident_id;
    uint32_t nexp = 1u;
    uint32_t nflat = 0u;
    bool stable = false;

    for (uint32_t pass = 0u; ok && pass < 16u; pass += 1u)
    {
        uint32_t wn = 0u;
        bool deferred_any = false;
        bool changed = false;
        uint32_t positions[1024];
        const uint32_t name_count = wf_pp_flat_names(cur, n, positions);
        // Keep unchanged tokens as a slice until a replacement consumes input.
        // A nested call can consume several of the names in positions.
        uint32_t literal = 0u;
        for (uint32_t j = 0u; j < name_count; j += 1u)
        {
            const uint32_t i = positions[j];
            if (i < literal)
            {
                continue;
            }
            const WfFlatTok t = cur[i];
            const bool is_paste_adj = has_rt_paste &&
                                      ((i > 0u && cur[i - 1u].kind == WF_TOK_PP_PASTE) ||
                                       (i + 1u < n && cur[i + 1u].kind == WF_TOK_PP_PASTE));
            if (!is_paste_adj && wf_pp_id_is_macro_bit(eng, t.data))
            {
                if (i > literal)
                {
                    if (wn + i - literal > 1024u)
                    {
                        ok = false;
                        break;
                    }
                    memcpy(nxt + wn, cur + literal, (size_t)(i - literal) * sizeof(WfFlatTok));
                    wn += i - literal;
                }
                literal = i;
                const uint32_t sid = t.data;
                const uint32_t smid = eng->macro_of_ident[sid];
                if (smid == 0u)
                {
                    continue;
                }
                const uint32_t matches = wf_pp_exp_matches(exp_ids, nexp, sid);
                uint32_t slot = (uint32_t)_tzcnt_u32(matches);
                const WfMacro* const sm = wf_pp_get_macro(eng, smid);
                if (BUSTER_UNLIKELY((matches & t.hs_mask) != 0u))
                {
                    if (slot == 0u || wf_pp_classify_blue_paint_cold(eng, sm, sid, cur, i, n, has_rt_paste, &has_blue_paint))
                    {
                        continue;
                    }
                    ok = false;
                    break;
                }

                if (sm->mac_kind == WF_MAC_DYNAMIC)
                {
                    if (sm->dyn_kind == 3u || sm->dyn_kind == 7u || wn >= 1024u)
                    {
                        ok = false;
                        break;
                    }
                    literal = i + 1u;
                    changed = true;
                    WfFlatTok dt = t;
                    dt.kind = WF_TOK_MACRO_IDENT;
                    dt.pad = sm->dyn_kind;
                    nxt[wn++] = dt;
                    has_dyn = true;
                    continue;
                }

                if (sm->mac_kind == WF_MAC_FUNC)
                {
                    if (i + 1u >= n)
                    {
                        ok = false;
                        break;
                    }
                    const uint8_t nk = cur[i + 1u].kind;
                    if (nk != WF_TOK_LPAREN)
                    {
                        if (nk == WF_TOK_PP_PARAM || nk == WF_TOK_MACRO_IDENT ||
                            ((nk == WF_TOK_IDENT || (nk >= WF_TOK_KW_FIRST && nk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cur[i + 1u].data)))
                        {
                            ok = false;
                            break;
                        }
                        continue;
                    }
                    const bool sm_has_paste = (sm->flags & BUSTER_WF_MAC_HAS_PASTE) != 0u;
                    const bool sm_var = (sm->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
                    if (wf_pp_mac_has_va_paste(eng, sm) || sm->param_count > 16u || sm->tok_count > 256u)
                    {
                        ok = false;
                        break;
                    }
                    const uint32_t sm_fixed = (sm_var && sm->param_count > 0u) ? (uint32_t)(sm->param_count - 1u) : (uint32_t)sm->param_count;

                    uint32_t sub_s[16];
                    uint32_t sub_e[16];
                    uint32_t sub_argc = 0u;
                    uint32_t dp = 1u;
                    bool closed = false;
                    uint32_t ai = i + 2u;
                    sub_s[0] = ai;
                    const bool outer_var = (va_out == NULL) && ((mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u);
                    const uint32_t outer_va_pid = (outer_var && mac->param_count > 0u) ? (uint32_t)(mac->param_count - 1u) : UINT32_MAX;
                    while (ai < n)
                    {
                        const uint8_t ak = cur[ai].kind;
                        if (ak == WF_TOK_LPAREN)
                        {
                            dp += 1u;
                        }
                        else if (ak == WF_TOK_RPAREN)
                        {
                            dp -= 1u;
                            if (dp == 0u)
                            {
                                closed = true;
                                break;
                            }
                        }
                        else if (ak == WF_TOK_COMMA && dp == 1u && (!sm_var || sub_argc < sm_fixed))
                        {
                            if (sub_argc < 16u)
                            {
                                sub_e[sub_argc] = ai;
                            }
                            sub_argc += 1u;
                            if (sub_argc < 16u)
                            {
                                sub_s[sub_argc] = ai + 1u;
                            }
                        }
                        else if (outer_var && ak == WF_TOK_PP_PARAM && cur[ai].data == outer_va_pid &&
                                 dp == 1u && !(sm_var && sub_argc >= sm_fixed))
                        {
                            ok = false;
                            break;
                        }
                        ai += 1u;
                    }
                    if (!ok || !closed)
                    {
                        ok = false;
                        break;
                    }
                    if (sub_argc < 16u)
                    {
                        sub_e[sub_argc] = ai;
                    }
                    const uint32_t total_sub = sub_argc + 1u;
                    bool arity_ok = false;
                    if (sm_var)
                    {
                        if (sm->param_count == 1u || total_sub == sm->param_count)
                        {
                            arity_ok = true;
                        }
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
                    if (!arity_ok)
                    {
                        ok = false;
                        break;
                    }

                    const uint32_t sbs = sm->tok_start;
                    const uint32_t sbn = sm->tok_count;
                    uint16_t sm_raw_pmask = 0u;
                    uint16_t sm_nonraw_pmask = 0u;
                    const __m512i vpar_sm = _mm512_set1_epi8((char)WF_TOK_PP_PARAM);
                    for (uint32_t sbi = 0u; sbi < sbn; sbi += 64u)
                    {
                        const uint32_t rem = sbn - sbi;
                        const uint64_t lim = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                        uint64_t pm = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(eng->pp_tok_kind + sbs + sbi)), vpar_sm) & lim;
                        while (pm != 0u)
                        {
                            const uint32_t pos = sbs + sbi + (uint32_t)__builtin_ctzll(pm);
                            pm &= pm - 1u;
                            const uint32_t pid = eng->pp_tok_data[pos];
                            if (pid >= sm->param_count)
                            {
                                ok = false;
                                break;
                            }
                            if ((eng->pp_tok_flags[pos] & (BUSTER_WF_PP_PARAM_RAW | BUSTER_WF_PP_PARAM_STR)) != 0u)
                            {
                                sm_raw_pmask |= (uint16_t)(1u << pid);
                            }
                            else
                            {
                                sm_nonraw_pmask |= (uint16_t)(1u << pid);
                            }
                        }
                        if (!ok)
                        {
                            break;
                        }
                    }
                    if (!ok)
                    {
                        break;
                    }

                    // Argument ranges are ordered and disjoint. Resume at the next name
                    // instead of visiting punctuation again for each enclosing invocation.
                    bool arg_needs_prescan = false;
                    uint32_t arg_name = j + 1u;
                    for (uint32_t p = 0u; p < sm->param_count && !arg_needs_prescan; p += 1u)
                    {
                        if (((sm_nonraw_pmask >> p) & 1u) == 0u)
                        {
                            continue;
                        }
                        for (; arg_name < name_count && positions[arg_name] < sub_e[p]; arg_name += 1u)
                        {
                            const uint32_t k = positions[arg_name];
                            if (k < sub_s[p])
                            {
                                continue;
                            }
                            const WfFlatTok at = cur[k];
                            if (wf_pp_id_is_macro_bit(eng, at.data))
                            {
                                if ((wf_pp_exp_matches(exp_ids, nexp, at.data) & at.hs_mask) != 0u)
                                {
                                    continue;
                                }
                                const uint32_t amid = eng->macro_of_ident[at.data];
                                if (amid == 0u)
                                {
                                    continue;
                                }
                                const WfMacro* const am = wf_pp_get_macro(eng, amid);
                                if (am->mac_kind == WF_MAC_FUNC)
                                {
                                    if (k + 1u < sub_e[p] && cur[k + 1u].kind == WF_TOK_LPAREN)
                                    {
                                        arg_needs_prescan = true;
                                        break;
                                    }
                                    if (k + 1u < sub_e[p] && (cur[k + 1u].kind == WF_TOK_PP_PARAM ||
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
                    if (!ok)
                    {
                        break;
                    }
                    if (arg_needs_prescan)
                    {
                        if (sm_var && sm->param_count > 1u)
                        {
                            ok = false;
                            break;
                        }
                        arg_name = j + 1u;
                        for (uint32_t p = 0u; p < sm->param_count && ok; p += 1u)
                        {
                            if (((sm_raw_pmask >> p) & 1u) == 0u)
                            {
                                continue;
                            }
                            for (; arg_name < name_count && positions[arg_name] < sub_e[p]; arg_name += 1u)
                            {
                                const uint32_t k = positions[arg_name];
                                if (k >= sub_s[p] && wf_pp_id_is_macro_bit(eng, cur[k].data))
                                {
                                    ok = false;
                                    break;
                                }
                            }
                        }
                        if (!ok)
                        {
                            break;
                        }
                        deferred_any = true;
                        continue;
                    }

                    if (matches == 0u)
                    {
                        if (nexp >= 32u)
                        {
                            ok = false;
                            break;
                        }
                        slot = nexp;
                        exp_ids[nexp++] = sid;
                    }
                    if (nflat < 64u)
                    {
                        flat_mids[nflat++] = smid;
                    }
                    if (BUSTER_UNLIKELY(va_out != NULL) && wf_pp_va_mark_nested_params_cold(cur, i + 2u, ai, va_out))
                    {
                        used_param_in_nested_call = true;
                    }
                    const uint32_t nhs = t.hs_mask | (1u << slot);

                    const uint32_t sub_start = wn;
                    for (uint32_t sbi = 0u; sbi < sbn; sbi += 1u)
                    {
                        const uint8_t sbk = eng->pp_tok_kind[sbs + sbi];
                        const uint8_t sbfl = eng->pp_tok_flags[sbs + sbi];
                        const uint32_t sbd = eng->pp_tok_data[sbs + sbi];
                        if (sbk == WF_TOK_PP_PARAM)
                        {
                            const uint32_t as = sub_s[sbd];
                            const uint32_t ae = sub_e[sbd];
                            if ((sbfl & BUSTER_WF_PP_PARAM_STR) != 0u)
                            {
                                if (ae - as == 1u && cur[as].kind == WF_TOK_PP_PARAM &&
                                    (cur[as].flags & (BUSTER_WF_PP_PARAM_RAW | BUSTER_WF_PP_PARAM_STR | BUSTER_WF_PP_PARAM_STR_EXP)) == 0u)
                                {
                                    if (wn >= 1024u)
                                    {
                                        ok = false;
                                        break;
                                    }
                                    nxt[wn++] = (WfFlatTok){
                                        .kind = WF_TOK_PP_PARAM,
                                        .len = 0u,
                                        .flags = (uint8_t)((sbfl & BUSTER_WF_PP_SPACE) | BUSTER_WF_PP_PARAM_STR_EXP),
                                        .pad = 0u,
                                        .hs_mask = nhs,
                                        .data = cur[as].data,
                                    };
                                    continue;
                                }
                                if (ae - as <= 32u)
                                {
                                    bool const_ok = true;
                                    WfPpTok tmp_st[32];
                                    for (uint32_t k = as; k < ae; k += 1u)
                                    {
                                        const WfFlatTok at = cur[k];
                                        if (at.kind == WF_TOK_PP_PARAM || at.kind == WF_TOK_MACRO_IDENT || at.kind == WF_TOK_PP_PASTE ||
                                            at.kind == WF_TOK_PP_NUMBER || at.kind == WF_TOK_OTHER)
                                        {
                                            const_ok = false;
                                            break;
                                        }
                                        tmp_st[k - as] = (WfPpTok){
                                            .kind = at.kind,
                                            .len = at.len,
                                            .flags = (uint8_t)(k > as ? (at.flags & BUSTER_WF_PP_SPACE) : 0u),
                                            .hs_len = 0u,
                                            .data = at.data,
                                            .src_off = 0u,
                                            .hs_off = 0u,
                                        };
                                    }
                                    if (const_ok && wn < 1024u)
                                    {
                                        const WfPpTok st_tok = wf_pp_stringify_cold(eng, tmp_st, ae - as, 0u, sbfl & BUSTER_WF_PP_SPACE);
                                        nxt[wn++] = (WfFlatTok){
                                            .kind = st_tok.kind,
                                            .len = st_tok.len,
                                            .flags = st_tok.flags,
                                            .pad = 0u,
                                            .hs_mask = nhs,
                                            .data = st_tok.data,
                                        };
                                        continue;
                                    }
                                }
                                ok = false;
                                break;
                            }
                            const bool is_raw_p = (sbfl & BUSTER_WF_PP_PARAM_RAW) != 0u;
                            if (as == ae)
                            {
                                if (is_raw_p)
                                {
                                    if (wn >= 1024u)
                                    {
                                        ok = false;
                                        break;
                                    }
                                    nxt[wn++] = (WfFlatTok){ .kind = WF_TOK_PP_PLACEMARKER };
                                }
                                continue;
                            }
                            for (uint32_t k = as; k < ae; k += 1u)
                            {
                                if (wn >= 1024u)
                                {
                                    ok = false;
                                    break;
                                }
                                WfFlatTok at = cur[k];
                                if (at.kind == WF_TOK_PP_PARAM)
                                {
                                    if (is_raw_p && (at.flags & (BUSTER_WF_PP_PARAM_STR | BUSTER_WF_PP_PARAM_STR_EXP)) != 0u)
                                    {
                                        ok = false;
                                        break;
                                    }
                                    if ((at.flags & (BUSTER_WF_PP_PARAM_STR | BUSTER_WF_PP_PARAM_STR_EXP)) == 0u)
                                    {
                                        used_param_in_nested_call = true;
                                    }
                                }
                                else if (is_raw_p && at.kind == WF_TOK_MACRO_IDENT && at.pad == 0xffu)
                                {
                                    ok = false;
                                    break;
                                }
                                at.hs_mask |= nhs;
                                nxt[wn++] = at;
                            }
                            if (!ok)
                            {
                                break;
                            }
                        }
                        else
                        {
                            if (wn >= 1024u)
                            {
                                ok = false;
                                break;
                            }
                            nxt[wn++] = (WfFlatTok){
                                .kind = sbk,
                                .len = eng->pp_tok_len[sbs + sbi],
                                .flags = (uint8_t)(sbfl & BUSTER_WF_PP_SPACE),
                                .pad = 0u,
                                .hs_mask = nhs,
                                .data = sbd,
                            };
                        }
                    }
                    if (!ok)
                    {
                        break;
                    }
                    if (sm_has_paste)
                    {
                        uint32_t sub_wn = wn - sub_start;
                        bool p_chg = false;
                        if (!wf_pp_fold_paste_flat(eng, nxt + sub_start, sub_wn, &sub_wn, &p_chg, &has_rt_paste, false))
                        {
                            ok = false;
                            break;
                        }
                        wn = sub_start + sub_wn;
                    }
                    literal = ai + 1u;
                    changed = true;
                    continue;
                }

                if (sm->mac_kind == WF_MAC_EMPTY)
                {
                    literal = i + 1u;
                    changed = true;
                    if (nflat < 64u)
                    {
                        flat_mids[nflat++] = smid;
                    }
                    wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, sid);
                    continue;
                }
                if (sm->mac_kind == WF_MAC_SINGLE)
                {
                    const uint8_t sk = sm->single_kind;
                    if (sk == WF_TOK_MACRO_IDENT || sk == WF_TOK_OTHER || sk == WF_TOK_PP_EMPTY ||
                        sk == WF_TOK_PP_PLACEMARKER || sk == WF_TOK_PP_NUMBER || wn >= 1024u)
                    {
                        ok = false;
                        break;
                    }
                    uint32_t nhs = t.hs_mask;
                    if (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST))
                    {
                        if (matches == 0u)
                        {
                            if (nexp >= 32u)
                            {
                                ok = false;
                                break;
                            }
                            slot = nexp;
                            exp_ids[nexp++] = sid;
                        }
                        nhs |= (1u << slot);
                    }
                    else
                    {
                        wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, sid);
                    }
                    literal = i + 1u;
                    changed = true;
                    if (nflat < 64u)
                    {
                        flat_mids[nflat++] = smid;
                    }
                    nxt[wn++] = (WfFlatTok){
                        .kind = sk,
                        .len = sm->single_len,
                        .flags = (uint8_t)(t.flags & BUSTER_WF_PP_SPACE),
                        .pad = 0u,
                        .hs_mask = nhs,
                        .data = sm->single_data,
                    };
                    continue;
                }
                if (sm->mac_kind == WF_MAC_OBJECT)
                {
                    const uint32_t sbs = sm->tok_start;
                    const uint32_t sbn = sm->tok_count;
                    if ((sm->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u && (sbn > 128u || wn + sbn > 1024u))
                    {
                        if (wn >= 1024u)
                        {
                            ok = false;
                            break;
                        }
                        literal = i + 1u;
                        changed = true;
                        WfFlatTok ot = t;
                        ot.kind = WF_TOK_MACRO_IDENT;
                        ot.pad = 0xffu;
                        ot.data = sid;
                        nxt[wn++] = ot;
                        if (nflat < 64u)
                        {
                            flat_mids[nflat++] = smid;
                        }
                        has_call_obj = true;
                        continue;
                    }
                    if (sbn > 256u)
                    {
                        ok = false;
                        break;
                    }
                    if (matches == 0u)
                    {
                        if (nexp >= 32u)
                        {
                            ok = false;
                            break;
                        }
                        slot = nexp;
                        exp_ids[nexp++] = sid;
                    }
                    if (nflat < 64u)
                    {
                        flat_mids[nflat++] = smid;
                    }
                    const uint32_t nhs = t.hs_mask | (1u << slot);
                    if ((sm->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u)
                    {
                        if (wn + sbn > 1024u)
                        {
                            ok = false;
                            break;
                        }
                        literal = i + 1u;
                        changed = true;
                        for (uint32_t sbi = 0u; sbi < sbn; sbi += 1u)
                        {
                            nxt[wn++] = (WfFlatTok){
                                .kind = eng->pp_tok_kind[sbs + sbi],
                                .len = eng->pp_tok_len[sbs + sbi],
                                .flags = (uint8_t)(eng->pp_tok_flags[sbs + sbi] & BUSTER_WF_PP_SPACE),
                                .pad = 0u,
                                .hs_mask = nhs,
                                .data = eng->pp_tok_data[sbs + sbi],
                            };
                        }
                    }
                    else
                    {
                        WfFlatTok ob[256];
                        for (uint32_t sbi = 0u; sbi < sbn; sbi += 1u)
                        {
                            ob[sbi] = (WfFlatTok){
                                .kind = eng->pp_tok_kind[sbs + sbi],
                                .len = eng->pp_tok_len[sbs + sbi],
                                .flags = (uint8_t)(eng->pp_tok_flags[sbs + sbi] & BUSTER_WF_PP_SPACE),
                                .pad = 0u,
                                .hs_mask = nhs,
                                .data = eng->pp_tok_data[sbs + sbi],
                            };
                        }
                        uint32_t ob_n = sbn;
                        bool p_chg = false;
                        if (!wf_pp_fold_paste_flat(eng, ob, sbn, &ob_n, &p_chg, &has_rt_paste, false) || wn + ob_n > 1024u)
                        {
                            ok = false;
                            break;
                        }
                        literal = i + 1u;
                        changed = true;
                        for (uint32_t sbi = 0u; sbi < ob_n; sbi += 1u)
                        {
                            nxt[wn++] = ob[sbi];
                        }
                    }
                    continue;
                }
                ok = false;
                break;
            }
        }

        if (!ok)
        {
            break;
        }
        if (!changed)
        {
            if (deferred_any)
            {
                ok = false;
            }
            else
            {
                stable = true;
            }
            break;
        }
        if (literal < n)
        {
            if (wn + n - literal > 1024u)
            {
                ok = false;
                break;
            }
            memcpy(nxt + wn, cur + literal, (size_t)(n - literal) * sizeof(WfFlatTok));
            wn += n - literal;
        }
        any_changed = true;
        WfFlatTok* const tmp = cur;
        cur = nxt;
        nxt = tmp;
        n = wn;
    }

    if (ok && stable && n > 0u)
    {
        const uint8_t lk = cur[n - 1u].kind;
        if ((lk == WF_TOK_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cur[n - 1u].data))
        {
            const uint32_t lid = cur[n - 1u].data;
            if ((wf_pp_exp_matches(exp_ids, nexp, lid) & cur[n - 1u].hs_mask) == 0u)
            {
                const uint32_t lmid = eng->macro_of_ident[lid];
                const WfMacro* const lmac = lmid != 0u ? wf_pp_get_macro(eng, lmid) : NULL;
                if (lmac != NULL && lmac->mac_kind == WF_MAC_FUNC)
                {
                    ok = false;
                }
            }
        }
    }

    if (ok && stable && has_blue_paint && has_rt_paste)
    {
        ok = false;
    }

    if (!ok || !stable)
    {
        for (uint32_t ei = 1u; ei < nexp; ei += 1u)
        {
            wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, exp_ids[ei]);
        }
        if (BUSTER_UNLIKELY(va_out != NULL))
        {
            va_out->pdep_slot = wf_pp_save_va_deps_cold(eng, pdeps, npdeps, pdep_ovf, false);
            va_out->tmpl_idx = 0xffffu;
            va_out->cf_flags = 0u;
        }
        else
        {
            (void)wf_pp_save_plan_deps_cold(eng, mid, pdeps, npdeps, pdep_ovf, false);
            mac->cached_gen = mac_gen;
            mac->cached_mode = 3u;
            mac->cached_has_flt = 0u;
            mac->param_start = 0u;
        }
    }
    else
    {
        for (uint32_t ei = 1u; ei < nexp; ei += 1u)
        {
            wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, exp_ids[ei]);
        }

        bool has_flt = false;
        bool has_str = false;
        bool actual_rt_paste = false;
        uint32_t param_uses = 0u;
        uint16_t exp_pmask = va_out != NULL ? va_out->nested_call_pmask : 0u;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            const uint8_t bk = cur[i].kind;
            if (bk == WF_TOK_FLOAT)
            {
                has_flt = true;
            }
            if (bk == WF_TOK_IDENT || bk == WF_TOK_MACRO_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
            {
                wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, cur[i].data);
            }
            if (bk == WF_TOK_PP_PASTE)
            {
                actual_rt_paste = true;
            }
            else if (bk == WF_TOK_PP_PARAM)
            {
                param_uses += 1u;
                if ((cur[i].flags & BUSTER_WF_PP_PARAM_STR_EXP) != 0u)
                {
                    has_str = true;
                    exp_pmask |= (uint16_t)(1u << cur[i].data);
                }
                else if ((cur[i].flags & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    has_str = true;
                }
                else if ((cur[i].flags & BUSTER_WF_PP_PARAM_RAW) == 0u)
                {
                    exp_pmask |= (uint16_t)(1u << cur[i].data);
                }
            }
        }

        bool pdep_saved = true;
        uint32_t va_pdep_slot = 0u;
        if (BUSTER_UNLIKELY(va_out != NULL))
        {
            va_pdep_slot = wf_pp_save_va_deps_cold(eng, pdeps, npdeps, pdep_ovf, true);
            pdep_saved = (va_pdep_slot != UINT32_MAX);
        }
        else if (npdeps == 0u && !pdep_ovf)
        {
            if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
            {
                eng->macro_pdep[mid] = 0u;
            }
        }
        else
        {
            pdep_saved = wf_pp_save_plan_deps_cold(eng, mid, pdeps, npdeps, pdep_ovf, true);
        }
        if (!pdep_saved)
        {
            if (BUSTER_UNLIKELY(va_out != NULL))
            {
                va_out->pdep_slot = UINT32_MAX;
                va_out->tmpl_idx = 0xffffu;
                va_out->cf_flags = 0u;
            }
            else
            {
                mac->cached_gen = mac_gen;
                mac->cached_mode = 3u;
                mac->cached_has_flt = 0u;
                mac->param_start = 0u;
            }
        }
        else
        {
            if (BUSTER_LIKELY(va_out == NULL))
            {
                wf_pp_save_flat_deps_cold(eng, mid, nflat > 0u ? flat_mids : NULL, nflat);
            }

            if (BUSTER_LIKELY(va_out == NULL) && n == 0u && is_func)
            {
                mac->cached_gen = mac_gen;
                mac->cached_mode = 4u;
                mac->cached_need = 0u;
                mac->cached_has_flt = 0u;
                mac->cached_pad = 0u;
            }
            else
            {
                uint32_t lit_off = va_out != NULL ? 0u : mac->tok_start;
                bool lit_ok = true;
                if (n > 0u && (any_changed || mac->mac_kind == WF_MAC_SINGLE))
                {
                    if (eng->pp_tok_used + n > eng->pp_tok_cap)
                    {
                        (void)wf_grow_pp_toks_cold(eng, eng->pp_tok_used + n);
                    }
                    if (eng->pp_tok_used + n > eng->pp_tok_cap)
                    {
                        if (BUSTER_UNLIKELY(va_out != NULL))
                        {
                            va_out->pdep_slot = UINT32_MAX;
                            va_out->tmpl_idx = 0xffffu;
                            va_out->cf_flags = 0u;
                        }
                        else
                        {
                            if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
                            {
                                eng->macro_pdep[mid] = UINT32_MAX;
                            }
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 3u;
                            mac->cached_has_flt = 0u;
                            mac->param_start = 0u;
                        }
                        lit_ok = false;
                    }
                    else
                    {
                        lit_off = eng->pp_tok_used;
                        for (uint32_t i = 0u; i < n; i += 1u)
                        {
                            eng->pp_tok_kind[lit_off + i] = cur[i].kind;
                            eng->pp_tok_len[lit_off + i] = cur[i].len;
                            eng->pp_tok_flags[lit_off + i] = cur[i].flags;
                            eng->pp_tok_data[lit_off + i] = cur[i].data;
                        }
                        eng->pp_tok_used = lit_off + n;
                    }
                }

                if (lit_ok)
                {
                    if (BUSTER_LIKELY(va_out == NULL) && param_uses == 0u && !has_dyn && !has_call_obj && !actual_rt_paste && !has_str)
                    {
                        const uint8_t cf5 = (uint8_t)((has_flt ? BUSTER_WF_CF_FLT : 0u) |
                                                      (has_blue_paint ? BUSTER_WF_CF_BLUE_PAINT : 0u));
                        mac->param_start = lit_off;
                        mac->cached_gen = mac_gen;
                        mac->cached_mode = 5u;
                        mac->cached_need = (uint16_t)n;
                        mac->cached_has_flt = cf5;
                        mac->cached_pad = 0u;
                        const bool last_is_func = (has_blue_paint && n > 0u &&
                                                   (cur[n - 1u].kind == WF_TOK_IDENT ||
                                                    (cur[n - 1u].kind >= WF_TOK_KW_FIRST && cur[n - 1u].kind <= WF_TOK_KW_LAST)) &&
                                                   wf_pp_id_is_macro_bit(eng, cur[n - 1u].data));
                        if (!last_is_func && n <= 127u && mid != 0u && mid < BUSTER_WF_MAX_MACROS && mac_gen < 65535u)
                        {
                            if (!is_func)
                            {
                                wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                    .fast_tag = 6u,
                                    .tok_kind = (uint8_t)(n | (has_flt ? 0x80u : 0u)),
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = lit_off,
                                });
                            }
                            else if ((mac->flags & BUSTER_WF_MAC_USES_PARAMS) == 0u)
                            {
                                wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                    .fast_tag = 5u,
                                    .tok_kind = (uint8_t)(n | (has_flt ? 0x80u : 0u)),
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = lit_off,
                                });
                            }
                        }
                    }
                    else if ((eng->pp_tmpl_used >= eng->pp_tmpl_cap && !wf_grow_pp_tmpls_cold(eng)) ||
                             (BUSTER_UNLIKELY(va_out != NULL) && eng->pp_tmpl_used >= 0xfffeu) ||
                             (eng->pp_bc_used + n + 8u > eng->pp_bc_cap && !wf_grow_pp_bc_cold(eng, eng->pp_bc_used + n + 8u)))
                    {
                        if (BUSTER_UNLIKELY(va_out != NULL))
                        {
                            va_out->pdep_slot = UINT32_MAX;
                            va_out->tmpl_idx = 0xffffu;
                            va_out->cf_flags = 0u;
                        }
                        else
                        {
                            if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
                            {
                                eng->macro_pdep[mid] = UINT32_MAX;
                            }
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 3u;
                            mac->cached_has_flt = 0u;
                            mac->param_start = 0u;
                        }
                    }
                    else
                    {
                        const uint32_t bc_off = eng->pp_bc_used;
                        uint32_t bw = bc_off;
                        uint32_t i = 0u;
                        bool has_param_call = false;
                        while (i < n)
                        {
                            if (actual_rt_paste && i + 1u < n && cur[i + 1u].kind == WF_TOK_PP_PASTE)
                            {
                                uint32_t ops[32];
                                uint32_t nop = 0u;
                                uint32_t j = i;
                                for (;;)
                                {
                                    if (nop < 32u)
                                    {
                                        if (cur[j].kind == WF_TOK_PP_PARAM)
                                        {
                                            const uint32_t pop = (cur[j].flags & BUSTER_WF_PP_PARAM_RAW) != 0u ? BUSTER_WF_BC_ARG_RAW : BUSTER_WF_BC_ARG_EXP;
                                            ops[nop++] = wf_bc_make(pop, cur[j].data);
                                        }
                                        else if (cur[j].kind == WF_TOK_MACRO_IDENT)
                                        {
                                            ops[nop++] = wf_bc_make(BUSTER_WF_BC_DYN, (uint32_t)cur[j].pad);
                                        }
                                        else
                                        {
                                            ops[nop++] = wf_bc_make(BUSTER_WF_BC_LIT, (1u << 14) | j);
                                        }
                                    }
                                    if (j + 2u < n && cur[j + 1u].kind == WF_TOK_PP_PASTE)
                                    {
                                        j += 2u;
                                    }
                                    else
                                    {
                                        break;
                                    }
                                }
                                eng->pp_bc[bw++] = wf_bc_make(BUSTER_WF_BC_PASTE, nop);
                                for (uint32_t k = 0u; k < nop; k += 1u)
                                {
                                    eng->pp_bc[bw++] = ops[k];
                                }
                                i = j + 1u;
                                continue;
                            }
                            const uint8_t bk = cur[i].kind;
                            if (bk == WF_TOK_PP_PARAM)
                            {
                                const uint32_t op = ((cur[i].flags & BUSTER_WF_PP_PARAM_STR_EXP) != 0u) ? BUSTER_WF_BC_STR_EXP
                                                  : (((cur[i].flags & BUSTER_WF_PP_PARAM_STR) != 0u) ? BUSTER_WF_BC_STR_RAW : BUSTER_WF_BC_ARG_EXP);
                                if (op == BUSTER_WF_BC_ARG_EXP && i + 1u < n &&
                                    (cur[i + 1u].kind == WF_TOK_LPAREN || cur[i + 1u].kind == WF_TOK_PP_PARAM || cur[i + 1u].kind == WF_TOK_MACRO_IDENT))
                                {
                                    has_param_call = true;
                                }
                                eng->pp_bc[bw++] = wf_bc_make(op, cur[i].data);
                                i += 1u;
                                continue;
                            }
                            if (bk == WF_TOK_MACRO_IDENT)
                            {
                                eng->pp_bc[bw++] = (cur[i].pad == 0xffu) ? wf_bc_make(BUSTER_WF_BC_CALL_OBJ, cur[i].data)
                                                                         : wf_bc_make(BUSTER_WF_BC_DYN, (uint32_t)cur[i].pad);
                                i += 1u;
                                continue;
                            }
                            const uint32_t rs = i;
                            i += 1u;
                            while (i < n && cur[i].kind != WF_TOK_PP_PARAM && cur[i].kind != WF_TOK_MACRO_IDENT &&
                                   !(actual_rt_paste && i + 1u < n && cur[i + 1u].kind == WF_TOK_PP_PASTE))
                            {
                                i += 1u;
                            }
                            eng->pp_bc[bw++] = wf_bc_make(BUSTER_WF_BC_LIT, ((i - rs) << 14) | rs);
                        }
                        eng->pp_bc_used = bw;

                        const uint32_t eff_np = BUSTER_UNLIKELY(va_out != NULL)
                                                    ? ((uint32_t)(mac->param_count - 1u) + va_out->va_argc)
                                                    : (is_func ? (uint32_t)mac->param_count : 0u);
                        const bool is_var = (va_out == NULL) && ((mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u);
                        const uint8_t tflags = (uint8_t)((has_flt ? BUSTER_WF_TMPL_FLT : 0u) |
                                                         (has_dyn ? BUSTER_WF_TMPL_DYN : 0u) |
                                                         (actual_rt_paste ? BUSTER_WF_TMPL_PASTE : 0u) |
                                                         (has_str ? BUSTER_WF_TMPL_STR : 0u) |
                                                         (is_var ? BUSTER_WF_TMPL_VARIADIC : 0u) |
                                                         (used_param_in_nested_call ? BUSTER_WF_TMPL_NESTED_PARAM : 0u) |
                                                         (has_param_call ? BUSTER_WF_TMPL_PARAM_CALL : 0u) |
                                                         (has_call_obj ? BUSTER_WF_TMPL_CALL_OBJ : 0u));

                        const bool last_is_bp_mac = (has_blue_paint && n > 0u &&
                                                     (cur[n - 1u].kind == WF_TOK_IDENT ||
                                                      (cur[n - 1u].kind >= WF_TOK_KW_FIRST && cur[n - 1u].kind <= WF_TOK_KW_LAST)) &&
                                                     wf_pp_id_is_macro_bit(eng, cur[n - 1u].data));
                        uint64_t patch_info = 0u;
                        const bool can_patch8 = (va_out == NULL) && !last_is_bp_mac && is_func && (eff_np == 1u || eff_np == 2u) && !is_var &&
                                                n >= 1u && n <= 32u && !has_dyn && !has_call_obj && !has_str && !actual_rt_paste &&
                                                !has_param_call && param_uses > 0u && param_uses <= 8u && lit_off + 32u <= eng->pp_tok_cap;
                        if (can_patch8)
                        {
                            uint32_t shift = 0u;
                            for (uint32_t k = 0u; k < n; k += 1u)
                            {
                                if (cur[k].kind == WF_TOK_PP_PARAM)
                                {
                                    const uint64_t entry = (uint64_t)(0x80u | (cur[k].data << 5) | k);
                                    patch_info |= (entry << shift);
                                    shift += 8u;
                                }
                            }
                        }

                        const uint32_t tmpl_idx = eng->pp_tmpl_used++;
                        eng->pp_tmpls[tmpl_idx] = (WfPpTmpl){
                            .bc_off = bc_off,
                            .lit_off = lit_off,
                            .bc_len = (uint16_t)(bw - bc_off),
                            .lit_len = (uint16_t)n,
                            .exp_pmask = exp_pmask,
                            .param_count = (uint8_t)eff_np,
                            .flags = tflags,
                            .patch_info = patch_info,
                            .dep_bloom = pdep_bloom[0] | pdep_bloom[1] | pdep_bloom[2] | pdep_bloom[3],
                        };

                        const uint8_t cf7 = (uint8_t)((has_flt ? BUSTER_WF_CF_FLT : 0u) |
                                                      (has_dyn ? BUSTER_WF_CF_DYN : 0u) |
                                                      (actual_rt_paste ? BUSTER_WF_CF_PASTE : 0u) |
                                                      (has_str ? BUSTER_WF_CF_STR : 0u) |
                                                      (has_blue_paint ? BUSTER_WF_CF_BLUE_PAINT : 0u));
                        if (BUSTER_UNLIKELY(va_out != NULL))
                        {
                            va_out->tmpl_idx = (uint16_t)tmpl_idx;
                            va_out->cf_flags = cf7;
                            va_out->pdep_slot = va_pdep_slot;
                        }
                        else
                        {
                            mac->param_start = tmpl_idx;
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 7u;
                            mac->cached_need = (uint16_t)n;
                            mac->cached_has_flt = cf7;
                            mac->cached_pad = (uint8_t)(param_uses < 255u ? param_uses : 255u);

                            if (!last_is_bp_mac && mid != 0u && mid < BUSTER_WF_MAX_MACROS && mac_gen < 65535u)
                            {
                                if (is_func && !has_dyn && !has_call_obj && !has_str && !has_flt && !actual_rt_paste && !is_var &&
                                    eff_np == 1u && n == 2u && cur[0].kind != WF_TOK_PP_PARAM && cur[1].kind == WF_TOK_PP_PARAM && cur[1].data == 0u)
                                {
                                    wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                        .fast_tag = 7u,
                                        .tok_kind = cur[0].kind,
                                        .aux = (uint16_t)mac_gen,
                                        .tok_data = cur[0].data,
                                    });
                                }
                                else if (can_patch8)
                                {
                                    wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                        .fast_tag = 8u,
                                        .tok_kind = (uint8_t)((n & 0x3fu) | (eff_np == 2u ? 0x40u : 0u) | (has_flt ? 0x80u : 0u)),
                                        .aux = (uint16_t)mac_gen,
                                        .tok_data = tmpl_idx,
                                    });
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
static bool wf_pp_batch_tmpl_lookup_cold(WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen, uint64_t dh)
{
    bool hit = false;
    WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint32_t epoch = eng->batch_ident_epoch;
    const uint32_t id = mac->ident_id;
    if (pool != NULL && !eng->hdr_rec_active && dh != 0u && epoch != 0u && mid != 0u && mid < BUSTER_WF_MAX_MACROS)
    {
        uint32_t s = wf_batch_mac_hash(id, dh) & (BUSTER_WF_HR_TMPL_HT - 1u);
        for (uint32_t pr = 0u; pr < 16u; pr += 1u)
        {
            const uint16_t e = pool->tmpl_ht[s];
            if (e == 0u)
            {
                break;
            }
            const WfBatchTmpl* const bt = &pool->tmpls[e - 1u];
            if (bt->epoch == epoch && bt->ident_id == id && bt->def_hash == dh)
            {
                const uint32_t ndep = bt->dep_cnt;
                const WfBatchDep* const deps = pool->tmpl_deps + bt->dep_off;
                uint32_t dep_ids[256];
                bool deps_ok = (ndep <= 255u);
                for (uint32_t i = 0u; deps_ok && i < ndep; i += 1u)
                {
                    const uint32_t did = deps[i].id;
                    dep_ids[i] = did;
                    const uint32_t dmid = wf_pp_id_is_macro_bit(eng, did) ? eng->macro_of_ident[did] : 0u;
                    const uint64_t cur_dh = dmid != 0u ? (eng->macro_def_hash[dmid] | UINT64_C(1)) : UINT64_C(0);
                    if (cur_dh != deps[i].dh)
                    {
                        deps_ok = false;
                    }
                }
                if (deps_ok)
                {
                    const uint32_t lit_len = bt->lit_len;
                    const uint32_t bc_len = bt->bc_len;
                    const uint8_t cm = bt->cached_mode;
                    const uint32_t ni64 = bt->i64_cnt;
                    const uint32_t nf64 = bt->f64_cnt;
                    if (BUSTER_UNLIKELY(eng->pp_tok_used + lit_len + 32u > eng->pp_tok_cap))
                    {
                        (void)wf_grow_pp_toks_cold(eng, eng->pp_tok_used + lit_len + 32u);
                    }
                    if (BUSTER_UNLIKELY(cm == 7u && eng->pp_tmpl_used >= eng->pp_tmpl_cap))
                    {
                        (void)wf_grow_pp_tmpls_cold(eng);
                    }
                    if (BUSTER_UNLIKELY(cm == 7u && eng->pp_bc_used + bc_len > eng->pp_bc_cap))
                    {
                        (void)wf_grow_pp_bc_cold(eng, eng->pp_bc_used + bc_len);
                    }
                    const bool space_ok = (eng->pp_tok_used + lit_len + 32u <= eng->pp_tok_cap) &&
                                          (eng->i64_count + ni64 < BUSTER_WF_MAX_I64_POOL) &&
                                          (eng->f64_count + nf64 < BUSTER_WF_MAX_F64_POOL) &&
                                          (cm != 7u || (eng->pp_tmpl_used < eng->pp_tmpl_cap && eng->pp_bc_used + bc_len <= eng->pp_bc_cap));
                    if (space_ok && wf_pp_save_plan_deps_cold(eng, mid, dep_ids, ndep, false, bt->set_dep_bits != 0u))
                    {
                        const uint32_t i64_base = eng->i64_count;
                        for (uint32_t i = 0u; i < ni64; i += 1u)
                        {
                            const WfHdrI64Lit lit = pool->tmpl_i64s[bt->i64_off + i];
                            const uint32_t dst = eng->i64_count++;
                            eng->i64_pool[dst] = lit.val;
                            eng->i64_type[dst] = lit.ty;
                            eng->i64_is_ll[dst] = lit.is_ll;
                            eng->i64_src[dst] = 0u;
                        }
                        const uint32_t f64_base = eng->f64_count;
                        for (uint32_t i = 0u; i < nf64; i += 1u)
                        {
                            const WfHdrF64Lit flt = pool->tmpl_f64s[bt->f64_off + i];
                            const uint32_t dst = eng->f64_count++;
                            eng->f64_pool[dst] = flt.bits;
                            eng->f64_is_f32[dst] = flt.is_f32;
                            eng->f64_src[dst] = 0u;
                        }
                        uint32_t lit_off = 0u;
                        if (lit_len > 0u)
                        {
                            lit_off = eng->pp_tok_used;
                            const WfBatchTok* const src = pool->tmpl_toks + bt->lit_off;
                            uint8_t* const dk = eng->pp_tok_kind + lit_off;
                            uint8_t* const dl = eng->pp_tok_len + lit_off;
                            uint8_t* const df = eng->pp_tok_flags + lit_off;
                            uint32_t* const dd = eng->pp_tok_data + lit_off;
                            if (ni64 == 0u && nf64 == 0u)
                            {
                                for (uint32_t i = 0u; i < lit_len; i += 1u)
                                {
                                    dk[i] = src[i].kind;
                                    dl[i] = src[i].len;
                                    df[i] = src[i].flags;
                                    dd[i] = src[i].data;
                                }
                            }
                            else
                            {
                                for (uint32_t i = 0u; i < lit_len; i += 1u)
                                {
                                    const uint8_t k = src[i].kind;
                                    uint32_t d = src[i].data;
                                    if (k == WF_TOK_INT64)
                                    {
                                        d += i64_base;
                                    }
                                    else if (k == WF_TOK_FLOAT)
                                    {
                                        d += f64_base;
                                    }
                                    dk[i] = k;
                                    dl[i] = src[i].len;
                                    df[i] = src[i].flags;
                                    dd[i] = d;
                                }
                            }
                            eng->pp_tok_used = lit_off + lit_len;
                        }
                        if (cm == 3u)
                        {
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 3u;
                            mac->cached_has_flt = 0u;
                            mac->param_start = 0u;
                        }
                        else if (cm == 4u)
                        {
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 4u;
                            mac->cached_need = 0u;
                            mac->cached_has_flt = 0u;
                            mac->cached_pad = 0u;
                        }
                        else if (cm == 5u)
                        {
                            mac->param_start = lit_off;
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 5u;
                            mac->cached_need = bt->cached_need;
                            mac->cached_has_flt = bt->cached_has_flt;
                            mac->cached_pad = 0u;
                            if ((bt->fast_tag == 5u || bt->fast_tag == 6u) && mac_gen < 65535u)
                            {
                                wf_pp_set_mac_fast(eng, mid, id, (WfMacFast){
                                    .fast_tag = bt->fast_tag,
                                    .tok_kind = bt->fast_tok_kind,
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = lit_off,
                                });
                            }
                        }
                        else
                        {
                            const uint32_t bc_off = eng->pp_bc_used;
                            if (bc_len > 0u)
                            {
                                memcpy(eng->pp_bc + bc_off, pool->tmpl_bc + bt->bc_off, (size_t)bc_len * sizeof(uint32_t));
                                eng->pp_bc_used = bc_off + bc_len;
                            }
                            const uint32_t tmpl_idx = eng->pp_tmpl_used++;
                            WfPpTmpl t = bt->tmpl;
                            t.bc_off = bc_off;
                            t.lit_off = lit_off;
                            eng->pp_tmpls[tmpl_idx] = t;
                            mac->param_start = tmpl_idx;
                            mac->cached_gen = mac_gen;
                            mac->cached_mode = 7u;
                            mac->cached_need = bt->cached_need;
                            mac->cached_has_flt = bt->cached_has_flt;
                            mac->cached_pad = bt->cached_pad;
                            if (bt->fast_tag == 7u && mac_gen < 65535u)
                            {
                                uint32_t fd = bt->fast_tok_data;
                                if (bt->fast_tok_kind == WF_TOK_INT64)
                                {
                                    fd += i64_base;
                                }
                                else if (bt->fast_tok_kind == WF_TOK_FLOAT)
                                {
                                    fd += f64_base;
                                }
                                wf_pp_set_mac_fast(eng, mid, id, (WfMacFast){
                                    .fast_tag = 7u,
                                    .tok_kind = bt->fast_tok_kind,
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = fd,
                                });
                            }
                            else if (bt->fast_tag == 8u && mac_gen < 65535u)
                            {
                                wf_pp_set_mac_fast(eng, mid, id, (WfMacFast){
                                    .fast_tag = 8u,
                                    .tok_kind = bt->fast_tok_kind,
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = tmpl_idx,
                                });
                            }
                        }
                        hit = true;
                    }
                    break;
                }
            }
            s = (s + 1u) & (BUSTER_WF_HR_TMPL_HT - 1u);
        }
    }
    return hit;
}

BUSTER_WF_COLD
static void wf_pp_batch_tmpl_store_cold(WfEngine* eng, uint32_t mid, const WfMacro* mac, uint64_t dh)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint32_t epoch = eng->batch_ident_epoch;
    const uint8_t cm = mac->cached_mode;
    if (pool != NULL && dh != 0u && epoch != 0u && mid != 0u && mid < BUSTER_WF_MAX_MACROS &&
        (mac->flags & BUSTER_WF_MAC_HAS_LINE) == 0u &&
        (cm == 3u || cm == 4u || cm == 5u || cm == 7u) && pool->tmpl_count < BUSTER_WF_HR_MAX_TMPLS)
    {
        const uint32_t sl = eng->macro_pdep[mid];
        if (sl != UINT32_MAX)
        {
            const uint32_t dep_s = sl >> 8;
            const uint32_t dep_n = sl & 0xffu;
            uint32_t src_lit_off = 0u;
            uint32_t lit_len = 0u;
            uint32_t src_bc_off = 0u;
            uint32_t bc_len = 0u;
            WfPpTmpl tmpl_copy;
            memset(&tmpl_copy, 0, sizeof(tmpl_copy));
            if (cm == 5u)
            {
                src_lit_off = mac->param_start;
                lit_len = mac->cached_need;
            }
            else if (cm == 7u)
            {
                tmpl_copy = eng->pp_tmpls[mac->param_start];
                src_lit_off = tmpl_copy.lit_off;
                lit_len = tmpl_copy.lit_len;
                src_bc_off = tmpl_copy.bc_off;
                bc_len = tmpl_copy.bc_len;
            }
            bool ok = (cm != 7u || (tmpl_copy.flags & BUSTER_WF_TMPL_DYN) == 0u) &&
                      (lit_len <= 1024u) &&
                      (pool->tmpl_tok_used + lit_len <= BUSTER_WF_HR_MAX_TMPL_TOKS) &&
                      (pool->tmpl_bc_used + bc_len <= BUSTER_WF_HR_MAX_TMPL_BC) &&
                      (pool->tmpl_dep_used + dep_n <= BUSTER_WF_HR_MAX_TMPL_DEPS);
            uint32_t ni64 = 0u;
            uint32_t nf64 = 0u;
            if (ok && lit_len > 0u)
            {
                const uint8_t* const ks = eng->pp_tok_kind + src_lit_off;
                const uint32_t* const ds = eng->pp_tok_data + src_lit_off;
                for (uint32_t i = 0u; i < lit_len; i += 1u)
                {
                    const uint8_t k = ks[i];
                    if (k == WF_TOK_PP_NUMBER || k == WF_TOK_SPELL)
                    {
                        ok = false;
                        break;
                    }
                    else if (k == WF_TOK_STR)
                    {
                        const uint32_t d = ds[i];
                        if (d < BUSTER_WF_VFS_ARENA_BASE || d >= BUSTER_WF_VFS_ARENA_BASE + eng->vfs_used)
                        {
                            ok = false;
                            break;
                        }
                    }
                    else if (k == WF_TOK_INT64)
                    {
                        if (ds[i] >= eng->i64_count || ni64 >= 255u)
                        {
                            ok = false;
                            break;
                        }
                        ni64 += 1u;
                    }
                    else if (k == WF_TOK_FLOAT)
                    {
                        if (ds[i] >= eng->f64_count || nf64 >= 255u)
                        {
                            ok = false;
                            break;
                        }
                        nf64 += 1u;
                    }
                }
                if (ok && (pool->tmpl_i64_used + ni64 > BUSTER_WF_HR_MAX_TMPL_I64S ||
                           pool->tmpl_f64_used + nf64 > BUSTER_WF_HR_MAX_TMPL_F64S))
                {
                    ok = false;
                }
            }
            if (ok)
            {
                uint32_t s = wf_batch_mac_hash(mac->ident_id, dh) & (BUSTER_WF_HR_TMPL_HT - 1u);
                for (uint32_t pr = 0u; pr < 16u; pr += 1u)
                {
                    const uint16_t cur_e = pool->tmpl_ht[s];
                    if (cur_e != 0u && pool->tmpls[cur_e - 1u].epoch == epoch &&
                        pool->tmpls[cur_e - 1u].ident_id == mac->ident_id &&
                        pool->tmpls[cur_e - 1u].def_hash == dh &&
                        pool->tmpls[cur_e - 1u].dep_cnt == dep_n)
                    {
                        const WfBatchDep* const edeps = pool->tmpl_deps + pool->tmpls[cur_e - 1u].dep_off;
                        const WfPlanDep* const pds = eng->pp_plan_deps + dep_s;
                        bool same = true;
                        for (uint32_t i = 0u; i < dep_n; i += 1u)
                        {
                            const uint32_t did = pds[i].id;
                            const uint32_t dmid = wf_pp_id_is_macro_bit(eng, did) ? eng->macro_of_ident[did] : 0u;
                            const uint64_t cur_dh = dmid != 0u ? (eng->macro_def_hash[dmid] | UINT64_C(1)) : UINT64_C(0);
                            if (edeps[i].id != did || edeps[i].dh != cur_dh)
                            {
                                same = false;
                                break;
                            }
                        }
                        if (same)
                        {
                            break;
                        }
                    }
                    if (cur_e == 0u || pool->tmpls[cur_e - 1u].epoch != epoch)
                    {
                        const uint32_t idx = pool->tmpl_count++;
                        const uint32_t dst_i64 = pool->tmpl_i64_used;
                        const uint32_t dst_f64 = pool->tmpl_f64_used;
                        uint32_t wi64 = 0u;
                        uint32_t wf64 = 0u;
                        uint32_t dst_lit = 0u;
                        if (lit_len > 0u)
                        {
                            dst_lit = pool->tmpl_tok_used;
                            pool->tmpl_tok_used = dst_lit + lit_len;
                            const uint8_t* const sk = eng->pp_tok_kind + src_lit_off;
                            const uint8_t* const sln = eng->pp_tok_len + src_lit_off;
                            const uint8_t* const sf = eng->pp_tok_flags + src_lit_off;
                            const uint32_t* const sd = eng->pp_tok_data + src_lit_off;
                            WfBatchTok* const dt = pool->tmpl_toks + dst_lit;
                            for (uint32_t i = 0u; i < lit_len; i += 1u)
                            {
                                const uint8_t k = sk[i];
                                uint32_t d = sd[i];
                                if (k == WF_TOK_INT64)
                                {
                                    pool->tmpl_i64s[dst_i64 + wi64] = (WfHdrI64Lit){
                                        .val = eng->i64_pool[d],
                                        .ty = eng->i64_type[d],
                                        .is_ll = eng->i64_is_ll[d],
                                    };
                                    d = wi64++;
                                }
                                else if (k == WF_TOK_FLOAT)
                                {
                                    pool->tmpl_f64s[dst_f64 + wf64] = (WfHdrF64Lit){
                                        .bits = eng->f64_pool[d],
                                        .is_f32 = eng->f64_is_f32[d],
                                    };
                                    d = wf64++;
                                }
                                dt[i] = (WfBatchTok){
                                    .data = d,
                                    .kind = k,
                                    .len = sln[i],
                                    .flags = sf[i],
                                    .pad = 0u,
                                };
                            }
                            pool->tmpl_i64_used = dst_i64 + wi64;
                            pool->tmpl_f64_used = dst_f64 + wf64;
                        }
                        uint32_t dst_bc = 0u;
                        if (bc_len > 0u)
                        {
                            dst_bc = pool->tmpl_bc_used;
                            pool->tmpl_bc_used = dst_bc + bc_len;
                            memcpy(pool->tmpl_bc + dst_bc, eng->pp_bc + src_bc_off, (size_t)bc_len * sizeof(uint32_t));
                        }
                        uint32_t dst_dep = 0u;
                        if (dep_n > 0u)
                        {
                            dst_dep = pool->tmpl_dep_used;
                            pool->tmpl_dep_used = dst_dep + dep_n;
                            const WfPlanDep* const pds = eng->pp_plan_deps + dep_s;
                            WfBatchDep* const dst_d = pool->tmpl_deps + dst_dep;
                            for (uint32_t i = 0u; i < dep_n; i += 1u)
                            {
                                const uint32_t did = pds[i].id;
                                const uint32_t dmid = wf_pp_id_is_macro_bit(eng, did) ? eng->macro_of_ident[did] : 0u;
                                dst_d[i] = (WfBatchDep){
                                    .dh = dmid != 0u ? (eng->macro_def_hash[dmid] | UINT64_C(1)) : UINT64_C(0),
                                    .id = did,
                                    .pad = 0u,
                                };
                            }
                        }
                        const WfMacFast mf = eng->mac_fast[mid];
                        uint32_t ftd = mf.tok_data;
                        if (mf.fast_tag == 7u && (mf.tok_kind == WF_TOK_INT64 || mf.tok_kind == WF_TOK_FLOAT))
                        {
                            ftd = 0u;
                        }
                        pool->tmpls[idx] = (WfBatchTmpl){
                            .def_hash = dh,
                            .epoch = epoch,
                            .ident_id = mac->ident_id,
                            .lit_off = dst_lit,
                            .lit_len = lit_len,
                            .bc_off = dst_bc,
                            .bc_len = bc_len,
                            .dep_off = dst_dep,
                            .fast_tok_data = ftd,
                            .dep_cnt = (uint16_t)dep_n,
                            .cached_need = mac->cached_need,
                            .i64_off = (uint16_t)dst_i64,
                            .f64_off = (uint16_t)dst_f64,
                            .i64_cnt = (uint8_t)wi64,
                            .f64_cnt = (uint8_t)wf64,
                            .cached_mode = cm,
                            .cached_has_flt = mac->cached_has_flt,
                            .cached_pad = mac->cached_pad,
                            .fast_tag = mf.fast_tag,
                            .fast_tok_kind = mf.tok_kind,
                            .set_dep_bits = (uint8_t)((cm == 5u || cm == 7u) ? 1u : 0u),
                            .tmpl = tmpl_copy,
                        };
                        pool->tmpl_ht[s] = (uint16_t)(idx + 1u);
                        break;
                    }
                    s = (s + 1u) & (BUSTER_WF_HR_TMPL_HT - 1u);
                }
            }
        }
    }
}

BUSTER_WF_COLD
static bool wf_pp_batch_va_lookup_cold(
    WfEngine* eng, uint32_t id, uint64_t spec_dh,
    uint16_t* out_tmpl_idx, uint8_t* out_cf_flags, uint32_t* out_pdep_slot)
{
    bool hit = false;
    WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint32_t epoch = eng->batch_ident_epoch;
    if (pool != NULL && !eng->hdr_rec_active && spec_dh != 0u && epoch != 0u)
    {
        uint32_t s = wf_batch_mac_hash(id, spec_dh) & (BUSTER_WF_HR_TMPL_HT - 1u);
        for (uint32_t pr = 0u; pr < 16u; pr += 1u)
        {
            const uint16_t e = pool->tmpl_ht[s];
            if (e == 0u)
            {
                break;
            }
            const WfBatchTmpl* const bt = &pool->tmpls[e - 1u];
            if (bt->epoch == epoch && bt->ident_id == id && bt->def_hash == spec_dh &&
                (bt->cached_mode == 3u || bt->cached_mode == 7u))
            {
                const uint32_t ndep = bt->dep_cnt;
                const WfBatchDep* const deps = pool->tmpl_deps + bt->dep_off;
                uint32_t dep_ids[256];
                bool deps_ok = (ndep <= 255u);
                for (uint32_t i = 0u; deps_ok && i < ndep; i += 1u)
                {
                    const uint32_t did = deps[i].id;
                    dep_ids[i] = did;
                    const uint32_t dmid = wf_pp_id_is_macro_bit(eng, did) ? eng->macro_of_ident[did] : 0u;
                    const uint64_t cur_dh = dmid != 0u ? (eng->macro_def_hash[dmid] | UINT64_C(1)) : UINT64_C(0);
                    if (cur_dh != deps[i].dh)
                    {
                        deps_ok = false;
                    }
                }
                if (deps_ok)
                {
                    const uint8_t cm = bt->cached_mode;
                    if (cm == 3u)
                    {
                        const uint32_t pdep_slot = wf_pp_save_va_deps_cold(eng, dep_ids, ndep, false, false);
                        *out_tmpl_idx = 0xffffu;
                        *out_cf_flags = 0u;
                        *out_pdep_slot = pdep_slot;
                        hit = true;
                    }
                    else
                    {
                        const uint32_t lit_len = bt->lit_len;
                        const uint32_t bc_len = bt->bc_len;
                        const uint32_t ni64 = bt->i64_cnt;
                        const uint32_t nf64 = bt->f64_cnt;
                        if (BUSTER_UNLIKELY(eng->pp_tok_used + lit_len + 32u > eng->pp_tok_cap))
                        {
                            (void)wf_grow_pp_toks_cold(eng, eng->pp_tok_used + lit_len + 32u);
                        }
                        if (BUSTER_UNLIKELY(eng->pp_tmpl_used >= eng->pp_tmpl_cap))
                        {
                            (void)wf_grow_pp_tmpls_cold(eng);
                        }
                        if (BUSTER_UNLIKELY(eng->pp_bc_used + bc_len > eng->pp_bc_cap))
                        {
                            (void)wf_grow_pp_bc_cold(eng, eng->pp_bc_used + bc_len);
                        }
                        const bool space_ok = (eng->pp_tok_used + lit_len + 32u <= eng->pp_tok_cap) &&
                                              (eng->i64_count + ni64 < BUSTER_WF_MAX_I64_POOL) &&
                                              (eng->f64_count + nf64 < BUSTER_WF_MAX_F64_POOL) &&
                                              (eng->pp_tmpl_used < eng->pp_tmpl_cap) &&
                                              (eng->pp_tmpl_used < 0xfffeu) &&
                                              (eng->pp_bc_used + bc_len <= eng->pp_bc_cap);
                        if (space_ok)
                        {
                            const uint32_t pdep_slot = wf_pp_save_va_deps_cold(eng, dep_ids, ndep, false, true);
                            if (pdep_slot != UINT32_MAX)
                            {
                                const uint32_t i64_base = eng->i64_count;
                                for (uint32_t i = 0u; i < ni64; i += 1u)
                                {
                                    const WfHdrI64Lit lit = pool->tmpl_i64s[bt->i64_off + i];
                                    const uint32_t dst = eng->i64_count++;
                                    eng->i64_pool[dst] = lit.val;
                                    eng->i64_type[dst] = lit.ty;
                                    eng->i64_is_ll[dst] = lit.is_ll;
                                }
                                const uint32_t f64_base = eng->f64_count;
                                for (uint32_t i = 0u; i < nf64; i += 1u)
                                {
                                    const WfHdrF64Lit flt = pool->tmpl_f64s[bt->f64_off + i];
                                    const uint32_t dst = eng->f64_count++;
                                    eng->f64_pool[dst] = flt.bits;
                                    eng->f64_is_f32[dst] = flt.is_f32;
                                }
                                uint32_t lit_off = 0u;
                                if (lit_len > 0u)
                                {
                                    lit_off = eng->pp_tok_used;
                                    const WfBatchTok* const src = pool->tmpl_toks + bt->lit_off;
                                    uint8_t* const dk = eng->pp_tok_kind + lit_off;
                                    uint8_t* const dl = eng->pp_tok_len + lit_off;
                                    uint8_t* const df = eng->pp_tok_flags + lit_off;
                                    uint32_t* const dd = eng->pp_tok_data + lit_off;
                                    if (ni64 == 0u && nf64 == 0u)
                                    {
                                        for (uint32_t i = 0u; i < lit_len; i += 1u)
                                        {
                                            dk[i] = src[i].kind;
                                            dl[i] = src[i].len;
                                            df[i] = src[i].flags;
                                            dd[i] = src[i].data;
                                        }
                                    }
                                    else
                                    {
                                        for (uint32_t i = 0u; i < lit_len; i += 1u)
                                        {
                                            const uint8_t k = src[i].kind;
                                            uint32_t d = src[i].data;
                                            if (k == WF_TOK_INT64)
                                            {
                                                d += i64_base;
                                            }
                                            else if (k == WF_TOK_FLOAT)
                                            {
                                                d += f64_base;
                                            }
                                            dk[i] = k;
                                            dl[i] = src[i].len;
                                            df[i] = src[i].flags;
                                            dd[i] = d;
                                        }
                                    }
                                    eng->pp_tok_used = lit_off + lit_len;
                                }
                                const uint32_t bc_off = eng->pp_bc_used;
                                if (bc_len > 0u)
                                {
                                    memcpy(eng->pp_bc + bc_off, pool->tmpl_bc + bt->bc_off, (size_t)bc_len * sizeof(uint32_t));
                                    eng->pp_bc_used = bc_off + bc_len;
                                }
                                const uint32_t tmpl_idx = eng->pp_tmpl_used++;
                                WfPpTmpl t = bt->tmpl;
                                t.bc_off = bc_off;
                                t.lit_off = lit_off;
                                eng->pp_tmpls[tmpl_idx] = t;
                                *out_tmpl_idx = (uint16_t)tmpl_idx;
                                *out_cf_flags = bt->cached_has_flt;
                                *out_pdep_slot = pdep_slot;
                                hit = true;
                            }
                        }
                    }
                    break;
                }
            }
            s = (s + 1u) & (BUSTER_WF_HR_TMPL_HT - 1u);
        }
    }
    return hit;
}

BUSTER_WF_COLD
static void wf_pp_batch_va_store_cold(
    WfEngine* eng, const WfMacro* mac, uint64_t spec_dh,
    uint16_t tmpl_idx, uint8_t cf_flags, uint32_t pdep_slot)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint32_t epoch = eng->batch_ident_epoch;
    if (pool != NULL && spec_dh != 0u && epoch != 0u &&
        (mac->flags & BUSTER_WF_MAC_HAS_LINE) == 0u &&
        pdep_slot != UINT32_MAX && tmpl_idx != 0u && pool->tmpl_count < BUSTER_WF_HR_MAX_TMPLS)
    {
        const uint8_t cm = (tmpl_idx == 0xffffu) ? 3u : 7u;
        const uint32_t dep_s = pdep_slot >> 8;
        const uint32_t dep_n = pdep_slot & 0xffu;
        uint32_t src_lit_off = 0u;
        uint32_t lit_len = 0u;
        uint32_t src_bc_off = 0u;
        uint32_t bc_len = 0u;
        WfPpTmpl tmpl_copy;
        memset(&tmpl_copy, 0, sizeof(tmpl_copy));
        if (cm == 7u)
        {
            tmpl_copy = eng->pp_tmpls[tmpl_idx];
            src_lit_off = tmpl_copy.lit_off;
            lit_len = tmpl_copy.lit_len;
            src_bc_off = tmpl_copy.bc_off;
            bc_len = tmpl_copy.bc_len;
        }
        bool ok = (cm != 7u || (tmpl_copy.flags & BUSTER_WF_TMPL_DYN) == 0u) &&
                  (lit_len <= 1024u) &&
                  (pool->tmpl_tok_used + lit_len <= BUSTER_WF_HR_MAX_TMPL_TOKS) &&
                  (pool->tmpl_bc_used + bc_len <= BUSTER_WF_HR_MAX_TMPL_BC) &&
                  (pool->tmpl_dep_used + dep_n <= BUSTER_WF_HR_MAX_TMPL_DEPS);
        uint32_t ni64 = 0u;
        uint32_t nf64 = 0u;
        if (ok && lit_len > 0u)
        {
            const uint8_t* const ks = eng->pp_tok_kind + src_lit_off;
            const uint32_t* const ds = eng->pp_tok_data + src_lit_off;
            for (uint32_t i = 0u; i < lit_len; i += 1u)
            {
                const uint8_t k = ks[i];
                if (k == WF_TOK_PP_NUMBER || k == WF_TOK_SPELL)
                {
                    ok = false;
                    break;
                }
                else if (k == WF_TOK_STR)
                {
                    const uint32_t d = ds[i];
                    if (d < BUSTER_WF_VFS_ARENA_BASE || d >= BUSTER_WF_VFS_ARENA_BASE + eng->vfs_used)
                    {
                        ok = false;
                        break;
                    }
                }
                else if (k == WF_TOK_INT64)
                {
                    if (ds[i] >= eng->i64_count || ni64 >= 255u)
                    {
                        ok = false;
                        break;
                    }
                    ni64 += 1u;
                }
                else if (k == WF_TOK_FLOAT)
                {
                    if (ds[i] >= eng->f64_count || nf64 >= 255u)
                    {
                        ok = false;
                        break;
                    }
                    nf64 += 1u;
                }
            }
            if (ok && (pool->tmpl_i64_used + ni64 > BUSTER_WF_HR_MAX_TMPL_I64S ||
                       pool->tmpl_f64_used + nf64 > BUSTER_WF_HR_MAX_TMPL_F64S))
            {
                ok = false;
            }
        }
        if (ok)
        {
            uint32_t s = wf_batch_mac_hash(mac->ident_id, spec_dh) & (BUSTER_WF_HR_TMPL_HT - 1u);
            for (uint32_t pr = 0u; pr < 16u; pr += 1u)
            {
                const uint16_t cur_e = pool->tmpl_ht[s];
                if (cur_e != 0u && pool->tmpls[cur_e - 1u].epoch == epoch &&
                    pool->tmpls[cur_e - 1u].ident_id == mac->ident_id &&
                    pool->tmpls[cur_e - 1u].def_hash == spec_dh &&
                    pool->tmpls[cur_e - 1u].dep_cnt == dep_n)
                {
                    const WfBatchDep* const edeps = pool->tmpl_deps + pool->tmpls[cur_e - 1u].dep_off;
                    const WfPlanDep* const pds = eng->pp_plan_deps + dep_s;
                    bool same = true;
                    for (uint32_t i = 0u; i < dep_n; i += 1u)
                    {
                        const uint32_t did = pds[i].id;
                        const uint32_t dmid = wf_pp_id_is_macro_bit(eng, did) ? eng->macro_of_ident[did] : 0u;
                        const uint64_t cur_dh = dmid != 0u ? (eng->macro_def_hash[dmid] | UINT64_C(1)) : UINT64_C(0);
                        if (edeps[i].id != did || edeps[i].dh != cur_dh)
                        {
                            same = false;
                            break;
                        }
                    }
                    if (same)
                    {
                        break;
                    }
                }
                if (cur_e == 0u || pool->tmpls[cur_e - 1u].epoch != epoch)
                {
                    const uint32_t idx = pool->tmpl_count++;
                    const uint32_t dst_i64 = pool->tmpl_i64_used;
                    const uint32_t dst_f64 = pool->tmpl_f64_used;
                    uint32_t wi64 = 0u;
                    uint32_t wf64 = 0u;
                    uint32_t dst_lit = 0u;
                    if (lit_len > 0u)
                    {
                        dst_lit = pool->tmpl_tok_used;
                        pool->tmpl_tok_used = dst_lit + lit_len;
                        const uint8_t* const sk = eng->pp_tok_kind + src_lit_off;
                        const uint8_t* const sln = eng->pp_tok_len + src_lit_off;
                        const uint8_t* const sf = eng->pp_tok_flags + src_lit_off;
                        const uint32_t* const sd = eng->pp_tok_data + src_lit_off;
                        WfBatchTok* const dt = pool->tmpl_toks + dst_lit;
                        for (uint32_t i = 0u; i < lit_len; i += 1u)
                        {
                            const uint8_t k = sk[i];
                            uint32_t d = sd[i];
                            if (k == WF_TOK_INT64)
                            {
                                pool->tmpl_i64s[dst_i64 + wi64] = (WfHdrI64Lit){
                                    .val = eng->i64_pool[d],
                                    .ty = eng->i64_type[d],
                                    .is_ll = eng->i64_is_ll[d],
                                };
                                d = wi64++;
                            }
                            else if (k == WF_TOK_FLOAT)
                            {
                                pool->tmpl_f64s[dst_f64 + wf64] = (WfHdrF64Lit){
                                    .bits = eng->f64_pool[d],
                                    .is_f32 = eng->f64_is_f32[d],
                                };
                                d = wf64++;
                            }
                            dt[i] = (WfBatchTok){
                                .data = d,
                                .kind = k,
                                .len = sln[i],
                                .flags = sf[i],
                                .pad = 0u,
                            };
                        }
                        pool->tmpl_i64_used = dst_i64 + wi64;
                        pool->tmpl_f64_used = dst_f64 + wf64;
                    }
                    uint32_t dst_bc = 0u;
                    if (bc_len > 0u)
                    {
                        dst_bc = pool->tmpl_bc_used;
                        pool->tmpl_bc_used = dst_bc + bc_len;
                        memcpy(pool->tmpl_bc + dst_bc, eng->pp_bc + src_bc_off, (size_t)bc_len * sizeof(uint32_t));
                    }
                    uint32_t dst_dep = 0u;
                    if (dep_n > 0u)
                    {
                        dst_dep = pool->tmpl_dep_used;
                        pool->tmpl_dep_used = dst_dep + dep_n;
                        const WfPlanDep* const pds = eng->pp_plan_deps + dep_s;
                        WfBatchDep* const dst_d = pool->tmpl_deps + dst_dep;
                        for (uint32_t i = 0u; i < dep_n; i += 1u)
                        {
                            const uint32_t did = pds[i].id;
                            const uint32_t dmid = wf_pp_id_is_macro_bit(eng, did) ? eng->macro_of_ident[did] : 0u;
                            dst_d[i] = (WfBatchDep){
                                .dh = dmid != 0u ? (eng->macro_def_hash[dmid] | UINT64_C(1)) : UINT64_C(0),
                                .id = did,
                                .pad = 0u,
                            };
                        }
                    }
                    pool->tmpls[idx] = (WfBatchTmpl){
                        .def_hash = spec_dh,
                        .epoch = epoch,
                        .ident_id = mac->ident_id,
                        .lit_off = dst_lit,
                        .lit_len = lit_len,
                        .bc_off = dst_bc,
                        .bc_len = bc_len,
                        .dep_off = dst_dep,
                        .fast_tok_data = 0u,
                        .dep_cnt = (uint16_t)dep_n,
                        .cached_need = (uint16_t)lit_len,
                        .i64_off = (uint16_t)dst_i64,
                        .f64_off = (uint16_t)dst_f64,
                        .i64_cnt = (uint8_t)wi64,
                        .f64_cnt = (uint8_t)wf64,
                        .cached_mode = cm,
                        .cached_has_flt = cf_flags,
                        .cached_pad = 0u,
                        .fast_tag = 0u,
                        .fast_tok_kind = 0u,
                        .set_dep_bits = (uint8_t)(cm == 7u ? 1u : 0u),
                        .tmpl = tmpl_copy,
                    };
                    pool->tmpl_ht[s] = (uint16_t)(idx + 1u);
                    break;
                }
                s = (s + 1u) & (BUSTER_WF_HR_TMPL_HT - 1u);
            }
        }
    }
}

// Unified compact macro-template bytecode compiler: zero-stack fast path for clean bodies (~75% of macros),
// delegating only ## / nested-macro bodies to wf_pp_compile_tmpl_complex_cold.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_pp_compile_tmpl_cold(
    WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen)
{
    wf_pp_sync_mac_fast_cache(eng, mid, mac);
    const bool is_func = (mac->mac_kind == WF_MAC_FUNC);
    bool done = false;
    const bool batch_cache_elig = eng->batch_ident_persist && eng->hdr_pool != NULL;
    const uint64_t def_hash = (batch_cache_elig && mid != 0u && mid < BUSTER_WF_MAX_MACROS) ? eng->macro_def_hash[mid] : 0u;
    const bool use_batch_cache = def_hash != 0u;
    bool cache_hit = false;
    if (use_batch_cache && wf_pp_batch_tmpl_lookup_cold(eng, mid, mac, mac_gen, def_hash))
    {
        done = true;
        cache_hit = true;
    }
    if (!done && ((mac->mac_kind != WF_MAC_SINGLE && mac->mac_kind != WF_MAC_OBJECT && !is_func) ||
                  (is_func && (mac->param_count > 16u || wf_pp_mac_has_va_paste(eng, mac))) ||
                  (mac->mac_kind != WF_MAC_SINGLE && mac->tok_count > 1024u)))
    {
        if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
        {
            eng->macro_pdep[mid] = UINT32_MAX;
        }
        mac->cached_gen = mac_gen;
        mac->cached_mode = 8u;
        done = true;
    }

    if (!done && (mac->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u && mac->mac_kind != WF_MAC_SINGLE)
    {
        const uint32_t bs0 = mac->tok_start;
        const uint32_t n = mac->tok_count;
        const uint8_t* bks = eng->pp_tok_kind + bs0;
        const uint8_t* bfls = eng->pp_tok_flags + bs0;
        const uint32_t* bds = eng->pp_tok_data + bs0;
        uint32_t pdeps[272];
        uint32_t npdeps = 0u;
        uint64_t pdep_bloom[4] = { 0u, 0u, 0u, 0u };
        bool pdep_ovf = false;
        const uint32_t self_id = mac->ident_id;
        bool has_flt = false;
        bool has_str = false;
        uint32_t param_uses = 0u;
        uint16_t exp_pmask = 0u;
        bool clean = true;
        bool did_fold = false;
        uint32_t out_n = 0u;
        uint32_t flat_mids[64];
        uint32_t nflat = 0u;
        uint8_t fk[128];
        uint8_t fl[128];
        uint8_t ff[128];
        uint32_t fd[128];

        for (uint32_t i = 0u; i < n; i += 1u)
        {
            const uint8_t bk = bks[i];
            if (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
            {
                const uint32_t bd = bds[i];
                if (wf_pp_id_is_macro_bit(eng, bd) && bd != self_id)
                {
                    const uint32_t smid = eng->macro_of_ident[bd];
                    const WfMacro* const sm = smid != 0u ? wf_pp_get_macro(eng, smid) : NULL;
                    if (sm != NULL && sm->mac_kind == WF_MAC_EMPTY && n <= 128u &&
                        (!is_func || (did_fold ? (out_n == 0u || fk[out_n - 1u] != WF_TOK_PP_PARAM) : (i == 0u || bks[i - 1u] != WF_TOK_PP_PARAM))))
                    {
                        if (!did_fold)
                        {
                            if (i > 0u)
                            {
                                memcpy(fk, bks, i);
                                memcpy(fl, eng->pp_tok_len + bs0, i);
                                memcpy(ff, bfls, i);
                                memcpy(fd, bds, (size_t)i * sizeof(uint32_t));
                            }
                            out_n = i;
                            did_fold = true;
                        }
                        if (nflat < 64u)
                        {
                            flat_mids[nflat++] = smid;
                        }
                        wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, bd);
                        continue;
                    }
                    if (sm != NULL && sm->mac_kind == WF_MAC_SINGLE && n <= 128u)
                    {
                        const uint8_t sk = sm->single_kind;
                        const uint32_t sd = sm->single_data;
                        const bool plain_ok = (sm->flags & BUSTER_WF_MAC_ALWAYS_PLAIN) != 0u;
                        const bool id_ok = !plain_ok &&
                                           (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST)) &&
                                           sd != self_id && sd != bd && !wf_pp_id_is_macro_bit(eng, sd);
                        if ((plain_ok || id_ok) &&
                            sk != WF_TOK_MACRO_IDENT && sk != WF_TOK_OTHER &&
                            sk != WF_TOK_PP_EMPTY && sk != WF_TOK_PP_PLACEMARKER &&
                            sk != WF_TOK_PP_NUMBER)
                        {
                            if (!did_fold)
                            {
                                if (i > 0u)
                                {
                                    memcpy(fk, bks, i);
                                    memcpy(fl, eng->pp_tok_len + bs0, i);
                                    memcpy(ff, bfls, i);
                                    memcpy(fd, bds, (size_t)i * sizeof(uint32_t));
                                }
                                out_n = i;
                                did_fold = true;
                            }
                            if (out_n >= 128u)
                            {
                                clean = false;
                                break;
                            }
                            fk[out_n] = sk;
                            fl[out_n] = sm->single_len;
                            ff[out_n] = (uint8_t)(bfls[i] & BUSTER_WF_PP_SPACE);
                            fd[out_n] = sd;
                            out_n += 1u;
                            if (sk == WF_TOK_FLOAT)
                            {
                                has_flt = true;
                            }
                            if (nflat < 64u)
                            {
                                flat_mids[nflat++] = smid;
                            }
                            wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, bd);
                            if (id_ok)
                            {
                                wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, sd);
                            }
                            continue;
                        }
                    }
                    if (sm != NULL && sm->mac_kind == WF_MAC_OBJECT && sm->cached_mode == 5u &&
                        (sm->cached_has_flt & BUSTER_WF_CF_BLUE_PAINT) == 0u &&
                        sm->cached_gen == mac_gen && sm->cached_need > 0u && sm->cached_need <= 32u &&
                        smid < BUSTER_WF_MAX_MACROS && eng->macro_pdep[smid] != UINT32_MAX)
                    {
                        const uint32_t sn = (uint32_t)sm->cached_need;
                        const uint32_t base_out = did_fold ? out_n : i;
                        if (base_out + sn <= 128u)
                        {
                            const uint32_t sfs = sm->param_start;
                            bool sub_ok = true;
                            for (uint32_t sj = 0u; sj < sn; sj += 1u)
                            {
                                const uint8_t sk = eng->pp_tok_kind[sfs + sj];
                                if ((sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST)) &&
                                    wf_pp_id_is_macro_bit(eng, eng->pp_tok_data[sfs + sj]))
                                {
                                    sub_ok = false;
                                    break;
                                }
                            }
                            if (sub_ok)
                            {
                                if (!did_fold)
                                {
                                    if (i > 0u)
                                    {
                                        memcpy(fk, bks, i);
                                        memcpy(fl, eng->pp_tok_len + bs0, i);
                                        memcpy(ff, bfls, i);
                                        memcpy(fd, bds, (size_t)i * sizeof(uint32_t));
                                    }
                                    out_n = i;
                                    did_fold = true;
                                }
                                memcpy(fk + out_n, eng->pp_tok_kind + sfs, sn);
                                memcpy(fl + out_n, eng->pp_tok_len + sfs, sn);
                                memcpy(ff + out_n, eng->pp_tok_flags + sfs, sn);
                                memcpy(fd + out_n, eng->pp_tok_data + sfs, (size_t)sn * sizeof(uint32_t));
                                ff[out_n] = (uint8_t)(bfls[i] & BUSTER_WF_PP_SPACE);
                                out_n += sn;
                                if ((sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u)
                                {
                                    has_flt = true;
                                }
                                if (nflat < 64u)
                                {
                                    flat_mids[nflat++] = smid;
                                }
                                wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, bd);
                                const uint32_t sm_sl = eng->macro_pdep[smid];
                                if (sm_sl != 0u)
                                {
                                    const uint32_t sm_ds = sm_sl >> 8;
                                    const uint32_t sm_dn = sm_sl & 0xffu;
                                    for (uint32_t dj = 0u; dj < sm_dn; dj += 1u)
                                    {
                                        wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, eng->pp_plan_deps[sm_ds + dj].id);
                                    }
                                }
                                continue;
                            }
                        }
                    }
                    clean = false;
                    break;
                }
                wf_pp_pdep_add(pdeps, &npdeps, pdep_bloom, &pdep_ovf, self_id, bd);
            }
            else if (bk == WF_TOK_PP_PARAM)
            {
                const uint32_t bd = bds[i];
                if (!is_func || bd >= mac->param_count)
                {
                    clean = false;
                    break;
                }
                param_uses += 1u;
                if ((bfls[i] & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    has_str = true;
                }
                else
                {
                    exp_pmask |= (uint16_t)(1u << bd);
                }
            }
            else if (bk == WF_TOK_FLOAT)
            {
                has_flt = true;
            }
            else if (bk == WF_TOK_MACRO_IDENT || bk == WF_TOK_OTHER || bk == WF_TOK_PP_EMPTY ||
                     bk == WF_TOK_PP_STR || bk == WF_TOK_PP_NUMBER || bk == WF_TOK_PP_PLACEMARKER)
            {
                clean = false;
                break;
            }
            if (did_fold)
            {
                if (out_n >= 128u)
                {
                    clean = false;
                    break;
                }
                fk[out_n] = bk;
                fl[out_n] = eng->pp_tok_len[bs0 + i];
                ff[out_n] = bfls[i];
                fd[out_n] = bds[i];
                out_n += 1u;
            }
        }

        if (clean)
        {
            const uint32_t fn = did_fold ? out_n : n;
            uint32_t lit_off = bs0;
            bool lit_ok = true;
            if (did_fold && fn > 0u)
            {
                if (eng->pp_tok_used + fn > eng->pp_tok_cap)
                {
                    (void)wf_grow_pp_toks_cold(eng, eng->pp_tok_used + fn);
                }
                if (eng->pp_tok_used + fn > eng->pp_tok_cap)
                {
                    if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
                    {
                        eng->macro_pdep[mid] = UINT32_MAX;
                    }
                    mac->cached_gen = mac_gen;
                    mac->cached_mode = 3u;
                    mac->cached_has_flt = 0u;
                    mac->param_start = 0u;
                    lit_ok = false;
                    done = true;
                }
                else
                {
                    lit_off = eng->pp_tok_used;
                    memcpy(eng->pp_tok_kind + lit_off, fk, fn);
                    memcpy(eng->pp_tok_len + lit_off, fl, fn);
                    memcpy(eng->pp_tok_flags + lit_off, ff, fn);
                    memcpy(eng->pp_tok_data + lit_off, fd, (size_t)fn * sizeof(uint32_t));
                    eng->pp_tok_used = lit_off + fn;
                    bks = eng->pp_tok_kind + lit_off;
                    bfls = eng->pp_tok_flags + lit_off;
                    bds = eng->pp_tok_data + lit_off;
                }
            }
            if (lit_ok)
            {
                bool pdep_saved = true;
                if (npdeps == 0u && !pdep_ovf)
                {
                    if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
                    {
                        eng->macro_pdep[mid] = 0u;
                    }
                }
                else
                {
                    pdep_saved = wf_pp_save_plan_deps_cold(eng, mid, pdeps, npdeps, pdep_ovf, true);
                }
                if (!pdep_saved)
                {
                    mac->cached_gen = mac_gen;
                    mac->cached_mode = 3u;
                    mac->cached_has_flt = 0u;
                    mac->param_start = 0u;
                    done = true;
                }
                else
                {
                    wf_pp_save_flat_deps_cold(eng, mid, nflat > 0u ? flat_mids : NULL, nflat);
                    if (param_uses == 0u && !has_str)
                    {
                        mac->param_start = lit_off;
                        mac->cached_gen = mac_gen;
                        mac->cached_mode = 5u;
                        mac->cached_need = (uint16_t)fn;
                        mac->cached_has_flt = has_flt ? BUSTER_WF_CF_FLT : 0u;
                        mac->cached_pad = 0u;
                        if (fn <= 127u && mid != 0u && mid < BUSTER_WF_MAX_MACROS && mac_gen < 65535u)
                        {
                            if (!is_func)
                            {
                                wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                    .fast_tag = 6u,
                                    .tok_kind = (uint8_t)(fn | (has_flt ? 0x80u : 0u)),
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = lit_off,
                                });
                            }
                            else if ((mac->flags & BUSTER_WF_MAC_USES_PARAMS) == 0u)
                            {
                                wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                    .fast_tag = 5u,
                                    .tok_kind = (uint8_t)(fn | (has_flt ? 0x80u : 0u)),
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = lit_off,
                                });
                            }
                        }
                        done = true;
                    }
                    else if ((eng->pp_tmpl_used < eng->pp_tmpl_cap || wf_grow_pp_tmpls_cold(eng)) &&
                             (eng->pp_bc_used + fn + 8u <= eng->pp_bc_cap || wf_grow_pp_bc_cold(eng, eng->pp_bc_used + fn + 8u)))
                    {
                        const uint32_t bc_off = eng->pp_bc_used;
                        uint32_t bw = bc_off;
                        uint32_t i = 0u;
                        bool has_param_call = false;
                        while (i < fn)
                        {
                            if (bks[i] == WF_TOK_PP_PARAM)
                            {
                                const uint32_t op = ((bfls[i] & BUSTER_WF_PP_PARAM_STR) != 0u) ? BUSTER_WF_BC_STR_RAW : BUSTER_WF_BC_ARG_EXP;
                                if (op == BUSTER_WF_BC_ARG_EXP && i + 1u < fn &&
                                    (bks[i + 1u] == WF_TOK_LPAREN || bks[i + 1u] == WF_TOK_PP_PARAM))
                                {
                                    has_param_call = true;
                                }
                                eng->pp_bc[bw++] = wf_bc_make(op, bds[i]);
                                i += 1u;
                            }
                            else
                            {
                                const uint32_t rs = i;
                                i += 1u;
                                while (i < fn && bks[i] != WF_TOK_PP_PARAM)
                                {
                                    i += 1u;
                                }
                                eng->pp_bc[bw++] = wf_bc_make(BUSTER_WF_BC_LIT, ((i - rs) << 14) | rs);
                            }
                        }
                        eng->pp_bc_used = bw;

                        const bool is_var = (mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
                        uint8_t tflags = (uint8_t)((has_flt ? BUSTER_WF_TMPL_FLT : 0u) |
                                                   (has_str ? BUSTER_WF_TMPL_STR : 0u) |
                                                   (is_var ? BUSTER_WF_TMPL_VARIADIC : 0u) |
                                                   (has_param_call ? BUSTER_WF_TMPL_PARAM_CALL : 0u));
                        uint64_t patch_info = 0u;
                        const uint32_t np = (uint32_t)mac->param_count;
                        const bool can_patch8 = is_func && (np == 1u || np == 2u) && !is_var &&
                                                fn >= 1u && fn <= 32u && !has_str && !has_param_call &&
                                                param_uses > 0u && param_uses <= 8u && lit_off + 32u <= eng->pp_tok_cap;
                        if (can_patch8)
                        {
                            uint32_t shift = 0u;
                            for (uint32_t k = 0u; k < fn; k += 1u)
                            {
                                if (bks[k] == WF_TOK_PP_PARAM)
                                {
                                    patch_info |= ((uint64_t)(0x80u | (bds[k] << 5) | k) << shift);
                                    shift += 8u;
                                }
                            }
                        }
                        const uint32_t tmpl_idx = eng->pp_tmpl_used++;
                        eng->pp_tmpls[tmpl_idx] = (WfPpTmpl){
                            .bc_off = bc_off,
                            .lit_off = lit_off,
                            .bc_len = (uint16_t)(bw - bc_off),
                            .lit_len = (uint16_t)fn,
                            .exp_pmask = exp_pmask,
                            .param_count = (uint8_t)np,
                            .flags = tflags,
                            .patch_info = patch_info,
                            .dep_bloom = pdep_bloom[0] | pdep_bloom[1] | pdep_bloom[2] | pdep_bloom[3],
                        };
                        mac->param_start = tmpl_idx;
                        mac->cached_gen = mac_gen;
                        mac->cached_mode = 7u;
                        mac->cached_need = (uint16_t)fn;
                        mac->cached_has_flt = (uint8_t)((has_flt ? BUSTER_WF_CF_FLT : 0u) | (has_str ? BUSTER_WF_CF_STR : 0u));
                        mac->cached_pad = (uint8_t)(param_uses < 255u ? param_uses : 255u);
                        if (mid != 0u && mid < BUSTER_WF_MAX_MACROS && mac_gen < 65535u)
                        {
                            if (!has_str && !has_flt && !is_var && np == 1u && fn == 2u &&
                                bks[0] != WF_TOK_PP_PARAM && bks[1] == WF_TOK_PP_PARAM && bds[1] == 0u)
                            {
                                wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                    .fast_tag = 7u,
                                    .tok_kind = bks[0],
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = bds[0],
                                });
                            }
                            else if (can_patch8)
                            {
                                wf_pp_set_mac_fast(eng, mid, mac->ident_id, (WfMacFast){
                                    .fast_tag = 8u,
                                    .tok_kind = (uint8_t)((fn & 0x3fu) | (np == 2u ? 0x40u : 0u) | (has_flt ? 0x80u : 0u)),
                                    .aux = (uint16_t)mac_gen,
                                    .tok_data = tmpl_idx,
                                });
                            }
                        }
                        done = true;
                    }
                }
            }
        }
    }

    // X-list WF_MAC_OBJECT macros (body starting with `X(...)` where `X` is a function-like macro) are
    // expanded once per `#define X(...)` redefinition; mark them cm=8 so wf_pp_expand_xlist_soa_cold
    // streams them with `X`'s compiled bytecode hoisted once instead of recompiling the whole list.
    if (!done && mac->mac_kind == WF_MAC_OBJECT && (mac->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u && mac->tok_count > 32u)
    {
        const uint32_t bs0 = mac->tok_start;
        if (eng->pp_tok_kind[bs0] == WF_TOK_IDENT && eng->pp_tok_kind[bs0 + 1u] == WF_TOK_LPAREN)
        {
            const uint32_t xid = eng->pp_tok_data[bs0];
            if (wf_pp_id_is_macro_bit(eng, xid))
            {
                const uint32_t xmid = eng->macro_of_ident[xid];
                const WfMacro* const xmac = xmid != 0u ? wf_pp_get_macro(eng, xmid) : NULL;
                if (xmac != NULL && xmac->mac_kind == WF_MAC_FUNC)
                {
                    if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
                    {
                        eng->macro_pdep[mid] = UINT32_MAX;
                    }
                    mac->cached_gen = mac_gen;
                    mac->cached_mode = 8u;
                    done = true;
                }
            }
        }
    }

    if (!done)
    {
        wf_pp_compile_tmpl_complex_cold(eng, mid, mac, mac_gen, NULL);
    }
    if (use_batch_cache && !cache_hit)
    {
        wf_pp_batch_tmpl_store_cold(eng, mid, mac, def_hash);
    }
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
            wf_soa_copy_warm(out_k + out_n, out_d + out_n, src_k, src_d, fit);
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

// Outlined General Case E (keeps wf_pp_expand_subtile_cold compact in L1I with minimal stack spills!).
BUSTER_WF_COLD
static uint32_t wf_pp_phase2_case_e_cold(
    WfEngine* eng, WfTile* tile, uint32_t start_count,
    const uint8_t* kinds, const uint32_t* datas, uint32_t src_base, uint32_t count,
    uint32_t in_i, bool is_eof, uint32_t half, uint32_t seg_cap, uint32_t saved_cap,
    WfPpTok* seg_in, WfPpTok* exp_out,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t max_tile, bool* io_spilled,
    uint32_t* io_dl_cursor, uint32_t* io_last_soff, uint32_t* out_defer_stk_cnt)
{
    uint32_t seg_end = in_i + 1u;
    for (;;)
    {
        if (seg_end < count && kinds[seg_end] == WF_TOK_LPAREN)
        {
            const uint32_t next_end = wf_pp_skip_balanced_parens(kinds, seg_end, count);
            if (next_end == UINT32_MAX)
            {
                seg_end = count;
                break;
            }
            seg_end = next_end;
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
    const uint32_t seg_base_soff = wf_pp_resolve_inv_soff(eng, tile, start_count, out_k, out_d, out_n,
                                                          kinds, datas, src_base, in_i, count, &dl_cursor, &last_soff);
    const uint32_t seg_n = seg_end - in_i;
    const uint32_t n_in = seg_n < seg_cap ? seg_n : seg_cap;
    for (uint32_t si = 0u; si < n_in; si += 1u)
    {
        const uint32_t ti = in_i + si;
        const uint32_t orig_ti = src_base + ti;
        uint32_t soff = (si == 0u) ? seg_base_soff : last_soff;
        while (dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[dl_cursor] < orig_ti)
        {
            dl_cursor += 1u;
        }
        if (dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[dl_cursor] == orig_ti)
        {
            soff = tile->dyn_line_off[dl_cursor];
        }
        else if ((kinds[ti] == WF_TOK_STR || (kinds[ti] >= WF_TOK_LPAREN && kinds[ti] <= WF_TOK_INC)) &&
                 datas[ti] >= eng->cur_src_start && datas[ti] < eng->cur_src_end)
        {
            soff = datas[ti];
        }
        if (soff > last_soff)
        {
            last_soff = soff;
        }
        const uint8_t fl = (si > 0u) ? wf_pp_space_flag_at(eng, kinds, datas, ti) : 0u;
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
    bool seg_truncated = false;
    const uint32_t n_out = wf_pp_expand_stream_cold(eng, seg_in, n_in, exp_out, seg_cap, seg_allow_defer, &seg_defer, &seg_truncated);
    eng->pp_work_cap = saved_cap;
    if (seg_truncated)
    {
        wf_fail_cold(eng, "macro expansion capacity exceeded");
    }

    bool saw_flt = false;
    if (BUSTER_LIKELY(!(*io_spilled) && out_n + n_out <= max_tile))
    {
        for (uint32_t ei = 0u; ei < n_out; ei += 1u)
        {
            const uint8_t ek = exp_out[ei].kind;
            if (BUSTER_UNLIKELY(ek == WF_TOK_OTHER || ek == WF_TOK_PP_EMPTY || ek == WF_TOK_PP_PLACEMARKER))
            {
                continue;
            }
            out_k[out_n] = ek;
            out_d[out_n] = exp_out[ei].data;
            if (BUSTER_UNLIKELY(ek == WF_TOK_FLOAT))
            {
                saw_flt = true;
            }
            out_n += 1u;
        }
    }
    else
    {
        for (uint32_t ei = 0u; ei < n_out; ei += 1u)
        {
            const uint8_t ek = exp_out[ei].kind;
            if (ek == WF_TOK_OTHER || ek == WF_TOK_PP_EMPTY || ek == WF_TOK_PP_PLACEMARKER)
            {
                continue;
            }
            if (!(*io_spilled) && out_n < max_tile)
            {
                out_k[out_n] = ek;
                out_d[out_n] = exp_out[ei].data;
                if (ek == WF_TOK_FLOAT)
                {
                    saw_flt = true;
                }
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
    if (saw_flt)
    {
        tile->saw_float = true;
    }
    *io_out_n = out_n;
    *io_dl_cursor = dl_cursor;
    *io_last_soff = last_soff;
    *out_defer_stk_cnt = seg_defer;
    return seg_end;
}

typedef struct WfSoaCtx WfSoaCtx;
struct WfSoaCtx
{
    WfEngine* eng;
    WfPhase2State* p2;
    uint8_t* out_k;
    uint32_t* out_d;
    uint32_t out_n;
    uint32_t out_cap;
    uint32_t top_in_i;
    uint32_t inv_soff;
    uint32_t active_ids[16];
    uint32_t active_cnt;
    uint64_t active_bloom;
    uint8_t* scr_base;
    uint32_t scr_depth;
    bool saw_float;
    bool kw_mac;
    bool need_defer;
};

static inline uint32_t wf_pp_ctx_inv_soff(WfSoaCtx* ctx)
{
    if (BUSTER_UNLIKELY(ctx->inv_soff == UINT32_MAX))
    {
        WfPhase2State* const p2 = ctx->p2;
        ctx->inv_soff = wf_pp_resolve_inv_soff(
            ctx->eng, ctx->eng->tile, p2->start_count, p2->out_k, p2->out_d, p2->out_n,
            p2->src_k, p2->src_d, p2->src_base, ctx->top_in_i, p2->count, &p2->dl_cursor, &p2->last_soff);
    }
    return ctx->inv_soff;
}

static inline bool wf_pp_is_active_id(const WfSoaCtx* ctx, uint32_t id)
{
    bool active = false;
    if (BUSTER_UNLIKELY(((ctx->active_bloom >> (id & 63u)) & 1u) != 0u))
    {
        for (uint32_t i = 0u; i < ctx->active_cnt; i += 1u)
        {
            if (ctx->active_ids[i] == id)
            {
                active = true;
                break;
            }
        }
    }
    return active;
}

static inline bool wf_pp_tok_is_active_func(WfEngine* eng, uint8_t k, uint32_t d)
{
    bool is_func = false;
    if ((k == WF_TOK_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, d))
    {
        const uint32_t lmid = eng->macro_of_ident[d];
        const WfMacro* const lmac = lmid != 0u ? wf_pp_get_macro(eng, lmid) : NULL;
        is_func = (lmac != NULL && lmac->mac_kind == WF_MAC_FUNC);
    }
    return is_func;
}

BUSTER_WF_WARM_FE
static bool wf_pp_collect_args_soa(
    WfEngine* eng, const uint8_t* src_k, const uint32_t* src_d, uint32_t start_i, uint32_t src_end,
    bool src_is_body, bool kw_mac, uint32_t param_count, bool is_var,
    uint32_t* arg_s, uint32_t* arg_e, uint16_t* out_arg_mac_mask, uint32_t* out_rparen_i)
{
    const uint32_t fixed_params = (is_var && param_count > 0u) ? (param_count - 1u) : param_count;
    const __m512i vlp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i vrp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    const __m512i vcm = _mm512_set1_epi8((char)WF_TOK_COMMA);
    const __m512i vsc = _mm512_set1_epi8((char)(src_is_body ? WF_TOK_IDENT : WF_TOK_MACRO_IDENT));

    uint32_t ai = start_i;
    uint32_t argc = 0u;
    uint32_t dp = 1u;
    uint16_t mac_mask = 0u;
    bool closed = false;
    arg_s[0] = ai;

    while (ai < src_end)
    {
        const uint32_t rem = src_end - ai;
        const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
        const __m512i vk = _mm512_loadu_si512((const void*)(src_k + ai));
        const uint64_t m_rp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vrp);
        const uint64_t m_lp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vlp);
        const uint64_t m_cm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vcm);
        uint64_t m_id = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vsc);
        if (BUSTER_UNLIKELY(src_is_body && kw_mac))
        {
            const __mmask64 m_kw = _mm512_mask_cmpge_epu8_mask(rm, vk, _mm512_set1_epi8((char)WF_TOK_KW_FIRST)) &
                                   _mm512_mask_cmple_epu8_mask(rm, vk, _mm512_set1_epi8((char)WF_TOK_KW_LAST));
            m_id |= (uint64_t)m_kw;
        }
        if (dp == 1u && m_rp != 0u)
        {
            const uint32_t rp_off = (uint32_t)__builtin_ctzll(m_rp);
            const uint64_t before_rp = (UINT64_C(1) << rp_off) - 1u;
            if (BUSTER_LIKELY(((m_lp | m_id) & before_rp) == 0u))
            {
                uint64_t cb = m_cm & before_rp;
                while (cb != 0u)
                {
                    if (is_var && argc >= fixed_params)
                    {
                        break;
                    }
                    const uint32_t co = (uint32_t)__builtin_ctzll(cb);
                    cb &= cb - 1u;
                    const uint32_t pos = ai + co;
                    if (argc < 16u)
                    {
                        arg_e[argc] = pos;
                    }
                    argc += 1u;
                    if (argc < 16u)
                    {
                        arg_s[argc] = pos + 1u;
                    }
                }
                ai += rp_off;
                closed = true;
                break;
            }
        }
        uint64_t m_ev = m_lp | m_rp | m_cm | m_id;
        while (m_ev != 0u)
        {
            const uint32_t eo = (uint32_t)__builtin_ctzll(m_ev);
            m_ev &= m_ev - 1u;
            const uint32_t pos = ai + eo;
            const uint64_t bit = UINT64_C(1) << eo;
            if ((m_lp & bit) != 0u)
            {
                dp += 1u;
            }
            else if ((m_rp & bit) != 0u)
            {
                dp -= 1u;
                if (dp == 0u)
                {
                    ai = pos;
                    closed = true;
                    break;
                }
            }
            else if ((m_cm & bit) != 0u)
            {
                if (dp == 1u && (!is_var || argc < fixed_params))
                {
                    if (argc < 16u)
                    {
                        arg_e[argc] = pos;
                    }
                    argc += 1u;
                    if (argc < 16u)
                    {
                        arg_s[argc] = pos + 1u;
                    }
                }
            }
            else if (!src_is_body || wf_pp_id_is_macro_bit(eng, src_d[pos]))
            {
                if (argc < 16u)
                {
                    mac_mask |= (uint16_t)(1u << argc);
                }
            }
        }
        if (closed)
        {
            break;
        }
        ai += (rem < 64u ? rem : 64u);
    }

    bool arity_ok = false;
    if (!closed)
    {
        *out_rparen_i = UINT32_MAX;
    }
    else
    {
        if (argc < 16u)
        {
            arg_e[argc] = ai;
        }
        if (is_var)
        {
            if (param_count == 1u || argc + 1u == param_count)
            {
                arity_ok = true;
            }
            else if (argc + 1u == fixed_params && fixed_params < 16u)
            {
                arg_s[fixed_params] = ai;
                arg_e[fixed_params] = ai;
                arity_ok = true;
            }
        }
        else
        {
            arity_ok = (param_count == 0u) ? (argc == 0u && ai == start_i) : (argc + 1u == param_count);
        }
        *out_arg_mac_mask = mac_mask;
        *out_rparen_i = ai;
    }
    return arity_ok;
}

static inline __attribute__((always_inline)) void wf_soa_copy_unmasked_16(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d)
{
    _mm_storeu_si128((__m128i*)dst_k, _mm_loadu_si128((const __m128i*)src_k));
    _mm512_storeu_si512((void*)dst_d, _mm512_loadu_si512((const void*)src_d));
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_exec_mac_soa(
    WfSoaCtx* ctx, uint32_t mid,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t in_i, uint32_t src_end_flags);

static inline uint32_t wf_pp_exec_mac_soa_to(
    WfSoaCtx* ctx, uint32_t mid,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t in_i, uint32_t src_end, bool src_is_body,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t out_cap)
{
    uint8_t* const sv_k = ctx->out_k;
    uint32_t* const sv_d = ctx->out_d;
    const uint32_t sv_n = ctx->out_n;
    const uint32_t sv_cap = ctx->out_cap;
    const bool sv_def = ctx->need_defer;
    ctx->out_k = out_k;
    ctx->out_d = out_d;
    ctx->out_n = *io_out_n;
    ctx->out_cap = out_cap;
    ctx->need_defer = false;
    const uint32_t next_i = wf_pp_exec_mac_soa(ctx, mid, src_k, src_d, in_i, src_end | (src_is_body ? UINT32_C(0x80000000) : 0u));
    if (next_i != UINT32_MAX)
    {
        *io_out_n = ctx->out_n;
    }
    ctx->out_k = sv_k;
    ctx->out_d = sv_d;
    ctx->out_n = sv_n;
    ctx->out_cap = sv_cap;
    ctx->need_defer = sv_def;
    return next_i;
}

// Expands a SoA token slice `[start_i .. end_i)` directly into `out_k/out_d`: used for BOTH recursive arg prescan AND Direct-SoA X-lists!
BUSTER_WF_WARM_FE
static bool wf_pp_expand_range_soa(
    WfSoaCtx* ctx, const uint8_t* src_k, const uint32_t* src_d,
    uint32_t start_i, uint32_t end_i, bool src_is_body,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t out_cap)
{
    WfEngine* const eng = ctx->eng;
    const uint16_t* const mac_of_id = eng->macro_of_ident;
    const __m512i vsc = _mm512_set1_epi8((char)(src_is_body ? WF_TOK_IDENT : WF_TOK_MACRO_IDENT));
    const __m512i vflt = _mm512_set1_epi8((char)WF_TOK_FLOAT);
    const bool check_kw = src_is_body && ctx->kw_mac;
    uint32_t i = start_i;
    uint32_t on = *io_out_n;
    bool ok = true;

    while (i < end_i && ok)
    {
        const uint32_t run_s = i;
        uint32_t stop_i = end_i;
        uint32_t stop_mid = 0u;

        while (i < end_i)
        {
            const uint32_t rem = end_i - i;
            const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
            const __m512i vk = _mm512_loadu_si512((const void*)(src_k + i));
            if (BUSTER_UNLIKELY(src_is_body && _mm512_mask_cmpeq_epi8_mask(rm, vk, vflt) != 0u))
            {
                ctx->saw_float = true;
            }
            uint64_t m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vsc);
            if (BUSTER_UNLIKELY(check_kw))
            {
                m |= (uint64_t)(_mm512_mask_cmpge_epu8_mask(rm, vk, _mm512_set1_epi8((char)WF_TOK_KW_FIRST)) &
                                _mm512_mask_cmple_epu8_mask(rm, vk, _mm512_set1_epi8((char)WF_TOK_KW_LAST)));
            }
            if (!src_is_body)
            {
                if (m != 0u)
                {
                    stop_i = i + (uint32_t)__builtin_ctzll(m);
                    stop_mid = mac_of_id[src_d[stop_i]];
                    break;
                }
            }
            else
            {
                while (m != 0u)
                {
                    const uint32_t pos = i + (uint32_t)__builtin_ctzll(m);
                    m &= m - 1u;
                    const uint32_t id = src_d[pos];
                    if (wf_pp_id_is_macro_bit(eng, id))
                    {
                        stop_i = pos;
                        stop_mid = mac_of_id[id];
                        break;
                    }
                }
                if (stop_i != end_i)
                {
                    break;
                }
            }
            i += (rem < 64u ? rem : 64u);
        }

        if (stop_i > run_s)
        {
            const uint32_t rl = stop_i - run_s;
            if (BUSTER_UNLIKELY(on + rl > out_cap))
            {
                ok = false;
                break;
            }
            if (rl == 1u)
            {
                out_k[on] = src_k[run_s];
                out_d[on] = src_d[run_s];
            }
            else if (BUSTER_LIKELY(rl <= 16u))
            {
                wf_soa_copy_unmasked_16(out_k + on, out_d + on, src_k + run_s, src_d + run_s);
            }
            else
            {
                wf_soa_copy_warm(out_k + on, out_d + on, src_k + run_s, src_d + run_s, rl);
            }
            on += rl;
        }
        if (stop_i >= end_i)
        {
            break;
        }

        if (BUSTER_UNLIKELY(stop_mid == 0u))
        {
            if (on >= out_cap)
            {
                ok = false;
                break;
            }
            out_k[on] = wf_pp_base_kind_for_id(src_d[stop_i]);
            out_d[on] = src_d[stop_i];
            on += 1u;
            i = stop_i + 1u;
            continue;
        }
        const uint32_t next_i = wf_pp_exec_mac_soa_to(ctx, stop_mid, src_k, src_d, stop_i, end_i, src_is_body,
                                                      out_k, out_d, &on, out_cap);
        if (next_i == UINT32_MAX)
        {
            ok = false;
            break;
        }
        i = next_i;
    }

    if (ok)
    {
        *io_out_n = on;
    }
    return ok;
}

typedef struct WfSoaArgs WfSoaArgs;
struct WfSoaArgs
{
    uint32_t arg_s[16];
    uint32_t arg_e[16];
    const uint8_t* exp_k[16];
    const uint32_t* exp_d[16];
    uint32_t exp_s[16];
    uint32_t exp_e[16];
};

// Outlined BUSTER_WF_BC_PASTE executor: keeps cold ## pasting out of wf_pp_exec_mac_soa's hot instruction footprint.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) bool wf_pp_exec_paste_bc_cold(
    WfSoaCtx* ctx, const WfSoaArgs* sa,
    const uint8_t* bks, const uint8_t* bls, const uint32_t* bds,
    const uint32_t* bc, uint32_t bc_len, uint32_t* io_pc, uint32_t nop,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t src_end, bool src_is_body, uint32_t next_i,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_on, uint32_t out_cap)
{
    WfEngine* const eng = ctx->eng;
    uint32_t pc = *io_pc;
    uint32_t on = *io_on;
    bool have_cur = false;
    uint8_t ck = 0u, cl = 0u;
    uint32_t cd = 0u;
    bool ok = true;
    for (uint32_t c = 0u; c < nop && ok; c += 1u)
    {
        const uint32_t pop = bc[pc++];
        const uint32_t pkind = pop >> BUSTER_WF_BC_OP_SHIFT;
        const uint32_t ppay = pop & UINT32_C(0x0fffffff);
        if (pkind == BUSTER_WF_BC_ARG_RAW || pkind == BUSTER_WF_BC_ARG_EXP)
        {
            const bool is_exp_arg = (pkind == BUSTER_WF_BC_ARG_EXP);
            const uint8_t* const ak_p = is_exp_arg ? sa->exp_k[ppay] : src_k;
            const uint32_t* const ad_p = is_exp_arg ? sa->exp_d[ppay] : src_d;
            const uint32_t as = is_exp_arg ? sa->exp_s[ppay] : sa->arg_s[ppay];
            const uint32_t ae = is_exp_arg ? sa->exp_e[ppay] : sa->arg_e[ppay];
            const bool arg_body = is_exp_arg ? (ak_p == eng->pp_tok_kind) : src_is_body;
            if (as == ae)
            {
                continue;
            }
            uint8_t k0 = ak_p[as];
            uint32_t d0 = ad_p[as];
            if (k0 == WF_TOK_PP_NUMBER)
            {
                ok = false;
                break;
            }
            if (k0 == WF_TOK_MACRO_IDENT)
            {
                k0 = wf_pp_base_kind_for_id(d0);
            }
            if (!have_cur)
            {
                ck = k0;
                cl = 0u;
                cd = d0;
                have_cur = true;
            }
            else
            {
                uint8_t pk = 0u, pl = 0u;
                uint32_t pd = 0u;
                if (!wf_pp_paste_pair_fast(eng, ck, cl, cd, k0, 0u, d0, &pk, &pl, &pd))
                {
                    WfPpTok tl = { .kind = ck, .len = cl, .flags = 0u, .hs_len = 0u, .data = cd, .src_off = 0u, .hs_off = 0u };
                    WfPpTok tr = { .kind = k0, .len = 0u, .flags = 0u, .hs_len = 0u, .data = d0, .src_off = 0u, .hs_off = 0u };
                    const WfPpTok tp = wf_pp_paste_pair_cold(eng, &tl, &tr);
                    pk = tp.kind;
                    pl = tp.len;
                    pd = tp.data;
                }
                if (pk == WF_TOK_PP_PLACEMARKER)
                {
                    have_cur = false;
                }
                else
                {
                    ck = pk;
                    cl = pl;
                    cd = pd;
                }
            }
            if (ae - as > 1u)
            {
                if (have_cur)
                {
                    if (ck == WF_TOK_OTHER || ck == WF_TOK_PP_EMPTY || ck == WF_TOK_PP_NUMBER ||
                        ck == WF_TOK_MACRO_IDENT ||
                        ((ck == WF_TOK_IDENT || (ck >= WF_TOK_KW_FIRST && ck <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cd)) ||
                        on >= out_cap)
                    {
                        ok = false;
                        break;
                    }
                    out_k[on] = ck;
                    out_d[on] = cd;
                    if (ck == WF_TOK_FLOAT)
                    {
                        ctx->saw_float = true;
                    }
                    on += 1u;
                    have_cur = false;
                }
                if (ae - as > 2u)
                {
                    if (!wf_pp_expand_range_soa(ctx, ak_p, ad_p, as + 1u, ae - 1u, arg_body, out_k, out_d, &on, out_cap))
                    {
                        ok = false;
                        break;
                    }
                }
                uint8_t kl = ak_p[ae - 1u];
                uint32_t dl = ad_p[ae - 1u];
                if (kl == WF_TOK_PP_NUMBER)
                {
                    ok = false;
                    break;
                }
                if (kl == WF_TOK_MACRO_IDENT)
                {
                    kl = wf_pp_base_kind_for_id(dl);
                }
                ck = kl;
                cl = 0u;
                cd = dl;
                have_cur = true;
            }
        }
        else
        {
            uint8_t rk = 0u;
            uint8_t rl = 0u;
            uint32_t rd = 0u;
            if (pkind == BUSTER_WF_BC_DYN)
            {
                wf_pp_emit_dyn_soa(eng, (uint8_t)ppay, wf_pp_ctx_inv_soff(ctx), &rk, &rd, 0u);
            }
            else
            {
                const uint32_t rel = ppay & 0x3fffu;
                rk = bks[rel];
                rl = bls[rel];
                rd = bds[rel];
            }
            if (!have_cur)
            {
                ck = rk;
                cl = rl;
                cd = rd;
                have_cur = true;
            }
            else
            {
                uint8_t pk = 0u, pl = 0u;
                uint32_t pd = 0u;
                if (!wf_pp_paste_pair_fast(eng, ck, cl, cd, rk, rl, rd, &pk, &pl, &pd))
                {
                    WfPpTok tl = { .kind = ck, .len = cl, .flags = 0u, .hs_len = 0u, .data = cd, .src_off = 0u, .hs_off = 0u };
                    WfPpTok tr = { .kind = rk, .len = rl, .flags = 0u, .hs_len = 0u, .data = rd, .src_off = 0u, .hs_off = 0u };
                    const WfPpTok tp = wf_pp_paste_pair_cold(eng, &tl, &tr);
                    pk = tp.kind;
                    pl = tp.len;
                    pd = tp.data;
                }
                if (pk == WF_TOK_PP_PLACEMARKER)
                {
                    have_cur = false;
                }
                else
                {
                    ck = pk;
                    cl = pl;
                    cd = pd;
                }
            }
        }
    }
    if (ok)
    {
        *io_pc = pc;
        if (!have_cur || ck == WF_TOK_PP_PLACEMARKER)
        {
            *io_on = on;
        }
        else if (ck == WF_TOK_OTHER || ck == WF_TOK_PP_EMPTY || ck == WF_TOK_PP_NUMBER)
        {
            ok = false;
        }
        else
        {
            bool emitted = false;
            if (ck == WF_TOK_MACRO_IDENT || ((ck == WF_TOK_IDENT || (ck >= WF_TOK_KW_FIRST && ck <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cd)))
            {
                const uint32_t pmid = eng->macro_of_ident[cd];
                if (pmid == 0u)
                {
                    ck = wf_pp_base_kind_for_id(cd);
                }
                else if (wf_pp_is_active_id(ctx, cd))
                {
                    ok = false;
                }
                else
                {
                    const WfMacro* const pm = wf_pp_get_macro(eng, pmid);
                    if (pm->mac_kind == WF_MAC_FUNC)
                    {
                        bool next_lp = false;
                        if (pc < bc_len && (bc[pc] >> BUSTER_WF_BC_OP_SHIFT) == BUSTER_WF_BC_LIT && bks[bc[pc] & 0x3fffu] == WF_TOK_LPAREN)
                        {
                            next_lp = true;
                        }
                        else if (pc == bc_len && next_i < src_end && src_k[next_i] == WF_TOK_LPAREN)
                        {
                            next_lp = true;
                        }
                        if (next_lp)
                        {
                            ok = false;
                        }
                        else
                        {
                            ck = wf_pp_base_kind_for_id(cd);
                        }
                    }
                    else
                    {
                        const uint8_t mk1 = WF_TOK_MACRO_IDENT;
                        ok = wf_pp_exec_mac_soa_to(ctx, pmid, &mk1, &cd, 0u, 1u, false, out_k, out_d, &on, out_cap) != UINT32_MAX;
                        if (ok)
                        {
                            *io_on = on;
                        }
                        emitted = true;
                    }
                }
            }
            if (ok && !emitted)
            {
                if (on >= out_cap)
                {
                    ok = false;
                }
                else
                {
                    out_k[on] = ck;
                    out_d[on] = cd;
                    if (ck == WF_TOK_FLOAT)
                    {
                        ctx->saw_float = true;
                    }
                    *io_on = on + 1u;
                }
            }
        }
    }
    return ok;
}

// Hoisted Direct-SoA X-list range expander: when a macro body starts with `X(...)` (repeated X-macro invocations),
// hoists `X`'s plan validation, active-set check, and compiled bytecode pointer once outside the loop,
// streaming all `X(...)` rows directly into `out_k/out_d` without per-row wf_pp_exec_mac_soa dispatch.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) bool wf_pp_expand_xlist_soa_cold(
    WfSoaCtx* ctx, const uint8_t* src_k, const uint32_t* src_d,
    uint32_t start_i, uint32_t end_i,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t out_cap)
{
    WfEngine* const eng = ctx->eng;
    bool ret = false;
    bool fallback = false;
    bool done = false;
    uint32_t fallback_i = start_i;
    uint32_t x_id = 0u;
    uint32_t x_mid = 0u;
    WfMacro* xmac = NULL;

    if (start_i + 2u >= end_i || src_k[start_i] != WF_TOK_IDENT || src_k[start_i + 1u] != WF_TOK_LPAREN ||
        ctx->active_cnt + 1u >= 16u)
    {
        fallback = true;
    }
    else
    {
        x_id = src_d[start_i];
        if (!wf_pp_id_is_macro_bit(eng, x_id) || wf_pp_is_active_id(ctx, x_id))
        {
            fallback = true;
        }
        else
        {
            x_mid = eng->macro_of_ident[x_id];
            if (x_mid == 0u)
            {
                fallback = true;
            }
            else
            {
                xmac = wf_pp_get_macro(eng, x_mid);
                if (xmac->mac_kind != WF_MAC_FUNC)
                {
                    fallback = true;
                }
            }
        }
    }

    if (!fallback && xmac->tok_count == 0u)
    {
        uint32_t i = start_i;
        bool ok_e = true;
        while (i < end_i)
        {
            if (i + 1u < end_i && src_k[i] == WF_TOK_IDENT && src_d[i] == x_id && src_k[i + 1u] == WF_TOK_LPAREN)
            {
                const uint32_t after = wf_pp_skip_balanced_parens_fast(src_k, i + 1u, end_i);
                if (after == UINT32_MAX)
                {
                    ok_e = false;
                    break;
                }
                i = after;
                continue;
            }
            fallback = true;
            fallback_i = i;
            break;
        }
        if (!fallback)
        {
            ret = ok_e;
            done = true;
        }
    }

    const WfPpTmpl* tmpl = NULL;
    if (!fallback && !done)
    {
        const uint32_t mac_gen = eng->pp_macro_gen;
        if (BUSTER_UNLIKELY(!wf_pp_plan_valid(eng, x_mid, xmac, mac_gen)))
        {
            wf_pp_compile_tmpl_cold(eng, x_mid, xmac, mac_gen);
        }
        if (xmac->cached_mode != 7u)
        {
            fallback = true;
        }
        else
        {
            tmpl = &eng->pp_tmpls[xmac->param_start];
            if ((tmpl->flags & (BUSTER_WF_TMPL_DYN | BUSTER_WF_TMPL_CALL_OBJ)) != 0u ||
                (xmac->cached_has_flt & BUSTER_WF_CF_BLUE_PAINT) != 0u)
            {
                fallback = true;
            }
            else if (BUSTER_UNLIKELY((tmpl->dep_bloom & ctx->active_bloom) != 0u &&
                                      !wf_pp_plan_active_disjoint(eng, x_mid, ctx->active_ids, ctx->active_cnt)))
            {
                fallback = true;
            }
        }
    }

    if (fallback)
    {
        ret = wf_pp_expand_range_soa(ctx, src_k, src_d, fallback_i, end_i, true, out_k, out_d, io_out_n, out_cap);
        done = true;
    }

    if (!done)
    {
        if (!ctx->saw_float)
        {
            const __m512i vflt = _mm512_set1_epi8((char)WF_TOK_FLOAT);
            for (uint32_t fi = start_i; fi < end_i; fi += 64u)
            {
                const uint32_t rem = end_i - fi;
                const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
                if (BUSTER_UNLIKELY(_mm512_mask_cmpeq_epi8_mask(rm, _mm512_loadu_si512((const void*)(src_k + fi)), vflt) != 0u))
                {
                    ctx->saw_float = true;
                    break;
                }
            }
        }

        const uint8_t* const bks = eng->pp_tok_kind + tmpl->lit_off;
        const uint8_t* const bls = eng->pp_tok_len + tmpl->lit_off;
        const uint32_t* const bds = eng->pp_tok_data + tmpl->lit_off;
        const uint32_t* const bc = eng->pp_bc + tmpl->bc_off;
        const uint32_t bc_len = tmpl->bc_len;
        const uint32_t np = (uint32_t)tmpl->param_count;
        const bool is_var = (tmpl->flags & BUSTER_WF_TMPL_VARIADIC) != 0u;
        const bool is_simple2 = (tmpl->flags & (BUSTER_WF_TMPL_PASTE | BUSTER_WF_TMPL_STR | BUSTER_WF_TMPL_PARAM_CALL)) == 0u;
        const uint16_t exp_pmask = tmpl->exp_pmask;
        const bool check_nested_comma = (tmpl->flags & BUSTER_WF_TMPL_NESTED_PARAM) != 0u;
        const __m512i vcom = _mm512_set1_epi8((char)WF_TOK_COMMA);
        const uint64_t prev_bloom = ctx->active_bloom;
        const uint64_t x_bloom = prev_bloom | (UINT64_C(1) << (x_id & 63u));
        const bool kw_mac = ctx->kw_mac;

        uint32_t i = start_i;
        uint32_t on = *io_out_n;
        bool ok = true;
        while (i < end_i && ok)
        {
            if (BUSTER_LIKELY(i + 1u < end_i && src_k[i] == WF_TOK_IDENT && src_d[i] == x_id && src_k[i + 1u] == WF_TOK_LPAREN))
            {
                WfSoaArgs sa;
                uint16_t arg_mac_mask = 0u;
                uint32_t rparen_i = 0u;
                if (!wf_pp_collect_args_soa(eng, src_k, src_d, i + 2u, end_i, true, kw_mac,
                                            np, is_var, sa.arg_s, sa.arg_e, &arg_mac_mask, &rparen_i))
                {
                    ok = false;
                    break;
                }
                const uint32_t next_i = rparen_i + 1u;
                const uint32_t on_row0 = on;
                const uint16_t prescan_mask = (uint16_t)(exp_pmask & arg_mac_mask);

                if (BUSTER_LIKELY(prescan_mask == 0u && is_simple2))
                {
                    for (uint32_t pc = 0u; pc < bc_len; pc += 1u)
                    {
                        const uint32_t ins = bc[pc];
                        if ((ins >> BUSTER_WF_BC_OP_SHIFT) == BUSTER_WF_BC_LIT)
                        {
                            const uint32_t rel = ins & 0x3fffu;
                            const uint32_t rl = (ins >> 14) & 0x3fffu;
                            if (BUSTER_UNLIKELY(on + rl > out_cap))
                            {
                                ok = false;
                                break;
                            }
                            if (rl == 1u)
                            {
                                out_k[on] = bks[rel];
                                out_d[on] = bds[rel];
                            }
                            else if (BUSTER_LIKELY(rl <= 16u))
                            {
                                wf_soa_copy_unmasked_16(out_k + on, out_d + on, bks + rel, bds + rel);
                            }
                            else
                            {
                                wf_soa_copy_warm(out_k + on, out_d + on, bks + rel, bds + rel, rl);
                            }
                            on += rl;
                        }
                        else
                        {
                            const uint32_t pid = ins & 15u;
                            const uint32_t as = sa.arg_s[pid];
                            const uint32_t al = sa.arg_e[pid] - as;
                            if (al != 0u)
                            {
                                if (BUSTER_UNLIKELY(on + al > out_cap))
                                {
                                    ok = false;
                                    break;
                                }
                                if (al == 1u)
                                {
                                    out_k[on] = src_k[as];
                                    out_d[on] = src_d[as];
                                }
                                else if (BUSTER_LIKELY(al <= 16u))
                                {
                                    wf_soa_copy_unmasked_16(out_k + on, out_d + on, src_k + as, src_d + as);
                                }
                                else
                                {
                                    wf_soa_copy_warm(out_k + on, out_d + on, src_k + as, src_d + as, al);
                                }
                                on += al;
                            }
                        }
                    }
                }
                else
                {
                    const uint32_t saved_depth = ctx->scr_depth;
                    uint8_t* pk_buf = NULL;
                    uint32_t* pd_buf = NULL;
                    uint32_t pused = 0u;
                    bool row_ok = true;
                    if (prescan_mask != 0u)
                    {
                        if (ctx->scr_depth >= 16u)
                        {
                            row_ok = false;
                        }
                        else
                        {
                            pk_buf = ctx->scr_base + ctx->scr_depth * 81920u;
                            pd_buf = (uint32_t*)(pk_buf + 16384u);
                            ctx->scr_depth += 1u;
                        }
                    }
                    for (uint32_t p = 0u; p < np && row_ok; p += 1u)
                    {
                        if (((prescan_mask >> p) & 1u) != 0u)
                        {
                            const uint32_t es = pused;
                            uint32_t ee = es;
                            if (!wf_pp_expand_range_soa(ctx, src_k, src_d, sa.arg_s[p], sa.arg_e[p], true,
                                                        pk_buf, pd_buf, &ee, 16320u))
                            {
                                row_ok = false;
                                break;
                            }
                            if (check_nested_comma && ee > es)
                            {
                                bool has_comma = false;
                                for (uint32_t k = es; k < ee; k += 64u)
                                {
                                    const uint32_t rem = ee - k;
                                    const uint64_t valid = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                                    if (((uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(pk_buf + k)), vcom) & valid) != 0u)
                                    {
                                        has_comma = true;
                                        break;
                                    }
                                }
                                if (BUSTER_UNLIKELY(has_comma))
                                {
                                    uint32_t ndp = 0u;
                                    for (uint32_t k = es; k < ee; k += 1u)
                                    {
                                        const uint8_t ek = pk_buf[k];
                                        if (ek == WF_TOK_LPAREN)
                                        {
                                            ndp += 1u;
                                        }
                                        else if (ek == WF_TOK_RPAREN && ndp > 0u)
                                        {
                                            ndp -= 1u;
                                        }
                                        else if (ek == WF_TOK_COMMA && ndp == 0u)
                                        {
                                            row_ok = false;
                                            break;
                                        }
                                    }
                                }
                            }
                            if (!row_ok)
                            {
                                break;
                            }
                            pused = ee;
                            sa.exp_k[p] = pk_buf;
                            sa.exp_d[p] = pd_buf;
                            sa.exp_s[p] = es;
                            sa.exp_e[p] = ee;
                        }
                        else
                        {
                            sa.exp_k[p] = src_k;
                            sa.exp_d[p] = src_d;
                            sa.exp_s[p] = sa.arg_s[p];
                            sa.exp_e[p] = sa.arg_e[p];
                        }
                    }
                    if (row_ok)
                    {
                        ctx->active_ids[ctx->active_cnt++] = x_id;
                        ctx->active_bloom = x_bloom;
                        uint32_t pc = 0u;
                        while (pc < bc_len && row_ok)
                        {
                            const uint32_t ins = bc[pc++];
                            const uint32_t op = ins >> BUSTER_WF_BC_OP_SHIFT;
                            const uint32_t pay = ins & UINT32_C(0x0fffffff);
                            switch (op)
                            {
                                case BUSTER_WF_BC_LIT:
                                {
                                    const uint32_t rel = pay & 0x3fffu;
                                    const uint32_t rl = pay >> 14;
                                    if (on + rl > out_cap)
                                    {
                                        row_ok = false;
                                        break;
                                    }
                                    if (rl == 1u)
                                    {
                                        out_k[on] = bks[rel];
                                        out_d[on] = bds[rel];
                                    }
                                    else if (BUSTER_LIKELY(rl <= 16u))
                                    {
                                        wf_soa_copy_unmasked_16(out_k + on, out_d + on, bks + rel, bds + rel);
                                    }
                                    else
                                    {
                                        wf_soa_copy_warm(out_k + on, out_d + on, bks + rel, bds + rel, rl);
                                    }
                                    on += rl;
                                    break;
                                }
                                case BUSTER_WF_BC_ARG_EXP:
                                {
                                    const uint32_t es = sa.exp_s[pay];
                                    const uint32_t al = sa.exp_e[pay] - es;
                                    if (al > 0u)
                                    {
                                        if (on + al > out_cap)
                                        {
                                            row_ok = false;
                                            break;
                                        }
                                        if (al == 1u)
                                        {
                                            out_k[on] = sa.exp_k[pay][es];
                                            out_d[on] = sa.exp_d[pay][es];
                                        }
                                        else if (BUSTER_LIKELY(al <= 16u))
                                        {
                                            wf_soa_copy_unmasked_16(out_k + on, out_d + on, sa.exp_k[pay] + es, sa.exp_d[pay] + es);
                                        }
                                        else
                                        {
                                            wf_soa_copy_warm(out_k + on, out_d + on, sa.exp_k[pay] + es, sa.exp_d[pay] + es, al);
                                        }
                                        on += al;
                                        if (BUSTER_UNLIKELY((tmpl->flags & BUSTER_WF_TMPL_PARAM_CALL) != 0u &&
                                                             wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u])))
                                        {
                                            row_ok = false;
                                            break;
                                        }
                                    }
                                    break;
                                }
                                case BUSTER_WF_BC_STR_RAW:
                                {
                                    if (on >= out_cap)
                                    {
                                        row_ok = false;
                                        break;
                                    }
                                    const uint32_t sd = wf_pp_stringify_soa_cold(eng, src_k, src_d, sa.arg_s[pay], sa.arg_e[pay], true);
                                    if (sd == UINT32_MAX)
                                    {
                                        row_ok = false;
                                        break;
                                    }
                                    out_k[on] = WF_TOK_STR;
                                    out_d[on] = sd;
                                    on += 1u;
                                    break;
                                }
                                case BUSTER_WF_BC_STR_EXP:
                                {
                                    if (on >= out_cap)
                                    {
                                        row_ok = false;
                                        break;
                                    }
                                    if (((arg_mac_mask >> pay) & 1u) == 0u)
                                    {
                                        const uint32_t sd = wf_pp_stringify_soa_cold(eng, src_k, src_d, sa.arg_s[pay], sa.arg_e[pay], true);
                                        if (sd == UINT32_MAX)
                                        {
                                            row_ok = false;
                                            break;
                                        }
                                        out_k[on] = WF_TOK_STR;
                                        out_d[on] = sd;
                                        on += 1u;
                                    }
                                    else if (sa.exp_e[pay] - sa.exp_s[pay] <= 1u)
                                    {
                                        out_k[on] = WF_TOK_STR;
                                        out_d[on] = wf_pp_stringify_soa_cold(eng, sa.exp_k[pay], sa.exp_d[pay], sa.exp_s[pay], sa.exp_e[pay], false);
                                        on += 1u;
                                    }
                                    else
                                    {
                                        row_ok = false;
                                    }
                                    break;
                                }
                                case BUSTER_WF_BC_PASTE:
                                    row_ok = wf_pp_exec_paste_bc_cold(
                                        ctx, &sa, bks, bls, bds, bc, bc_len, &pc, pay,
                                        src_k, src_d, end_i, true, next_i, out_k, out_d, &on, out_cap);
                                    break;
                                default:
                                    row_ok = false;
                                    break;
                            }
                        }
                        ctx->active_cnt -= 1u;
                        ctx->active_bloom = prev_bloom;
                    }
                    ctx->scr_depth = saved_depth;
                    if (!row_ok)
                    {
                        ok = false;
                    }
                }

                if (ok && BUSTER_UNLIKELY(on > on_row0 && next_i < end_i && src_k[next_i] == WF_TOK_LPAREN))
                {
                    if (wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u]))
                    {
                        ok = false;
                    }
                }
                i = next_i;
                continue;
            }

            const uint8_t rk = src_k[i];
            if (rk == WF_TOK_IDENT || (kw_mac && rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST))
            {
                const uint32_t rid = src_d[i];
                if (wf_pp_id_is_macro_bit(eng, rid))
                {
                    const uint32_t rmid = eng->macro_of_ident[rid];
                    if (rmid != 0u)
                    {
                        const uint32_t next_i = wf_pp_exec_mac_soa_to(ctx, rmid, src_k, src_d, i, end_i, true,
                                                                      out_k, out_d, &on, out_cap);
                        if (next_i == UINT32_MAX)
                        {
                            ok = false;
                            break;
                        }
                        i = next_i;
                        continue;
                    }
                }
            }
            if (BUSTER_UNLIKELY(on >= out_cap))
            {
                ok = false;
                break;
            }
            out_k[on] = rk;
            out_d[on] = src_d[i];
            on += 1u;
            i += 1u;
        }

        if (ok)
        {
            if ((tmpl->flags & BUSTER_WF_TMPL_FLT) != 0u)
            {
                ctx->saw_float = true;
            }
            wf_pp_replay_flat_deps(eng, x_mid);
            *io_out_n = on;
            ret = true;
        }
    }
    return ret;
}

// Outlined Direct-SoA 1-param streaming for large non-paste WF_MAC_FUNC X-lists (CV_Reg_X64_XList(X), UI_InitStacks(state), etc.).
BUSTER_WF_WARM_FE
static __attribute__((noinline)) bool wf_pp_exec_xlist1_cold(
    WfSoaCtx* ctx, const WfMacro* mac,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t in_i, uint32_t src_end, bool src_is_body,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t out_cap,
    uint32_t* out_next_i, bool* out_need_defer)
{
    WfEngine* const eng = ctx->eng;
    bool ret = false;
    uint32_t arg_s[16];
    uint32_t arg_e[16];
    uint16_t arg_mac_mask = 0u;
    uint32_t rparen_i = 0u;
    if (!wf_pp_collect_args_soa(eng, src_k, src_d, in_i + 2u, src_end, src_is_body, ctx->kw_mac,
                                1u, false, arg_s, arg_e, &arg_mac_mask, &rparen_i))
    {
        if (rparen_i == UINT32_MAX && ctx->active_cnt == 0u && !ctx->p2->is_eof)
        {
            *out_need_defer = true;
        }
    }
    else
    {
        uint8_t ak0 = 0u;
        uint32_t ad0 = 0u;
        bool have_single = false;
        const uint32_t saved_depth = ctx->scr_depth;
        if ((arg_mac_mask & 1u) == 0u)
        {
            if (arg_e[0] - arg_s[0] == 1u)
            {
                ak0 = src_k[arg_s[0]];
                ad0 = src_d[arg_s[0]];
                if (ak0 == WF_TOK_MACRO_IDENT)
                {
                    ak0 = wf_pp_base_kind_for_id(ad0);
                }
                have_single = true;
            }
        }
        else if (arg_e[0] - arg_s[0] == 1u)
        {
            uint8_t rk = src_k[arg_s[0]];
            uint32_t rd = src_d[arg_s[0]];
            if (rk == WF_TOK_MACRO_IDENT)
            {
                rk = wf_pp_base_kind_for_id(rd);
            }
            if (wf_pp_tok_is_active_func(eng, rk, rd))
            {
                ak0 = rk;
                ad0 = rd;
                have_single = true;
            }
            else if (ctx->scr_depth + 1u < 16u)
            {
                uint8_t* const tkb = ctx->scr_base + ctx->scr_depth * 81920u;
                uint32_t* const tdb = (uint32_t*)(tkb + 16384u);
                ctx->scr_depth += 1u;
                uint32_t ee = 0u;
                if (wf_pp_expand_range_soa(ctx, src_k, src_d, arg_s[0], arg_e[0], src_is_body, tkb, tdb, &ee, 16320u) && ee == 1u)
                {
                    ak0 = tkb[0];
                    ad0 = tdb[0];
                    if (ak0 == WF_TOK_MACRO_IDENT)
                    {
                        ak0 = wf_pp_base_kind_for_id(ad0);
                    }
                    have_single = true;
                }
                ctx->scr_depth = saved_depth;
            }
        }

        if (have_single)
        {
            uint8_t* const pk_buf = ctx->scr_base + ctx->scr_depth * 81920u;
            uint32_t* const pd_buf = (uint32_t*)(pk_buf + 16384u);
            ctx->scr_depth += 1u;
            const uint32_t bn = mac->tok_count;
            const uint8_t* const bks = eng->pp_tok_kind + mac->tok_start;
            const uint8_t* const bfls = eng->pp_tok_flags + mac->tok_start;
            const uint32_t* const bds = eng->pp_tok_data + mac->tok_start;
            const __m512i vpar = _mm512_set1_epi8((char)WF_TOK_PP_PARAM);
            const __m512i vstr = _mm512_set1_epi8((char)BUSTER_WF_PP_PARAM_STR);
            const __m512i vak = _mm512_set1_epi8((char)ak0);
            const __m512i vad = _mm512_set1_epi32((int)ad0);
            uint32_t bi = 0u;
            bool sub_ok = true;
            while (bi + 64u <= bn)
            {
                const __m512i vk = _mm512_loadu_si512((const void*)(bks + bi));
                const __mmask64 pm = _mm512_cmpeq_epi8_mask(vk, vpar);
                if (pm != 0u && _mm512_mask_test_epi8_mask(pm, _mm512_loadu_si512((const void*)(bfls + bi)), vstr) != 0u)
                {
                    sub_ok = false;
                    break;
                }
                _mm512_storeu_si512((void*)(pk_buf + bi), _mm512_mask_blend_epi8(pm, vk, vak));
                const uint64_t pm64 = (uint64_t)pm;
                _mm512_storeu_si512((void*)(pd_buf + bi), _mm512_mask_blend_epi32((__mmask16)pm64, _mm512_loadu_si512((const void*)(bds + bi)), vad));
                _mm512_storeu_si512((void*)(pd_buf + bi + 16u), _mm512_mask_blend_epi32((__mmask16)(pm64 >> 16), _mm512_loadu_si512((const void*)(bds + bi + 16u)), vad));
                _mm512_storeu_si512((void*)(pd_buf + bi + 32u), _mm512_mask_blend_epi32((__mmask16)(pm64 >> 32), _mm512_loadu_si512((const void*)(bds + bi + 32u)), vad));
                _mm512_storeu_si512((void*)(pd_buf + bi + 48u), _mm512_mask_blend_epi32((__mmask16)(pm64 >> 48), _mm512_loadu_si512((const void*)(bds + bi + 48u)), vad));
                bi += 64u;
            }
            for (; sub_ok && bi < bn; bi += 1u)
            {
                const bool is_p = (bks[bi] == WF_TOK_PP_PARAM);
                if (is_p && (bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    sub_ok = false;
                    break;
                }
                pk_buf[bi] = is_p ? ak0 : bks[bi];
                pd_buf[bi] = is_p ? ad0 : bds[bi];
            }
            if (!sub_ok)
            {
                ctx->scr_depth = saved_depth;
            }
            else
            {
                const uint32_t on0 = *io_out_n;
                uint32_t on = on0;
                const uint64_t prev_bloom = ctx->active_bloom;
                ctx->active_ids[ctx->active_cnt++] = mac->ident_id;
                ctx->active_bloom = prev_bloom | (UINT64_C(1) << (mac->ident_id & 63u));
                bool xok = wf_pp_expand_xlist_soa_cold(ctx, pk_buf, pd_buf, 0u, bn, out_k, out_d, &on, out_cap);
                ctx->active_cnt -= 1u;
                ctx->active_bloom = prev_bloom;
                ctx->scr_depth = saved_depth;
                if (xok && on > on0 && rparen_i + 1u < src_end && src_k[rparen_i + 1u] == WF_TOK_LPAREN)
                {
                    if (wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u]))
                    {
                        xok = false;
                    }
                }
                if (!xok)
                {
                    *io_out_n = on0;
                }
                else
                {
                    if (ctx->active_cnt == 0u)
                    {
                        wf_census_mac_stop(eng, WF_CMAC_FUNC_D2_FLAT8, on - on0);
                    }
                    *io_out_n = on;
                    *out_next_i = rparen_i + 1u;
                    ret = true;
                }
            }
        }
    }
    return ret;
}

// Outlined slow bytecode / prescan / paste / stringify template executor (holds the 512B WfSoaArgs frame
// so wf_pp_exec_mac_soa stays ~160B with 6 register args and zero stack arguments).
BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint32_t wf_pp_exec_tmpl_slow_cold(
    WfSoaCtx* ctx, uint32_t mid, const WfMacro* mac, const WfPpTmpl* tmpl,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t src_end_flags,
    uint32_t next_i, const uint32_t* in_arg_s, const uint32_t* in_arg_e, uint16_t arg_mac_mask)
{
    WfEngine* const eng = ctx->eng;
    const bool src_is_body = (src_end_flags >> 31) != 0u;
    const uint32_t src_end = src_end_flags & UINT32_C(0x7fffffff);
    uint8_t* const out_k = ctx->out_k;
    uint32_t* const out_d = ctx->out_d;
    const uint32_t out_cap = ctx->out_cap;
    const uint32_t saved_depth = ctx->scr_depth;
    WfSoaArgs sa;
    bool prep_ok = true;
    uint32_t res_next = UINT32_MAX;

    if (mac->mac_kind == WF_MAC_FUNC)
    {
        const uint32_t pc_cnt = (uint32_t)tmpl->param_count;
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t pi = 0u; pi < pc_cnt; pi += 1u)
        {
            sa.arg_s[pi] = in_arg_s[pi];
            sa.arg_e[pi] = in_arg_e[pi];
        }
        const uint16_t prescan_mask = (uint16_t)(tmpl->exp_pmask & arg_mac_mask);
        uint8_t* pk_buf = NULL;
        uint32_t* pd_buf = NULL;
        uint32_t pused = 0u;
        if (prescan_mask != 0u)
        {
            if (ctx->scr_depth >= 16u)
            {
                prep_ok = false;
            }
            else
            {
                pk_buf = ctx->scr_base + ctx->scr_depth * 81920u;
                pd_buf = (uint32_t*)(pk_buf + 16384u);
                ctx->scr_depth += 1u;
            }
        }
        const __m512i vcom = _mm512_set1_epi8((char)WF_TOK_COMMA);
        for (uint32_t p = 0u; p < pc_cnt && prep_ok; p += 1u)
        {
            if (((prescan_mask >> p) & 1u) != 0u)
            {
                const uint32_t es = pused;
                uint32_t ee = es;
                if (!wf_pp_expand_range_soa(ctx, src_k, src_d, sa.arg_s[p], sa.arg_e[p], src_is_body,
                                            pk_buf, pd_buf, &ee, 16320u))
                {
                    prep_ok = false;
                    break;
                }
                if ((tmpl->flags & BUSTER_WF_TMPL_NESTED_PARAM) != 0u && ee > es)
                {
                    bool has_comma = false;
                    for (uint32_t k = es; k < ee; k += 64u)
                    {
                        const uint32_t rem = ee - k;
                        const uint64_t valid = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                        if (((uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(pk_buf + k)), vcom) & valid) != 0u)
                        {
                            has_comma = true;
                            break;
                        }
                    }
                    if (BUSTER_UNLIKELY(has_comma))
                    {
                        uint32_t ndp = 0u;
                        for (uint32_t k = es; k < ee; k += 1u)
                        {
                            const uint8_t ek = pk_buf[k];
                            if (ek == WF_TOK_LPAREN)
                            {
                                ndp += 1u;
                            }
                            else if (ek == WF_TOK_RPAREN && ndp > 0u)
                            {
                                ndp -= 1u;
                            }
                            else if (ek == WF_TOK_COMMA && ndp == 0u)
                            {
                                prep_ok = false;
                                break;
                            }
                        }
                    }
                }
                if (!prep_ok)
                {
                    break;
                }
                pused = ee;
                sa.exp_k[p] = pk_buf;
                sa.exp_d[p] = pd_buf;
                sa.exp_s[p] = es;
                sa.exp_e[p] = ee;
            }
            else
            {
                sa.exp_k[p] = src_k;
                sa.exp_d[p] = src_d;
                sa.exp_s[p] = sa.arg_s[p];
                sa.exp_e[p] = sa.arg_e[p];
            }
        }
        if (!prep_ok)
        {
            ctx->scr_depth = saved_depth;
        }
    }

    if (prep_ok)
    {
        const uint64_t prev_bloom = ctx->active_bloom;
        ctx->active_ids[ctx->active_cnt++] = mac->ident_id;
        ctx->active_bloom = prev_bloom | (UINT64_C(1) << (mac->ident_id & 63u));
        const uint32_t on0 = ctx->out_n;
        uint32_t on = on0;
        const uint8_t* const bks = eng->pp_tok_kind + tmpl->lit_off;
        const uint8_t* const bls = eng->pp_tok_len + tmpl->lit_off;
        const uint32_t* const bds = eng->pp_tok_data + tmpl->lit_off;
        const uint32_t* const bc = eng->pp_bc + tmpl->bc_off;
        const uint32_t bc_len = tmpl->bc_len;
        bool exec_ok = true;
        uint32_t pc = 0u;

        if (BUSTER_LIKELY((tmpl->flags & (BUSTER_WF_TMPL_DYN | BUSTER_WF_TMPL_PASTE | BUSTER_WF_TMPL_STR | BUSTER_WF_TMPL_CALL_OBJ | BUSTER_WF_TMPL_PARAM_CALL)) == 0u))
        {
            while (pc < bc_len)
            {
                const uint32_t ins = bc[pc++];
                if ((ins >> BUSTER_WF_BC_OP_SHIFT) == BUSTER_WF_BC_LIT)
                {
                    const uint32_t rel = ins & 0x3fffu;
                    const uint32_t rl = (ins >> 14) & 0x3fffu;
                    if (BUSTER_UNLIKELY(on + rl > out_cap))
                    {
                        exec_ok = false;
                        break;
                    }
                    if (rl == 1u)
                    {
                        out_k[on] = bks[rel];
                        out_d[on] = bds[rel];
                    }
                    else if (BUSTER_LIKELY(rl <= 16u))
                    {
                        wf_soa_copy_unmasked_16(out_k + on, out_d + on, bks + rel, bds + rel);
                    }
                    else
                    {
                        wf_soa_copy_warm(out_k + on, out_d + on, bks + rel, bds + rel, rl);
                    }
                    on += rl;
                }
                else
                {
                    const uint32_t pid = ins & 15u;
                    const uint32_t es = sa.exp_s[pid];
                    const uint32_t al = sa.exp_e[pid] - es;
                    if (al != 0u)
                    {
                        if (BUSTER_UNLIKELY(on + al > out_cap))
                        {
                            exec_ok = false;
                            break;
                        }
                        if (al == 1u)
                        {
                            out_k[on] = sa.exp_k[pid][es];
                            out_d[on] = sa.exp_d[pid][es];
                        }
                        else if (BUSTER_LIKELY(al <= 16u))
                        {
                            wf_soa_copy_unmasked_16(out_k + on, out_d + on, sa.exp_k[pid] + es, sa.exp_d[pid] + es);
                        }
                        else
                        {
                            wf_soa_copy_warm(out_k + on, out_d + on, sa.exp_k[pid] + es, sa.exp_d[pid] + es, al);
                        }
                        on += al;
                    }
                }
            }
        }
        else
        {
            while (pc < bc_len && exec_ok)
            {
                const uint32_t ins = bc[pc++];
                const uint32_t op = ins >> BUSTER_WF_BC_OP_SHIFT;
                const uint32_t pay = ins & UINT32_C(0x0fffffff);
                switch (op)
                {
                    case BUSTER_WF_BC_LIT:
                    {
                        const uint32_t rel = pay & 0x3fffu;
                        const uint32_t rl = pay >> 14;
                        if (on + rl > out_cap)
                        {
                            exec_ok = false;
                            break;
                        }
                        if (rl == 1u)
                        {
                            out_k[on] = bks[rel];
                            out_d[on] = bds[rel];
                        }
                        else if (BUSTER_LIKELY(rl <= 16u))
                        {
                            wf_soa_copy_unmasked_16(out_k + on, out_d + on, bks + rel, bds + rel);
                        }
                        else
                        {
                            wf_soa_copy_warm(out_k + on, out_d + on, bks + rel, bds + rel, rl);
                        }
                        on += rl;
                        break;
                    }
                    case BUSTER_WF_BC_ARG_EXP:
                    {
                        const uint32_t es = sa.exp_s[pay];
                        const uint32_t al = sa.exp_e[pay] - es;
                        if (al > 0u)
                        {
                            if (on + al > out_cap)
                            {
                                exec_ok = false;
                                break;
                            }
                            if (al == 1u)
                            {
                                out_k[on] = sa.exp_k[pay][es];
                                out_d[on] = sa.exp_d[pay][es];
                            }
                            else if (BUSTER_LIKELY(al <= 16u))
                            {
                                wf_soa_copy_unmasked_16(out_k + on, out_d + on, sa.exp_k[pay] + es, sa.exp_d[pay] + es);
                            }
                            else
                            {
                                wf_soa_copy_warm(out_k + on, out_d + on, sa.exp_k[pay] + es, sa.exp_d[pay] + es, al);
                            }
                            on += al;
                            if (BUSTER_UNLIKELY((tmpl->flags & BUSTER_WF_TMPL_PARAM_CALL) != 0u &&
                                                 wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u])))
                            {
                                exec_ok = false;
                                break;
                            }
                        }
                        break;
                    }
                    case BUSTER_WF_BC_STR_RAW:
                    {
                        if (on >= out_cap)
                        {
                            exec_ok = false;
                            break;
                        }
                        const uint32_t sd = wf_pp_stringify_soa_cold(eng, src_k, src_d, sa.arg_s[pay], sa.arg_e[pay], src_is_body);
                        if (sd == UINT32_MAX)
                        {
                            exec_ok = false;
                            break;
                        }
                        out_k[on] = WF_TOK_STR;
                        out_d[on] = sd;
                        on += 1u;
                        break;
                    }
                    case BUSTER_WF_BC_STR_EXP:
                    {
                        if (on >= out_cap)
                        {
                            exec_ok = false;
                            break;
                        }
                        if (((arg_mac_mask >> pay) & 1u) == 0u)
                        {
                            const uint32_t sd = wf_pp_stringify_soa_cold(eng, src_k, src_d, sa.arg_s[pay], sa.arg_e[pay], src_is_body);
                            if (sd == UINT32_MAX)
                            {
                                exec_ok = false;
                                break;
                            }
                            out_k[on] = WF_TOK_STR;
                            out_d[on] = sd;
                            on += 1u;
                        }
                        else if (sa.exp_e[pay] - sa.exp_s[pay] <= 1u)
                        {
                            out_k[on] = WF_TOK_STR;
                            out_d[on] = wf_pp_stringify_soa_cold(eng, sa.exp_k[pay], sa.exp_d[pay], sa.exp_s[pay], sa.exp_e[pay], false);
                            on += 1u;
                        }
                        else
                        {
                            exec_ok = false;
                        }
                        break;
                    }
                    case BUSTER_WF_BC_DYN:
                    {
                        if (on >= out_cap)
                        {
                            exec_ok = false;
                            break;
                        }
                        wf_pp_emit_dyn_soa(eng, (uint8_t)pay, wf_pp_ctx_inv_soff(ctx), out_k, out_d, on);
                        on += 1u;
                        break;
                    }
                    case BUSTER_WF_BC_CALL_OBJ:
                    {
                        const uint32_t oid = pay;
                        const uint32_t omid = eng->macro_of_ident[oid];
                        if (omid == 0u)
                        {
                            exec_ok = false;
                            break;
                        }
                        const uint8_t mk1 = WF_TOK_MACRO_IDENT;
                        const uint32_t on_before = on;
                        ctx->out_n = on;
                        if (wf_pp_exec_mac_soa(ctx, omid, &mk1, &oid, 0u, 1u) == UINT32_MAX)
                        {
                            exec_ok = false;
                            break;
                        }
                        on = ctx->out_n;
                        if (on > on_before)
                        {
                            bool next_lp = false;
                            if (pc < bc_len && (bc[pc] >> BUSTER_WF_BC_OP_SHIFT) == BUSTER_WF_BC_LIT && bks[bc[pc] & 0x3fffu] == WF_TOK_LPAREN)
                            {
                                next_lp = true;
                            }
                            else if (pc == bc_len && next_i < src_end && src_k[next_i] == WF_TOK_LPAREN)
                            {
                                next_lp = true;
                            }
                            if (next_lp && wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u]))
                            {
                                exec_ok = false;
                            }
                        }
                        break;
                    }
                    case BUSTER_WF_BC_PASTE:
                        exec_ok = wf_pp_exec_paste_bc_cold(
                            ctx, &sa, bks, bls, bds, bc, bc_len, &pc, pay,
                            src_k, src_d, src_end, src_is_body, next_i, out_k, out_d, &on, out_cap);
                        break;
                    default:
                        exec_ok = false;
                        break;
                }
            }
        }

        ctx->active_cnt -= 1u;
        ctx->active_bloom = prev_bloom;
        ctx->scr_depth = saved_depth;

        if (exec_ok && on > on0 && next_i < src_end && src_k[next_i] == WF_TOK_LPAREN)
        {
            if (wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u]))
            {
                exec_ok = false;
            }
        }
        if (!exec_ok)
        {
            ctx->out_n = on0;
        }
        else
        {
            if ((tmpl->flags & BUSTER_WF_TMPL_FLT) != 0u)
            {
                ctx->saw_float = true;
            }
            wf_pp_replay_flat_deps(eng, mid);
            if (ctx->active_cnt == 0u)
            {
                const uint32_t ck = (tmpl->flags & BUSTER_WF_TMPL_PASTE) != 0u ? WF_CMAC_FUNC_D2_PASTE9
                                  : ((tmpl->flags & BUSTER_WF_TMPL_NESTED_PARAM) != 0u ? WF_CMAC_FUNC_D2_FLAT8 : WF_CMAC_FUNC_D2_PLAIN);
                wf_census_mac_stop(eng, ck, on - on0);
            }
            ctx->out_n = on;
            res_next = next_i;
        }
    }

    return res_next;
}

// Collect all top-level comma-separated positional arguments of a variadic cm=3 call (up to 16 args).
BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_collect_va_args_soa(
    WfEngine* eng, const uint8_t* src_k, const uint32_t* src_d, uint32_t start_i, uint32_t src_end,
    bool src_is_body, bool kw_mac,
    uint32_t* arg_s, uint32_t* arg_e, uint16_t* out_arg_mac_mask, uint32_t* out_total_argc, uint32_t* out_rparen_i)
{
    const __m512i vlp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i vrp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    const __m512i vcm = _mm512_set1_epi8((char)WF_TOK_COMMA);
    const __m512i vsc = _mm512_set1_epi8((char)(src_is_body ? WF_TOK_IDENT : WF_TOK_MACRO_IDENT));

    uint32_t ai = start_i;
    uint32_t argc = 0u;
    uint32_t dp = 1u;
    uint16_t mac_mask = 0u;
    bool closed = false;
    arg_s[0] = ai;

    while (ai < src_end)
    {
        const uint32_t rem = src_end - ai;
        const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
        const __m512i vk = _mm512_loadu_si512((const void*)(src_k + ai));
        const uint64_t m_rp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vrp);
        const uint64_t m_lp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vlp);
        const uint64_t m_cm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vcm);
        uint64_t m_id = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vsc);
        if (BUSTER_UNLIKELY(src_is_body && kw_mac))
        {
            const __mmask64 m_kw = _mm512_mask_cmpge_epu8_mask(rm, vk, _mm512_set1_epi8((char)WF_TOK_KW_FIRST)) &
                                   _mm512_mask_cmple_epu8_mask(rm, vk, _mm512_set1_epi8((char)WF_TOK_KW_LAST));
            m_id |= (uint64_t)m_kw;
        }
        if (dp == 1u && m_rp != 0u)
        {
            const uint32_t rp_off = (uint32_t)__builtin_ctzll(m_rp);
            const uint64_t before_rp = (UINT64_C(1) << rp_off) - 1u;
            if (BUSTER_LIKELY(((m_lp | m_id) & before_rp) == 0u))
            {
                uint64_t cb = m_cm & before_rp;
                while (cb != 0u)
                {
                    const uint32_t co = (uint32_t)__builtin_ctzll(cb);
                    cb &= cb - 1u;
                    const uint32_t pos = ai + co;
                    if (argc < 16u)
                    {
                        arg_e[argc] = pos;
                    }
                    argc += 1u;
                    if (argc < 16u)
                    {
                        arg_s[argc] = pos + 1u;
                    }
                }
                ai += rp_off;
                closed = true;
                break;
            }
        }
        uint64_t m_ev = m_lp | m_rp | m_cm | m_id;
        while (m_ev != 0u)
        {
            const uint32_t eo = (uint32_t)__builtin_ctzll(m_ev);
            m_ev &= m_ev - 1u;
            const uint32_t pos = ai + eo;
            const uint64_t bit = UINT64_C(1) << eo;
            if ((m_lp & bit) != 0u)
            {
                dp += 1u;
            }
            else if ((m_rp & bit) != 0u)
            {
                dp -= 1u;
                if (dp == 0u)
                {
                    ai = pos;
                    closed = true;
                    break;
                }
            }
            else if ((m_cm & bit) != 0u)
            {
                if (dp == 1u)
                {
                    if (argc < 16u)
                    {
                        arg_e[argc] = pos;
                    }
                    argc += 1u;
                    if (argc < 16u)
                    {
                        arg_s[argc] = pos + 1u;
                    }
                }
            }
            else if (!src_is_body || wf_pp_id_is_macro_bit(eng, src_d[pos]))
            {
                if (argc < 16u)
                {
                    mac_mask |= (uint16_t)(1u << argc);
                }
            }
        }
        if (closed)
        {
            break;
        }
        ai += (rem < 64u ? rem : 64u);
    }

    bool ok = false;
    if (!closed)
    {
        *out_rparen_i = UINT32_MAX;
        *out_total_argc = 0u;
    }
    else
    {
        if (argc < 16u)
        {
            arg_e[argc] = ai;
        }
        *out_arg_mac_mask = mac_mask;
        *out_total_argc = argc + 1u;
        *out_rparen_i = ai;
        ok = (argc < 16u);
    }
    return ok;
}

// Arity-specialized variadic cm=3 template lookup, batch-cache/compile, and argument preparation (va_argc = 1..8).
// Pure non-recursive leaf with respect to the macro execution SCC; caller invokes wf_pp_exec_tmpl_slow_cold.
BUSTER_WF_COLD
static __attribute__((noinline)) bool wf_pp_prepare_va_spec_cold(
    WfSoaCtx* ctx, uint32_t mid, WfMacro* mac,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t in_i, uint32_t src_end_flags,
    WfPpTmpl* out_tmpl, uint32_t* arg_s, uint32_t* arg_e, uint16_t* out_arg_mac_mask,
    uint32_t* out_next_i, uint32_t* out_pdep_slot)
{
    WfEngine* const eng = ctx->eng;
    const bool src_is_body = (src_end_flags >> 31) != 0u;
    const uint32_t src_end = src_end_flags & UINT32_C(0x7fffffff);
    uint16_t arg_mac_mask = 0u;
    uint32_t total_argc = 0u;
    uint32_t rparen_i = 0u;
    bool ready = false;

    if (mac->param_count >= 1u && mac->param_count <= 16u && !wf_pp_mac_has_va_paste(eng, mac))
    {
        if (!wf_pp_collect_va_args_soa(eng, src_k, src_d, in_i + 2u, src_end, src_is_body, ctx->kw_mac,
                                       arg_s, arg_e, &arg_mac_mask, &total_argc, &rparen_i))
        {
            if (rparen_i == UINT32_MAX && ctx->active_cnt == 0u && !ctx->p2->is_eof)
            {
                ctx->need_defer = true;
            }
        }
        else
        {
            const uint32_t fixed_params = (uint32_t)(mac->param_count - 1u);
            if (total_argc > fixed_params && total_argc <= 16u)
            {
                const uint32_t va_argc = total_argc - fixed_params;
                if (va_argc >= 1u && va_argc <= 8u)
                {
                    const uint32_t mac_gen = eng->pp_macro_gen;
                    uint32_t dir_idx = 0u;
                    bool have_dir = false;
                    if ((mac->cached_has_flt & BUSTER_WF_CF_VA_SPEC) != 0u)
                    {
                        dir_idx = mac->param_start;
                        have_dir = true;
                    }
                    else if (eng->pp_tmpl_used + 3u <= eng->pp_tmpl_cap || wf_grow_pp_tmpls_cold(eng))
                    {
                        if (eng->pp_tmpl_used + 3u <= eng->pp_tmpl_cap)
                        {
                            dir_idx = eng->pp_tmpl_used;
                            eng->pp_tmpl_used = dir_idx + 3u;
                            memset(eng->pp_tmpls + dir_idx, 0, sizeof(WfPpVaDir));
                            wf_note_mac_cache_mut(eng, mid, 0u);
                            mac->param_start = dir_idx;
                            mac->cached_has_flt |= BUSTER_WF_CF_VA_SPEC;
                            have_dir = true;
                        }
                    }

                    if (have_dir)
                    {
                        const uint32_t k = va_argc - 1u;
                        WfPpVaDir dir;
                        memcpy(&dir, eng->pp_tmpls + dir_idx, sizeof(dir));
                        uint16_t tmpl_idx = dir.tmpl_idx[k];
                        uint8_t cf_flags = dir.cf_flags[k];
                        uint32_t pdep_slot = dir.pdep_slot[k];

                        if (tmpl_idx != 0u && dir.gen[k] != mac_gen)
                        {
                            if (wf_pp_va_pdep_valid_cold(eng, pdep_slot))
                            {
                                dir.gen[k] = mac_gen;
                                memcpy(eng->pp_tmpls + dir_idx, &dir, sizeof(dir));
                            }
                            else
                            {
                                tmpl_idx = 0u;
                            }
                        }

                        if (tmpl_idx == 0u)
                        {
                            const bool batch_elig = eng->batch_ident_persist && eng->hdr_pool != NULL &&
                                                    mid != 0u && mid < BUSTER_WF_MAX_MACROS;
                            const uint64_t def_hash = batch_elig ? eng->macro_def_hash[mid] : 0u;
                            uint64_t spec_dh = def_hash != 0u ? (def_hash ^ ((uint64_t)va_argc << 24)) : 0u;
                            if (def_hash != 0u && spec_dh == 0u)
                            {
                                spec_dh = UINT64_C(1);
                            }
                            const bool use_batch = (spec_dh != 0u);
                            bool cache_hit = false;
                            if (use_batch && wf_pp_batch_va_lookup_cold(eng, mac->ident_id, spec_dh, &tmpl_idx, &cf_flags, &pdep_slot))
                            {
                                cache_hit = true;
                            }
                            if (!cache_hit)
                            {
                                WfVaSpecOut va_out = {
                                    .va_argc = va_argc,
                                    .pdep_slot = UINT32_MAX,
                                    .tmpl_idx = 0xffffu,
                                    .nested_call_pmask = 0u,
                                    .cf_flags = 0u,
                                    .pad = { 0u, 0u, 0u },
                                };
                                wf_pp_compile_tmpl_complex_cold(eng, mid, mac, mac_gen, &va_out);
                                tmpl_idx = va_out.tmpl_idx;
                                cf_flags = va_out.cf_flags;
                                pdep_slot = va_out.pdep_slot;
                                if (use_batch)
                                {
                                    wf_pp_batch_va_store_cold(eng, mac, spec_dh, tmpl_idx, cf_flags, pdep_slot);
                                }
                            }
                            memcpy(&dir, eng->pp_tmpls + dir_idx, sizeof(dir));
                            dir.tmpl_idx[k] = tmpl_idx;
                            dir.cf_flags[k] = cf_flags;
                            dir.pdep_slot[k] = pdep_slot;
                            dir.gen[k] = mac_gen;
                            memcpy(eng->pp_tmpls + dir_idx, &dir, sizeof(dir));
                        }

                        if (tmpl_idx != 0u && tmpl_idx != 0xffffu)
                        {
                            const WfPpTmpl tmpl_local = eng->pp_tmpls[tmpl_idx];
                            bool can_run = true;
                            if (BUSTER_UNLIKELY(ctx->active_cnt != 0u))
                            {
                                if ((cf_flags & BUSTER_WF_CF_BLUE_PAINT) != 0u ||
                                    ((tmpl_local.dep_bloom & ctx->active_bloom) != 0u &&
                                     !wf_pp_va_pdep_disjoint_cold(eng, pdep_slot, ctx->active_ids, ctx->active_cnt)))
                                {
                                    can_run = false;
                                }
                            }
                            if (can_run)
                            {
                                *out_tmpl = tmpl_local;
                                *out_arg_mac_mask = arg_mac_mask;
                                *out_next_i = rparen_i + 1u;
                                *out_pdep_slot = pdep_slot;
                                ready = true;
                            }
                        }
                    }
                }
            }
        }
    }
    return ready;
}

// Resolve a WF_MAC_SINGLE alias pointing to a WF_MAC_FUNC when followed by '(' without recursion.
BUSTER_WF_COLD
static __attribute__((noinline)) uint32_t wf_pp_resolve_single_func_alias_cold(WfSoaCtx* ctx, const WfMacro* mac)
{
    WfEngine* const eng = ctx->eng;
    uint32_t tmid_out = 0u;
    if (ctx->active_cnt < 15u &&
        (mac->single_kind == WF_TOK_IDENT ||
         (mac->single_kind >= WF_TOK_KW_FIRST && mac->single_kind <= WF_TOK_KW_LAST)) &&
        wf_pp_id_is_macro_bit(eng, mac->single_data))
    {
        const uint32_t tid = mac->single_data;
        const uint32_t tmid = eng->macro_of_ident[tid];
        if (tmid != 0u && tid != mac->ident_id && !wf_pp_is_active_id(ctx, tid))
        {
            const WfMacro* const tmac = wf_pp_get_macro(eng, tmid);
            if (tmac->mac_kind == WF_MAC_FUNC)
            {
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_use_macro_cold(eng, tmid);
                }
                ctx->active_ids[ctx->active_cnt++] = mac->ident_id;
                ctx->active_bloom |= (UINT64_C(1) << (mac->ident_id & 63u));
                tmid_out = tmid;
            }
        }
    }
    return tmid_out;
}

// Unified compact SoA macro executor (6 register args, ~160B stack frame): handles fast object/func/template
// bytecode directly and delegates prescan/paste/stringify to wf_pp_exec_tmpl_slow_cold.
// Returns consumed next_i on success, or UINT32_MAX to roll back cleanly to Prosser.
BUSTER_WF_WARM_FE
static uint32_t wf_pp_exec_mac_soa(
    WfSoaCtx* ctx, uint32_t mid,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t in_i, uint32_t src_end_flags)
{
    WfEngine* const eng = ctx->eng;
    const bool src_is_body = (src_end_flags >> 31) != 0u;
    const uint32_t src_end = src_end_flags & UINT32_C(0x7fffffff);
    uint8_t* const out_k = ctx->out_k;
    uint32_t* const out_d = ctx->out_d;
    const uint32_t out_cap = ctx->out_cap;
    uint32_t res_next = UINT32_MAX;
    bool done = (BUSTER_UNLIKELY(ctx->active_cnt >= 16u) != 0);
    const uint32_t alias_saved_cnt = ctx->active_cnt;
    const uint64_t alias_saved_bloom = ctx->active_bloom;
    WfMacro* mac = NULL;

    if (!done)
    {
        mac = wf_pp_get_macro(eng, mid);
        if (BUSTER_UNLIKELY(wf_pp_is_active_id(ctx, mac->ident_id)))
        {
            done = true;
        }
    }

    if (!done && mac->mac_kind == WF_MAC_EMPTY)
    {
        if (ctx->active_cnt == 0u)
        {
            wf_census_mac_stop(eng, WF_CMAC_EMPTY, 0u);
        }
        res_next = in_i + 1u;
        done = true;
    }

    if (!done && mac->mac_kind == WF_MAC_SINGLE)
    {
        const WfMacro* const term = wf_pp_resolve_single_fast(eng, mac);
        if (term != NULL)
        {
            const uint32_t inc = (uint32_t)(term->mac_kind - 1u);
            const uint32_t on = ctx->out_n;
            if (inc == 0u || on < out_cap)
            {
                if (inc != 0u)
                {
                    out_k[on] = term->single_kind;
                    out_d[on] = term->single_data;
                    if (BUSTER_UNLIKELY(term->single_kind == WF_TOK_FLOAT))
                    {
                        ctx->saw_float = true;
                    }
                    ctx->out_n = on + 1u;
                }
                if (ctx->active_cnt == 0u)
                {
                    wf_census_mac_stop(eng, inc == 0u ? WF_CMAC_EMPTY : WF_CMAC_SINGLE, inc);
                }
                res_next = in_i + 1u;
            }
            done = true;
        }
        else if (in_i + 1u < src_end && src_k[in_i + 1u] == WF_TOK_LPAREN)
        {
            const uint32_t tmid = wf_pp_resolve_single_func_alias_cold(ctx, mac);
            if (tmid != 0u)
            {
                mid = tmid;
                mac = wf_pp_get_macro(eng, tmid);
            }
        }
    }

    if (!done && mac->mac_kind == WF_MAC_DYNAMIC)
    {
        const uint32_t on = ctx->out_n;
        if (!(mac->dyn_kind == 3u && ctx->active_cnt != 0u) && on < out_cap)
        {
            wf_pp_emit_dyn_soa(eng, mac->dyn_kind, wf_pp_ctx_inv_soff(ctx), out_k, out_d, on);
            ctx->out_n = on + 1u;
            if (ctx->active_cnt == 0u)
            {
                wf_census_mac_stop(eng, WF_CMAC_DYNAMIC, 1u);
            }
            res_next = in_i + 1u;
        }
        done = true;
    }

    if (!done && mac->mac_kind == WF_MAC_FUNC)
    {
        if (in_i + 1u >= src_end)
        {
            if (ctx->active_cnt == 0u && !ctx->p2->is_eof)
            {
                ctx->need_defer = true;
            }
            else if (ctx->out_n < out_cap)
            {
                const uint32_t on = ctx->out_n;
                out_k[on] = wf_pp_base_kind_for_id(mac->ident_id);
                out_d[on] = src_d[in_i];
                ctx->out_n = on + 1u;
                res_next = in_i + 1u;
            }
            done = true;
        }
        else
        {
            const uint8_t nk = src_k[in_i + 1u];
            if (nk != WF_TOK_LPAREN)
            {
                const bool next_is_mac = !src_is_body
                                             ? (nk == WF_TOK_MACRO_IDENT)
                                             : ((nk == WF_TOK_IDENT || (ctx->kw_mac && nk >= WF_TOK_KW_FIRST && nk <= WF_TOK_KW_LAST)) &&
                                                wf_pp_id_is_macro_bit(eng, src_d[in_i + 1u]));
                if (!next_is_mac && ctx->out_n < out_cap)
                {
                    const uint32_t on = ctx->out_n;
                    out_k[on] = wf_pp_base_kind_for_id(mac->ident_id);
                    out_d[on] = src_d[in_i];
                    ctx->out_n = on + 1u;
                    res_next = in_i + 1u;
                }
                done = true;
            }
            else if (mac->tok_count == 0u)
            {
                const uint32_t after = wf_pp_skip_balanced_parens_fast(src_k, in_i + 1u, src_end);
                if (after == UINT32_MAX)
                {
                    if (ctx->active_cnt == 0u && !ctx->p2->is_eof)
                    {
                        ctx->need_defer = true;
                    }
                }
                else
                {
                    if (ctx->active_cnt == 0u)
                    {
                        wf_census_mac_stop(eng, WF_CMAC_FUNC_EMPTY, 0u);
                    }
                    res_next = after;
                }
                done = true;
            }
        }
    }

    uint8_t cm = 0u;
    if (!done)
    {
        const uint32_t mac_gen = eng->pp_macro_gen;
        if (BUSTER_UNLIKELY(!wf_pp_plan_valid(eng, mid, mac, mac_gen)))
        {
            wf_pp_compile_tmpl_cold(eng, mid, mac, mac_gen);
        }
        cm = mac->cached_mode;

        if (cm == 4u || cm == 5u)
        {
            if (BUSTER_UNLIKELY(ctx->active_cnt != 0u &&
                                ((mac->cached_has_flt & BUSTER_WF_CF_BLUE_PAINT) != 0u ||
                                 !wf_pp_plan_active_disjoint(eng, mid, ctx->active_ids, ctx->active_cnt))))
            {
                done = true;
            }
        }
        else if (cm == 7u)
        {
            if (BUSTER_UNLIKELY(ctx->active_cnt != 0u &&
                                ((mac->cached_has_flt & BUSTER_WF_CF_BLUE_PAINT) != 0u ||
                                 ((eng->pp_tmpls[mac->param_start].dep_bloom & ctx->active_bloom) != 0u &&
                                  !wf_pp_plan_active_disjoint(eng, mid, ctx->active_ids, ctx->active_cnt)))))
            {
                done = true;
            }
        }
    }

    if (!done && cm == 5u)
    {
        uint32_t next_i = in_i + 1u;
        bool ok5 = true;
        if (mac->mac_kind == WF_MAC_FUNC)
        {
            const uint32_t after = wf_pp_skip_balanced_parens_fast(src_k, in_i + 1u, src_end);
            if (after == UINT32_MAX)
            {
                if (ctx->active_cnt == 0u && !ctx->p2->is_eof)
                {
                    ctx->need_defer = true;
                }
                ok5 = false;
            }
            else
            {
                next_i = after;
            }
        }
        if (ok5)
        {
            const uint32_t fn = (uint32_t)mac->cached_need;
            const uint32_t on = ctx->out_n;
            if (on + fn <= out_cap)
            {
                wf_pp_replay_flat_deps(eng, mid);
                if (fn > 0u)
                {
                    const uint32_t fs = mac->param_start;
                    if (fn == 1u)
                    {
                        out_k[on] = eng->pp_tok_kind[fs];
                        out_d[on] = eng->pp_tok_data[fs];
                    }
                    else if (BUSTER_LIKELY(fn <= 16u))
                    {
                        wf_soa_copy_unmasked_16(out_k + on, out_d + on, eng->pp_tok_kind + fs, eng->pp_tok_data + fs);
                    }
                    else
                    {
                        wf_soa_copy_warm(out_k + on, out_d + on, eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                    }
                    ctx->out_n = on + fn;
                }
                if ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u)
                {
                    ctx->saw_float = true;
                }
                if (ctx->active_cnt == 0u)
                {
                    wf_census_mac_stop(eng, mac->mac_kind == WF_MAC_FUNC ? WF_CMAC_FUNC_D1B : WF_CMAC_OBJ_FLAT, fn);
                }
                res_next = next_i;
            }
        }
        done = true;
    }

    if (!done && (cm == 4u || cm == 7u))
    {
        uint32_t arg_s[16];
        uint32_t arg_e[16];
        uint16_t arg_mac_mask = 0u;
        if (cm == 4u)
        {
            uint32_t rparen_i = 0u;
            const bool is_var = (mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
            if (!wf_pp_collect_args_soa(eng, src_k, src_d, in_i + 2u, src_end, src_is_body, ctx->kw_mac,
                                        mac->param_count, is_var, arg_s, arg_e, &arg_mac_mask, &rparen_i))
            {
                if (rparen_i == UINT32_MAX && ctx->active_cnt == 0u && !ctx->p2->is_eof)
                {
                    ctx->need_defer = true;
                }
            }
            else if (arg_mac_mask == 0u)
            {
                wf_pp_replay_flat_deps(eng, mid);
                if (ctx->active_cnt == 0u)
                {
                    wf_census_mac_stop(eng, WF_CMAC_FUNC_WRAP_EMPTY, 0u);
                }
                res_next = rparen_i + 1u;
            }
        }
        else
        {
            const WfPpTmpl* const tmpl = &eng->pp_tmpls[mac->param_start];
            if (mac->mac_kind != WF_MAC_FUNC)
            {
                res_next = wf_pp_exec_tmpl_slow_cold(
                    ctx, mid, mac, tmpl, src_k, src_d, src_end_flags, in_i + 1u, NULL, NULL, 0u);
            }
            else
            {
                uint32_t rparen_i = 0u;
                const bool is_var = (tmpl->flags & BUSTER_WF_TMPL_VARIADIC) != 0u;
                if (!wf_pp_collect_args_soa(eng, src_k, src_d, in_i + 2u, src_end, src_is_body, ctx->kw_mac,
                                            tmpl->param_count, is_var, arg_s, arg_e, &arg_mac_mask, &rparen_i))
                {
                    if (rparen_i == UINT32_MAX && ctx->active_cnt == 0u && !ctx->p2->is_eof)
                    {
                        ctx->need_defer = true;
                    }
                }
                else
                {
                    const uint32_t next_i = rparen_i + 1u;
                    const uint16_t prescan_mask = (uint16_t)(tmpl->exp_pmask & arg_mac_mask);
                    if (BUSTER_LIKELY(prescan_mask == 0u &&
                                         (tmpl->flags & (BUSTER_WF_TMPL_DYN | BUSTER_WF_TMPL_PASTE | BUSTER_WF_TMPL_STR | BUSTER_WF_TMPL_CALL_OBJ | BUSTER_WF_TMPL_PARAM_CALL)) == 0u))
                    {
                        const uint32_t on0 = ctx->out_n;
                        uint32_t on = on0;
                        const uint8_t* const bks = eng->pp_tok_kind + tmpl->lit_off;
                        const uint32_t* const bds = eng->pp_tok_data + tmpl->lit_off;
                        const uint32_t* const bc = eng->pp_bc + tmpl->bc_off;
                        const uint32_t bc_len = tmpl->bc_len;
                        bool exec_ok = true;
                        for (uint32_t pc = 0u; pc < bc_len; pc += 1u)
                        {
                            const uint32_t ins = bc[pc];
                            if ((ins >> BUSTER_WF_BC_OP_SHIFT) == BUSTER_WF_BC_LIT)
                            {
                                const uint32_t rel = ins & 0x3fffu;
                                const uint32_t rl = (ins >> 14) & 0x3fffu;
                                if (BUSTER_UNLIKELY(on + rl > out_cap))
                                {
                                    exec_ok = false;
                                    break;
                                }
                                if (rl == 1u)
                                {
                                    out_k[on] = bks[rel];
                                    out_d[on] = bds[rel];
                                }
                                else if (BUSTER_LIKELY(rl <= 16u))
                                {
                                    wf_soa_copy_unmasked_16(out_k + on, out_d + on, bks + rel, bds + rel);
                                }
                                else
                                {
                                    wf_soa_copy_warm(out_k + on, out_d + on, bks + rel, bds + rel, rl);
                                }
                                on += rl;
                            }
                            else
                            {
                                const uint32_t pid = ins & 15u;
                                const uint32_t as = arg_s[pid];
                                const uint32_t al = arg_e[pid] - as;
                                if (al != 0u)
                                {
                                    if (BUSTER_UNLIKELY(on + al > out_cap))
                                    {
                                        exec_ok = false;
                                        break;
                                    }
                                    if (al == 1u)
                                    {
                                        out_k[on] = src_k[as];
                                        out_d[on] = src_d[as];
                                    }
                                    else if (BUSTER_LIKELY(al <= 16u))
                                    {
                                        wf_soa_copy_unmasked_16(out_k + on, out_d + on, src_k + as, src_d + as);
                                    }
                                    else
                                    {
                                        wf_soa_copy_warm(out_k + on, out_d + on, src_k + as, src_d + as, al);
                                    }
                                    on += al;
                                }
                            }
                        }
                        if (exec_ok && on > on0 && next_i < src_end && src_k[next_i] == WF_TOK_LPAREN)
                        {
                            if (wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u]))
                            {
                                exec_ok = false;
                            }
                        }
                        if (exec_ok)
                        {
                            if ((tmpl->flags & BUSTER_WF_TMPL_FLT) != 0u)
                            {
                                ctx->saw_float = true;
                            }
                            wf_pp_replay_flat_deps(eng, mid);
                            if (ctx->active_cnt == 0u)
                            {
                                wf_census_mac_stop(eng, (tmpl->flags & BUSTER_WF_TMPL_NESTED_PARAM) != 0u ? WF_CMAC_FUNC_D2_FLAT8 : WF_CMAC_FUNC_D2_PLAIN, on - on0);
                            }
                            ctx->out_n = on;
                            res_next = next_i;
                        }
                    }
                    else
                    {
                        res_next = wf_pp_exec_tmpl_slow_cold(
                            ctx, mid, mac, tmpl, src_k, src_d, src_end_flags, next_i, arg_s, arg_e, arg_mac_mask);
                    }
                }
            }
        }
        done = true;
    }

    // Direct-SoA X-list streaming for non-paste WF_MAC_OBJECT macros (DW_ExprOp_XList, DW_AttribKind_XList, etc.)!
    if (!done && (cm == 3u || cm == 8u) && mac->mac_kind == WF_MAC_OBJECT && (mac->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u)
    {
        const uint32_t on0 = ctx->out_n;
        uint32_t on = on0;
        const uint64_t prev_bloom = ctx->active_bloom;
        ctx->active_ids[ctx->active_cnt++] = mac->ident_id;
        ctx->active_bloom = prev_bloom | (UINT64_C(1) << (mac->ident_id & 63u));
        bool xok = wf_pp_expand_xlist_soa_cold(ctx, eng->pp_tok_kind, eng->pp_tok_data,
                                               mac->tok_start, mac->tok_start + mac->tok_count,
                                               out_k, out_d, &on, out_cap);
        ctx->active_cnt -= 1u;
        ctx->active_bloom = prev_bloom;
        if (xok && on > on0 && in_i + 1u < src_end && src_k[in_i + 1u] == WF_TOK_LPAREN)
        {
            if (wf_pp_tok_is_active_func(eng, out_k[on - 1u], out_d[on - 1u]))
            {
                xok = false;
            }
        }
        if (xok)
        {
            if (ctx->active_cnt == 0u)
            {
                wf_census_mac_stop(eng, WF_CMAC_OBJ_PLAIN, on - on0);
            }
            ctx->out_n = on;
            res_next = in_i + 1u;
        }
        done = true;
    }

    // Direct-SoA 1-param streaming for large non-paste WF_MAC_FUNC X-lists (outlined to keep wf_pp_exec_mac_soa compact).
    if (!done && (cm == 3u || cm == 8u) && mac->mac_kind == WF_MAC_FUNC &&
        (mac->flags & (BUSTER_WF_MAC_HAS_PASTE | BUSTER_WF_MAC_VARIADIC)) == 0u &&
        mac->param_count == 1u && mac->tok_count > 0u && mac->tok_count <= 16320u && ctx->scr_depth < 16u)
    {
        uint32_t on = ctx->out_n;
        uint32_t xn = in_i;
        bool xd = false;
        if (wf_pp_exec_xlist1_cold(ctx, mac, src_k, src_d, in_i, src_end, src_is_body,
                                   out_k, out_d, &on, out_cap, &xn, &xd))
        {
            ctx->out_n = on;
            res_next = xn;
        }
        else if (xd)
        {
            ctx->need_defer = true;
        }
        done = true;
    }

    if (BUSTER_UNLIKELY(!done && cm == 3u && mac->mac_kind == WF_MAC_FUNC &&
                        (mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u))
    {
        WfPpTmpl va_tmpl;
        uint32_t va_arg_s[16];
        uint32_t va_arg_e[16];
        uint32_t va_next_i = 0u;
        uint32_t va_pdep_slot = 0u;
        uint16_t va_mac_mask = 0u;
        if (wf_pp_prepare_va_spec_cold(ctx, mid, mac, src_k, src_d, in_i, src_end_flags,
                                       &va_tmpl, va_arg_s, va_arg_e, &va_mac_mask, &va_next_i, &va_pdep_slot))
        {
            res_next = wf_pp_exec_tmpl_slow_cold(
                ctx, mid, mac, &va_tmpl, src_k, src_d, src_end_flags, va_next_i,
                va_arg_s, va_arg_e, va_mac_mask);
            if (res_next != UINT32_MAX && BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_pp_replay_va_deps_cold(eng, mid, va_pdep_slot);
            }
        }
    }

    ctx->active_cnt = alias_saved_cnt;
    ctx->active_bloom = alias_saved_bloom;
    return res_next;
}

BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_pp_spill_run_cold(
    WfEngine* eng, uint32_t in_i, uint32_t n, uint32_t out_n)
{
    WfPhase2State* const st = &eng->pp_p2_state;
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    uint32_t ton = out_n;
    bool tsp = st->spilled;
    wf_pp_emit_or_spill_soa_cold(eng, st->out_k, st->out_d, &ton, max_tile, &tsp, st->src_k + in_i, st->src_d + in_i, n);
    st->spilled = tsp;
    return ton;
}

// Compact top-level slow-stop entry: runs unified SoA bytecode / Direct-SoA X-list engine,
// falling back to C17 Prosser (`wf_pp_phase2_case_e_cold`) ONLY on hideset recursion, spill, or corner cases.
BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_pp_phase2_slow_stop_cold(
    WfEngine* eng, uint32_t mid, uint32_t in_i, uint32_t out_n)
{
    WfPhase2State* const st = &eng->pp_p2_state;
    if (BUSTER_UNLIKELY(!st->inited))
    {
        const uint32_t half = eng->pp_work_cap / 2u;
        const uint32_t seg_cap = half / 2u;
        WfPpTok* const seg_in = eng->pp_work_in + half;
        uint32_t last_soff = eng->inc_stack[eng->inc_depth].line_off;
        if (last_soff < eng->cur_src_start || last_soff > eng->cur_src_end)
        {
            last_soff = eng->cur_src_start;
        }
        st->dl_cursor = 0u;
        st->last_soff = last_soff;
        st->defer_stk_cnt = 0u;
        st->defer_raw_pos = st->count;
        st->half = half;
        st->seg_cap = seg_cap;
        st->saved_cap = eng->pp_work_cap;
        st->seg_in = seg_in;
        st->exp_out = seg_in + seg_cap;
        st->defer_raw = false;
        st->inited = true;
    }

    WfTile* const tile = eng->tile;
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    uint8_t* const out_k = st->out_k;
    uint32_t* const out_d = st->out_d;
    bool spilled = st->spilled;
    uint64_t ret = 0u;
    bool done = false;

    if (BUSTER_UNLIKELY(mid == 0u))
    {
        const uint8_t sk = WF_TOK_IDENT;
        const uint32_t sd = st->src_d[in_i];
        if (BUSTER_LIKELY(!spilled && out_n < max_tile))
        {
            out_k[out_n] = sk;
            out_d[out_n] = sd;
            out_n += 1u;
        }
        else
        {
            wf_pp_emit_or_spill_soa_cold(eng, out_k, out_d, &out_n, max_tile, &spilled, &sk, &sd, 1u);
        }
        st->out_n = out_n;
        st->spilled = spilled;
        ret = ((uint64_t)out_n << 32) | (uint64_t)(in_i + 1u);
        done = true;
    }
    else if (BUSTER_LIKELY(!spilled))
    {
        const uint64_t kw1_mask = (UINT64_C(1) << (BUSTER_WF_KW_COUNT - 63u)) - 1u;
        const bool kw_mac = (((eng->is_macro_bits[0] & ~UINT64_C(1)) | (eng->is_macro_bits[1] & kw1_mask)) != 0u);
        WfSoaCtx ctx;
        ctx.eng = eng;
        ctx.p2 = st;
        ctx.out_k = out_k;
        ctx.out_d = out_d;
        ctx.out_n = out_n;
        ctx.out_cap = max_tile;
        ctx.top_in_i = in_i;
        ctx.inv_soff = UINT32_MAX;
        ctx.active_cnt = 0u;
        ctx.active_bloom = 0u;
        ctx.scr_base = (uint8_t*)eng->pp_work_out;
        ctx.scr_depth = 0u;
        ctx.saw_float = false;
        ctx.kw_mac = kw_mac;
        ctx.need_defer = false;
        const uint32_t counter0 = eng->pp_counter;
        const uint32_t next_i = wf_pp_exec_mac_soa(&ctx, mid, st->src_k, st->src_d, in_i, st->count);
        // A failed attempt drops its output and the call is expanded again (#5332): give back the __COUNTER__ values
        // it took, so that the retry numbers them from the same base.
        eng->pp_counter = next_i != UINT32_MAX ? eng->pp_counter : counter0;
        if (next_i != UINT32_MAX)
        {
            out_n = ctx.out_n;
            if (BUSTER_UNLIKELY(ctx.saw_float))
            {
                tile->saw_float = true;
            }
            st->out_n = out_n;
            ret = ((uint64_t)out_n << 32) | (uint64_t)next_i;
            done = true;
        }
        else if (ctx.need_defer)
        {
            st->defer_raw = true;
            st->defer_raw_pos = in_i;
            st->out_n = out_n;
            ret = ((uint64_t)out_n << 32) | (uint64_t)UINT32_MAX;
            done = true;
        }
    }

    if (!done)
    {
        // Genuine C17 Prosser fallback (self-referential hidesets, , ## __VA_ARGS__, spill, multi-token #exp):
        uint32_t seg_defer = 0u;
        const uint32_t on0_e = out_n;
        const uint32_t next_i = wf_pp_phase2_case_e_cold(
            eng, tile, st->start_count, st->src_k, st->src_d, st->src_base, st->count, in_i, st->is_eof,
            st->half, st->seg_cap, st->saved_cap, st->seg_in, st->exp_out,
            out_k, out_d, &out_n, max_tile, &spilled, &st->dl_cursor, &st->last_soff, &seg_defer);
        wf_census_mac_stop(eng, WF_CMAC_SLOW_PROSSER, out_n >= on0_e ? (out_n - on0_e) : 0u);
        st->out_n = out_n;
        st->spilled = spilled;
        if (seg_defer > 0u)
        {
            st->defer_stk_cnt = seg_defer;
            ret = ((uint64_t)out_n << 32) | (uint64_t)UINT32_MAX;
        }
        else
        {
            ret = ((uint64_t)out_n << 32) | (uint64_t)next_i;
        }
    }
    return ret;
}

BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint32_t wf_pp_detach_tail_cold(
    WfTile* tile, uint32_t pos, uint32_t src_end)
{
    const uint32_t rem = src_end - pos;
    if (rem > 0u)
    {
        wf_soa_copy_warm(tile->alt_kind, tile->alt_data, tile->kind + pos, tile->data + pos, rem);
    }
    memset(tile->alt_kind + rem, 0, BUSTER_WF_TILE_PAD);
    return rem;
}

BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_pp_finish_defer_cold(
    WfEngine* eng, const WfPhase2State* st,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t src_base, uint32_t src_end,
    uint8_t* out_k, uint32_t* out_d, uint32_t out_n, uint32_t max_tile)
{
    WfTile* const tile = eng->tile;
    const uint32_t half = eng->pp_work_cap / 2u;
    const uint32_t seg_cap = half / 2u;
    WfPpTok* const seg_in = eng->pp_work_in + half;
    uint32_t raw_def_n = 0u;
    if (st->defer_raw && st->defer_raw_pos < src_end)
    {
        raw_def_n = src_end - st->defer_raw_pos;
        if (raw_def_n > seg_cap)
        {
            raw_def_n = seg_cap;
        }
        const uint32_t orig_def_pos = src_base + st->defer_raw_pos;
        uint32_t rdl = 0u;
        while (rdl < tile->dyn_line_count && tile->dyn_line_idx[rdl] < orig_def_pos)
        {
            rdl += 1u;
        }
        for (uint32_t di = 0u; di < raw_def_n; di += 1u)
        {
            const uint32_t ti = st->defer_raw_pos + di;
            const uint32_t orig_ti = src_base + ti;
            uint32_t dsoff = 0u;
            while (rdl < tile->dyn_line_count && tile->dyn_line_idx[rdl] < orig_ti)
            {
                rdl += 1u;
            }
            if (rdl < tile->dyn_line_count && tile->dyn_line_idx[rdl] == orig_ti)
            {
                dsoff = tile->dyn_line_off[rdl];
            }
            seg_in[di] = (WfPpTok){
                .kind = src_k[ti],
                .len = 0u,
                .flags = 0u,
                .hs_len = 0u,
                .data = src_d[ti],
                .src_off = dsoff,
                .hs_off = 0u,
            };
        }
    }

    uint32_t w = out_n;
    tile->dyn_line_count = 0u;
    if (raw_def_n > 0u)
    {
        if (!st->spilled && w + raw_def_n <= max_tile)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = w;
            for (uint32_t di = 0u; di < raw_def_n; di += 1u)
            {
                if (seg_in[di].src_off != 0u)
                {
                    wf_tile_record_dyn_line_cold(eng, w, seg_in[di].src_off);
                }
                out_k[w] = seg_in[di].kind;
                out_d[w] = seg_in[di].data;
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
                if (eng->pp_spill_tail < eng->pp_spill_cap)
                {
                    eng->pp_spill[eng->pp_spill_tail++] = seg_in[di];
                }
                else
                {
                    wf_fail_cold(eng, "pp spill buffer exhausted");
                    break;
                }
            }
        }
    }
    else if (st->defer_stk_cnt > 0u)
    {
        if (!st->spilled && w + st->defer_stk_cnt <= max_tile)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = w;
            for (uint32_t i = 0u; i < st->defer_stk_cnt; i += 1u)
            {
                const WfPpTok dt = eng->pp_work_in[st->defer_stk_cnt - 1u - i];
                if (dt.src_off != 0u && wf_id_needs_dyn_line(eng, dt.data, dt.kind))
                {
                    wf_tile_record_dyn_line_cold(eng, w, dt.src_off);
                }
                out_k[w] = dt.kind;
                out_d[w] = dt.data;
                w += 1u;
            }
        }
        else
        {
            eng->pp_deferred_macro = false;
            eng->pp_deferred_pos = w;
            eng->pp_spill_defer_off = eng->pp_spill_tail;
            for (uint32_t i = 0u; i < st->defer_stk_cnt; i += 1u)
            {
                if (eng->pp_spill_tail < eng->pp_spill_cap)
                {
                    eng->pp_spill[eng->pp_spill_tail++] = eng->pp_work_in[st->defer_stk_cnt - 1u - i];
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
    memset(out_k + w, 0, BUSTER_WF_TILE_PAD);
    return w;
}

// Gap-tolerant SIMD burst loop for 1-param 2-token `(lit, param0)` shrinking macros (e.g. ZYDIS_NOTMIN(x) -> , x).
// Processes 4 consecutive calls (16 input tokens -> 8 output tokens) per SIMD step for both plain and Tag-2 macro args!
BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_pp_tag7_burst_cold(
    WfEngine* eng, uint32_t in_i, uint32_t out_n, uint32_t sm_id, uint64_t mf64)
{
    const WfPhase2State* const st = &eng->pp_p2_state;
    const uint8_t* const src_k = st->src_k;
    const uint32_t* const src_d = st->src_d;
    const uint32_t src_end = st->count;
    uint8_t* const out_k = st->out_k;
    uint32_t* const out_d = st->out_d;
    const uint32_t out_cap = BUSTER_WF_TILE_MAX - 64u;
    const uint8_t b0k = (uint8_t)(mf64 >> 8);
    const uint32_t b0d = (uint32_t)(mf64 >> 32);
    WfTile* const tile = eng->tile;
    const WfMacFast* const mac_fast_id = eng->mac_fast_id;

    const uint32_t pat_k4 = (uint32_t)WF_TOK_MACRO_IDENT | ((uint32_t)WF_TOK_LPAREN << 8) | ((uint32_t)WF_TOK_RPAREN << 24);
    const __m128i vpat_mask = _mm_set1_epi32((int)0xff00ffffu);
    const __m128i vpat_val = _mm_set1_epi32((int)pat_k4);
    const __m128i vsm_id = _mm_set1_epi32((int)sm_id);
    const __m128i v_lp16 = _mm_set1_epi8((char)WF_TOK_LPAREN);
    const __m128i v_rp16 = _mm_set1_epi8((char)WF_TOK_RPAREN);
    const __m128i v_cm16 = _mm_set1_epi8((char)WF_TOK_COMMA);
    const __m128i v_mc16 = _mm_set1_epi8((char)WF_TOK_MACRO_IDENT);
    const __m128i v_pack_k = _mm_setr_epi8(-1, 2, -1, 6, -1, 10, -1, 14, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i v_b0k_even = _mm_setr_epi8((char)b0k, 0, (char)b0k, 0, (char)b0k, 0, (char)b0k, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m256i v_b0d = _mm256_set1_epi32((int)b0d);
    const __m512i v_id_arg_idx = _mm512_setr_epi32(0, 4, 8, 12, 2, 6, 10, 14, 0, 0, 0, 0, 0, 0, 0, 0);

    uint32_t n_burst = 0u;
    uint32_t n_burst_toks = 0u;
    uint32_t n_single = 0u;
    uint32_t n_empty = 0u;
    uint32_t gap = 0u;

    while (in_i < src_end)
    {
        const uint8_t rk = src_k[in_i];
        if (rk == WF_TOK_MACRO_IDENT)
        {
            const uint32_t rd = src_d[in_i];
            if (rd == sm_id)
            {
                // 4-call SIMD burst (16 input tokens -> 8 output tokens per step):
                while (in_i + 16u <= src_end && out_n + 8u <= out_cap)
                {
                    const __m128i vk16 = _mm_loadu_si128((const __m128i*)(src_k + in_i));
                    if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(vk16, vpat_mask), vpat_val)) != 0xffff)
                    {
                        break;
                    }
                    const __m512i vd16 = _mm512_loadu_si512((const void*)(src_d + in_i));
                    const __m256i vids_args = _mm512_castsi512_si256(_mm512_permutexvar_epi32(v_id_arg_idx, vd16));
                    if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm256_castsi256_si128(vids_args), vsm_id)) != 0xffff)
                    {
                        break;
                    }
                    const uint32_t bad_m = (uint32_t)_mm_movemask_epi8(
                        _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(vk16, v_lp16), _mm_cmpeq_epi8(vk16, v_rp16)),
                                     _mm_cmpeq_epi8(vk16, v_cm16)));
                    if ((bad_m & 0x4444u) != 0u)
                    {
                        break;
                    }
                    const uint32_t mac_m = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(vk16, v_mc16)) & 0x4444u;
                    if (mac_m == 0u)
                    {
                        _mm_storel_epi64((__m128i*)(out_k + out_n), _mm_or_si128(_mm_shuffle_epi8(vk16, v_pack_k), v_b0k_even));
                        const __m128i vargs = _mm256_extracti128_si256(vids_args, 1);
                        const __m256i vd_out = _mm256_unpacklo_epi32(
                            v_b0d, _mm256_permute4x64_epi64(_mm256_castsi128_si256(vargs), 0x50));
                        _mm256_storeu_si256((__m256i*)(out_d + out_n), vd_out);
                        out_n += 8u;
                        in_i += 16u;
                        n_burst += 4u;
                        n_burst_toks += 8u;
                        gap = 0u;
                        continue;
                    }
                    if (mac_m == 0x4444u)
                    {
                        uint64_t m0, m1, m2, m3;
                        memcpy(&m0, &mac_fast_id[src_d[in_i + 2u]], 8u);
                        memcpy(&m1, &mac_fast_id[src_d[in_i + 6u]], 8u);
                        memcpy(&m2, &mac_fast_id[src_d[in_i + 10u]], 8u);
                        memcpy(&m3, &mac_fast_id[src_d[in_i + 14u]], 8u);
                        if (((uint8_t)m0 == 2u) & ((uint8_t)m1 == 2u) & ((uint8_t)m2 == 2u) & ((uint8_t)m3 == 2u))
                        {
                            const uint8_t k0 = (uint8_t)(m0 >> 8);
                            const uint8_t k1 = (uint8_t)(m1 >> 8);
                            const uint8_t k2 = (uint8_t)(m2 >> 8);
                            const uint8_t k3 = (uint8_t)(m3 >> 8);
                            if (BUSTER_LIKELY((k0 != WF_TOK_FLOAT) & (k1 != WF_TOK_FLOAT) &
                                                 (k2 != WF_TOK_FLOAT) & (k3 != WF_TOK_FLOAT)))
                            {
                                const uint64_t k8 = (uint64_t)b0k | ((uint64_t)k0 << 8) |
                                                    ((uint64_t)b0k << 16) | ((uint64_t)k1 << 24) |
                                                    ((uint64_t)b0k << 32) | ((uint64_t)k2 << 40) |
                                                    ((uint64_t)b0k << 48) | ((uint64_t)k3 << 56);
                                memcpy(out_k + out_n, &k8, 8u);
                                const __m256i vd_out = _mm256_setr_epi32(
                                    (int)b0d, (int)(uint32_t)(m0 >> 32),
                                    (int)b0d, (int)(uint32_t)(m1 >> 32),
                                    (int)b0d, (int)(uint32_t)(m2 >> 32),
                                    (int)b0d, (int)(uint32_t)(m3 >> 32));
                                _mm256_storeu_si256((__m256i*)(out_d + out_n), vd_out);
                                out_n += 8u;
                                in_i += 16u;
                                n_burst += 4u;
                                n_burst_toks += 8u;
                                gap = 0u;
                                continue;
                            }
                        }
                    }
                    break;
                }
                if (in_i >= src_end)
                {
                    break;
                }
                if (src_k[in_i] != WF_TOK_MACRO_IDENT || src_d[in_i] != sm_id)
                {
                    continue;
                }

                uint32_t k4;
                memcpy(&k4, src_k + in_i, 4u);
                if (in_i + 3u >= src_end || (k4 & 0xff00ffffu) != pat_k4 || out_n + 2u > out_cap)
                {
                    break;
                }
                uint8_t ak0 = (uint8_t)(k4 >> 16);
                if (ak0 == WF_TOK_LPAREN || ak0 == WF_TOK_RPAREN || ak0 == WF_TOK_COMMA)
                {
                    break;
                }
                uint32_t ad0 = src_d[in_i + 2u];
                bool emit_arg = true;
                if (ak0 == WF_TOK_MACRO_IDENT)
                {
                    uint64_t amf;
                    memcpy(&amf, &mac_fast_id[ad0], sizeof(amf));
                    const uint32_t atag = (uint32_t)(uint8_t)amf;
                    if (atag == 1u)
                    {
                        emit_arg = false;
                    }
                    else if (atag == 2u || (atag == 3u && !wf_pp_id_is_macro_bit(eng, (uint32_t)(amf >> 32))))
                    {
                        ak0 = (uint8_t)(amf >> 8);
                        ad0 = (uint32_t)(amf >> 32);
                        if (BUSTER_UNLIKELY(ak0 == WF_TOK_FLOAT))
                        {
                            tile->saw_float = true;
                        }
                    }
                    else
                    {
                        break;
                    }
                }
                out_k[out_n] = b0k;
                out_d[out_n] = b0d;
                out_n += 1u;
                if (BUSTER_LIKELY(emit_arg))
                {
                    out_k[out_n] = ak0;
                    out_d[out_n] = ad0;
                    out_n += 1u;
                    n_burst_toks += 2u;
                }
                else
                {
                    n_burst_toks += 1u;
                }
                n_burst += 1u;
                in_i += 4u;
                gap = 0u;
                continue;
            }
            if (gap >= 8u || out_n >= out_cap)
            {
                break;
            }
            uint64_t gmf;
            memcpy(&gmf, &mac_fast_id[rd], sizeof(gmf));
            const uint32_t gtag = (uint32_t)(uint8_t)gmf;
            if (gtag == 1u)
            {
                n_empty += 1u;
            }
            else if (gtag == 2u || (gtag == 3u && !wf_pp_id_is_macro_bit(eng, (uint32_t)(gmf >> 32))))
            {
                const uint8_t gk = (uint8_t)(gmf >> 8);
                n_single += 1u;
                out_k[out_n] = gk;
                out_d[out_n] = (uint32_t)(gmf >> 32);
                if (BUSTER_UNLIKELY(gk == WF_TOK_FLOAT))
                {
                    tile->saw_float = true;
                }
                out_n += 1u;
            }
            else
            {
                break;
            }
            in_i += 1u;
            gap += 1u;
            continue;
        }
        if (gap >= 8u || out_n >= out_cap)
        {
            break;
        }
        out_k[out_n] = rk;
        out_d[out_n] = src_d[in_i];
        out_n += 1u;
        in_i += 1u;
        gap += 1u;
    }
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        if (n_burst != 0u)
        {
            eng->census->mac_stops[WF_CMAC_FUNC_1P_BURST] += n_burst;
            eng->census->mac_toks_out += n_burst_toks;
        }
        if (n_single != 0u)
        {
            eng->census->mac_stops[WF_CMAC_SINGLE] += n_single;
            eng->census->mac_toks_out += n_single;
        }
        if (n_empty != 0u)
        {
            eng->census->mac_stops[WF_CMAC_EMPTY] += n_empty;
        }
    }
#else
    BUSTER_UNUSED(n_burst);
    BUSTER_UNUSED(n_burst_toks);
    BUSTER_UNUSED(n_single);
    BUSTER_UNUSED(n_empty);
#endif
    return ((uint64_t)out_n << 32) | (uint64_t)in_i;
}

// Outlined preserve_most Tag-8 1-or-2-param fast patcher: keeps wf_pp_expand_raw_to_tile compact (<2.7 KB) and zero-canary.
BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_pp_tag8_patch_fast(
    WfEngine* eng, uint32_t in_i, uint32_t out_n, uint64_t mf64)
{
    uint64_t ret = ((uint64_t)out_n << 32) | (uint64_t)in_i;
    const WfPhase2State* const st = &eng->pp_p2_state;
    const uint8_t* const src_k = st->src_k;
    const uint32_t* const src_d = st->src_d;
    const uint32_t src_end = st->count;
    uint8_t* const out_k = st->out_k;
    uint32_t* const out_d = st->out_d;
    const uint32_t out_cap_eff = st->spilled ? 0u : (BUSTER_WF_TILE_MAX - 64u);
    const uint32_t tk = (uint32_t)(uint8_t)(mf64 >> 8);
    const uint32_t tbn = tk & 0x3fu;
    const bool is_2p = (tk & 0x40u) != 0u;
    const uint32_t need_end = is_2p ? (in_i + 5u) : (in_i + 3u);
    if (BUSTER_LIKELY(need_end < src_end && out_n + tbn <= out_cap_eff &&
                         src_k[in_i + 1u] == WF_TOK_LPAREN && src_k[need_end] == WF_TOK_RPAREN &&
                         (!is_2p || src_k[in_i + 3u] == WF_TOK_COMMA)))
    {
        WfTile* const tile = eng->tile;
        const WfMacFast* const mac_fast_id = eng->mac_fast_id;
        uint8_t k0 = src_k[in_i + 2u];
        uint32_t d0 = src_d[in_i + 2u];
        bool ok = (k0 != WF_TOK_LPAREN && k0 != WF_TOK_RPAREN && k0 != WF_TOK_COMMA);
        if (ok && BUSTER_UNLIKELY(k0 == WF_TOK_MACRO_IDENT))
        {
            uint64_t amf0;
            memcpy(&amf0, &mac_fast_id[d0], sizeof(amf0));
            const uint32_t at0 = (uint32_t)(uint8_t)amf0;
            if (at0 == 2u || (at0 == 3u && !wf_pp_id_is_macro_bit(eng, (uint32_t)(amf0 >> 32))))
            {
                k0 = (uint8_t)(amf0 >> 8);
                d0 = (uint32_t)(amf0 >> 32);
                if (k0 == WF_TOK_COMMA)
                {
                    ok = false;
                }
                else if (BUSTER_UNLIKELY(k0 == WF_TOK_FLOAT))
                {
                    tile->saw_float = true;
                }
            }
            else
            {
                ok = false;
            }
        }
        uint8_t k1 = 0u;
        uint32_t d1 = 0u;
        if (ok && is_2p)
        {
            k1 = src_k[in_i + 4u];
            d1 = src_d[in_i + 4u];
            if (k1 == WF_TOK_LPAREN || k1 == WF_TOK_RPAREN || k1 == WF_TOK_COMMA)
            {
                ok = false;
            }
            else if (BUSTER_UNLIKELY(k1 == WF_TOK_MACRO_IDENT))
            {
                uint64_t amf1;
                memcpy(&amf1, &mac_fast_id[d1], sizeof(amf1));
                const uint32_t at1 = (uint32_t)(uint8_t)amf1;
                if (at1 == 2u || (at1 == 3u && !wf_pp_id_is_macro_bit(eng, (uint32_t)(amf1 >> 32))))
                {
                    k1 = (uint8_t)(amf1 >> 8);
                    d1 = (uint32_t)(amf1 >> 32);
                    if (k1 == WF_TOK_COMMA)
                    {
                        ok = false;
                    }
                    else if (BUSTER_UNLIKELY(k1 == WF_TOK_FLOAT))
                    {
                        tile->saw_float = true;
                    }
                }
                else
                {
                    ok = false;
                }
            }
        }
        if (ok)
        {
            const WfPpTmpl* const tmpl = eng->pp_tmpls + (uint32_t)(mf64 >> 32);
            const uint32_t fs = tmpl->lit_off;
            const uint8_t* const bks = eng->pp_tok_kind + fs;
            const uint32_t* const bds = eng->pp_tok_data + fs;
            if (tbn <= 16u)
            {
                wf_soa_copy_unmasked_16(out_k + out_n, out_d + out_n, bks, bds);
            }
            else
            {
                _mm256_storeu_si256((__m256i*)(out_k + out_n), _mm256_loadu_si256((const __m256i*)bks));
                _mm512_storeu_si512((void*)(out_d + out_n), _mm512_loadu_si512((const void*)bds));
                _mm512_storeu_si512((void*)(out_d + out_n + 16u), _mm512_loadu_si512((const void*)(bds + 16u)));
            }
            uint64_t pi = tmpl->patch_info;
            do
            {
                const uint32_t b = (uint32_t)(uint8_t)pi;
                pi >>= 8;
                const uint32_t pos = b & 31u;
                const bool is_p1 = ((b >> 5) & 1u) != 0u;
                out_k[out_n + pos] = is_p1 ? k1 : k0;
                out_d[out_n + pos] = is_p1 ? d1 : d0;
            } while (pi != 0u);
            if (BUSTER_UNLIKELY((tk & 0x80u) != 0u))
            {
                tile->saw_float = true;
            }
            wf_census_mac_stop(eng, WF_CMAC_FUNC_D2_PLAIN, tbn);
            ret = ((uint64_t)(out_n + tbn) << 32) | (uint64_t)(need_end + 1u);
        }
    }
    return ret;
}

// Header-recording / dependency-capture raw -> tile path (routes every macro stop through slow_stop_cold).
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_pp_expand_raw_rec_cold(
    WfEngine* eng, const uint8_t* src_k, const uint32_t* src_d, uint32_t src_end,
    uint8_t* out_k, uint32_t* out_d, uint32_t out_n)
{
    WfTile* const tile = eng->tile;
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    uint32_t out_cap_eff = max_tile;
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    uint32_t in_i = 0u;
    bool deferred = false;
    while (in_i < src_end && !deferred)
    {
        const uint32_t win_base = in_i;
        const uint32_t rem = src_end - win_base;
        const uint32_t win_len = rem < 64u ? rem : 64u;
        const uint32_t win_end = win_base + win_len;
        const __m512i vk = _mm512_loadu_si512((const void*)(src_k + win_base));
        uint64_t m_left = (uint64_t)_mm512_cmpeq_epi8_mask(vk, vmac);
        for (;;)
        {
            const uint32_t target = (m_left != 0u) ? (win_base + (uint32_t)_tzcnt_u64(m_left)) : win_end;
            const uint32_t n = target - in_i;
            if (n != 0u)
            {
                if (BUSTER_LIKELY(out_n + n <= out_cap_eff))
                {
                    wf_soa_copy_warm(out_k + out_n, out_d + out_n, src_k + in_i, src_d + in_i, n);
                    out_n += n;
                }
                else
                {
                    out_n = wf_pp_spill_run_cold(eng, in_i, n, out_n);
                    if (eng->pp_p2_state.spilled)
                    {
                        out_cap_eff = 0u;
                    }
                }
                in_i = target;
            }
            if (m_left == 0u)
            {
                break;
            }
            const uint32_t mid = eng->macro_of_ident[src_d[in_i]];
            const uint64_t sr = wf_pp_phase2_slow_stop_cold(eng, mid, in_i, out_n);
            out_n = (uint32_t)(sr >> 32);
            const uint32_t next_i = (uint32_t)sr;
            if (eng->pp_p2_state.spilled)
            {
                out_cap_eff = 0u;
            }
            if (BUSTER_UNLIKELY(next_i == UINT32_MAX))
            {
                out_n = wf_pp_finish_defer_cold(
                    eng, &eng->pp_p2_state, src_k, src_d, eng->pp_p2_state.src_base, src_end, out_k, out_d, out_n, max_tile);
                deferred = true;
                break;
            }
            in_i = next_i;
            if (in_i >= win_end)
            {
                break;
            }
            m_left &= (~UINT64_C(0) << (in_i - win_base));
        }
    }
    if (!deferred)
    {
        tile->dyn_line_count = 0u;
        eng->pp_deferred_macro = false;
        eng->pp_deferred_pos = out_n;
        tile->count = out_n;
        memset(out_k + out_n, 0, BUSTER_WF_TILE_PAD);
    }
    return out_n;
}

// Single-pass zero-detach segmented raw -> tile expander (< 3.5 KB hot code, preserve_most callees, zero stack canary).
// Streams from L1D-pinned `src_k/src_d[0..src_end]` directly into `tile->kind/data[out_n..]`,
// using branch-free 1-load `eng->mac_fast_id[mac_id]` and compact switch jump-table dispatch.
BUSTER_WF_HOT_FE
static __attribute__((noinline)) uint32_t wf_pp_expand_raw_to_tile(
    WfEngine* eng, uint8_t* src_k, const uint32_t* src_d, uint32_t src_end,
    uint32_t src_base, uint32_t start_count, uint32_t out_n, bool is_eof)
{
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    WfTile* const tile = eng->tile;
    uint8_t* const out_k = tile->kind;
    uint32_t* const out_d = tile->data;
    bool finished = false;
    if (BUSTER_LIKELY(src_end != 0u))
    {
        memset(src_k + src_end, 0, BUSTER_WF_TILE_PAD);

        WfPhase2State* const st = &eng->pp_p2_state;
        st->start_count = start_count;
        st->src_base = src_base;
        st->count = src_end;
        st->src_k = src_k;
        st->src_d = src_d;
        st->out_k = out_k;
        st->out_d = out_d;
        st->is_eof = is_eof;
        st->spilled = false;
        st->inited = false;

        if (BUSTER_UNLIKELY(((uint8_t)eng->hdr_rec_active | eng->pp_dep_capture_on) != 0u))
        {
            out_n = wf_pp_expand_raw_rec_cold(eng, src_k, src_d, src_end, out_k, out_d, out_n);
            finished = true;
        }
        else
        {
            const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
            uint32_t out_cap_eff = max_tile;
            const WfMacFast* const restrict mac_fast_id = eng->mac_fast_id;
            const uint32_t mac_gen = eng->pp_macro_gen;
            const uint32_t fast_gen_ok = (mac_gen < 65535u) ? mac_gen : 65535u;
            const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
            uint32_t in_i = 0u;

            while (in_i < src_end)
            {
                const uint32_t win_base = in_i;
                const uint32_t rem = src_end - win_base;
                const uint32_t win_len = rem < 64u ? rem : 64u;
                const uint32_t win_end = win_base + win_len;
                const __m512i vk = _mm512_loadu_si512((const void*)(src_k + win_base));
                uint64_t m_left = (uint64_t)_mm512_cmpeq_epi8_mask(vk, vmac);
                uint32_t target = 0u;
                uint32_t mac_id = 0u;
                uint64_t mf64 = 0u;
                if (BUSTER_LIKELY(out_n + win_len <= out_cap_eff))
                {
                    _mm512_storeu_si512((void*)(out_k + out_n), vk);
                    _mm512_storeu_si512((void*)(out_d + out_n), _mm512_loadu_si512((const void*)(src_d + win_base)));
                    _mm512_storeu_si512((void*)(out_d + out_n + 16u), _mm512_loadu_si512((const void*)(src_d + win_base + 16u)));
                    _mm512_storeu_si512((void*)(out_d + out_n + 32u), _mm512_loadu_si512((const void*)(src_d + win_base + 32u)));
                    _mm512_storeu_si512((void*)(out_d + out_n + 48u), _mm512_loadu_si512((const void*)(src_d + win_base + 48u)));

                    while (m_left != 0u)
                    {
                        const uint32_t b = (uint32_t)_tzcnt_u64(m_left);
                        target = win_base + b;
                        mac_id = src_d[target];
                        memcpy(&mf64, &mac_fast_id[mac_id], sizeof(mf64));
                        const uint32_t tag = (uint32_t)(uint8_t)mf64;
                        if (BUSTER_LIKELY((tag - 2u) <= 1u))
                        {
                            const uint32_t td = (uint32_t)(mf64 >> 32);
                            const uint32_t check_id = (tag == 3u) ? td : 0u;
                            if (BUSTER_LIKELY(!wf_pp_id_is_macro_bit(eng, check_id)))
                            {
                                const uint8_t tk = (uint8_t)(mf64 >> 8);
                                out_k[out_n + b] = tk;
                                out_d[out_n + b] = td;
                                if (BUSTER_UNLIKELY(tk == WF_TOK_FLOAT))
                                {
                                    tile->saw_float = true;
                                }
                                wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                                m_left &= m_left - 1u;
                                continue;
                            }
                        }
                        out_n += b;
                        in_i = target;
                        break;
                    }
                    if (m_left == 0u)
                    {
                        out_n += win_len;
                        in_i = win_end;
                        continue;
                    }
                }
                else
                {
                    if (m_left == 0u)
                    {
                        out_n = wf_pp_spill_run_cold(eng, win_base, win_len, out_n);
                        if (eng->pp_p2_state.spilled)
                        {
                            out_cap_eff = 0u;
                        }
                        in_i = win_end;
                        continue;
                    }
                    const uint32_t b = (uint32_t)_tzcnt_u64(m_left);
                    target = win_base + b;
                    mac_id = src_d[target];
                    memcpy(&mf64, &mac_fast_id[mac_id], sizeof(mf64));
                    if (b != 0u)
                    {
                        out_n = wf_pp_spill_run_cold(eng, win_base, b, out_n);
                        if (eng->pp_p2_state.spilled)
                        {
                            out_cap_eff = 0u;
                        }
                    }
                    in_i = target;
                }

                {
                    const uint32_t tag = (uint32_t)(uint8_t)mf64;
                    bool handled = false;
                    switch (tag)
                    {
                        case 1u:
                            wf_census_mac_stop(eng, WF_CMAC_EMPTY, 0u);
                            in_i += 1u;
                            handled = true;
                            break;

                        case 2u:
                        case 3u:
                        {
                            const uint8_t tk = (uint8_t)(mf64 >> 8);
                            const uint32_t td = (uint32_t)(mf64 >> 32);
                            const uint32_t check_id = (tag == 3u) ? td : 0u;
                            if (BUSTER_LIKELY(out_n < out_cap_eff && !wf_pp_id_is_macro_bit(eng, check_id)))
                            {
                                out_k[out_n] = tk;
                                out_d[out_n] = td;
                                if (BUSTER_UNLIKELY(tk == WF_TOK_FLOAT))
                                {
                                    tile->saw_float = true;
                                }
                                wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                                out_n += 1u;
                                in_i += 1u;
                                handled = true;
                            }
                            break;
                        }

                        case 4u:
                            if (BUSTER_LIKELY(in_i + 1u < src_end && src_k[in_i + 1u] == WF_TOK_LPAREN))
                            {
                                const uint32_t after = wf_pp_skip_balanced_parens_fast(src_k, in_i + 1u, src_end);
                                if (BUSTER_LIKELY(after != UINT32_MAX))
                                {
                                    wf_census_mac_stop(eng, WF_CMAC_FUNC_EMPTY, 0u);
                                    in_i = after;
                                    handled = true;
                                }
                            }
                            break;

                        case 5u:
                            if (BUSTER_LIKELY((uint32_t)(uint16_t)(mf64 >> 16) == fast_gen_ok &&
                                                 in_i + 1u < src_end && src_k[in_i + 1u] == WF_TOK_LPAREN))
                            {
                                const uint32_t tk = (uint32_t)(uint8_t)(mf64 >> 8);
                                const uint32_t fn = tk & 0x7fu;
                                if (BUSTER_LIKELY(out_n + fn <= out_cap_eff))
                                {
                                    const uint32_t after = wf_pp_skip_balanced_parens_fast(src_k, in_i + 1u, src_end);
                                    if (BUSTER_LIKELY(after != UINT32_MAX))
                                    {
                                        if (fn > 0u)
                                        {
                                            const uint32_t fs = (uint32_t)(mf64 >> 32);
                                            if (BUSTER_LIKELY(fn <= 16u))
                                            {
                                                wf_soa_copy_unmasked_16(out_k + out_n, out_d + out_n, eng->pp_tok_kind + fs, eng->pp_tok_data + fs);
                                            }
                                            else
                                            {
                                                wf_soa_copy_warm(out_k + out_n, out_d + out_n, eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                                            }
                                            out_n += fn;
                                        }
                                        if (BUSTER_UNLIKELY((tk & 0x80u) != 0u))
                                        {
                                            tile->saw_float = true;
                                        }
                                        wf_census_mac_stop(eng, WF_CMAC_FUNC_D1B, fn);
                                        in_i = after;
                                        handled = true;
                                    }
                                }
                            }
                            break;

                        case 6u:
                            if (BUSTER_LIKELY((uint32_t)(uint16_t)(mf64 >> 16) == fast_gen_ok))
                            {
                                const uint32_t tk = (uint32_t)(uint8_t)(mf64 >> 8);
                                const uint32_t fn = tk & 0x7fu;
                                if (BUSTER_LIKELY(out_n + fn <= out_cap_eff))
                                {
                                    if (fn > 0u)
                                    {
                                        const uint32_t fs = (uint32_t)(mf64 >> 32);
                                        if (BUSTER_LIKELY(fn <= 16u))
                                        {
                                            wf_soa_copy_unmasked_16(out_k + out_n, out_d + out_n, eng->pp_tok_kind + fs, eng->pp_tok_data + fs);
                                        }
                                        else
                                        {
                                            wf_soa_copy_warm(out_k + out_n, out_d + out_n, eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                                        }
                                        out_n += fn;
                                    }
                                    if (BUSTER_UNLIKELY((tk & 0x80u) != 0u))
                                    {
                                        tile->saw_float = true;
                                    }
                                    wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, fn);
                                    in_i += 1u;
                                    handled = true;
                                }
                            }
                            break;

                        case 7u:
                            if (BUSTER_LIKELY((uint32_t)(uint16_t)(mf64 >> 16) == fast_gen_ok && out_cap_eff != 0u &&
                                                 in_i + 3u < src_end && src_k[in_i + 1u] == WF_TOK_LPAREN && src_k[in_i + 3u] == WF_TOK_RPAREN))
                            {
                                const uint64_t r7 = wf_pp_tag7_burst_cold(eng, in_i, out_n, mac_id, mf64);
                                const uint32_t next_i = (uint32_t)r7;
                                if (next_i != in_i)
                                {
                                    out_n = (uint32_t)(r7 >> 32);
                                    in_i = next_i;
                                    handled = true;
                                }
                            }
                            break;

                        case 8u:
                            if (BUSTER_LIKELY((uint32_t)(uint16_t)(mf64 >> 16) == fast_gen_ok))
                            {
                                const uint64_t r8 = wf_pp_tag8_patch_fast(eng, in_i, out_n, mf64);
                                const uint32_t next_i = (uint32_t)r8;
                                if (BUSTER_LIKELY(next_i != in_i))
                                {
                                    out_n = (uint32_t)(r8 >> 32);
                                    in_i = next_i;
                                    handled = true;
                                }
                            }
                            break;

                        default:
                            break;
                    }

                    if (!handled)
                    {
                        const uint64_t sr = wf_pp_phase2_slow_stop_cold(eng, eng->macro_of_ident[mac_id], in_i, out_n);
                        out_n = (uint32_t)(sr >> 32);
                        const uint32_t next_i = (uint32_t)sr;
                        if (BUSTER_UNLIKELY(eng->pp_p2_state.spilled))
                        {
                            out_cap_eff = 0u;
                        }
                        if (BUSTER_UNLIKELY(next_i == UINT32_MAX))
                        {
                            out_n = wf_pp_finish_defer_cold(eng, &eng->pp_p2_state, src_k, src_d, src_base, src_end, out_k, out_d, out_n, max_tile);
                            finished = true;
                            break;
                        }
                        in_i = next_i;
                    }
                }
            }
        }
    }

    if (BUSTER_LIKELY(!finished))
    {
        tile->dyn_line_count = 0u;
        eng->pp_deferred_macro = false;
        eng->pp_deferred_pos = out_n;
        tile->count = out_n;
        memset(out_k + out_n, 0, BUSTER_WF_TILE_PAD);
    }
    if (BUSTER_UNLIKELY(eng->pp_pragma_pending))
    {
        out_n = wf_pp_pragma_ops_cold(eng, out_n);
    }
    return out_n;
}

// The baked macro tables are copied in when a tile first holds a macro's name. A unit that names no macro never pays
// for them: 21 of the 94 page faults of `int x;` on the 9700X (#4961). kinds is padded with zeros past count.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_pp_materialize_for_tile_cold(WfEngine* eng, const uint8_t* kinds, uint32_t start, uint32_t count)
{
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    uint64_t named = 0u;
    for (uint32_t i = start; i < count && named == 0u; i += 64u)
    {
        named = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
    }
    if (named != 0u)
    {
        wf_materialize_baked_pp_cold(eng);
    }
}

// Tile expander for deferred-carry / non-raw tiles: Phase A scans tile->kind at 64 tok/cycle in-place
// and overwrites 1-for-1 Tag 2/3 macros with ZERO literal copies; on a shrinking/growing/slow macro it
// detaches the remaining tail [pos..count) into alt_kind/alt_data and streams back via wf_pp_expand_raw_to_tile.
BUSTER_WF_HOT_FE
static uint32_t wf_pp_expand_tile(WfEngine* eng, uint32_t start_count, bool is_eof)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    uint32_t res = count;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = count;
    if (eng->has_macros && start_count < count)
    {
        uint8_t* const kinds = tile->kind;
        uint32_t* const datas = tile->data;
        memset(kinds + count, 0, BUSTER_WF_TILE_PAD);
        if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
        {
            wf_pp_materialize_for_tile_cold(eng, kinds, start_count, count);
        }

        const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
        uint32_t detach_pos = UINT32_MAX;

        if (BUSTER_UNLIKELY(((uint8_t)eng->hdr_rec_active | eng->pp_dep_capture_on) != 0u))
        {
            for (uint32_t i = start_count; i < count; i += 64u)
            {
                const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
                if (m != 0u)
                {
                    detach_pos = i + (uint32_t)_tzcnt_u64(m);
                    break;
                }
            }
        }
        else
        {
            const WfMacFast* const mac_fast_id = eng->mac_fast_id;
            for (uint32_t i = start_count; i < count && detach_pos == UINT32_MAX; i += 64u)
            {
                uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
                if (BUSTER_LIKELY(m == 0u))
                {
                    continue;
                }
                do
                {
                    const uint32_t pos = i + (uint32_t)_tzcnt_u64(m);
                    const uint32_t mac_id = datas[pos];
                    uint64_t mf64;
                    memcpy(&mf64, &mac_fast_id[mac_id], sizeof(mf64));
                    const uint32_t tag = (uint32_t)(uint8_t)mf64;
                    if (BUSTER_LIKELY(tag == 2u))
                    {
                        const uint8_t tk = (uint8_t)(mf64 >> 8);
                        kinds[pos] = tk;
                        datas[pos] = (uint32_t)(mf64 >> 32);
                        if (BUSTER_UNLIKELY(tk == WF_TOK_FLOAT))
                        {
                            tile->saw_float = true;
                        }
                        wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                    }
                    else if (tag == 3u)
                    {
                        const uint32_t td = (uint32_t)(mf64 >> 32);
                        if (BUSTER_LIKELY(!wf_pp_id_is_macro_bit(eng, td)))
                        {
                            kinds[pos] = (uint8_t)(mf64 >> 8);
                            datas[pos] = td;
                            wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                        }
                        else
                        {
                            detach_pos = pos;
                            break;
                        }
                    }
                    else
                    {
                        detach_pos = pos;
                        break;
                    }
                    m &= m - 1u;
                } while (m != 0u);
            }
        }

        if (detach_pos != UINT32_MAX)
        {
            const uint32_t rem = wf_pp_detach_tail_cold(tile, detach_pos, count);
            res = wf_pp_expand_raw_to_tile(eng, tile->alt_kind, tile->alt_data, rem, detach_pos, start_count, detach_pos, is_eof);
        }
        else
        {
            tile->dyn_line_count = 0u;
        }
    }
    if (BUSTER_UNLIKELY(eng->pp_pragma_pending))
    {
        res = wf_pp_pragma_ops_cold(eng, res);
    }
    return res;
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
        while (p < len && (raw[p] == ' ' || raw[p] == '\t'))
        {
            p += 1u;
        }
        const uint32_t ns = p;
        while (p < len && wf_pp_is_ident_cont(raw[p]))
        {
            p += 1u;
        }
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
                    while (vp < len && (raw[vp] == ' ' || raw[vp] == '\t'))
                    {
                        vp += 1u;
                    }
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


// The _Pragma operator (C17 6.10.9, #5303): a dynamic built-in macro (kind 7) whose expansion is one WF_TOK_PRAGMA_OP,
// so recognizing it costs the macro lookup every identifier already has, and macro-generated uses expand alike;
// wf_pp_pragma_ops_cold then takes `( string-literal )` after it. `defined(_Pragma)` is 1, as in clang. The baked
// tables hold it; `--dump-baked-predefs` adds it to tables that lack it.
BUSTER_WF_COLD
static void wf_pp_seed_pragma_op_cold(WfEngine* eng)
{
    const uint32_t id = wf_pp_intern_raw(eng, (const uint8_t*)"_Pragma", 7u);
    if (id != 0u && id < BUSTER_WF_MAX_IDENTS && eng->macro_of_ident[id] == 0u)
    {
        WfMacro m;
        memset(&m, 0, sizeof(m));
        m.ident_id = id;
        m.mac_kind = WF_MAC_DYNAMIC;
        m.dyn_kind = 7u;
        wf_pp_install_macro_struct(eng, id, &m, false);
        const uint32_t mid = eng->macro_of_ident[id];
        if (mid != 0u)
        {
            eng->macro_def_hash[mid] = UINT64_C(0xdddd000000000007);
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
                const uint8_t* const qn = wf_ident_ptr(eng, qid);
                const uint32_t ql = (uint32_t)eng->ident_str_len[qid];
                const uint32_t qh = ql <= 24u ? wf_hash_24_u32(qn, ql) : wf_hash_long(qn, ql);
                eng->defined_bloom[wf_bloom_word(qh)] |= wf_bloom_mask(qh);
                eng->has_defines = true;
            }
        }
    }

    // Dynamic built-in macros (__LINE__, __FILE__, __COUNTER__, __DATE__, __TIME__, __BASE_FILE__):
    static const struct
    {
        const char* name;
        uint8_t dk;
    } dyns[6] = {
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
        if (i == 0u)
        {
            eng->line_ident_id = id;
        }
        else if (i == 1u)
        {
            eng->file_ident_id = id;
        }
        else if (i == 2u)
        {
            eng->counter_ident_id = id;
        }
        else if (i == 3u)
        {
            eng->date_ident_id = id;
        }
        else if (i == 4u)
        {
            eng->time_ident_id = id;
        }
        else if (i == 5u)
        {
            eng->base_file_ident_id = id;
        }
        WfMacro m;
        memset(&m, 0, sizeof(m));
        m.ident_id = id;
        m.mac_kind = WF_MAC_DYNAMIC;
        m.dyn_kind = dyns[i].dk;
        wf_pp_install_macro_struct(eng, id, &m, false);
        const uint32_t mid = eng->macro_of_ident[id];
        if (mid != 0u)
        {
            eng->macro_def_hash[mid] = UINT64_C(0xdddd000000000000) | (uint64_t)dyns[i].dk;
        }
    }

    wf_pp_seed_pragma_op_cold(eng);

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

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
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
#if BUSTER_WF_OPT
    const bool has_opt_predefs = (eng->opt != NULL && eng->opt->cfg.opt_active);
#else
    const bool has_opt_predefs = false;
#endif
    if (!(!eng->pp_strict_ansi && !has_opt_predefs && eng->cli_define_count == 0u && eng->cli_undef_count == 0u))
    {
        if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
        {
            wf_materialize_baked_pp_cold(eng);
        }
        if (eng->pp_strict_ansi)
        {
            const uint32_t lid = wf_pp_intern_raw(eng, (const uint8_t*)"linux", 5u);
            const uint32_t uid = wf_pp_intern_raw(eng, (const uint8_t*)"unix", 4u);
            wf_pp_undef_id(eng, lid);
            wf_pp_undef_id(eng, uid);
            wf_pp_define_cstr_line_cold(eng, "__STRICT_ANSI__ 1");
        }
#if BUSTER_WF_OPT
        if (has_opt_predefs)
        {
            wf_opt_seed_predefs_cold(eng);
        }
#endif

        // Apply CLI -D definitions (format: NAME or NAME=VALUE or F(x)=VALUE):
        for (uint32_t i = 0u; i < eng->cli_define_count; i += 1u)
        {
            const char* const d = eng->cli_defines[i];
            const char* const eq = strchr(d, '=');
            char line[1024];
            const char* const value = eq != NULL ? eq + 1 : "1";
            uint32_t used = wf_str_put(line, (uint32_t)sizeof(line), 0u, d, eq != NULL ? (uint32_t)(eq - d) : (uint32_t)strlen(d));
            used = wf_str_put(line, (uint32_t)sizeof(line), used, " ", 1u);
            (void)wf_str_put(line, (uint32_t)sizeof(line), used, value, (uint32_t)strlen(value));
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
