// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// What the readers of declarations ask compiler/lower_entity.c about a name that means something already (#6202, T4).
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_AGAIN_KIND " is declared again as another kind of symbol"
#define BUSTER_WF_AGAIN_TYPE " is declared again with another type"
#define BUSTER_WF_AGAIN_TWICE " is defined twice"
#define BUSTER_WF_AGAIN_STATIC " is static here and was declared without static before"
#define BUSTER_WF_AGAIN_NOT_STATIC " was declared static before and is not here"
#define BUSTER_WF_AGAIN_THREAD " is thread-local in one declaration and not in another"
#define BUSTER_WF_AGAIN_TAG " is the tag of another kind of type"
#define BUSTER_WF_AGAIN_SCOPE " is declared twice in one scope"
#define BUSTER_WF_AGAIN_VARIES " is declared again as a type of variable size"
#define BUSTER_WF_AGAIN_PARAM " is the name of two parameters"
#define BUSTER_WF_NO_PARAM " is declared between a function's identifier list and its body, but is not in the list"
#define BUSTER_WF_BLOCK_VARIES " has linkage and a type of variable size"

// With the token of an enumerator in wf_declare_local: its scope is the one around the enum's braces.
#define BUSTER_WF_UNDO_AT_ENUMERATOR UINT32_C(0x40000000)

BUSTER_WF_PRESERVE_COLD static bool wf_empty_list_counts_cold(WfEngine* eng, uint32_t id, WfType result);
BUSTER_WF_PRESERVE_COLD static void wf_refuse_again_cold(WfEngine* eng, uint32_t id, const char* why);
BUSTER_WF_PRESERVE_COLD static bool wf_leave_list_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark, const uint32_t* params, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_keep_list_names_cold(WfEngine* eng, uint32_t fn);
BUSTER_WF_PRESERVE_COLD static void wf_enter_list_names_cold(WfEngine* eng, uint32_t fn, uint32_t brace);
BUSTER_WF_PRESERVE_COLD static void wf_note_tag_body(WfEngine* eng, uint32_t id, uint32_t p);
BUSTER_WF_PRESERVE_COLD static void wf_note_counted_cold(WfEngine* eng, uint32_t id);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_type_of_text_cold(WfEngine* eng, uint32_t p);
BUSTER_WF_PRESERVE_COLD static void wf_note_type_cold(WfEngine* eng, uint32_t p, uint32_t type);
BUSTER_WF_PRESERVE_COLD static WfType wf_declare_block_object_cold(WfEngine* eng, uint32_t id, WfType now, bool is_tls);
BUSTER_WF_PRESERVE_COLD static void wf_declare_block_fn_cold(WfEngine* eng, uint32_t id, WfBind own, WfTypeCode code, uint32_t at);
BUSTER_WF_PRESERVE_COLD static void wf_check_linked_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_COLD static void wf_forget_linked_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_COLD static void wf_linked_end_cold(WfEngine* eng, const WfLinkedReading* reading, bool whole);

// A reading of the body of the function fn begins, which isn't the only one.
static inline WfLinkedReading wf_linked_begin(WfEngine* eng, uint32_t fn)
{
    const WfLinkedReading reading = { .fn = fn, .mark = eng->linked_changes, .noted = eng->linked_noted, .outer_quiet = eng->linked_quiet };
    eng->linked_readings += 1u;
    eng->linked_quiet = BUSTER_UNLIKELY(eng->linked != NULL) && (eng->linked_quiet || eng->linked->is_noted[fn] != 0u);
    return reading;
}

// It ends, and is WHOLE unless it broke off, which takes back what it noted, with what whole readings inside of it did.
static inline void wf_linked_end(WfEngine* eng, const WfLinkedReading* reading, bool whole)
{
    eng->linked_readings -= 1u;
    eng->linked_quiet = reading->outer_quiet;
    if (BUSTER_UNLIKELY(eng->linked_changes != reading->mark))
    {
        wf_linked_end_cold(eng, reading, whole);
    }
}
BUSTER_WF_PRESERVE_COLD static bool wf_tag_is_later(const WfEngine* eng, uint32_t id, uint32_t val);
BUSTER_WF_PRESERVE_COLD static bool wf_brace_is_no_scope_cold(const WfTile* tile, uint32_t u);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_block_depth_cold(const WfTile* tile, uint32_t at, uint32_t* outside);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_tag_late_sid_cold(WfEngine* eng, uint32_t id, uint32_t sid);

// The number of the struct or union that the tag id means in the text that is read now, or 0 for wf_parse_struct_spec_cold to find out: nothing
// has declared it, it is another kind of tag, or the file may declare it behind the function or the list that is read late now.
static inline __attribute__((always_inline)) uint32_t wf_tag_seen_sid(WfEngine* eng, uint32_t id, bool is_union)
{
    const uint32_t sid = wf_tag_record_sid(eng->tag_struct_id[id], is_union);
    return BUSTER_UNLIKELY((eng->tags_known | eng->late_proto) != 0u) ? wf_tag_late_sid_cold(eng, id, sid) : sid;
}

BUSTER_WF_PRESERVE_RARE static bool wf_tag_is_here_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t scope);
BUSTER_WF_PRESERVE_RARE static uint32_t wf_enter_statement_cold(WfEngine* eng, uint32_t p, uint32_t scope);
BUSTER_WF_PRESERVE_RARE static void wf_end_statements_cold(WfEngine* eng, uint32_t p);
BUSTER_WF_PRESERVE_RARE static void wf_hold_statements_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_RARE static void wf_end_for_names_cold(WfEngine* eng, uint32_t tag_mark, uint32_t p);

// A `for` begins. Its step is lowered behind its body, whose last token can also be that of the statements around it, so those wait until the
// `for` has ended (wf_end_for_names_cold). TAGS is tag_undo_count: a statement that waits has a tag.
static inline void wf_hold_statements(WfEngine* eng, uint32_t tags)
{
    if (BUSTER_UNLIKELY(tags != 0u))
    {
        wf_hold_statements_cold(eng);
    }
}
BUSTER_WF_PRESERVE_COLD static void wf_check_block_fn_cold(WfEngine* eng, uint32_t id, uint32_t result);
BUSTER_WF_PRESERVE_COLD static void wf_hide_list_tags_cold(WfEngine* eng, uint32_t fn);
BUSTER_WF_PRESERVE_COLD static void wf_forget_names_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark);
BUSTER_WF_PRESERVE_COLD static void wf_meet_tag_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines);

#if BUSTER_WF_OPT && defined(BUSTER_WF_IR_SINK) && BUSTER_WF_IR_SINK
static void wf_b1_declare_enumerator_cold(WfEngine* eng, uint32_t id);
static void wf_b1_init_zero_cold(WfEngine* eng, int32_t off, uint32_t size);
static void wf_b1_init_take_back_cold(WfEngine* eng, int32_t off, uint32_t ty);
static void wf_b1_init_copy_cold(WfEngine* eng, int32_t off, uint32_t size, const WfInitRep* rep);
#else
// Only buster-opt has walks for its IR (WF_INIT_IR).
static inline void wf_b1_init_zero_cold(WfEngine* eng, int32_t off, uint32_t size)
{
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(off);
    BUSTER_UNUSED(size);
}

static inline void wf_b1_init_take_back_cold(WfEngine* eng, int32_t off, uint32_t ty)
{
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(off);
    BUSTER_UNUSED(ty);
}

static inline void wf_b1_init_copy_cold(WfEngine* eng, int32_t off, uint32_t size, const WfInitRep* rep)
{
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(off);
    BUSTER_UNUSED(size);
    BUSTER_UNUSED(rep);
}
#endif

// Whether the tag id was last declared in the scope of token p, whose wf_tag_scope_at is SCOPE.
static inline bool wf_tag_is_here(WfEngine* eng, uint32_t id, uint32_t p, uint32_t scope)
{
    return eng->tag_undo_count != 0u && wf_tag_is_here_cold(eng, id, p, scope);
}

// Whether the token is a keyword in front of a tag.
static inline bool wf_tok_is_tag_kw(uint8_t kind)
{
    return kind == WF_TOK_KW_STRUCT || kind == WF_TOK_KW_UNION || kind == WF_TOK_KW_ENUM;
}

// Whether the token begins a selection or iteration statement, or its second part.
static inline bool wf_tok_controls(uint8_t kind)
{
    return kind == WF_TOK_KW_IF || kind == WF_TOK_KW_ELSE || kind == WF_TOK_KW_WHILE || kind == WF_TOK_KW_FOR || kind == WF_TOK_KW_DO || kind == WF_TOK_KW_SWITCH;
}

// Whether a declaration has bound the name id to a file-scope object.
static inline bool wf_is_known_object(const WfEngine* eng, uint32_t id)
{
    const uint32_t kind = wf_bind_sym_kind(eng->binds[id]);
    return (kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS) || kind == WF_SYM_TLS;
}

// Some file-scope text is read twice, such as `sizeof(struct S { int a; })` in a constant: what the tokens before eng->defs_end
// define isn't defined again, so that never goes back. Token p, which defines something, is read now. Returns whether it is for the first time.
static inline bool wf_defines_first(WfEngine* eng, uint32_t p)
{
    const bool first = eng->tile == eng->lazy_tile || p >= eng->defs_end;
    eng->defs_end = first && eng->tile != eng->lazy_tile ? p + 1u : eng->defs_end;
    return first;
}

BUSTER_WF_COLD static bool wf_tag_has_body_cold(const WfEngine* eng, uint32_t id);
BUSTER_WF_PRESERVE_COLD static bool wf_tag_body_is_read_again(WfEngine* eng, uint32_t id, uint32_t p);

// Refuses the tag id, whose value is VAL, unless it is new or of KIND: 0, BUSTER_WF_TAG_UNION_BIT or BUSTER_WF_TAG_ENUM_BIT
// (C17 6.7.2.3p3).
static inline void wf_check_tag(WfEngine* eng, uint32_t id, uint32_t val, uint32_t kind)
{
    if (BUSTER_UNLIKELY(val != 0u && (val & BUSTER_WF_TAG_KIND_MASK) != kind))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TAG);
    }
}

// The tag id at token p, of KIND, as wf_check_tag has it. IS_KNOWN says that it means the tag that is visible, and not one that it declares
// for its own block, and DEFINES that a body follows it: a type has one at most (C17 6.7.2.3p1). Most mentions of a tag need
// no more than a look at its kind.
static inline __attribute__((always_inline)) void wf_meet_tag(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines)
{
    const uint32_t val = eng->tag_struct_id[id];
    if (val == 0u)
    {
        // wf_defines_first's note of the first one, which is for the file's.
        eng->defs_end = defines && eng->local_scope_depth == 0u && eng->tile != eng->lazy_tile && p >= eng->defs_end ? p + 1u : eng->defs_end;
    }
    else if (BUSTER_UNLIKELY(defines || (val & BUSTER_WF_TAG_KIND_MASK) != kind))
    {
        wf_meet_tag_cold(eng, id, p, kind, is_known, defines);
    }
}

// Which of the first 16 of the count parameters whose identifier words these are, 0 for one without a name, has the name of one before
// it. A name is the word's low bits (BUSTER_WF_PARAM_ID_MASK).
static inline __attribute__((always_inline)) uint32_t wf_names_repeated(__m512i words, uint32_t count)
{
    const __m512i ids = _mm512_and_si512(words, _mm512_set1_epi32((int)BUSTER_WF_PARAM_ID_MASK));
    const __mmask16 named = _mm512_mask_test_epi32_mask((__mmask16)_bzhi_u32(0xffffu, count), ids, ids);
    const __m512i before = _mm512_maskz_conflict_epi32(named, ids);
    return _mm512_test_epi32_mask(before, before);
}

BUSTER_WF_PRESERVE_COLD static void wf_declare_param_cold(WfEngine* eng, uint32_t id, WfType type);
BUSTER_WF_PRESERVE_COLD static void wf_enter_params_cold(
    WfEngine* eng, uint32_t p, uint32_t limit, const uint32_t* ids, const uint32_t* types, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_refuse_repeated_param_cold(WfEngine* eng, const uint32_t* words, uint32_t count);

// Refuses two parameters with one name in a list that was read, whose identifier words these are (C17 6.7p3).
static inline __attribute__((always_inline)) void wf_check_param_names(WfEngine* eng, const uint32_t* words, uint32_t count)
{
    if (BUSTER_UNLIKELY(count > 16u || wf_names_repeated(_mm512_maskz_loadu_epi32((__mmask16)_bzhi_u32(0xffffu, count), words), count) != 0u))
    {
        wf_refuse_repeated_param_cold(eng, words, count);
    }
}

BUSTER_WF_WARM_FE static void wf_check_stored_protos(WfEngine* eng);

// A typedef's name is about to be declared: the prototypes in front of it are looked at without it. `int f(T a); typedef int T;` has no type for a.
static inline __attribute__((always_inline)) void wf_check_waiting_protos(WfEngine* eng)
{
    if (BUSTER_UNLIKELY(eng->protos_checked != eng->lazy_proto_count))
    {
        wf_check_stored_protos(eng);
    }
}

static bool wf_proto_names_repeat_warm(const uint8_t* kinds, const uint32_t* datas, uint32_t count);

// Whether two parameters of a prototype that would stay unread may have one name, by the count tokens of its list: true for more than 32.
// Every prototype in a header passes here, so what is asked first is whether any identifier stands in the list twice, but for those that a
// parameter begins with, which are types: `size_t, size_t`.
static inline __attribute__((always_inline)) bool wf_proto_names_repeat(const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    const __m256i k = _mm256_loadu_si256((const __m256i*)(const void*)kinds);
    const uint32_t commas = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_COMMA));
    const uint32_t idents = _bzhi_u32(_mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_IDENT)), count) & ~((commas << 1) | 1u);
    const __mmask16 low = (__mmask16)idents;
    __m512i ids = _mm512_maskz_loadu_epi32(low, datas);
    bool many = false;
    if (count > 16u)
    {
        // Up to 16 of 32 tokens, close together, as in wf_pack_values. With more of them, only the names are few enough.
        many = _mm_popcnt_u32(idents) > 16;
        const __mmask16 high = (__mmask16)(idents >> 16);
        const __m512i from_high = _mm512_maskz_compress_epi32(high, _mm512_maskz_loadu_epi32(high, datas + 16u));
        ids = _mm512_or_si512(_mm512_maskz_compress_epi32(low, ids), _mm512_maskz_expand_epi32((__mmask16)(0xffffu << (uint32_t)_mm_popcnt_u32(low)), from_high));
    }
    const __m512i before = _mm512_maskz_conflict_epi32(_mm512_test_epi32_mask(ids, ids), ids);
    return count > 32u || (BUSTER_UNLIKELY(many || _mm512_test_epi32_mask(before, before) != 0u) && wf_proto_names_repeat_warm(kinds, datas, count));
}

// Whether a deferred parameter list [0, count) has a forbidden parameter specifier (C17 6.7.6.3p2, 6.7.5p2),
// a `restrict` that isn't a plain `* restrict` / `[restrict` on an object type (6.7.3p2), or a qualifier without a type (6.7.2p2).
BUSTER_WF_PRESERVE_END_COLD_OZ static bool wf_proto_has_bad_spec_cold(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count);

static inline __attribute__((always_inline)) bool wf_proto_has_bad_spec(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    static const uint8_t wf_proto_spec_lut[64] __attribute__((aligned(64))) = {
        [WF_TOK_KW_TYPEDEF - 64u] = 1u,
        [WF_TOK_KW_STATIC - 64u] = 1u,
        [WF_TOK_KW_EXTERN - 64u] = 1u,
        [WF_TOK_KW_INLINE - 64u] = 1u,
        [WF_TOK_KW_NORETURN - 64u] = 1u,
        [WF_TOK_KW_THREAD_LOCAL - 64u] = 1u,
        [WF_TOK_KW_ALIGNAS - 64u] = 1u,
        [WF_TOK_KW_AUTO - 64u] = 2u,
        [WF_TOK_KW_RESTRICT - 64u] = 4u,
        [WF_TOK_KW_CONST - 64u] = 8u,
        [WF_TOK_KW_VOLATILE - 64u] = 8u,
        [WF_TOK_KW_REGISTER - 64u] = 8u,
    };
    bool bad = false;
    if (count != 0u)
    {
        if (BUSTER_UNLIKELY(count > 32u))
        {
            bad = wf_proto_has_bad_spec_cold(eng, kinds, datas, count);
        }
        else
        {
            const uint32_t in = _bzhi_u32(~UINT32_C(0), count);
            const __m256i k = _mm256_maskz_loadu_epi8(in, kinds);
            const __mmask32 kw = _mm256_mask_cmpeq_epi8_mask(in, _mm256_and_si256(k, _mm256_set1_epi8((char)0xc0)), _mm256_set1_epi8(0x40));
            const __m256i fl = _mm512_castsi512_si256(
                _mm512_maskz_permutexvar_epi8((__mmask64)kw, _mm512_castsi256_si512(k), _mm512_load_si512(wf_proto_spec_lut)));
            if (BUSTER_UNLIKELY(_mm256_cmpneq_epi8_mask(fl, _mm256_setzero_si256()) != 0u))
            {
                const uint32_t m_bad = _mm256_cmpeq_epi8_mask(fl, _mm256_set1_epi8(1));
                const uint32_t m_auto = _mm256_cmpeq_epi8_mask(fl, _mm256_set1_epi8(2));
                const uint32_t m_res = _mm256_cmpeq_epi8_mask(fl, _mm256_set1_epi8(4));
                const uint32_t m_cvr = _mm256_cmpeq_epi8_mask(fl, _mm256_set1_epi8(8));
                bad = m_bad != 0u;
                if (BUSTER_LIKELY(!bad))
                {
                    uint32_t susp = m_auto;
                    if (BUSTER_UNLIKELY((m_res | m_cvr) != 0u))
                    {
                        const uint32_t m_ident = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_IDENT));
                        const uint32_t m_star = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_STAR));
                        const uint32_t m_lparen = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_LPAREN));
                        const uint32_t m_comma = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_COMMA));
                        const uint32_t m_pstart = (((m_comma | m_lparen) << 1) | 1u) & in;
                        if (m_res != 0u)
                        {
                            // `<keyword> * restrict` or `<type> ** restrict` with no parens and `*` not at parameter start
                            // is always a valid object-pointer restrict.
                            const uint32_t m_rparen = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_RPAREN));
                            const uint32_t safe_res = (m_lparen | m_rparen) == 0u
                                                          ? (m_res & ((m_star & ~m_pstart) << 1) & ~(m_ident << 2) & ~(m_cvr << 2))
                                                          : 0u;
                            susp |= m_res & ~safe_res;
                        }
                        if (m_cvr != 0u && susp == 0u)
                        {
                            // Carry-propagate across arbitrarily long leading const/volatile/register chains: bit j of m_after
                            // is the token immediately behind each leading chain, so (m_after >> 1) is its last qualifier.
                            const uint64_t m_after = ((uint64_t)m_cvr + (uint64_t)(m_cvr & m_pstart)) & ~(uint64_t)m_cvr;
                            const uint32_t tail_lead = (uint32_t)(m_after >> 1) & ~((uint32_t)kw >> 1);
                            if (BUSTER_UNLIKELY(tail_lead != 0u))
                            {
                                const uint32_t m_rparen = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_RPAREN));
                                const uint32_t m_lbrack = _mm256_mask_cmpeq_epi8_mask(in, k, _mm256_set1_epi8((char)WF_TOK_LBRACKET));
                                const uint32_t m_ends = ((m_comma | m_rparen) >> 1) | (UINT32_C(1) << (count - 1u));
                                susp |= (tail_lead & m_ends) | (((tail_lead << 1) & (m_star | m_lparen | m_lbrack)) >> 1) |
                                        (((tail_lead << 1) & m_ident & (m_ends | (m_lbrack >> 1))) >> 1);
                            }
                        }
                    }
                    if (BUSTER_UNLIKELY(susp != 0u))
                    {
                        bad = wf_proto_has_bad_spec_cold(eng, kinds, datas, count);
                    }
                }
            }
        }
    }
    return bad;
}

// The last entry of the undo log from the one at `from` on that the name id has, or UINT32_MAX.
static inline uint32_t wf_undo_from(const WfEngine* eng, uint32_t id, uint32_t from)
{
    _Static_assert(sizeof(WfUndo) == 16u && offsetof(WfUndo, ident_id) == 0u, "four entries in a vector");
    const __m512i want = _mm512_set1_epi32((int)id);
    uint32_t found = UINT32_MAX;
    uint32_t end = eng->undo_count;
    while (found == UINT32_MAX && end > from)
    {
        const uint32_t start = end - from > 4u ? end - 4u : from;
        const __mmask16 in = (__mmask16)_bzhi_u32(0x1111u, 4u * (end - start));
        const uint32_t hit = _mm512_mask_cmpeq_epi32_mask(in, _mm512_maskz_loadu_epi32(in, eng->undo + start), want);
        found = hit != 0u ? start + (31u - (uint32_t)_lzcnt_u32(hit)) / 4u : UINT32_MAX;
        end = start;
    }
    return found;
}

// One explicit `aligned(...)` attribute recorded on a parameter of a function definition (#6624).
typedef struct WfParamAlign WfParamAlign;
struct WfParamAlign
{
    uint32_t fn_id;
    uint16_t param_idx;
    uint8_t align_code;
    uint8_t pad;
};

BUSTER_WF_COLD static void wf_record_param_aligns_cold(WfEngine* eng, uint32_t fn_id, const uint8_t* codes, uint32_t nparams);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_param_own_align_code_cold(const WfEngine* eng, uint32_t fn_id, uint32_t param_idx);

static inline uint32_t wf_param_own_align_code(const WfEngine* eng, uint32_t fn_id, uint32_t param_idx)
{
    return BUSTER_UNLIKELY(eng->param_align_count != 0u) ? wf_param_own_align_code_cold(eng, fn_id, param_idx) : 0u;
}

// The parameters of a function as wf_parse_fn_params_cold reads them.
typedef struct WfFnParamRes WfFnParamRes;
struct WfFnParamRes
{
    uint32_t* dst_pids; // wf_param_pack's words
    uint32_t* dst_ptys;
    uint8_t* dst_palign; // optional per-parameter wf_align_code (allocated by caller, zeroed lazily when has_palign turns true)
    uint32_t nparams;
    uint32_t p64_mask;
    bool is_variadic;
    bool has_ellipsis; // explicit `...` (distinct from open `()`, #6927)
    bool has_special;
    bool record_sig;
    bool has_palign;   // true once dst_palign has at least one nonzero entry
    bool may_be_names; // set by the caller: the list may be an old-style definition's, `(a, b)`
    bool has_names;    // and it is one
    bool computes;     // a size in it is computed on the function's entry (wf_vm_list_cold)
    bool has_star;     // one of its parameters has a size `[*]`, which a definition's may not have
    WfWalk walk;       // set by the caller: whether this is that entry
    WfParamMask registers; // those with `register`
    // Whether wf_parse_fn_param_slow_cold read one of its parameters: only that one declares names or finds a size to compute. Then the
    // undo logs' ends in front of the list.
    bool is_slow;
    uint32_t undo_mark;
    uint32_t tag_mark;
};

// Declares id again, as a function whose result is of type `result` and whose code the caller gave the name already.
typedef struct WfFnDeclared WfFnDeclared;
struct WfFnDeclared
{
    WfType result;
    uint32_t at;              // the first token behind the `(` of its parameters,
    uint32_t count;           // and how many there are to the `)`
    const WfFnParamRes* read; // the parameters where they are read already, which a typedef's are, without tokens
    bool is_static;           // here
    bool old_style;           // a definition with an identifier list
    bool defines;             // a definition with a list of its own, which may be empty
};

// What the function's binding says of its type afterwards.
typedef enum WfFnAgain
{
    WF_FN_OWN,  // the declaration's own type counts from here on: the ones before gave no prototype
    WF_FN_SAME, // it has the type of the ones before
    WF_FN_KEPT, // it is bound with the composite type, which this declaration alone doesn't have
    WF_FN_LATER, // that shows once the parameters are read (wf_declare_read_fn_cold)
} WfFnAgain;

// Whether the function's type is settled, so that the declaration's own parameters aren't looked at again.
static inline bool wf_fn_is_settled(WfFnAgain again)
{
    return again == WF_FN_SAME || again == WF_FN_KEPT;
}

BUSTER_WF_PRESERVE_COLD static bool wf_counted_before_cold(const WfEngine* eng, uint32_t id, uint32_t* count);
BUSTER_WF_PRESERVE_COLD static WfType wf_declare_object_again_cold(WfEngine* eng, uint32_t id, WfType now, uint32_t flags, bool has_value);
BUSTER_WF_PRESERVE_COLD static void wf_declare_local_again_cold(WfEngine* eng, uint32_t id, WfBind bind, WfTypeCode code, uint32_t at);
BUSTER_WF_PRESERVE_COLD static void wf_declare_typedef_again_cold(WfEngine* eng, uint32_t id, WfType now);
BUSTER_WF_PRESERVE_COLD static void wf_declare_enumerator_again_cold(WfEngine* eng, uint32_t id);

// Whether a definition behind this one may be the second of two that no symbol shows, as the first waits until something names it
// (wf_check_defined_once_cold): the function has the binding before. A plain declaration between the two takes `inline` alone out of the
// binding, so any inline function that waits and isn't static counts. buster-opt keeps every function until the unit's end. Where this
// definition waits, its keeper says so.
static inline bool wf_may_be_kept_back(const WfEngine* eng, WfBind before)
{
    return BUSTER_WF_OPT || eng->inl_has_nonstatic || wf_bind_fn_is_static_inline(before);
}

// Whether the bodies in the queue come first where the function id, which has a binding, is bound again: a prototype without parameters or
// with another type was in force for them.
static inline bool wf_queue_goes_first(const WfEngine* eng, uint32_t id, uint32_t result, bool is_variadic)
{
    const WfBind before = eng->binds[id];
    const uint32_t waits = eng->fn_proto_idx[id];
    const uint32_t sig = wf_bind_fn_sig(before);
    const bool was_variadic = sig != 0u && sig <= eng->fn_sig_count && wf_fn_sig_is_variadic(&eng->fn_sigs[sig]);
    return eng->qfn_count != 0u && wf_bind_sym_kind(before) == WF_SYM_FUNC &&
           (waits != 0u ? eng->lazy_protos[waits].tok_len == 0u : was_variadic != is_variadic || wf_val_type(before) != result);
}

BUSTER_WF_PRESERVE_COLD static WfFnAgain wf_declare_fn_again_cold(WfEngine* eng, uint32_t id, const WfFnDeclared* d);
static WfFnAgain wf_declare_fn_by_tokens(WfEngine* eng, uint32_t id, uint32_t result, uint32_t p, uint32_t flags);
BUSTER_WF_PRESERVE_COLD static WfFnAgain wf_declare_read_fn_cold(
    WfEngine* eng, uint32_t id, uint32_t result, uint32_t flags, bool old_style, const WfFnParamRes* read);
static bool wf_params_declare_tag(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count, uint32_t proto);
BUSTER_WF_PRESERVE_COLD static void wf_keep_no_params_cold(WfEngine* eng, uint32_t id);
BUSTER_WF_PRESERVE_COLD static void wf_keep_old_style_cold(WfEngine* eng, uint32_t id, const uint32_t* types, const uint32_t* idents, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_check_defined_once_cold(WfEngine* eng);
