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

BUSTER_WF_COLD
static uint32_t wf_src_arena_alloc_cold(WfEngine* eng, uint32_t bytes)
{
    const uint32_t off = (eng->src_arena_used + 7u) & ~7u;
    if ((uint64_t)off + (uint64_t)bytes + 256u > eng->src_arena_cap)
    {
        eng->failed = true;
        eng->fail_reason = "source arena exhausted";
        return 0u;
    }
    eng->src_arena_used = off + bytes;
    return off;
}

BUSTER_WF_COLD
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

BUSTER_WF_WARM
static uint32_t wf_pp_count_newlines_avx512(const uint8_t* p, uint32_t len)
{
    const __m512i vnl = _mm512_set1_epi8('\n');
    uint32_t cnt = 0u;
    uint32_t i = 0u;
    while (i + 64u <= len)
    {
        const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i)), vnl);
        cnt += (uint32_t)__builtin_popcountll(m);
        i += 64u;
    }
    while (i < len)
    {
        cnt += (uint32_t)(p[i] == '\n');
        i += 1u;
    }
    return cnt;
}

BUSTER_WF_COLD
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

BUSTER_WF_WARM
static void wf_pp_update_ident_caches(WfEngine* eng, uint32_t id, uint8_t kind)
{
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS) return;
    const uint8_t* const name = eng->str_pool + eng->ident_str_off[id];
    const uint32_t len = (uint32_t)eng->ident_str_len[id];
    wf_caches_install_baked(eng, name, len, id, kind);
}

BUSTER_WF_WARM
static uint32_t wf_pp_intern_raw(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    if (len == 0u) return 0u;
    uint8_t padded[32];
    uint32_t hash;
    if (len <= 24u)
    {
        memset(padded, 0, sizeof(padded));
        memcpy(padded, name, len);
        hash = wf_hash_24_u32(padded, len);
        return (uint32_t)wf_intern_l2(eng, padded, len, hash, 0u);
    }
    hash = wf_hash_long(name, len);
    return (uint32_t)wf_intern_l2(eng, name, len, hash, 0u);
}

BUSTER_WF_WARM
static void wf_pp_install_macro_struct(WfEngine* eng, uint32_t id, const WfMacro* m)
{
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS) return;
    uint32_t mid = eng->macro_of_ident[id];
    if (mid == 0u)
    {
        if (eng->macro_count + 1u >= BUSTER_WF_MAX_MACROS) return;
        mid = ++eng->macro_count;
        eng->macro_of_ident[id] = mid;
    }
    eng->macros[mid] = *m;
    eng->macros[mid].ident_id = id;
    eng->is_macro_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
    eng->is_defined_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
    const uint8_t* const name = eng->str_pool + eng->ident_str_off[id];
    const uint32_t len = (uint32_t)eng->ident_str_len[id];
    const uint32_t hash = len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
    eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
    eng->has_macros = true;
    eng->has_defines = true;
    wf_pp_update_ident_caches(eng, id, WF_TOK_MACRO_IDENT);
}

BUSTER_WF_WARM
static void wf_pp_undef_id(WfEngine* eng, uint32_t id)
{
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS) return;
    eng->is_defined_bits[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
    if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u)
    {
        eng->is_macro_bits[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
        eng->macro_of_ident[id] = 0u;
        wf_pp_update_ident_caches(eng, id, wf_pp_base_kind_for_id(id));
    }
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

BUSTER_WF_COLD
static uint32_t wf_pp_copy_spliced_cold(const uint8_t* src, uint64_t p, uint64_t end, uint8_t* dst, uint32_t cap)
{
    uint32_t w = 0u;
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

BUSTER_WF_COLD
static WfPpTok wf_pp_parse_num_tok_cold(WfEngine* eng, const uint8_t* buf, uint32_t nlen, uint32_t src_off, uint8_t flags)
{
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
        if (!is_hex && (c == 'e' || c == 'E')) { is_float = true; break; }
        if (is_hex && (c == 'p' || c == 'P')) { is_float = true; break; }
    }
    if (is_float)
    {
        char tmp[96];
        const uint32_t cl = nlen < 90u ? nlen : 90u;
        memcpy(tmp, buf, cl);
        tmp[cl] = '\0';
        const bool is_f32 = (cl > 0u && (tmp[cl - 1u] == 'f' || tmp[cl - 1u] == 'F'));
        char* endp = NULL;
        const double dv = strtod(tmp, &endp);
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
        if (eng->f64_count < BUSTER_WF_MAX_F64_POOL)
        {
            const uint32_t fid = eng->f64_count++;
            eng->f64_pool[fid] = bits;
            eng->f64_is_f32[fid] = is_f32 ? 1u : 0u;
            t.kind = WF_TOK_FLOAT;
            t.data = fid;
            return t;
        }
    }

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
    while (i < nlen)
    {
        const uint8_t c = buf[i++];
        if (c == 'u' || c == 'U') is_u = true;
        else if (c == 'l' || c == 'L') l_cnt += 1u;
    }
    const bool is_l = (l_cnt != 0u);

    const bool fits_s32 = !is_u && !is_l && val <= (uint64_t)INT32_MAX;
    if (fits_s32)
    {
        t.kind = WF_TOK_INT;
        t.data = (uint32_t)val;
        return t;
    }
    uint32_t ty;
    if (is_l || val > UINT32_MAX) ty = wf_ty_scalar(3u, is_u || (!is_l && val > (uint64_t)INT64_MAX));
    else if (is_u || (val > (uint64_t)INT32_MAX && (is_hex || buf[0] == '0'))) ty = wf_ty_scalar(2u, true);
    else ty = wf_ty_scalar(3u, false);

    if (eng->i64_count < BUSTER_WF_MAX_I64_POOL)
    {
        const uint32_t idx = eng->i64_count++;
        eng->i64_pool[idx] = val;
        eng->i64_type[idx] = ty;
        eng->i64_is_ll[idx] = (l_cnt >= 2u) ? 1u : 0u;
        t.kind = WF_TOK_INT64;
        t.data = idx;
        return t;
    }
    t.kind = WF_TOK_INT;
    t.data = (uint32_t)val;
    return t;
}

BUSTER_WF_COLD
static uint32_t wf_pp_lex_buffer_cold(WfEngine* eng, const uint8_t* buf, uint32_t len, uint32_t base_src_off,
                                      bool in_src_arena, WfPpTok* out, uint32_t out_cap)
{
    uint32_t n = 0u;
    uint32_t p = 0u;
    bool had_space = false;

    while (p < len && n < out_cap)
    {
        const uint8_t c = buf[p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v')
        {
            had_space = true;
            p += 1u;
            continue;
        }
        if (c == '/' && p + 1u < len && buf[p + 1u] == '/')
        {
            had_space = true;
            p += 2u;
            while (p < len && buf[p] != '\n') p += 1u;
            continue;
        }
        if (c == '/' && p + 1u < len && buf[p + 1u] == '*')
        {
            had_space = true;
            p += 2u;
            while (p + 1u < len && !(buf[p] == '*' && buf[p + 1u] == '/')) p += 1u;
            p = (p + 1u < len) ? (p + 2u) : len;
            continue;
        }

        const uint8_t fl = had_space ? BUSTER_WF_PP_SPACE : 0u;
        const uint32_t cur_off = base_src_off + p;
        had_space = false;

        // C11/C17 prefixed string/char literals: L"..", u"..", U"..", u8"..", L'..', u'..', U'..', u8'..'
        uint32_t lit_pref = 0u;
        if ((c == 'L' || c == 'u' || c == 'U') && p + 1u < len && (buf[p + 1u] == '"' || buf[p + 1u] == '\''))
        {
            lit_pref = 1u;
        }
        else if (c == 'u' && p + 2u < len && buf[p + 1u] == '8' && (buf[p + 2u] == '"' || buf[p + 2u] == '\''))
        {
            lit_pref = 2u;
        }

        if (lit_pref != 0u || c == '"' || c == '\'')
        {
            const uint32_t qpos = p + lit_pref;
            const uint8_t quote = buf[qpos];
            if (quote == '"')
            {
                uint32_t q = qpos + 1u;
                while (q < len)
                {
                    if (buf[q] == '\\' && q + 1u < len) { q += 2u; continue; }
                    if (buf[q] == '"') { q += 1u; break; }
                    q += 1u;
                }
                const uint32_t slen = q - qpos;
                uint32_t soff = in_src_arena ? (base_src_off + qpos) : wf_src_arena_copy_str_cold(eng, buf + qpos, slen);
                WfPpTok t = { .kind = WF_TOK_STR, .len = (uint8_t)(slen < 255u ? slen : 255u), .flags = fl, .hs_len = 0u, .data = soff, .src_off = cur_off, .hs_off = 0u };
                out[n++] = t;
                p = q;
                continue;
            }
            else
            {
                uint32_t cval = 0u;
                const uint64_t endq = wf_scan_char(buf, qpos, len, &cval);
                WfPpTok t = { .kind = WF_TOK_INT, .len = (uint8_t)(endq - qpos), .flags = fl, .hs_len = 0u, .data = cval, .src_off = cur_off, .hs_off = 0u };
                out[n++] = t;
                p = (uint32_t)endq;
                continue;
            }
        }

        if (wf_pp_is_ident_start(c))
        {
            const uint32_t s = p;
            p += 1u;
            while (p < len && wf_pp_is_ident_cont(buf[p])) p += 1u;
            const uint32_t ilen = p - s;
            const uint32_t id = wf_pp_intern_raw(eng, buf + s, ilen);
            uint8_t k = wf_pp_base_kind_for_id(id);
            if (id != 0u && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
            {
                k = WF_TOK_MACRO_IDENT;
            }
            WfPpTok t = { .kind = k, .len = (uint8_t)(ilen < 255u ? ilen : 255u), .flags = fl, .hs_len = 0u, .data = id, .src_off = cur_off, .hs_off = 0u };
            out[n++] = t;
            continue;
        }

        if ((c >= '0' && c <= '9') || (c == '.' && p + 1u < len && buf[p + 1u] >= '0' && buf[p + 1u] <= '9'))
        {
            const uint32_t s = p;
            p += 1u;
            while (p < len)
            {
                const uint8_t ch = buf[p];
                if (wf_pp_is_ident_cont(ch) || ch == '.')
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

        // Punctuators (3-char, 2-char, 1-char):
        const uint8_t c1 = (p + 1u < len) ? buf[p + 1u] : 0u;
        const uint8_t c2 = (p + 2u < len) ? buf[p + 2u] : 0u;
        uint8_t k = WF_TOK_OTHER;
        uint32_t step = 1u;

        if (c == '.' && c1 == '.' && c2 == '.')
        {
            // Emit 3 WF_TOK_DOT tokens to match Wavefront's parser expectation for `...`!
            for (uint32_t di = 0u; di < 3u && n < out_cap; di += 1u)
            {
                WfPpTok dt = { .kind = WF_TOK_DOT, .len = 1u, .flags = di == 0u ? fl : 0u, .hs_len = 0u, .data = cur_off + di, .src_off = cur_off + di, .hs_off = 0u };
                out[n++] = dt;
            }
            p += 3u;
            continue;
        }
        if (c == '<' && c1 == '<' && c2 == '=') { k = WF_TOK_SHL_ASSIGN; step = 3u; }
        else if (c == '>' && c1 == '>' && c2 == '=') { k = WF_TOK_SHR_ASSIGN; step = 3u; }
        else if (c == '#' && c1 == '#') { k = WF_TOK_PP_PASTE; step = 2u; }
        else if (c == '#') { k = WF_TOK_PP_STR; step = 1u; }
        else if (c == '-' && c1 == '>') { k = WF_TOK_ARROW; step = 2u; }
        else if (c == '+' && c1 == '+') { k = WF_TOK_INC; step = 2u; }
        else if (c == '-' && c1 == '-') { k = WF_TOK_DEC; step = 2u; }
        else if (c == '<' && c1 == '<') { k = WF_TOK_SHL; step = 2u; }
        else if (c == '>' && c1 == '>') { k = WF_TOK_SHR; step = 2u; }
        else if (c == '<' && c1 == '=') { k = WF_TOK_LE; step = 2u; }
        else if (c == '>' && c1 == '=') { k = WF_TOK_GE; step = 2u; }
        else if (c == '=' && c1 == '=') { k = WF_TOK_EQ; step = 2u; }
        else if (c == '!' && c1 == '=') { k = WF_TOK_NE; step = 2u; }
        else if (c == '&' && c1 == '&') { k = WF_TOK_LAND; step = 2u; }
        else if (c == '|' && c1 == '|') { k = WF_TOK_LOR; step = 2u; }
        else if (c == '+' && c1 == '=') { k = WF_TOK_ADD_ASSIGN; step = 2u; }
        else if (c == '-' && c1 == '=') { k = WF_TOK_SUB_ASSIGN; step = 2u; }
        else if (c == '*' && c1 == '=') { k = WF_TOK_MUL_ASSIGN; step = 2u; }
        else if (c == '/' && c1 == '=') { k = WF_TOK_DIV_ASSIGN; step = 2u; }
        else if (c == '%' && c1 == '=') { k = WF_TOK_MOD_ASSIGN; step = 2u; }
        else if (c == '&' && c1 == '=') { k = WF_TOK_AND_ASSIGN; step = 2u; }
        else if (c == '|' && c1 == '=') { k = WF_TOK_OR_ASSIGN; step = 2u; }
        else if (c == '^' && c1 == '=') { k = WF_TOK_XOR_ASSIGN; step = 2u; }
        else
        {
            switch (c)
            {
                case '(': k = WF_TOK_LPAREN; break;
                case ')': k = WF_TOK_RPAREN; break;
                case '[': k = WF_TOK_LBRACKET; break;
                case ']': k = WF_TOK_RBRACKET; break;
                case '{': k = WF_TOK_LBRACE; break;
                case '}': k = WF_TOK_RBRACE; break;
                case ';': k = WF_TOK_SEMI; break;
                case ',': k = WF_TOK_COMMA; break;
                case '.': k = WF_TOK_DOT; break;
                case ':': k = WF_TOK_COLON; break;
                case '?': k = WF_TOK_QUESTION; break;
                case '~': k = WF_TOK_BITNOT; break;
                case '!': k = WF_TOK_LNOT; break;
                case '+': k = WF_TOK_PLUS; break;
                case '-': k = WF_TOK_MINUS; break;
                case '*': k = WF_TOK_STAR; break;
                case '/': k = WF_TOK_SLASH; break;
                case '%': k = WF_TOK_PERCENT; break;
                case '&': k = WF_TOK_AMP; break;
                case '|': k = WF_TOK_BITOR; break;
                case '^': k = WF_TOK_BITXOR; break;
                case '<': k = WF_TOK_LT; break;
                case '>': k = WF_TOK_GT; break;
                case '=': k = WF_TOK_ASSIGN; break;
                default: k = WF_TOK_OTHER; break;
            }
        }
        if (k != WF_TOK_OTHER)
        {
            WfPpTok t = { .kind = k, .len = (uint8_t)step, .flags = fl, .hs_len = 0u, .data = cur_off, .src_off = cur_off, .hs_off = 0u };
            out[n++] = t;
        }
        p += step;
    }
    return n;
}

// ---------------------------------------------------------------------------
// 4. Token Spelling, # Stringification, and ## Token Pasting
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static uint32_t wf_pp_spell_tok_cold(const WfEngine* eng, const WfPpTok* t, uint8_t* dst, uint32_t cap)
{
    if (cap == 0u) return 0u;
    const uint8_t k = t->kind;
    if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
    {
        const uint32_t id = t->data;
        if (id != 0u && id < BUSTER_WF_MAX_IDENTS)
        {
            const uint32_t sl = (uint32_t)eng->ident_str_len[id];
            const uint32_t cp = sl < cap ? sl : cap;
            memcpy(dst, eng->str_pool + eng->ident_str_off[id], cp);
            return cp;
        }
        return 0u;
    }
    if (k == WF_TOK_INT)
    {
        int w = snprintf((char*)dst, cap, "%u", t->data);
        return w > 0 ? ((uint32_t)w < cap ? (uint32_t)w : cap - 1u) : 0u;
    }
    if (k == WF_TOK_INT64 && t->data < eng->i64_count)
    {
        const uint64_t v = eng->i64_pool[t->data];
        const uint32_t ty = eng->i64_type[t->data];
        const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
        const bool is64 = (ty & 3u) == 3u;
        int w = snprintf((char*)dst, cap, is64 ? (uns ? "%lluUL" : "%lldL") : (uns ? "%lluU" : "%lld"),
                         (unsigned long long)v);
        return w > 0 ? ((uint32_t)w < cap ? (uint32_t)w : cap - 1u) : 0u;
    }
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
        return w > 0 ? ((uint32_t)w < cap ? (uint32_t)w : cap - 1u) : 0u;
    }
    if (k == WF_TOK_STR)
    {
        const uint32_t soff = t->data;
        const uint64_t end = wf_scan_string(eng->src, soff, eng->src_arena_cap);
        const uint32_t sl = (uint32_t)(end - soff);
        const uint32_t cp = sl < cap ? sl : cap;
        memcpy(dst, eng->src + soff, cp);
        return cp;
    }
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
    return cp;
}

BUSTER_WF_COLD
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
    const uint32_t soff = wf_src_arena_copy_str_cold(eng, buf, w);
    WfPpTok out = { .kind = WF_TOK_STR, .len = (uint8_t)(w < 255u ? w : 255u), .flags = flags, .hs_len = 0u, .data = soff, .src_off = src_off, .hs_off = 0u };
    return out;
}

BUSTER_WF_COLD
static WfPpTok wf_pp_paste_pair_cold(WfEngine* eng, const WfPpTok* lhs, const WfPpTok* rhs)
{
    if (lhs->kind == WF_TOK_PP_PLACEMARKER)
    {
        WfPpTok r = *rhs;
        r.flags = (uint8_t)((r.flags & ~BUSTER_WF_PP_SPACE) | (lhs->flags & BUSTER_WF_PP_SPACE));
        return r;
    }
    if (rhs->kind == WF_TOK_PP_PLACEMARKER)
    {
        return *lhs;
    }
    uint8_t buf[512];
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
        return tmp[0];
    }
    return *lhs;
}

// ---------------------------------------------------------------------------
// 5. Hide-Set Operations & Iterative Prosser C17 Macro Expander
// ---------------------------------------------------------------------------

static inline bool wf_pp_hs_contains(const WfEngine* eng, const WfPpTok* t, uint32_t id)
{
    const uint32_t n = t->hs_len;
    if (n == 0u) return false;
    const uint32_t* const hs = eng->pp_hs_pool + t->hs_off;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        if (hs[i] == id) return true;
    }
    return false;
}

BUSTER_WF_COLD
static void wf_pp_hs_union_add(WfEngine* eng, uint32_t base_off, uint8_t base_len, uint32_t add_id,
                               uint32_t* out_off, uint8_t* out_len)
{
    for (uint32_t i = 0u; i < base_len; i += 1u)
    {
        if (eng->pp_hs_pool[base_off + i] == add_id)
        {
            *out_off = base_off;
            *out_len = base_len;
            return;
        }
    }
    if (base_len >= 63u || eng->pp_hs_used + (uint32_t)base_len + 1u >= eng->pp_hs_cap)
    {
        *out_off = base_off;
        *out_len = base_len;
        return;
    }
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

BUSTER_WF_COLD
static void wf_pp_hs_union_two(WfEngine* eng, uint32_t a_off, uint8_t a_len, uint32_t b_off, uint8_t b_len,
                               uint32_t* out_off, uint8_t* out_len)
{
    if (a_len == 0u) { *out_off = b_off; *out_len = b_len; return; }
    if (b_len == 0u) { *out_off = a_off; *out_len = a_len; return; }
    uint32_t tmp[64];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < a_len && n < 64u; i += 1u) tmp[n++] = eng->pp_hs_pool[a_off + i];
    for (uint32_t j = 0u; j < b_len && n < 64u; j += 1u)
    {
        const uint32_t id = eng->pp_hs_pool[b_off + j];
        bool dup = false;
        for (uint32_t i = 0u; i < n; i += 1u) { if (tmp[i] == id) { dup = true; break; } }
        if (!dup) tmp[n++] = id;
    }
    if (eng->pp_hs_used + n >= eng->pp_hs_cap) { *out_off = a_off; *out_len = a_len; return; }
    const uint32_t noff = eng->pp_hs_used;
    memcpy(eng->pp_hs_pool + noff, tmp, (size_t)n * sizeof(uint32_t));
    eng->pp_hs_used = noff + n;
    *out_off = noff;
    *out_len = (uint8_t)n;
}

BUSTER_WF_COLD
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
    if (eng->pp_hs_used + n >= eng->pp_hs_cap) { *out_off = 0u; *out_len = 0u; return; }
    const uint32_t noff = eng->pp_hs_used;
    memcpy(eng->pp_hs_pool + noff, tmp, (size_t)n * sizeof(uint32_t));
    eng->pp_hs_used = noff + n;
    *out_off = noff;
    *out_len = (uint8_t)n;
}

BUSTER_WF_COLD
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
        // __FILE__ / __BASE_FILE__
        const WfIncFrame* const fr = &eng->inc_stack[m->dyn_kind == 6u ? 0u : eng->inc_depth];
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
        const uint32_t soff = wf_src_arena_copy_str_cold(eng, buf, w);
        out.kind = WF_TOK_STR;
        out.data = soff;
        out.len = (uint8_t)(w < 255u ? w : 255u);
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
        static const uint8_t dstr[] = "\"Dec 11 2026\"";
        out.kind = WF_TOK_STR;
        out.data = wf_src_arena_copy_str_cold(eng, dstr, (uint32_t)(sizeof(dstr) - 1u));
        out.len = (uint8_t)(sizeof(dstr) - 1u);
    }
    else
    {
        static const uint8_t tstr[] = "\"12:00:00\"";
        out.kind = WF_TOK_STR;
        out.data = wf_src_arena_copy_str_cold(eng, tstr, (uint32_t)(sizeof(tstr) - 1u));
        out.len = (uint8_t)(sizeof(tstr) - 1u);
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

BUSTER_WF_COLD
static uint32_t wf_pp_expand_stream_cold(
    WfEngine* eng, const WfPpTok* in_toks, uint32_t in_count,
    WfPpTok* out_toks, uint32_t out_cap, bool allow_defer, uint32_t* out_deferred_stk_cnt)
{
    if (out_deferred_stk_cnt != NULL) *out_deferred_stk_cnt = 0u;
    if (in_count == 0u) return 0u;

    WfPpTok* const stk = eng->pp_work_in;
    const uint32_t stk_cap = eng->pp_work_cap;
    WfPpTok* const scratch = eng->pp_work_out;
    const uint32_t scr_cap = eng->pp_work_cap;

    // Reset transient hide-set pool per top-level expansion call.
    eng->pp_hs_used = 0u;

    WfPpExpFrame frames[16];
    uint32_t fp = 0u;

    // Frame 0 = top-level expansion: push in_toks in reverse order onto stk[0..in_count).
    const uint32_t init_n = in_count < stk_cap ? in_count : stk_cap;
    for (uint32_t i = 0u; i < init_n; i += 1u)
    {
        stk[i] = in_toks[init_n - 1u - i];
    }
    memset(&frames[0], 0, sizeof(frames[0]));
    frames[0].in_base = 0u;
    frames[0].in_sp = init_n;
    frames[0].out_base = 0u;
    frames[0].out_cnt = 0u;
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
            bool paused_for_prescan = false;

            while (fr->cur_body_i < bcount)
            {
                const uint32_t bi = fr->cur_body_i++;
                const uint32_t ti = bstart + bi;
                const uint8_t tk = eng->pp_tok_kind[ti];
                const uint8_t tfl = eng->pp_tok_flags[ti];
                const uint32_t td = eng->pp_tok_data[ti];

                if (tk == WF_TOK_PP_PARAM)
                {
                    const uint32_t pi = td;
                    const uint32_t as = pi < fr->arg_count ? fr->arg_start[pi] : 0u;
                    const uint32_t al = pi < fr->arg_count ? fr->arg_len[pi] : 0u;

                    if ((tfl & BUSTER_WF_PP_PARAM_STR) != 0u)
                    {
                        if (scr_used < scr_cap)
                        {
                            scratch[scr_used++] = wf_pp_stringify_cold(eng, scratch + as, al, fr->inv_src_off, tfl & BUSTER_WF_PP_SPACE);
                        }
                    }
                    else if ((tfl & BUSTER_WF_PP_PARAM_RAW) != 0u)
                    {
                        if (al == 0u)
                        {
                            // GNU `, ## __VA_ARGS__` comma elision:
                            if ((m->flags & BUSTER_WF_MAC_VARIADIC) != 0u &&
                                pi == (uint32_t)m->param_count - 1u &&
                                scr_used >= fr->subst_base + 2u &&
                                scratch[scr_used - 1u].kind == WF_TOK_PP_PASTE &&
                                scratch[scr_used - 2u].kind == WF_TOK_COMMA)
                            {
                                scr_used -= 2u;
                            }
                            else if (scr_used < scr_cap)
                            {
                                WfPpTok pm = { .kind = WF_TOK_PP_PLACEMARKER, .len = 0u, .flags = tfl & BUSTER_WF_PP_SPACE, .hs_len = 0u, .data = 0u, .src_off = fr->inv_src_off, .hs_off = 0u };
                                scratch[scr_used++] = pm;
                            }
                        }
                        else
                        {
                            for (uint32_t k = 0u; k < al && scr_used < scr_cap; k += 1u)
                            {
                                WfPpTok at = scratch[as + k];
                                if (k == 0u) at.flags = (uint8_t)((at.flags & ~BUSTER_WF_PP_SPACE) | (tfl & BUSTER_WF_PP_SPACE));
                                scratch[scr_used++] = at;
                            }
                        }
                    }
                    else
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
                                for (uint32_t k = 0u; k < al && scr_used < scr_cap; k += 1u)
                                {
                                    WfPpTok at = scratch[as + k];
                                    if (k == 0u) at.flags = (uint8_t)((at.flags & ~BUSTER_WF_PP_SPACE) | (tfl & BUSTER_WF_PP_SPACE));
                                    scratch[scr_used++] = at;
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
                                    memset(&frames[fp], 0, sizeof(frames[fp]));
                                    frames[fp].in_base = child_in_base;
                                    frames[fp].in_sp = child_in_base + al;
                                    frames[fp].out_base = scr_used;
                                    frames[fp].out_cnt = 0u;
                                    frames[fp].inv_flags = tfl & BUSTER_WF_PP_SPACE;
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
                if (scr_used < scr_cap)
                {
                    uint8_t out_k = tk;
                    if (tk == WF_TOK_IDENT || (tk >= WF_TOK_KW_FIRST && tk <= WF_TOK_KW_LAST))
                    {
                        if (td != 0u && td < BUSTER_WF_MAX_IDENTS &&
                            (((eng->is_macro_bits[td >> 6] >> (td & 63u)) & 1u) != 0u))
                        {
                            out_k = WF_TOK_MACRO_IDENT;
                        }
                    }
                    WfPpTok bt = {
                        .kind = out_k,
                        .len = eng->pp_tok_len[ti],
                        .flags = (uint8_t)(tfl & BUSTER_WF_PP_SPACE),
                        .hs_len = 0u,
                        .data = td,
                        .src_off = fr->inv_src_off,
                        .hs_off = 0u,
                    };
                    scratch[scr_used++] = bt;
                }
            }

            if (paused_for_prescan) continue;

            // Body substitution complete! Now perform ## pasting on scratch[fr->subst_base .. scr_used):
            uint32_t w = fr->subst_base;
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

            const uint32_t sub_cnt = w - fr->subst_base;
            if (sub_cnt > 0u)
            {
                scratch[fr->subst_base].flags = (uint8_t)((scratch[fr->subst_base].flags & ~BUSTER_WF_PP_SPACE) | (fr->inv_flags & BUSTER_WF_PP_SPACE));
                for (uint32_t k = 0u; k < sub_cnt; k += 1u)
                {
                    WfPpTok st = scratch[fr->subst_base + sub_cnt - 1u - k];
                    uint32_t noff = 0u;
                    uint8_t nlen = 0u;
                    wf_pp_hs_union_two(eng, st.hs_off, st.hs_len, fr->hs_off, fr->hs_len, &noff, &nlen);
                    st.hs_off = noff;
                    st.hs_len = nlen;
                    if (fr->in_sp < stk_cap) stk[fr->in_sp++] = st;
                }
            }

            // Reclaim arg & subst scratch space and resume expanding fr's input stack!
            scr_used = fr->arg_tok_base;
            fr->macro_id = 0u;
            continue;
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

            const WfMacro* const m = &eng->macros[mid];
            if (m->mac_kind == WF_MAC_EMPTY) continue;

            if (m->mac_kind == WF_MAC_DYNAMIC)
            {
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
                        wf_pp_hs_union_add(eng, tok.hs_off, tok.hs_len, id, &st.hs_off, &st.hs_len);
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
                uint32_t nhs_off = 0u;
                uint8_t nhs_len = 0u;
                wf_pp_hs_union_add(eng, tok.hs_off, tok.hs_len, id, &nhs_off, &nhs_len);
                const uint32_t bstart = m->tok_start;
                const uint32_t bcount = m->tok_count;
                if ((m->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u)
                {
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

                while (fr->in_sp > fr->in_base)
                {
                    const WfPpTok at = stk[--fr->in_sp];
                    if (at.kind == WF_TOK_LPAREN)
                    {
                        depth += 1u;
                        saw_any_arg_tok = true;
                        if (scr_used < scr_cap) scratch[scr_used++] = at;
                    }
                    else if (at.kind == WF_TOK_RPAREN)
                    {
                        depth -= 1u;
                        if (depth == 0u)
                        {
                            rparen_tok = at;
                            closed = true;
                            break;
                        }
                        saw_any_arg_tok = true;
                        if (scr_used < scr_cap) scratch[scr_used++] = at;
                    }
                    else if (at.kind == WF_TOK_COMMA && depth == 1u &&
                             (!is_var || arg_idx < fixed_params))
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
                        if (scr_used < scr_cap) scratch[scr_used++] = at;
                    }
                }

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

                if (arg_idx < 64u) fr->arg_len[arg_idx] = scr_used - fr->arg_start[arg_idx];
                uint32_t total_args = (saw_any_arg_tok || arg_idx > 0u) ? (arg_idx + 1u) : 0u;
                // Pad missing trailing variadic/empty args cleanly with empty ranges.
                while (total_args < nparams && total_args < 64u)
                {
                    fr->arg_start[total_args] = scr_used;
                    fr->arg_len[total_args] = 0u;
                    total_args += 1u;
                }

                uint32_t nhs_off = 0u;
                uint8_t nhs_len = 0u;
                wf_pp_hs_intersect_add(eng, tok.hs_off, tok.hs_len, rparen_tok.hs_off, rparen_tok.hs_len, id, &nhs_off, &nhs_len);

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

    return frames[0].out_cnt;
}

// ---------------------------------------------------------------------------
// 6. Full #define / #undef / #pragma / #line Handlers
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static void wf_pp_define_full_cold(WfEngine* eng, uint64_t name_start, uint32_t name_len, uint64_t after_name, uint64_t line_end)
{
    if (name_len == 0u) return;
    const uint8_t* const src = eng->src;
    const uint32_t id = wf_pp_intern_raw(eng, src + name_start, name_len);
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS) return;

    // Copy line-spliced tail [after_name, line_end) into a local stack buffer (or arena if >8KB).
    uint8_t stack_buf[8192];
    uint8_t* work = stack_buf;
    uint32_t work_cap = (uint32_t)sizeof(stack_buf);
    const uint64_t raw_len = line_end > after_name ? (line_end - after_name) : 0u;
    if (raw_len + 16u > work_cap)
    {
        const uint32_t aoff = wf_src_arena_alloc_cold(eng, (uint32_t)raw_len + 16u);
        if (eng->failed) return;
        work = eng->src_arena + aoff;
        work_cap = (uint32_t)raw_len + 16u;
    }
    const uint32_t wlen = wf_pp_copy_spliced_cold(src, after_name, line_end, work, work_cap);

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
    WfPpTok body_toks[1024];
    const uint32_t ntok = wf_pp_lex_buffer_cold(eng, work + body_p, wlen - body_p, (uint32_t)(after_name + body_p), false, body_toks, 1024u);

    WfMacro m;
    memset(&m, 0, sizeof(m));
    m.ident_id = id;
    if (is_variadic) m.flags |= BUSTER_WF_MAC_VARIADIC;
    if (gnu_va) m.flags |= BUSTER_WF_MAC_GNU_VA;

    if (!is_func && ntok == 0u)
    {
        m.mac_kind = WF_MAC_EMPTY;
        wf_pp_install_macro_struct(eng, id, &m);
        return;
    }

    // Check fast single-token non-ident literal / punctuator macro (O(1) in-place tile replace!).
    if (!is_func && ntok == 1u &&
        body_toks[0].kind != WF_TOK_IDENT && body_toks[0].kind != WF_TOK_MACRO_IDENT &&
        body_toks[0].kind != WF_TOK_PP_PASTE && body_toks[0].kind != WF_TOK_PP_STR &&
        !(body_toks[0].kind >= WF_TOK_KW_FIRST && body_toks[0].kind <= WF_TOK_KW_LAST))
    {
        m.mac_kind = WF_MAC_SINGLE;
        m.single_kind = body_toks[0].kind;
        m.single_data = body_toks[0].data;
        m.single_len = body_toks[0].len;
        if (m.single_kind == WF_TOK_INT)
        {
            m.flags |= BUSTER_WF_MAC_HAS_INT;
            m.const_int_val = (int64_t)(int32_t)m.single_data;
        }
        else if (m.single_kind == WF_TOK_INT64 && m.single_data < eng->i64_count)
        {
            m.flags |= BUSTER_WF_MAC_HAS_INT;
            m.const_int_val = (int64_t)eng->i64_pool[m.single_data];
        }
        wf_pp_install_macro_struct(eng, id, &m);
        return;
    }

    // Store params and body tokens into slab pool:
    if (is_func && param_count > 0u && eng->pp_param_used + param_count <= eng->pp_param_cap)
    {
        m.param_start = eng->pp_param_used;
        m.param_count = (uint16_t)param_count;
        memcpy(eng->pp_param_ids + m.param_start, param_ids, (size_t)param_count * sizeof(uint32_t));
        eng->pp_param_used += param_count;
    }

    const uint32_t tstart = eng->pp_tok_used;
    uint32_t tw = tstart;
    for (uint32_t i = 0u; i < ntok && tw < eng->pp_tok_cap; i += 1u)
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
                for (uint32_t pi = 0u; pi < param_count; pi += 1u)
                {
                    if (param_ids[pi] == nd) { pmatch = (int32_t)pi; break; }
                }
                if (pmatch >= 0)
                {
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
            for (uint32_t pi = 0u; pi < param_count; pi += 1u)
            {
                if (param_ids[pi] == d) { pmatch = (int32_t)pi; break; }
            }
            if (pmatch >= 0)
            {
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
        eng->pp_tok_kind[tw] = k;
        eng->pp_tok_len[tw] = l;
        eng->pp_tok_flags[tw] = fl;
        eng->pp_tok_data[tw] = d;
        tw += 1u;
    }

    eng->pp_tok_used = tw;
    m.mac_kind = is_func ? WF_MAC_FUNC : WF_MAC_OBJECT;
    m.tok_start = tstart;
    m.tok_count = tw - tstart;

    // Cache simple constant int for `(123)` or `-1` or `(-1)` so `#if MACRO` fast-path hits!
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

    wf_pp_install_macro_struct(eng, id, &m);
}

// ---------------------------------------------------------------------------
// 7. System Include Paths, Header Resolution, MI Guard Detection, #include
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static void wf_pp_init_sys_dirs_cold(WfEngine* eng)
{
    if (eng->pp_sys_dirs_inited) return;
    eng->pp_sys_dirs_inited = true;
    eng->inc_sys_start = eng->inc_dir_count;

    uint32_t sbuf_i = 0u;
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
    static const char* const std_dirs[] = {
        "/usr/local/include",
        "/usr/include/x86_64-linux-gnu",
        "/usr/include",
    };
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(std_dirs) / sizeof(std_dirs[0])); i += 1u)
    {
        if (access(std_dirs[i], R_OK | X_OK) == 0 && eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
        {
            eng->inc_dirs[eng->inc_dir_count++] = std_dirs[i];
        }
    }
}

BUSTER_WF_COLD
static bool wf_pp_resolve_include_cold(WfEngine* eng, const char* name, bool is_angled, bool is_next,
                                       char* out_path, uint32_t out_cap, uint32_t* out_dir_idx)
{
    wf_pp_init_sys_dirs_cold(eng);
    if (name[0] == '/')
    {
        if (access(name, R_OK) == 0)
        {
            snprintf(out_path, out_cap, "%s", name);
            if (out_dir_idx != NULL) *out_dir_idx = 0u;
            return true;
        }
        return false;
    }

    const WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
    if (!is_angled && !is_next && cur->file_path_len > 0u)
    {
        // Search relative to current file's directory first!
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
            return true;
        }
    }

    const uint32_t start_d = is_next ? (cur->dir_idx == UINT32_MAX ? 0u : cur->dir_idx + 1u) : 0u;
    for (uint32_t d = start_d; d < eng->inc_dir_count; d += 1u)
    {
        snprintf(out_path, out_cap, "%s/%s", eng->inc_dirs[d], name);
        if (access(out_path, R_OK) == 0)
        {
            if (out_dir_idx != NULL) *out_dir_idx = d;
            return true;
        }
    }
    return false;
}

// Detect classic MI include guard (`#ifndef GUARD` + `#define GUARD` ... matching `#endif` at EOF).
BUSTER_WF_COLD
static uint32_t wf_pp_detect_guard_cold(WfEngine* eng, uint32_t start, uint32_t end)
{
    const uint8_t* const src = eng->src;
    uint32_t p = start;
    // Skip leading whitespace and comments:
    while (p < end)
    {
        if (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n') { p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '/') { p += 2u; while (p < end && src[p] != '\n') p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '*')
        {
            p += 2u;
            while (p + 1u < end && !(src[p] == '*' && src[p + 1u] == '/')) p += 1u;
            p = (p + 1u < end) ? (p + 2u) : end;
            continue;
        }
        break;
    }
    if (p >= end || src[p] != '#') return 0u;
    p += 1u;
    while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
    if (p + 6u > end || memcmp(src + p, "ifndef", 6u) != 0 || (p + 6u < end && wf_pp_is_ident_cont(src[p + 6u]))) return 0u;
    p += 6u;
    while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
    const uint32_t gs = p;
    while (p < end && wf_pp_is_ident_cont(src[p])) p += 1u;
    const uint32_t glen = p - gs;
    if (glen == 0u) return 0u;
    while (p < end && src[p] != '\n') p += 1u;
    if (p < end) p += 1u;

    // Verify next non-ws/comment directive is `#define GUARD`:
    while (p < end)
    {
        if (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n') { p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '/') { p += 2u; while (p < end && src[p] != '\n') p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '*')
        {
            p += 2u;
            while (p + 1u < end && !(src[p] == '*' && src[p + 1u] == '/')) p += 1u;
            p = (p + 1u < end) ? (p + 2u) : end;
            continue;
        }
        break;
    }
    if (p >= end || src[p] != '#') return 0u;
    p += 1u;
    while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
    if (p + 6u > end || memcmp(src + p, "define", 6u) != 0 || (p + 6u < end && wf_pp_is_ident_cont(src[p + 6u]))) return 0u;
    p += 6u;
    while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
    if (p + glen > end || memcmp(src + p, src + gs, glen) != 0 || (p + glen < end && wf_pp_is_ident_cont(src[p + glen]))) return 0u;

    // Verify the opening `#ifndef` stays at depth >= 1 all the way to the final `#endif` (no trailing tokens after it!).
    uint32_t depth = 1u;
    while (p < end && src[p] != '\n') p += 1u;
    if (p < end) p += 1u;
    bool in_bc = false;
    while (p < end && depth > 0u)
    {
        const uint8_t c = src[p];
        if (in_bc)
        {
            if (c == '*' && p + 1u < end && src[p + 1u] == '/') { in_bc = false; p += 2u; continue; }
            p += 1u;
            continue;
        }
        if (c == '/' && p + 1u < end && src[p + 1u] == '*') { in_bc = true; p += 2u; continue; }
        if (c == '/' && p + 1u < end && src[p + 1u] == '/') { p += 2u; while (p < end && src[p] != '\n') p += 1u; continue; }
        if (c == '"' || c == '\'')
        {
            const uint8_t q = c;
            p += 1u;
            while (p < end)
            {
                if (src[p] == '\\' && p + 1u < end) { p += 2u; continue; }
                if (src[p] == q) { p += 1u; break; }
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
                p = q;
                while (p < end && src[p] != '\n') p += 1u;
                if (p < end) p += 1u;
                if (depth == 0u) break;
                continue;
            }
            else if (depth == 1u && ((dl == 4u && memcmp(src + ds, "else", 4u) == 0) ||
                                     (dl == 4u && memcmp(src + ds, "elif", 4u) == 0)))
            {
                // Top-level #else/#elif means NOT a pure single-guard wrapper!
                return 0u;
            }
            p = q;
            continue;
        }
        p += 1u;
    }
    if (depth != 0u) return 0u;
    // Check that only whitespace/comments remain after the closing #endif!
    while (p < end)
    {
        if (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n') { p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '/') { p += 2u; while (p < end && src[p] != '\n') p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '*')
        {
            p += 2u;
            while (p + 1u < end && !(src[p] == '*' && src[p + 1u] == '/')) p += 1u;
            p = (p + 1u < end) ? (p + 2u) : end;
            continue;
        }
        return 0u;
    }
    return wf_pp_intern_raw(eng, src + gs, glen);
}

BUSTER_WF_COLD
static uint64_t wf_pp_push_file_by_path_cold(WfEngine* eng, const char* full_path, uint32_t dir_idx, uint64_t resume_pos)
{
    if (eng->inc_depth + 1u >= BUSTER_WF_MAX_INC_DEPTH) return resume_pos;
    struct stat st;
    if (stat(full_path, &st) != 0 || st.st_size < 0) return resume_pos;

    // Look up in (dev, ino) header cache:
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
        const WfHdrCacheEntry* const ce = &eng->hdr_cache[hit];
        if (ce->pragma_once || (ce->guard_id != 0u && wf_pp_id_is_defined(eng, ce->guard_id)))
        {
            return resume_pos;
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
        nf->if_depth_base = eng->pp_if_depth;
        nf->hdr_idx = hit;
        eng->cur_src_start = ce->src_start;
        eng->cur_src_end = ce->src_end;
        return (uint64_t)ce->src_start;
    }

    const int fd = open(full_path, O_RDONLY);
    if (fd < 0) return resume_pos;
    const uint32_t fsz = (uint32_t)st.st_size;
    const uint32_t start = wf_src_arena_alloc_cold(eng, fsz + BUSTER_WF_SRC_PAD);
    if (eng->failed) { (void)close(fd); return resume_pos; }
    uint32_t got = 0u;
    while (got < fsz)
    {
        const ssize_t r = read(fd, eng->src_arena + start + got, (size_t)(fsz - got));
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    (void)close(fd);
    memset(eng->src_arena + start + got, 0, BUSTER_WF_SRC_PAD);

    const uint32_t plen = (uint32_t)strlen(full_path);
    const uint32_t poff = wf_src_arena_copy_str_cold(eng, (const uint8_t*)full_path, plen);
    const uint32_t guard_id = wf_pp_detect_guard_cold(eng, start, start + got);

    int32_t cidx = -1;
    if (eng->hdr_cache_count < BUSTER_WF_MAX_HDR_CACHE)
    {
        cidx = (int32_t)eng->hdr_cache_count++;
        eng->hdr_cache[cidx] = (WfHdrCacheEntry){
            .dev = (uint64_t)st.st_dev,
            .ino = (uint64_t)st.st_ino,
            .src_start = start,
            .src_end = start + got,
            .path_off = poff,
            .path_len = plen,
            .dir_idx = dir_idx,
            .guard_id = guard_id,
            .pragma_once = false,
        };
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
    nf->if_depth_base = eng->pp_if_depth;
    nf->hdr_idx = cidx;
    eng->cur_src_start = start;
    eng->cur_src_end = start + got;
    return (uint64_t)start;
}

BUSTER_WF_COLD
static uint64_t wf_pp_handle_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next)
{
    const uint8_t* const src = eng->src;
    uint64_t p = wf_pp_skip_ws(src, q, next);
    if (p >= next) return next;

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
        uint8_t sbuf[1024];
        const uint32_t sl = wf_pp_copy_spliced_cold(src, p, next, sbuf, (uint32_t)sizeof(sbuf));
        WfPpTok raw[128];
        WfPpTok exp[128];
        const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)p, false, raw, 128u);
        const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 128u, false, NULL);
        if (ne == 0u) return next;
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
            return next;
        }
    }

    if (name[0] == '\0') return next;
    char resolved[1024];
    uint32_t dir_idx = 0u;
    if (!wf_pp_resolve_include_cold(eng, name, is_angled, is_next, resolved, (uint32_t)sizeof(resolved), &dir_idx))
    {
        return next;
    }
    return wf_pp_push_file_by_path_cold(eng, resolved, dir_idx, next);
}

BUSTER_WF_COLD
static bool wf_pp_pop_include_cold(WfEngine* eng)
{
    if (eng->inc_depth == 0u) return false;
    eng->inc_depth -= 1u;
    const WfIncFrame* const fr = &eng->inc_stack[eng->inc_depth];
    eng->cur_src_start = fr->src_start;
    eng->cur_src_end = fr->src_end;
    eng->lex_pos = (uint64_t)fr->saved_pos;
    return true;
}

BUSTER_WF_COLD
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
        return;
    }
    if ((kw_len == 10u && memcmp(src + kw_s, "push_macro", 10u) == 0) ||
        (kw_len == 9u && memcmp(src + kw_s, "pop_macro", 9u) == 0))
    {
        const bool is_push = (kw_len == 10u);
        while (p < next && src[p] != '"') p += 1u;
        if (p >= next) return;
        p += 1u;
        const uint64_t ns = p;
        while (p < next && src[p] != '"' && src[p] != '\n') p += 1u;
        const uint32_t nlen = (uint32_t)(p - ns);
        if (nlen == 0u) return;
        const uint32_t id = wf_pp_intern_raw(eng, src + ns, nlen);
        if (id == 0u || id >= BUSTER_WF_MAX_IDENTS) return;

        if (is_push)
        {
            if (eng->pp_macro_sp < BUSTER_WF_MAX_PUSH_MACROS)
            {
                WfMacroSaved sv;
                memset(&sv, 0, sizeof(sv));
                sv.ident_id = id;
                sv.was_defined = wf_pp_id_is_defined(eng, id);
                const uint32_t mid = eng->macro_of_ident[id];
                if (sv.was_defined && mid != 0u) sv.saved = eng->macros[mid];
                eng->pp_macro_stack[eng->pp_macro_sp++] = sv;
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
                    if (sv.was_defined) wf_pp_install_macro_struct(eng, id, &sv.saved);
                    else wf_pp_undef_id(eng, id);
                    break;
                }
            }
        }
    }
}

BUSTER_WF_COLD
static void wf_pp_handle_line_cold(WfEngine* eng, uint64_t q, uint64_t next)
{
    uint8_t sbuf[1024];
    const uint32_t sl = wf_pp_copy_spliced_cold(eng->src, q, next, sbuf, (uint32_t)sizeof(sbuf));
    WfPpTok raw[64];
    WfPpTok exp[64];
    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)q, false, raw, 64u);
    const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 64u, false, NULL);
    if (ne == 0u) return;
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

// ---------------------------------------------------------------------------
// 8. Full C17 #if / #elif 64-bit Signed/Unsigned Constant Expression Evaluator
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static int64_t wf_pp_eval_has_query_cold(WfEngine* eng, uint32_t qid, const WfPpTok* toks, uint32_t start, uint32_t end)
{
    if (start >= end) return 0;
    if (qid == eng->has_include_id || qid == eng->has_include_next_id)
    {
        const bool is_next = (qid == eng->has_include_next_id);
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
        else return 0;
        char resolved[1024];
        return wf_pp_resolve_include_cold(eng, name, is_angled, is_next, resolved, (uint32_t)sizeof(resolved), NULL) ? 1 : 0;
    }

    uint8_t sbuf[128];
    const uint32_t sl = wf_pp_spell_tok_cold(eng, &toks[start], sbuf, (uint32_t)sizeof(sbuf) - 1u);
    sbuf[sl] = '\0';
    const char* s = (const char*)sbuf;

    if (qid == eng->has_builtin_id)
    {
        return (strcmp(s, "__builtin_expect") == 0 || strcmp(s, "__builtin_offsetof") == 0 ||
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
    if (qid == eng->has_attribute_id)
    {
        return (strcmp(s, "aligned") == 0 || strcmp(s, "__aligned__") == 0 ||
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
    if (qid == eng->has_feature_id || qid == eng->has_extension_id)
    {
        return (strcmp(s, "c_static_assert") == 0 || strcmp(s, "c_generic_selections") == 0 ||
                strcmp(s, "c_alignas") == 0 || strcmp(s, "c_alignof") == 0)
                   ? 1
                   : 0;
    }
    return 0;
}

BUSTER_WF_COLD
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

BUSTER_WF_COLD
static void wf_pp_eval_apply_cold(WfPpVal* vs, uint32_t* vsp_io, uint8_t op)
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
        return;
    }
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
        return;
    }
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

BUSTER_WF_COLD
static int64_t wf_pp_eval_if_cold(WfEngine* eng, uint64_t p, uint64_t end)
{
    uint8_t sbuf[4096];
    const uint32_t sl = wf_pp_copy_spliced_cold(eng->src, p, end, sbuf, (uint32_t)sizeof(sbuf));
    WfPpTok raw[512];
    WfPpTok pre[512];
    WfPpTok exp[512];
    WfPpTok fin[512];

    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)p, false, raw, 512u);
    const uint32_t np = wf_pp_rewrite_if_queries_cold(eng, raw, nr, pre, 512u);
    const uint32_t ne = wf_pp_expand_stream_cold(eng, pre, np, exp, 512u, false, NULL);
    const uint32_t nf = wf_pp_rewrite_if_queries_cold(eng, exp, ne, fin, 512u);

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
// 9. Tile-Level AVX-512 Macro Detection & Fast-Path / Prosser Expansion
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static uint32_t wf_pp_expand_tile_slow_cold(WfEngine* eng, uint32_t start_count, uint32_t first_mac, bool is_eof)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    uint8_t* const kinds = tile->kind;
    uint8_t* const lens = tile->tok_len;
    uint32_t* const datas = tile->data;

    // Fast 64-wide AVX-512 in-place pass: check if EVERY macro in [first_mac, count) is WF_MAC_SINGLE!
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    bool all_single = true;
    {
        uint32_t i = first_mac;
        while (i + 64u <= count && all_single)
        {
            uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
            while (m != 0u)
            {
                const uint32_t pos = i + (uint32_t)__builtin_ctzll(m);
                m &= m - 1u;
                const uint32_t mid = eng->macro_of_ident[datas[pos]];
                if (mid == 0u || eng->macros[mid].mac_kind != WF_MAC_SINGLE)
                {
                    all_single = false;
                    break;
                }
            }
            i += 64u;
        }
        while (i < count && all_single)
        {
            if (kinds[i] == WF_TOK_MACRO_IDENT)
            {
                const uint32_t mid = eng->macro_of_ident[datas[i]];
                if (mid == 0u || eng->macros[mid].mac_kind != WF_MAC_SINGLE)
                {
                    all_single = false;
                    break;
                }
            }
            i += 1u;
        }
    }
    if (all_single)
    {
        uint32_t i = first_mac;
        while (i + 64u <= count)
        {
            uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
            while (m != 0u)
            {
                const uint32_t pos = i + (uint32_t)__builtin_ctzll(m);
                m &= m - 1u;
                const WfMacro* const mac = &eng->macros[eng->macro_of_ident[datas[pos]]];
                kinds[pos] = mac->single_kind;
                lens[pos] = mac->single_len;
                datas[pos] = mac->single_data;
                if (mac->single_kind == WF_TOK_FLOAT) tile->saw_float = true;
            }
            i += 64u;
        }
        while (i < count)
        {
            if (kinds[i] == WF_TOK_MACRO_IDENT)
            {
                const WfMacro* const mac = &eng->macros[eng->macro_of_ident[datas[i]]];
                kinds[i] = mac->single_kind;
                lens[i] = mac->single_len;
                datas[i] = mac->single_data;
                if (mac->single_kind == WF_TOK_FLOAT) tile->saw_float = true;
            }
            i += 1u;
        }
        return count;
    }

    // General Prosser expansion on [first_mac, count):
    const uint32_t seg_n = count - first_mac;
    const uint32_t max_seg = eng->pp_work_cap / 2u;
    WfPpTok* const seg_in = eng->pp_work_out + max_seg;
    const uint32_t n_in = seg_n < max_seg ? seg_n : max_seg;

    uint32_t dl_cursor = 0u;
    for (uint32_t i = 0u; i < n_in; i += 1u)
    {
        const uint32_t ti = first_mac + i;
        uint32_t soff = eng->cur_src_start;
        while (dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[dl_cursor] < ti) dl_cursor += 1u;
        if (dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[dl_cursor] == ti)
        {
            soff = tile->dyn_line_off[dl_cursor];
        }
        else if (kinds[ti] == WF_TOK_STR)
        {
            soff = datas[ti];
        }
        uint8_t fl = 0u;
        if (i > 0u)
        {
            const uint8_t ck = kinds[ti];
            const uint8_t pk = kinds[ti - 1u];
            const bool cur_off = (ck == WF_TOK_STR || (ck >= WF_TOK_LPAREN && ck <= WF_TOK_INC)) &&
                                 datas[ti] > eng->cur_src_start && datas[ti] < eng->cur_src_end;
            const bool prev_off = (pk == WF_TOK_STR || (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)) &&
                                  !(pk == WF_TOK_STR && lens[ti - 1u] == 255u) &&
                                  datas[ti - 1u] >= eng->cur_src_start &&
                                  datas[ti - 1u] + (uint32_t)lens[ti - 1u] < eng->cur_src_end;
            if (cur_off && prev_off)
            {
                if (datas[ti - 1u] + (uint32_t)lens[ti - 1u] != datas[ti]) fl = BUSTER_WF_PP_SPACE;
            }
            else if (cur_off)
            {
                const uint8_t b = eng->src[datas[ti] - 1u];
                if (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') fl = BUSTER_WF_PP_SPACE;
            }
            else if (prev_off)
            {
                const uint8_t b = eng->src[datas[ti - 1u] + (uint32_t)lens[ti - 1u]];
                if (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') fl = BUSTER_WF_PP_SPACE;
            }
            else
            {
                fl = BUSTER_WF_PP_SPACE;
            }
        }
        seg_in[i] = (WfPpTok){
            .kind = kinds[ti],
            .len = lens[ti],
            .flags = fl,
            .hs_len = 0u,
            .data = datas[ti],
            .src_off = soff,
            .hs_off = 0u,
        };
    }

    // Narrow pp_work_cap to first half so stk=pp_work_in[0..max_seg), scratch=pp_work_out[0..max_seg),
    // seg_in=pp_work_out[max_seg..2*max_seg), and exp_out=pp_work_in[max_seg..2*max_seg) are 100% disjoint!
    const uint32_t saved_cap = eng->pp_work_cap;
    eng->pp_work_cap = max_seg;
    WfPpTok* const exp_out = eng->pp_work_in + max_seg;
    uint32_t defer_stk_cnt = 0u;
    const uint32_t n_out = wf_pp_expand_stream_cold(eng, seg_in, n_in, exp_out, max_seg, !is_eof, &defer_stk_cnt);
    eng->pp_work_cap = saved_cap;

    // Write expanded tokens back into tile starting at first_mac; spill any excess into eng->pp_spill (ZERO silent drops!).
    uint32_t w = first_mac;
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    bool spilled = false;
    for (uint32_t i = 0u; i < n_out; i += 1u)
    {
        const uint8_t k = exp_out[i].kind;
        if (k == WF_TOK_OTHER || k == WF_TOK_PP_EMPTY || k == WF_TOK_PP_PLACEMARKER) continue;
        if (w < max_tile)
        {
            kinds[w] = k;
            lens[w] = exp_out[i].len;
            datas[w] = exp_out[i].data;
            if (k == WF_TOK_FLOAT) tile->saw_float = true;
            w += 1u;
        }
        else
        {
            spilled = true;
            if (eng->pp_spill_tail < eng->pp_spill_cap)
            {
                eng->pp_spill[eng->pp_spill_tail++] = exp_out[i];
            }
            else
            {
                eng->failed = true;
                eng->fail_reason = "pp spill buffer exhausted";
                break;
            }
        }
    }

    if (defer_stk_cnt > 0u)
    {
        if (!spilled && w + defer_stk_cnt <= max_tile)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = w;
            for (uint32_t i = 0u; i < defer_stk_cnt; i += 1u)
            {
                const WfPpTok dt = eng->pp_work_in[defer_stk_cnt - 1u - i];
                kinds[w] = dt.kind;
                lens[w] = dt.len;
                datas[w] = dt.data;
                w += 1u;
            }
        }
        else
        {
            // Spill deferred tail right after spilled expanded tokens!
            eng->pp_deferred_macro = false;
            eng->pp_deferred_pos = w;
            eng->pp_spill_defer_off = eng->pp_spill_tail;
            for (uint32_t i = 0u; i < defer_stk_cnt; i += 1u)
            {
                if (eng->pp_spill_tail < eng->pp_spill_cap)
                {
                    eng->pp_spill[eng->pp_spill_tail++] = eng->pp_work_in[defer_stk_cnt - 1u - i];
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
    (void)start_count;
    return w;
}

// 64-wide AVX-512 zero-cost tile macro scan (~0.09 us when tile contains 0 active macros!).
BUSTER_WF_HOT_FE
static uint32_t wf_pp_expand_tile(WfEngine* eng, uint32_t start_count, bool is_eof)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = count;
    if (!eng->has_macros || start_count >= count) return count;

    const uint8_t* const kinds = tile->kind;
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    uint32_t i = start_count;
    while (i + 64u <= count)
    {
        const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
        if (__builtin_expect(m != 0u, 0))
        {
            return wf_pp_expand_tile_slow_cold(eng, start_count, i + (uint32_t)__builtin_ctzll(m), is_eof);
        }
        i += 64u;
    }
    while (i < count)
    {
        if (__builtin_expect(kinds[i] == WF_TOK_MACRO_IDENT, 0))
        {
            return wf_pp_expand_tile_slow_cold(eng, start_count, i, is_eof);
        }
        i += 1u;
    }
    return count;
}

// ---------------------------------------------------------------------------
// 10. Built-in Linux x86-64 C17 Predefines & CLI -D/-U Seeding
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static void wf_pp_define_cstr_line_cold(WfEngine* eng, const char* line)
{
    const uint32_t len = (uint32_t)strlen(line);
    if (len == 0u) return;
    const uint32_t off = wf_src_arena_copy_str_cold(eng, (const uint8_t*)line, len);
    if (eng->failed) return;
    const uint8_t* const s = eng->src_arena + off;
    uint32_t p = 0u;
    while (p < len && (s[p] == ' ' || s[p] == '\t')) p += 1u;
    const uint32_t ns = p;
    while (p < len && wf_pp_is_ident_cont(s[p])) p += 1u;
    if (p > ns)
    {
        wf_pp_define_full_cold(eng, (uint64_t)(off + ns), p - ns, (uint64_t)(off + p), (uint64_t)(off + len));
    }
}

BUSTER_WF_COLD
static void wf_pp_seed_predefines_cold(WfEngine* eng)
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
        wf_pp_install_macro_struct(eng, id, &m);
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
        "__unix__ 1",
        "__unix 1",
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
    if (eng->pp_strict_ansi)
    {
        wf_pp_define_cstr_line_cold(eng, "__STRICT_ANSI__ 1");
    }
    else
    {
        wf_pp_define_cstr_line_cold(eng, "linux 1");
        wf_pp_define_cstr_line_cold(eng, "unix 1");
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

#endif
