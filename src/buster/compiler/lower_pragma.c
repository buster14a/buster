// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Where `#pragma GCC diagnostic` takes effect (#6497). Included by lower.c.
//
// The preprocessor leaves a token where such a pragma changes what may be converted without a cast, with the whole state from there on. The
// line can stand anywhere, inside an expression too, but lowering takes the token only between two statements of a block or two declarations
// of the file. So before a tile's structure is read, each token that stands elsewhere moves: what it allows counts from the beginning of the
// statement or declaration around it, and what it takes back from the next one on. The program never gets less than it asked for.
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_PLACE_DEPTHS 256u // lowering refuses deeper ones
#define BUSTER_WF_NO_PLACE UINT32_MAX

// What a pair of braces holds.
typedef enum WfPlaceBraces : uint8_t
{
    WF_PLACE_FILE,  // none are open
    WF_PLACE_BLOCK, // statements
    WF_PLACE_VALUE, // those of a statement expression
    WF_PLACE_LIST,  // initializers, members or enumerators
} WfPlaceBraces;

typedef struct WfPlaceScan WfPlaceScan;
struct WfPlaceScan
{
    uint32_t brace;
    uint32_t paren;
    uint32_t tag_paren;                       // where the keyword stands that `tag` is about
    uint8_t tag;                              // 1 behind `struct`, `union` or `enum`, 2 behind the tag as well
    uint8_t last;                             // the token before
    bool assigned;                            // a declaration of the file has had its `=`
    bool old_style;                           // it is a definition whose parameters are declared behind the parentheses
    bool header_closed;                       // `last` closed those of if, while, for or switch
    bool boundary;                            // a statement or declaration has just ended, or its block has begun
    uint8_t holds[BUSTER_WF_PLACE_DEPTHS];    // by brace depth: a WfPlaceBraces
    uint8_t parens[BUSTER_WF_PLACE_DEPTHS];   // by brace depth: the parentheses that were open outside
    bool header[BUSTER_WF_PLACE_DEPTHS];      // by parenthesis depth
    bool parameters[BUSTER_WF_PLACE_DEPTHS];  // by parenthesis depth: they follow a name or another pair
};

// What the braces that open at the next token hold.
BUSTER_WF_COLD_END
static WfPlaceBraces wf_place_braces_cold(const WfPlaceScan* scan)
{
    const uint8_t last = scan->last;
    const WfPlaceBraces around = (WfPlaceBraces)scan->holds[scan->brace & (BUSTER_WF_PLACE_DEPTHS - 1u)];
    const bool level = scan->paren == scan->parens[scan->brace & (BUSTER_WF_PLACE_DEPTHS - 1u)];
    bool block = false;
    if (scan->tag == 0u && level && around == WF_PLACE_FILE)
    {
        block = !scan->assigned && (last == WF_TOK_RPAREN || last == WF_TOK_SEMI);
    }
    else if (scan->tag == 0u && level && around != WF_PLACE_LIST)
    {
        block = last == WF_TOK_LBRACE || last == WF_TOK_RBRACE || last == WF_TOK_SEMI || last == WF_TOK_COLON || last == WF_TOK_KW_ELSE ||
                last == WF_TOK_KW_DO || (last == WF_TOK_RPAREN && scan->header_closed);
    }
    return scan->tag == 0u && last == WF_TOK_LPAREN ? WF_PLACE_VALUE : block ? WF_PLACE_BLOCK : WF_PLACE_LIST;
}

// Whether the token of kind NEXT behind a declarator's parentheses begins the declaration of an old-style parameter.
static inline bool wf_place_is_old_style(uint8_t next)
{
    return next != WF_TOK_SEMI && next != WF_TOK_COMMA && next != WF_TOK_ASSIGN && next != WF_TOK_LBRACE && next != WF_TOK_LPAREN && next != WF_TOK_RPAREN &&
           next != WF_TOK_LBRACKET && next != WF_TOK_COLON && next != WF_TOK_KW_ATTRIBUTE && next != WF_TOK_KW_ASM && next != WF_TOK_EOF;
}

// Goes over a token of kind K, which isn't a pragma, before one of kind NEXT.
BUSTER_WF_COLD_END
static void wf_place_step_cold(WfPlaceScan* scan, uint8_t k, uint8_t next)
{
    const uint32_t mask = BUSTER_WF_PLACE_DEPTHS - 1u;
    const bool attribute = k == WF_TOK_KW_ATTRIBUTE || (k == WF_TOK_LPAREN && scan->last == WF_TOK_KW_ATTRIBUTE);
    const bool inside = scan->paren > scan->tag_paren; // an attribute of the tag
    bool boundary = false;
    bool header_closed = false;
    uint8_t tag = scan->tag != 0u && (attribute || inside) ? scan->tag : 0u;
    if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION || k == WF_TOK_KW_ENUM)
    {
        scan->tag_paren = tag == 0u ? scan->paren : scan->tag_paren;
        tag = tag == 0u ? 1u : tag;
    }
    else if (k == WF_TOK_IDENT && tag == 0u)
    {
        tag = scan->tag == 1u ? 2u : 0u;
    }
    else if (k == WF_TOK_LBRACE)
    {
        const WfPlaceBraces holds = wf_place_braces_cold(scan);
        scan->brace += 1u;
        scan->holds[scan->brace & mask] = (uint8_t)holds;
        scan->parens[scan->brace & mask] = (uint8_t)scan->paren;
        boundary = holds != WF_PLACE_LIST;
        tag = 0u;
    }
    else if (k == WF_TOK_RBRACE)
    {
        boundary = scan->brace != 0u && scan->holds[scan->brace & mask] == WF_PLACE_BLOCK;
        scan->brace -= scan->brace != 0u ? 1u : 0u;
        scan->assigned = scan->assigned && !(boundary && scan->brace == 0u);
        scan->old_style = scan->old_style && !(boundary && scan->brace == 0u);
    }
    else if (k == WF_TOK_SEMI)
    {
        const bool level = scan->paren == scan->parens[scan->brace & mask];
        boundary = level && scan->holds[scan->brace & mask] != WF_PLACE_LIST && !(scan->brace == 0u && scan->old_style);
        scan->assigned = scan->assigned && !(level && scan->brace == 0u);
    }
    else if (k == WF_TOK_LPAREN)
    {
        scan->paren += 1u;
        scan->header[scan->paren & mask] = scan->last == WF_TOK_KW_IF || scan->last == WF_TOK_KW_WHILE || scan->last == WF_TOK_KW_FOR || scan->last == WF_TOK_KW_SWITCH;
        scan->parameters[scan->paren & mask] = scan->last == WF_TOK_IDENT || scan->last == WF_TOK_RPAREN;
    }
    else if (k == WF_TOK_RPAREN)
    {
        const bool parameters = scan->parameters[scan->paren & mask];
        header_closed = scan->header[scan->paren & mask];
        scan->paren -= scan->paren != 0u ? 1u : 0u;
        scan->old_style = scan->old_style || (scan->brace == 0u && scan->paren == 0u && parameters && !scan->assigned && wf_place_is_old_style(next));
    }
    else if (k == WF_TOK_ASSIGN)
    {
        scan->assigned = scan->assigned || (scan->brace == 0u && scan->paren == 0u);
    }
    scan->tag = tag;
    scan->last = k;
    scan->header_closed = header_closed;
    scan->boundary = boundary;
}

// Whether lowering takes a pragma's token here, before a token of kind NEXT. One before an `else`, or a `while` that may be a `do`'s, would
// part a statement, one before a `}` can part a label from its end, and an old-style definition's body can follow a `;`.
static inline bool wf_place_is_here(const WfPlaceScan* scan, uint8_t next)
{
    return scan->boundary && next != WF_TOK_KW_ELSE && next != WF_TOK_KW_WHILE && next != WF_TOK_RBRACE && !(scan->brace == 0u && next == WF_TOK_LBRACE);
}

static inline bool wf_is_allow_pragma(uint8_t kind, uint32_t code)
{
    return kind == WF_TOK_PRAGMA_PACK && (code & (BUSTER_WF_PRAGMA_WEAK_BIT | BUSTER_WF_PRAGMA_VIS_BIT)) == 0u && (code & BUSTER_WF_PRAGMA_ALLOW_BIT) != 0u;
}

// Whether the tile has a token of `#pragma GCC diagnostic`. Most that have a pragma at all have another one, `#pragma pack` or `#pragma STDC`.
BUSTER_WF_COLD_END
static bool wf_has_allow_pragma_cold(const WfTile* tile)
{
    const __m512i v_pragma = _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK);
    bool found = false;
    for (uint32_t i = 0u; i < tile->count && !found; i += 64u)
    {
        const uint64_t in = _bzhi_u64(~UINT64_C(0), tile->count - i < 64u ? tile->count - i : 64u);
        for (uint64_t rest = _mm512_mask_cmpeq_epi8_mask(in, _mm512_maskz_loadu_epi8(in, tile->kind + i), v_pragma); rest != 0u && !found; rest &= rest - 1u)
        {
            const uint32_t p = i + (uint32_t)__builtin_ctzll(rest);
            found = wf_is_allow_pragma(tile->kind[p], tile->data[p]);
        }
    }
    return found;
}

// Moves the tokens of `#pragma GCC diagnostic` in the tile, whose tokens keep their count, to where lowering takes them. Returns whether one
// has moved. The tile starts between two declarations, or in the middle of a long initializer (wf_try_begin_stream_init_cold).
BUSTER_WF_COLD_END
static bool wf_place_pragmas_cold(WfEngine* eng)
{
    WfTile* const tile = eng->tile;
    uint8_t* const kinds = tile->kind;
    uint32_t* const datas = tile->data;
    const uint32_t count = tile->count;
    const bool inside = eng->stream_init.active;
    WfPlaceScan scan = {
        .last = inside ? WF_TOK_COMMA : WF_TOK_SEMI,
        .assigned = inside,
        .boundary = !inside,
    };
    uint32_t in_force = (uint32_t)eng->pragma_pack >> BUSTER_WF_PRAGMA_ALLOW_SHIFT;
    uint32_t wanted = in_force;
    uint32_t held = 0u; // tokens that have been taken out so far
    uint32_t place = BUSTER_WF_NO_PLACE; // the last one, in the tokens written
    uint32_t w = 0u;
    uint32_t follows = 0u; // the next token from i on that isn't a pragma's
    bool moved = false;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        while (follows < count && (follows < i || kinds[follows] == WF_TOK_PRAGMA_PACK))
        {
            follows += 1u;
        }
        const uint8_t k = kinds[i];
        const uint32_t data = datas[i];
        const uint8_t next = follows < count ? kinds[follows] : (uint8_t)WF_TOK_EOF;
        const bool here = wf_place_is_here(&scan, next);
        if (wf_is_allow_pragma(k, data))
        {
            wanted = data & BUSTER_WF_ALLOW_ALL;
            held += 1u;
        }
        for (; here && held != 0u; held -= 1u)
        {
            kinds[w] = WF_TOK_PRAGMA_PACK;
            datas[w] = BUSTER_WF_PRAGMA_ALLOW_BIT | wanted;
            w += 1u;
            in_force = wanted;
        }
        place = here ? w : place;
        if (!wf_is_allow_pragma(k, data))
        {
            const uint32_t added = wanted & ~in_force;
            if (added != 0u && k != WF_TOK_RBRACE)
            {
                in_force |= added;
                if (place != BUSTER_WF_NO_PLACE)
                {
                    memmove(kinds + place + 1u, kinds + place, w - place);
                    memmove(datas + place + 1u, datas + place, (size_t)(w - place) * sizeof(datas[0]));
                    kinds[place] = WF_TOK_PRAGMA_PACK;
                    datas[place] = BUSTER_WF_PRAGMA_ALLOW_BIT | in_force;
                    place += 1u;
                    w += 1u;
                    held -= 1u;
                }
                else
                {
                    eng->pragma_pack |= (uint8_t)(added << BUSTER_WF_PRAGMA_ALLOW_SHIFT); // in the initializer that is being read
                }
                moved = true;
            }
            moved = moved || held != 0u;
            kinds[w] = k;
            datas[w] = data;
            w += 1u;
            if (k != WF_TOK_PRAGMA_PACK)
            {
                uint32_t after = i + 1u;
                while (after < count && kinds[after] == WF_TOK_PRAGMA_PACK)
                {
                    after += 1u;
                }
                wf_place_step_cold(&scan, k, after < count ? kinds[after] : (uint8_t)WF_TOK_EOF);
            }
        }
    }
    for (; held != 0u; held -= 1u)
    {
        kinds[w] = WF_TOK_PRAGMA_PACK;
        datas[w] = BUSTER_WF_PRAGMA_ALLOW_BIT | wanted;
        w += 1u;
    }
    return moved;
}
