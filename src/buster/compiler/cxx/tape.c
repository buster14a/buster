// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The unit's tape (#6135): every token after preprocessing, one behind another, in compiler/cxx/token.h's kinds.
//
// Producer: cxx_take_tile, called by wf_compile_memory in the place of C's lowering, once for each tile of preprocessed
// tokens. Consumers: whatever reads C++, after cxx_end_tape. Contract: CxxTape's arrays (compiler/cxx/state.h) don't
// move, hold `count` tokens and may be read 64 further; a bracket's datum is its partner's place, so a reader jumps over
// what a pair holds.
//
// A tile's tokens go through 64 at a time and without a branch for what every block has:
//   - The C lexer cuts `::`, `...`, `.*`, `->*` and `<=>` into C's tokens. They are joined where their kinds follow each
//     other and their places in the source touch. Two tokens from different places never touch by accident: text that
//     expansion moves keeps the places of its own line.
//   - Words such as `and` get their operators' kinds, and a macro's name that wasn't expanded is a name. So is a type trait's
//     without a `(` behind it: libstdc++ has templates called __is_void and __make_unsigned, which clang reserves.
//   - Brackets are collected and linked in batches, with a stack that neither tests a bracket's direction nor its match.
// What is left, spelled constants, is rare and read one at a time.
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_CXX_TAPE_CAPACITY (UINT32_C(1) << 26)
#define BUSTER_CXX_TABLE_BYTES (UINT64_C(1) << 32) // of address space for the unit's other tables, behind the data
// Brackets a batch links before the stack's ends are tested, and the room that it therefore keeps on both.
#define BUSTER_CXX_BRACKET_BATCH 512u
#define BUSTER_CXX_BRACKET_ROOM 1024u
#define BUSTER_CXX_BRACKET_DEPTH 65536u

// The kinds from 160 on as the tape has them. The preprocessor's own kinds, which no finished tile has, are CXX_TOK_END.
#define BUSTER_CXX_REMAP_FIRST 160u
static const uint8_t cxx_remap[64] __attribute__((aligned(64))) = {
#define BUSTER_CXX_SAME(k) [(k) - BUSTER_CXX_REMAP_FIRST] = (k)
    BUSTER_CXX_SAME(160), BUSTER_CXX_SAME(161), BUSTER_CXX_SAME(162), BUSTER_CXX_SAME(163), BUSTER_CXX_SAME(164), BUSTER_CXX_SAME(165), BUSTER_CXX_SAME(166), BUSTER_CXX_SAME(167),
    BUSTER_CXX_SAME(168), BUSTER_CXX_SAME(169), BUSTER_CXX_SAME(170), BUSTER_CXX_SAME(171), BUSTER_CXX_SAME(172), BUSTER_CXX_SAME(173), BUSTER_CXX_SAME(174),
#undef BUSTER_CXX_SAME
    [CXX_TOK_ALT_LAND - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_LAND,
    [CXX_TOK_ALT_LOR - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_LOR,
    [CXX_TOK_ALT_LNOT - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_LNOT,
    [CXX_TOK_ALT_XOR - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_XOR,
    [CXX_TOK_ALT_AND - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_AND,
    [CXX_TOK_ALT_OR - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_OR,
    [CXX_TOK_ALT_COMPL - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_COMPL,
    [CXX_TOK_ALT_AND_ASSIGN - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_AND_ASSIGN,
    [CXX_TOK_ALT_OR_ASSIGN - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_OR_ASSIGN,
    [CXX_TOK_ALT_XOR_ASSIGN - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_XOR_ASSIGN,
    [CXX_TOK_ALT_NE - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_NE,
    [WF_TOK_MACRO_IDENT - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_NAME,
    [WF_TOK_PP_NUMBER - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_NUMBER,
    [WF_TOK_PRAGMA_PACK - BUSTER_CXX_REMAP_FIRST] = CXX_TOK_PRAGMA,
};
_Static_assert(CXX_TOK_ALT_FIRST == 175 && CXX_TOK_ALT_FIRST > BUSTER_CXX_REMAP_FIRST, "cxx_remap keeps every kind below the alternative operators");
_Static_assert(WF_TOK_PP_VA_OPT_CLOSE < BUSTER_CXX_REMAP_FIRST + 64, "cxx_remap covers the preprocessor's kinds");
_Static_assert((int)CXX_TOK_CHAR_SPELLED == (int)WF_TOK_SPELL && (int)CXX_TOK_NAME == (int)WF_TOK_IDENT && (int)CXX_TOK_STRING == (int)WF_TOK_STR, "the tape keeps C's kinds of literals and names");
_Static_assert((int)CXX_TOK_LPAREN == (int)WF_TOK_LPAREN && (int)CXX_TOK_RBRACKET == (int)WF_TOK_RBRACKET && (int)CXX_TOK_INC == (int)WF_TOK_INC && (int)CXX_TOK_STAR == (int)WF_TOK_STAR, "the tape keeps C's kinds of punctuators");

// Reserves the tape. A unit that ends with its first tile gets ordinary pages: a 2 MiB page costs the kernel as much as
// about 70 of them, and that tile's tokens fill no more (docs/cxx-rust-frontends.md, "Shared machinery").
BUSTER_WF_COLD
static bool cxx_begin_tape(WfEngine* eng, bool small)
{
    CxxUnit* const unit = &eng->cxx;
    const uint64_t kind_bytes = BUSTER_CXX_TAPE_CAPACITY;
    const uint64_t data_bytes = (uint64_t)BUSTER_CXX_TAPE_CAPACITY * sizeof(uint32_t);
    const uint64_t open_bytes = (BUSTER_CXX_BRACKET_DEPTH + 2u * BUSTER_CXX_BRACKET_ROOM) * sizeof(uint64_t);
    const uint64_t bytes = kind_bytes + data_bytes + BUSTER_CXX_TABLE_BYTES + open_bytes + BUSTER_WF_HUGE_PAGE;
    void* const map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    const bool ok = map != MAP_FAILED;
    if (ok)
    {
        const uintptr_t first = ((uintptr_t)map + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
        const uint64_t tables = kind_bytes + data_bytes + BUSTER_CXX_TABLE_BYTES;
        (void)madvise((void*)first, tables, small ? MADV_NOHUGEPAGE : MADV_HUGEPAGE);
        (void)madvise((void*)(first + tables), open_bytes, MADV_NOHUGEPAGE);
        unit->tape.kinds = (uint8_t*)first;
        unit->tape.data = (uint32_t*)(void*)((uint8_t*)first + kind_bytes);
        unit->tape.capacity = BUSTER_CXX_TAPE_CAPACITY;
        unit->open = (uint64_t*)(void*)((uint8_t*)first + tables);
        unit->open_count = BUSTER_CXX_BRACKET_ROOM;
        unit->open_capacity = (uint32_t)(open_bytes / sizeof(uint64_t));
    }
    else
    {
        wf_fail_cold(eng, "out of memory for the tape");
    }
    return ok;
}

static uint8_t cxx_spelled_number(WfEngine* eng, uint32_t* io_data);

// The kind and datum of the constant that the engine keeps as its spelling at src[*io_data]: a character, an integer that
// starts with 0, or a number that starts with a dot behind a name (wf_fixup_float_at_cold).
static uint8_t cxx_spelled_constant(WfEngine* eng, uint32_t* io_data)
{
    const uint8_t* const p = eng->src + *io_data;
    uint8_t kind = CXX_TOK_CHAR_SPELLED;
    if (p[0] == '.')
    {
        *io_data = wf_spell_number_cold(eng, *io_data, &kind);
        kind = cxx_spelled_number(eng, io_data);
    }
    else if (p[0] >= '0' && p[0] <= '9')
    {
        *io_data = (uint32_t)wf_pp_spell_lit_value_cold(eng, *io_data);
        kind = CXX_TOK_INT;
    }
    else if (p[0] == '\'' && p[1] != '\\' && p[1] != '\'' && p[1] < 0x80u && p[2] == '\'' && p[3] != '_') // no suffix
    {
        *io_data = p[1];
        kind = CXX_TOK_CHAR;
    }
    else if (p[0] == '\'' && p[1] == '\\' && (wf_char_esc_lut[p[2]] != 0u || p[2] == '0') && p[3] == '\'' && p[4] != '_')
    {
        *io_data = p[2] == '0' ? 0u : (uint32_t)wf_char_esc_lut[p[2]] - 1u;
        kind = CXX_TOK_CHAR;
    }
    return kind;
}

// The kind and datum of a number that C's readers left as its spelling, identifier *io_data: one with digit separators
// reads as it does without them. Any other stays CXX_TOK_NUMBER, for a reader that knows its suffix.
BUSTER_WF_COLD
static uint8_t cxx_spelled_number(WfEngine* eng, uint32_t* io_data)
{
    const uint8_t* const text = wf_ident_ptr(eng, *io_data);
    const uint32_t len = (uint32_t)eng->ident_str_len[*io_data];
    uint8_t plain[1024 + 64];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < len && n < 1024u; i += 1u)
    {
        plain[n] = text[i];
        n += text[i] != '$' ? 1u : 0u;
    }
    uint8_t kind = CXX_TOK_NUMBER;
    if (n != len && len < 1024u)
    {
        memset(plain + n, 0, 64u);
        const WfPpTok read = wf_pp_parse_num_tok_cold(eng, plain, n, UINT32_MAX, 0u);
        if (read.kind != WF_TOK_PP_NUMBER)
        {
            *io_data = read.data;
            kind = read.kind == WF_TOK_SPELL ? cxx_spelled_constant(eng, io_data) : read.kind;
        }
    }
    return kind;
}

// Links n brackets, whose places in the tape are at list[]. An entry of the stack is an opener's kind above its place. A
// closer takes the top one, and an opener writes there; both then write both partners, an opener into itself, so that
// neither direction nor match needs a branch. Returns whether every closer met its own kind of opener.
static bool cxx_link_brackets(CxxUnit* unit, const uint32_t* list, uint32_t n)
{
    const uint8_t* const kinds = unit->tape.kinds;
    uint32_t* const data = unit->tape.data;
    uint64_t* const stack = unit->open;
    uint32_t top = unit->open_count;
    uint64_t wrong = 0u;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const uint32_t me = list[i];
        const uint64_t kind = kinds[me];
        const uint32_t closer = (uint32_t)kind & 1u;
        top -= closer;
        const uint64_t entry = stack[top];
        const uint32_t opener = (uint32_t)entry;
        stack[top] = (kind << 32) | me;
        wrong |= ((entry >> 32) + 1u) ^ (closer != 0u ? kind : (entry >> 32) + 1u);
        data[me] = opener;
        data[closer != 0u ? opener : me] = me;
        top += 1u - closer;
    }
    unit->open_count = top;
    return wrong == 0u;
}

BUSTER_WF_COLD
static void cxx_link_or_fail(WfEngine* eng, const uint32_t* list, uint32_t n)
{
    CxxUnit* const unit = &eng->cxx;
    const bool matched = cxx_link_brackets(unit, list, n);
    if (!matched || unit->open_count < BUSTER_CXX_BRACKET_ROOM)
    {
        wf_fail_cold(eng, "unmatched bracket");
        unit->open_count = BUSTER_CXX_BRACKET_ROOM;
    }
    else if (unit->open_count >= unit->open_capacity - BUSTER_CXX_BRACKET_ROOM)
    {
        wf_fail_cold(eng, "brackets nested more than 65536 deep");
        unit->open_count = BUSTER_CXX_BRACKET_ROOM;
    }
}

// Of the overlapping pairs or triples of touching tokens whose first ones are at `starts`, the ones that a lexer takes
// from the left. `taken` has the tokens that already belong to one, and `length` is 2 or 3.
BUSTER_WF_COLD
static uint64_t cxx_leftmost(uint64_t starts, uint64_t taken, uint32_t length)
{
    uint64_t result = 0u;
    uint32_t next = (uint32_t)_tzcnt_u64(~taken);
    for (uint64_t m = starts; m != 0u; m &= m - 1u)
    {
        const uint32_t i = (uint32_t)_tzcnt_u64(m);
        if (i >= next)
        {
            result |= UINT64_C(1) << i;
            next = i + length;
        }
    }
    return result;
}

// C++20's `<=>` at the tile's tokens i with a bit in `at`, which are `<=` right in front of the next token. C's lexer has
// cut what follows as `>`, `>=`, `>>` or `>>=`: the `>` goes to the operator and the rest stays a token. Returns the bits
// of the operators that leave no rest, and changes the others in the tile.
BUSTER_WF_COLD
static uint64_t cxx_join_spaceships(WfTile* tile, uint32_t base, uint64_t at)
{
    uint64_t whole = 0u;
    for (uint64_t m = at; m != 0u; m &= m - 1u)
    {
        const uint32_t i = base + (uint32_t)_tzcnt_u64(m);
        const uint8_t next = tile->kind[i + 1u];
        const uint8_t rest = next == WF_TOK_GE ? (uint8_t)WF_TOK_ASSIGN : (next == WF_TOK_SHR ? (uint8_t)WF_TOK_GT : (next == WF_TOK_SHR_ASSIGN ? (uint8_t)WF_TOK_GE : (uint8_t)0u));
        if (next == WF_TOK_GT)
        {
            whole |= m & (0u - m);
        }
        else if (rest != 0u)
        {
            tile->kind[i] = CXX_TOK_SPACESHIP;
            tile->kind[i + 1u] = rest;
            tile->data[i + 1u] += 1u;
        }
    }
    return whole;
}

// How many of the tile's last tokens depend on the next tile's first: a run of those that can start or go on with a joined
// operator, or a type trait. They go back to the engine, which puts them in front of the next tile.
static uint32_t cxx_held_back(const uint8_t* kinds, uint32_t n)
{
    uint32_t held = 0u;
    bool open = true;
    while (open && held < n && held < 8u)
    {
        const uint8_t k = kinds[n - 1u - held];
        open = k == WF_TOK_COLON || k == WF_TOK_DOT || k == WF_TOK_ARROW || k == WF_TOK_LE || k == CXX_TOK_TRAIT || k == CXX_TOK_TRANSFORM;
        held += open ? 1u : 0u;
    }
    return held;
}

// Appends the tile's tokens to the tape and returns how many it took: all of them but cxx_held_back's, or all at the end.
BUSTER_WF_HOT_FE
static uint32_t cxx_take_tile(WfEngine* eng, bool at_end)
{
    WfTile* const tile = eng->tile;
    CxxUnit* const unit = &eng->cxx;
    if (BUSTER_UNLIKELY(eng->saw_stray))
    {
        wf_reject_stray_tile_cold(eng, tile, tile->count);
    }
    const uint32_t n = tile->count - (at_end ? 0u : cxx_held_back(tile->kind, tile->count));
    if (BUSTER_UNLIKELY(unit->tape.kinds == NULL))
    {
        (void)cxx_begin_tape(eng, at_end);
    }
    const uint32_t before = unit->tape.count;
    const bool room = !eng->failed && unit->tape.capacity - before >= n + 128u;
    if (!room && !eng->failed)
    {
        wf_fail_cold(eng, "the unit has more than 67 million tokens");
    }
    const uint8_t* const in_kinds = tile->kind;
    const uint32_t* const in_data = tile->data;
    uint8_t* const kinds = unit->tape.kinds;
    uint32_t* const data = unit->tape.data;
    uint32_t count = before;
    uint32_t brackets[BUSTER_CXX_BRACKET_BATCH + 128u];
    uint32_t bracket_count = 0u;
    const __mmask64 ships = eng->cxx.dialect >= CXX_DIALECT_20 ? ~(__mmask64)0 : 0u;
    const __m512i v_colon = _mm512_set1_epi8(WF_TOK_COLON);
    const __m512i v_dot = _mm512_set1_epi8(WF_TOK_DOT);
    const __m512i v_star = _mm512_set1_epi8(WF_TOK_STAR);
    const __m512i v_remap = _mm512_load_si512((const void*)cxx_remap);
    const __m512i v_remap_first = _mm512_set1_epi8((char)BUSTER_CXX_REMAP_FIRST);
    const __m512i v_iota = _mm512_load_si512((const void*)wf_iota64);
    uint64_t taken = 0u; // the block's tokens that belong to an operator from the block before
    uint64_t unknown = 0u;
    for (uint32_t i = 0u; room && i < n; i += 64u)
    {
        const uint32_t left = n - i;
        const uint64_t live = left >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << left) - 1u;
        __m512i k = _mm512_loadu_si512((const void*)(in_kinds + i));
        const __m512i k1 = _mm512_loadu_si512((const void*)(in_kinds + i + 1u));
        const __m512i k2 = _mm512_loadu_si512((const void*)(in_kinds + i + 2u));

        // Where a token's place in the source is one or two bytes in front of the next token's.
        uint64_t one = 0u;
        uint64_t two = 0u;
        __m512i d[4];
        for (uint32_t q = 0u; q < 4u; q += 1u)
        {
            d[q] = _mm512_loadu_si512((const void*)(in_data + i + q * 16u));
            const __m512i step = _mm512_sub_epi32(_mm512_loadu_si512((const void*)(in_data + i + q * 16u + 1u)), d[q]);
            one |= (uint64_t)_mm512_cmpeq_epi32_mask(step, _mm512_set1_epi32(1)) << (q * 16u);
            two |= (uint64_t)_mm512_cmpeq_epi32_mask(step, _mm512_set1_epi32(2)) << (q * 16u);
        }
        const uint64_t one_next = (one >> 1) | ((uint64_t)(in_data[i + 65u] - in_data[i + 64u] == 1u) << 63);
        const uint64_t dot = (uint64_t)_mm512_cmpeq_epi8_mask(k, v_dot) & one & live;
        const uint64_t star_next = (uint64_t)_mm512_cmpeq_epi8_mask(k1, v_star);
        uint64_t scope = (uint64_t)_mm512_cmpeq_epi8_mask(k, v_colon) & (uint64_t)_mm512_cmpeq_epi8_mask(k1, v_colon) & one & live & ~taken;
        uint64_t ellipsis = dot & (uint64_t)_mm512_cmpeq_epi8_mask(k1, v_dot) & (uint64_t)_mm512_cmpeq_epi8_mask(k2, v_dot) & one_next & ~taken;
        uint64_t dot_star = dot & star_next & ~taken;
        const uint64_t arrow_star = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_ARROW)) & star_next & two & live;
        uint64_t ship = (uint64_t)_mm512_mask_cmpeq_epi8_mask(ships, k, _mm512_set1_epi8(WF_TOK_LE)) & two & live;
        if (BUSTER_UNLIKELY(ship != 0u))
        {
            ship = cxx_join_spaceships(tile, i, ship);
            k = _mm512_loadu_si512((const void*)(in_kinds + i));
            d[0] = _mm512_loadu_si512((const void*)(in_data + i));
            d[1] = _mm512_loadu_si512((const void*)(in_data + i + 16u));
            d[2] = _mm512_loadu_si512((const void*)(in_data + i + 32u));
            d[3] = _mm512_loadu_si512((const void*)(in_data + i + 48u));
        }
        if (BUSTER_UNLIKELY(((scope & (scope << 1)) | (ellipsis & (ellipsis << 1))) != 0u))
        {
            scope = cxx_leftmost(scope, taken, 2u);
            ellipsis = cxx_leftmost(ellipsis, taken, 3u);
        }
        dot_star &= ~(ellipsis << 2); // in `(...*x)` the last dot isn't free
        const uint64_t pairs = scope | dot_star | arrow_star | ship | ellipsis;
        const uint64_t keep = live & ~(taken | (pairs << 1) | (ellipsis << 2));
        taken = (pairs >> 63) | (ellipsis >> 62);

        __m512i kind = _mm512_mask_mov_epi8(k, (__mmask64)scope, _mm512_set1_epi8(CXX_TOK_SCOPE));
        kind = _mm512_mask_mov_epi8(kind, (__mmask64)ellipsis, _mm512_set1_epi8(CXX_TOK_ELLIPSIS));
        kind = _mm512_mask_mov_epi8(kind, (__mmask64)dot_star, _mm512_set1_epi8(CXX_TOK_DOT_STAR));
        kind = _mm512_mask_mov_epi8(kind, (__mmask64)arrow_star, _mm512_set1_epi8(CXX_TOK_ARROW_STAR));
        kind = _mm512_mask_mov_epi8(kind, (__mmask64)ship, _mm512_set1_epi8(CXX_TOK_SPACESHIP));
        const __mmask64 trait = _kor_mask64(_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)CXX_TOK_TRAIT)), _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_TRANSFORM)));
        kind = _mm512_mask_mov_epi8(kind, _mm512_mask_cmpneq_epi8_mask(trait, k1, _mm512_set1_epi8(WF_TOK_LPAREN)), _mm512_set1_epi8(CXX_TOK_NAME));
        const __mmask64 high = _mm512_cmpge_epu8_mask(kind, v_remap_first);
        kind = _mm512_mask_permutexvar_epi8(kind, high, _mm512_sub_epi8(kind, v_remap_first), v_remap);
        unknown |= keep & (uint64_t)_mm512_testn_epi8_mask(kind, kind);
        const __m512i packed = _mm512_maskz_compress_epi8((__mmask64)keep, kind);
        _mm512_storeu_si512((void*)(kinds + count), packed);
        uint32_t to = count;
        for (uint32_t q = 0u; q < 4u; q += 1u)
        {
            const __mmask16 part = (__mmask16)(keep >> (q * 16u));
            _mm512_storeu_si512((void*)(data + to), _mm512_maskz_compress_epi32(part, d[q]));
            to += (uint32_t)_mm_popcnt_u32(part);
        }

        const uint64_t bracket = (uint64_t)_mm512_cmple_epu8_mask(_mm512_sub_epi8(packed, _mm512_set1_epi8(CXX_TOK_LPAREN)), _mm512_set1_epi8(CXX_TOK_RBRACKET - CXX_TOK_LPAREN));
        const uint32_t found = (uint32_t)_mm_popcnt_u64(bracket);
        const __m512i places = _mm512_maskz_compress_epi8((__mmask64)bracket, v_iota);
        const __m512i base = _mm512_set1_epi32((int)count);
        _mm512_storeu_si512((void*)(brackets + bracket_count), _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(places))));
        _mm512_storeu_si512((void*)(brackets + bracket_count + 16u), _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 1))));
        if (BUSTER_UNLIKELY(found > 32u))
        {
            _mm512_storeu_si512((void*)(brackets + bracket_count + 32u), _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 2))));
            _mm512_storeu_si512((void*)(brackets + bracket_count + 48u), _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 3))));
        }
        bracket_count += found;

        uint64_t spelled = (uint64_t)_mm512_cmpeq_epi8_mask(packed, _mm512_set1_epi8(CXX_TOK_CHAR_SPELLED)) | (uint64_t)_mm512_cmpeq_epi8_mask(packed, _mm512_set1_epi8(CXX_TOK_NUMBER));
        for (; BUSTER_UNLIKELY(spelled != 0u); spelled &= spelled - 1u)
        {
            const uint32_t at = count + (uint32_t)_tzcnt_u64(spelled);
            kinds[at] = kinds[at] == CXX_TOK_NUMBER ? cxx_spelled_number(eng, &data[at]) : cxx_spelled_constant(eng, &data[at]);
        }
        count = to;
        if (bracket_count >= BUSTER_CXX_BRACKET_BATCH)
        {
            cxx_link_or_fail(eng, brackets, bracket_count);
            bracket_count = 0u;
        }
    }
    if (BUSTER_UNLIKELY(unknown != 0u))
    {
        wf_fail_cold(eng, "a token of no C++ kind");
    }
    if (room)
    {
        cxx_link_or_fail(eng, brackets, bracket_count);
        unit->tape.count = count;
        _mm512_storeu_si512((void*)(kinds + count), _mm512_setzero_si512());
    }
    return n;
}

// The end of the unit's text. False when it failed or left a bracket open.
BUSTER_WF_COLD
static bool cxx_end_tape(WfEngine* eng)
{
    CxxUnit* const unit = &eng->cxx;
    if (!eng->failed && unit->tape.kinds == NULL)
    {
        (void)cxx_begin_tape(eng, true); // a unit without a token
    }
    if (!eng->failed && unit->open_count != BUSTER_CXX_BRACKET_ROOM)
    {
        wf_fail_cold(eng, "unmatched bracket at the end of the file");
    }
    if (!eng->failed)
    {
        // The rest of the kinds' last large page, and everything behind the data.
        uint8_t* const kinds_end = (uint8_t*)(((uintptr_t)(unit->tape.kinds + unit->tape.count) + 64u + 63u) & ~(uintptr_t)63u);
        uint8_t* const data_end = (uint8_t*)(((uintptr_t)(unit->tape.data + unit->tape.count) + 256u + 63u) & ~(uintptr_t)63u);
        uint8_t* const page_end = (uint8_t*)(((uintptr_t)kinds_end + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u));
        unit->spans[0] = (CxxSpan){ .next = kinds_end, .fresh = kinds_end, .end = page_end };
        unit->spans[1] = (CxxSpan){ .next = data_end, .fresh = data_end, .end = (uint8_t*)(void*)unit->tape.data + (uint64_t)BUSTER_CXX_TAPE_CAPACITY * sizeof(uint32_t) + BUSTER_CXX_TABLE_BYTES };
    }
    return !eng->failed;
}
