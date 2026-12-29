// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the lexer, the interner and the preprocessor need of compiler/header_index.c: the declarations of headers that wait for their names.
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_HX_FILTER_WORDS 2048u
#define BUSTER_WF_HX_KNOWN_WORDS 256u
#define BUSTER_WF_HX_CLASSES 128u
#define BUSTER_WF_HX_TEXTS 128u
#define BUSTER_WF_HX_FORMS 32u
#define BUSTER_WF_HX_ARGS 6u
#define BUSTER_WF_HX_NAMES 6u
#define BUSTER_WF_HX_AFFIX 16u
#define BUSTER_WF_HX_PASTED 32u
#define BUSTER_WF_HX_USES 64u
#define BUSTER_WF_HX_PAST 2048u
#define BUSTER_WF_HX_MAX_ITEMS 65535u
#define BUSTER_WF_HX_MAX_RUNS 8192u
#define BUSTER_WF_HX_MAX_NEED 8192u
#define BUSTER_WF_HX_ITEM_TOKENS 448u
#define BUSTER_WF_HX_TOKENS 65536u

#define BUSTER_WF_HX_CODE 0x20000000u    // a code of this file (engine.h has those of the pragmas)
#define BUSTER_WF_HX_CODE_KIND 0x3c000000u
#define BUSTER_WF_HX_PLACE 0x20000000u   // from here on wait the items from this number on
#define BUSTER_WF_HX_RUN 0x24000000u     // the same for a run with functions, by its number: they get their places among the kept functions
#define BUSTER_WF_HX_FUNCTION 0x28000000u // the function behind it is this item
#define BUSTER_WF_HX_BEHIND 0x2c000000u  // ... and ends before it
#define BUSTER_WF_HX_TYPE 0x30000000u    // this identifier has to be a typedef's name
#define BUSTER_WF_HX_NUMBER 0x03ffffffu

#define BUSTER_WF_HX_NOTE 0x80000000u    // in WfLateDef.len: the note is a declaration's, and end is its item

typedef struct WfHxItem WfHxItem;
struct WfHxItem
{
    uint32_t start;     // its text, and once it was read its tokens in WfHx.kinds and how many
    uint32_t end;
    uint16_t macros;    // how many macros there were
    uint16_t clock;     // the names that macros depend on had changed so often
    uint32_t functions; // the waiting functions before it, twice, and 1 for a function
};

typedef struct WfHxRun WfHxRun;
struct WfHxRun
{
    uint32_t item;
    uint32_t items;     // the first item behind it
    uint32_t function;  // how many waiting functions are before it
    uint32_t functions; // ... and in it
    uint32_t base;      // the first one's place among the kept functions
};

// What wf_hx_fill_cold does at one place of the tile.
typedef struct WfHxPlan WfHxPlan;
struct WfHxPlan
{
    uint32_t first; // its items
    uint32_t last;
    uint32_t from;  // the tokens behind it
    uint32_t n;
    uint32_t to;    // where the needed ones of the items go,
    uint32_t more;  // with how many tokens, before those
    uint32_t run;
};

// What a name means that may be a macro's.
enum WfHxClassKind : uint8_t
{
    WF_HX_NAME,  // no macro
    WF_HX_ONE,   // one token
    WF_HX_EMPTY, // nothing
    WF_HX_GONE,  // attributes: as if it weren't there
    WF_HX_CALL,  // attributes, behind which its list of arguments goes, too
    WF_HX_EXPR,  // an expression in parentheses around its arguments
    WF_HX_STOP,  // what uses it can't wait
};

typedef struct WfHxClass WfHxClass;
struct WfHxClass
{
    uint64_t key;
    uint64_t uses;    // the identifiers that it depends on, a bit each by the low six bits of their numbers
    uint32_t at;      // where the name stands
    uint32_t len;
    uint8_t kind;
    uint8_t token;    // WF_HX_ONE's
    uint8_t commas;   // WF_HX_CALL's and WF_HX_EXPR's
    bool more;        // ... or as many more as there are
    bool call;        // a macro with parameters: without a `(` behind it the name stands for itself
};

// The kinds of a macro call's arguments.
enum WfHxArg : uint8_t
{
    WF_HX_ARG_NONE,  // it has no token
    WF_HX_ARG_NAME,  // a name
    WF_HX_ARG_GROUP, // parentheses with a function's parameters
    WF_HX_ARG_TEXT,  // something else, which has to be the same text each time
};

// A name that a macro makes of one of its arguments.
enum WfHxMade : uint8_t
{
    WF_HX_MADE_DECLARED,
    WF_HX_MADE_PLAIN, // it only comes up on the way, and must be no macro's
    WF_HX_MADE_EMPTY, // ... and has to be a macro that stands for nothing
};

typedef struct WfHxName WfHxName;
struct WfHxName
{
    uint8_t before[BUSTER_WF_HX_AFFIX];
    uint8_t behind[BUSTER_WF_HX_AFFIX];
    uint8_t before_len;
    uint8_t behind_len;
    uint8_t arg;
    uint8_t made;
};

// How a macro is used that stands for declarations: what it was given, and which names it made of that.
typedef struct WfHxForm WfHxForm;
struct WfHxForm
{
    uint64_t uses;
    uint32_t len;  // the macro's name
    uint32_t at;
    uint32_t args;
    uint32_t names; // 0: what it stands for can't wait
    uint32_t tail_at; // the text between the call and its `;`
    uint32_t tail_len;
    uint32_t arg_at[BUSTER_WF_HX_ARGS]; // a text's
    uint32_t arg_len[BUSTER_WF_HX_ARGS];
    uint8_t arg_kind[BUSTER_WF_HX_ARGS];
    WfHxName name[BUSTER_WF_HX_NAMES];
};

typedef struct WfHx WfHx;
struct WfHx
{
    uint32_t count;      // items, numbered from 1
    uint32_t functions;
    uint32_t need_count;
    uint32_t run_count;
    uint32_t places;     // codes among the tile's tokens and those behind the lexer
    uint32_t named;      // identifiers up to it were asked whether they are `__builtin_f`
    uint32_t kept;       // eng->inl_def_count behind BUSTER_WF_HX_FUNCTION
    uint8_t pack;        // ... and eng->pragma_pack
    bool filtered;       // filter has every macro
    bool open;           // the stream's last token is a place
    bool learning;       // the names that are pasted are kept
    uint32_t stand_ins;  // the identifiers that stand for arguments, one behind the other
    uint32_t pasted_count;
    uint32_t pasted[BUSTER_WF_HX_PASTED];
    uint32_t clock;
    uint32_t at_clock;   // the macros of the names in past_id are those of this time
    uint32_t past_count;
    uint32_t form_count;
    uint32_t tokens;     // in kinds and data
    uint32_t stat_stays;
    uint32_t stat_taken;
    uint32_t stat_learned;
    uint64_t form_key[BUSTER_WF_HX_FORMS] __attribute__((aligned(64)));
    uint64_t text_uses[BUSTER_WF_HX_TEXTS] __attribute__((aligned(64)));
    uint8_t text_len[BUSTER_WF_HX_TEXTS] __attribute__((aligned(64))); // the length and 1
    uint8_t text_says[BUSTER_WF_HX_TEXTS] __attribute__((aligned(64)));
    uint64_t known[BUSTER_WF_HX_KNOWN_WORDS]; // the names on which something here depends, two bits in a word each
    uint8_t texts[BUSTER_WF_HX_TEXTS][64] __attribute__((aligned(64)));
    WfHxClass classes[BUSTER_WF_HX_CLASSES];
    WfHxForm forms[BUSTER_WF_HX_FORMS];
    uint64_t filter[BUSTER_WF_HX_FILTER_WORDS]; // the names that are or were macros, and those of wf_hx_stop_words
    // The macros of known names, each from one time up to another.
    uint32_t past_id[BUSTER_WF_HX_PAST] __attribute__((aligned(64)));
    uint32_t past_mid[BUSTER_WF_HX_PAST] __attribute__((aligned(64)));
    uint32_t past_from[BUSTER_WF_HX_PAST] __attribute__((aligned(64)));
    uint32_t past_until[BUSTER_WF_HX_PAST] __attribute__((aligned(64)));
    uint64_t asked[(BUSTER_WF_HX_MAX_ITEMS + 1u) / 64u];  // items that were named and not read yet
    uint64_t taken[(BUSTER_WF_HX_MAX_ITEMS + 1u) / 64u];  // ... and all that were named
    uint64_t needed[(BUSTER_WF_HX_MAX_ITEMS + 1u) / 64u]; // those that go into the next tile
    uint32_t need[BUSTER_WF_HX_MAX_NEED];
    WfHxRun runs[BUSTER_WF_HX_MAX_RUNS];
    uint32_t place_at[BUSTER_WF_HX_MAX_RUNS];
    WfHxPlan plans[BUSTER_WF_HX_MAX_RUNS];
    WfHxItem items[BUSTER_WF_HX_MAX_ITEMS + 1u];
    uint8_t kinds[BUSTER_WF_HX_TOKENS + BUSTER_WF_TILE_SLACK] __attribute__((aligned(64)));
    uint32_t data[BUSTER_WF_HX_TOKENS + BUSTER_WF_TILE_SLACK] __attribute__((aligned(64)));
};

#define BUSTER_WF_HX_MULTIPLIER UINT64_C(0xf2a74de452e6b439)

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

typedef struct WfHxKey WfHxKey;
struct WfHxKey
{
    uint64_t key;  // a name's last eight bytes, or all of a shorter one, with its length: up to eight bytes no two names have the same
    uint64_t hash;
};

// What a word of eight bytes before a name's end has to be shifted by, to lose the bytes in front of the name.
static const uint8_t wf_hx_shift[256] = { 0u, 56u, 48u, 40u, 32u, 24u, 16u, 8u };

static inline __attribute__((always_inline)) WfHxKey wf_hx_key(const uint8_t* name, uint32_t len)
{
    uint64_t last;
    memcpy(&last, name + len - 8, sizeof(last));
    WfHxKey key;
    key.key = (last >> wf_hx_shift[len & 255u]) ^ len;
    key.hash = key.key * BUSTER_WF_HX_MULTIPLIER;
    return key;
}

static inline __attribute__((always_inline)) uint64_t wf_hx_filter_bits(uint64_t hash)
{
    return (UINT64_C(1) << ((hash >> 47) & 63u)) | (UINT64_C(1) << ((hash >> 41) & 63u));
}

static inline __attribute__((always_inline)) bool wf_hx_filter_has(const WfHx* hx, uint64_t hash)
{
    const uint64_t bits = hx->filter[hash >> 53];
    return ((bits >> ((hash >> 47) & 63u)) & (bits >> ((hash >> 41) & 63u)) & 1u) != 0u;
}

static inline __attribute__((always_inline)) uint64_t* wf_hx_known_word(WfHx* hx, uint64_t hash)
{
    return &hx->known[(hash >> 33) & (BUSTER_WF_HX_KNOWN_WORDS - 1u)];
}

static inline __attribute__((always_inline)) uint64_t wf_hx_known_bits(uint64_t hash)
{
    return (UINT64_C(1) << ((hash >> 27) & 63u)) | (UINT64_C(1) << ((hash >> 21) & 63u));
}

static inline __attribute__((always_inline)) bool wf_hx_is_known(WfHx* hx, uint64_t hash)
{
    const uint64_t bits = wf_hx_known_bits(hash);
    return (*wf_hx_known_word(hx, hash) & bits) == bits;
}

static inline __attribute__((always_inline)) WfHxClass* wf_hx_class_slot(WfHx* hx, uint64_t hash)
{
    return &hx->classes[(hash >> 34) & (BUSTER_WF_HX_CLASSES - 1u)];
}

static inline __attribute__((always_inline)) void wf_hx_filter_add(WfHx* hx, uint64_t hash)
{
    hx->filter[hash >> 53] |= wf_hx_filter_bits(hash);
    wf_hx_class_slot(hx, hash)->len = 0u; // it may have said that the name is no macro
}

BUSTER_WF_WARM_FE static void wf_hx_note_known_cold(WfEngine* eng, uint32_t id, uint32_t mid, bool undefined);
BUSTER_WF_WARM_FE static void wf_hx_note_pragma_cold(WfEngine* eng, uint32_t code);
BUSTER_WF_WARM_FE static uint32_t wf_hx_stretch(WfEngine* eng, uint32_t count, bool parts);
BUSTER_WF_WARM_FE static void wf_hx_claim_cold(WfEngine* eng, uint32_t len, uint32_t hash);
BUSTER_WF_WARM_FE static void wf_hx_apply_cold(WfEngine* eng, uint32_t code);
static inline bool wf_hx_here(const WfEngine* eng);

// NAME gets a #define that waits for its first use.
static inline __attribute__((always_inline)) void wf_hx_note_late(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    if (eng->hx_on && eng->hx->filtered)
    {
        const uint64_t hash = wf_hx_key(name, len).hash;
        wf_hx_filter_add(eng->hx, hash);
        if (BUSTER_UNLIKELY(wf_hx_is_known(eng->hx, hash)))
        {
            wf_hx_note_known_cold(eng, 0u, 0u, false);
        }
    }
}

// Identifier ID, NAME, becomes macro MID, or its macro gets another definition (MID is 0).
static inline __attribute__((always_inline)) void wf_hx_note_macro(WfEngine* eng, uint32_t id, uint32_t mid, const uint8_t* name, uint32_t len)
{
    if (eng->hx_on && eng->hx->filtered)
    {
        const uint64_t hash = wf_hx_key(name, len).hash;
        wf_hx_filter_add(eng->hx, hash);
        if (BUSTER_UNLIKELY(wf_hx_is_known(eng->hx, hash)))
        {
            wf_hx_note_known_cold(eng, id, mid, false);
        }
    }
}

// Whether identifier ID, whose macro MID gets another definition, is to take a new number: a declaration that waits may need the old one. A mode that
// compares the two leaves them in one place.
static inline bool wf_hx_keeps_macro(WfEngine* eng, uint32_t id, uint32_t mid)
{
    const bool keeps = mid != 0u && eng->hx_on && eng->hx->count != 0u && !eng->pp_strict_ansi && wf_hx_is_known(eng->hx, wf_hx_key(wf_ident_ptr(eng, id), eng->ident_str_len[id]).hash);
    if (BUSTER_UNLIKELY(keeps))
    {
        wf_hx_note_known_cold(eng, id, mid, true);
    }
    return keeps;
}

// Identifier ID loses its definition.
static inline void wf_hx_note_undef(WfEngine* eng, uint32_t id)
{
    if (eng->hx_on && eng->hx->filtered && ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u &&
        wf_hx_is_known(eng->hx, wf_hx_key(wf_ident_ptr(eng, id), eng->ident_str_len[id]).hash))
    {
        wf_hx_note_known_cold(eng, id, eng->macro_of_ident[id], true);
    }
}

// Two names were pasted to identifier ID.
static inline void wf_hx_note_paste(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(eng->hx_on) && eng->hx->learning)
    {
        WfHx* const hx = eng->hx;
        hx->pasted[hx->pasted_count < BUSTER_WF_HX_PASTED ? hx->pasted_count : 0u] = id;
        hx->pasted_count += 1u;
    }
}

static inline void wf_hx_note_pragma(WfEngine* eng, uint32_t code)
{
    if (BUSTER_UNLIKELY(eng->hx_on))
    {
        wf_hx_note_pragma_cold(eng, code);
    }
}
