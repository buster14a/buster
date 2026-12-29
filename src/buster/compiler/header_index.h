// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the lexer and the interner need of compiler/header_index.c: the declarations of headers that wait for their names.
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_HX_FILTER_WORDS 2048u
#define BUSTER_WF_HX_CLASSES 256u
#define BUSTER_WF_HX_TYPES 512u
#define BUSTER_WF_HX_MAX_ITEMS 65535u
#define BUSTER_WF_HX_MAX_RUNS 8192u
#define BUSTER_WF_HX_MAX_NEED 32768u
#define BUSTER_WF_HX_ITEM_TOKENS 448u
#define BUSTER_WF_HX_TOKENS 65536u
#define BUSTER_WF_HX_PAST 1024u
#define BUSTER_WF_HX_DEPENDS 48u

#define BUSTER_WF_HX_CODE 0x20000000u    // a code of this file (engine.h has those of the pragmas)
#define BUSTER_WF_HX_CODE_KIND 0x3c000000u
#define BUSTER_WF_HX_PLACE 0x20000000u   // from here on wait the items from this number on
#define BUSTER_WF_HX_RUN 0x24000000u     // the same for a run with functions, by its number: they get their places among the kept functions
#define BUSTER_WF_HX_FUNCTION 0x28000000u // the function behind it is this item
#define BUSTER_WF_HX_BEHIND 0x2c000000u  // ... and ends before it
#define BUSTER_WF_HX_TYPE 0x30000000u    // this identifier has to be a typedef's name
#define BUSTER_WF_HX_NUMBER 0x03ffffffu

#define BUSTER_WF_HX_IS_FUNCTION 0x80000000u // in WfHxItem.macros
#define BUSTER_WF_HX_IS_TYPE 0x40000000u
#define BUSTER_WF_HX_MACROS 0x000fffffu
#define BUSTER_WF_HX_NOTE 0x80000000u    // in WfLateDef.len: the note is a declaration's, and end is its item

typedef struct WfHxItem WfHxItem;
struct WfHxItem
{
    uint32_t start;     // its text, and once it was read its tokens in WfHx.kinds and how many
    uint32_t end;
    uint32_t macros;    // how many macros there were
    uint32_t functions; // the waiting functions before it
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

typedef struct WfHxWord WfHxWord;
struct WfHxWord
{
    uint64_t first; // eight bytes from a name's start, zeros behind a shorter one
    uint64_t last;  // the eight bytes before its end
};

enum WfHxClassKind : uint8_t
{
    WF_HX_NAME,  // no macro
    WF_HX_EMPTY, // nothing
    WF_HX_GONE,  // attributes: as if it weren't there
    WF_HX_ONE,   // one token
    WF_HX_CALL,  // attributes, behind which its list of arguments goes, too
    WF_HX_STOP,  // what uses it can't wait
};

typedef struct WfHxClass WfHxClass;
struct WfHxClass
{
    WfHxWord word;
    uint32_t len;
    uint32_t at;      // where the name stands
    uint8_t kind;
    uint8_t token;    // WF_HX_ONE's
    uint8_t commas;   // WF_HX_CALL's
    bool more;        // ... or as many more as there are
    bool call;        // a macro with parameters: without a `(` behind it the name stands for itself
};

// A macro that a waiting declaration may use and that was undefined: the declarations from its number on up to this one saw it.
typedef struct WfHxPast WfHxPast;
struct WfHxPast
{
    uint32_t id;
    uint32_t mid;
    uint32_t until;
    uint32_t now; // what the identifier has while it has this one back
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
    uint32_t stand_in;   // the identifier that stands for an argument (wf_hx_class_cold)
    uint32_t stat_stays;
    uint32_t stat_unknown;
    uint32_t stat_taken;
    bool filtered;       // filter has every macro
    bool open;           // the stream's last token is a place
    bool again;          // a name that a waiting declaration depends on changed
    uint32_t change;
    uint32_t past_count;
    uint32_t tokens;     // in kinds and data
    WfHxPast past[BUSTER_WF_HX_PAST];
    WfHxClass classes[BUSTER_WF_HX_CLASSES];
    WfHxClass types[BUSTER_WF_HX_TYPES];
    uint64_t filter[BUSTER_WF_HX_FILTER_WORDS]; // the names that are or were macros, two bits in a word each, and wf_hx_stop_words
    uint64_t watch[BUSTER_WF_MAX_IDENTS / 64u]; // identifiers that a macro of a waiting declaration has or stands for
    uint64_t needed[(BUSTER_WF_HX_MAX_ITEMS + 1u) / 64u];
    uint32_t need[BUSTER_WF_HX_MAX_NEED];
    WfHxRun runs[BUSTER_WF_HX_MAX_RUNS];
    uint32_t place_at[BUSTER_WF_HX_MAX_RUNS];
    WfHxPlan plans[BUSTER_WF_HX_MAX_RUNS];
    WfHxItem items[BUSTER_WF_HX_MAX_ITEMS + 1u];
    uint8_t kinds[BUSTER_WF_HX_TOKENS + BUSTER_WF_TILE_SLACK] __attribute__((aligned(64)));
    uint32_t data[BUSTER_WF_HX_TOKENS + BUSTER_WF_TILE_SLACK] __attribute__((aligned(64)));
};

#define BUSTER_WF_HX_MULTIPLIER UINT64_C(0xa6681e7b0bd57f47)

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

typedef struct WfHxKey WfHxKey;
struct WfHxKey
{
    WfHxWord word;
    uint64_t hash;
};

// A name's first and last eight bytes, which with its length are all of a name of up to 16.
static inline __attribute__((always_inline)) WfHxKey wf_hx_key(const uint8_t* name, uint32_t len)
{
    const uint32_t head = len < 8u ? len : 8u;
    const uint64_t keep = _bzhi_u64(~UINT64_C(0), head * 8u);
    WfHxKey key;
    memcpy(&key.word.first, name, 8u);
    memcpy(&key.word.last, name + len - head, 8u);
    key.word.first &= keep;
    key.word.last &= keep;
    key.hash = ((key.word.first ^ ((key.word.last << 23) | (key.word.last >> 41))) + len) * BUSTER_WF_HX_MULTIPLIER;
    return key;
}

static inline __attribute__((always_inline)) WfHxClass* wf_hx_class_slot(WfHx* hx, uint64_t hash)
{
    return &hx->classes[(hash >> 24) & (BUSTER_WF_HX_CLASSES - 1u)];
}

static inline __attribute__((always_inline)) void wf_hx_filter_add(WfHx* hx, const uint8_t* name, uint32_t len)
{
    const WfHxKey key = wf_hx_key(name, len);
    hx->filter[(key.hash >> 44) & (BUSTER_WF_HX_FILTER_WORDS - 1u)] |= (UINT64_C(1) << ((key.hash >> 38) & 63u)) | (UINT64_C(1) << ((key.hash >> 32) & 63u));
    wf_hx_class_slot(hx, key.hash)->len = 0u; // it may have said that the name is no macro
}

static inline __attribute__((always_inline)) bool wf_hx_may_be_macro(const WfHx* hx, const uint8_t* name, uint32_t len)
{
    const uint64_t hash = wf_hx_key(name, len).hash;
    const uint64_t bits = hx->filter[(hash >> 44) & (BUSTER_WF_HX_FILTER_WORDS - 1u)];
    return ((bits >> ((hash >> 38) & 63u)) & (bits >> ((hash >> 32) & 63u)) & 1u) != 0u;
}

// NAME becomes a macro, now or when it is used.
static inline __attribute__((always_inline)) void wf_hx_note_macro(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    if (eng->hx_on && eng->hx->filtered)
    {
        wf_hx_filter_add(eng->hx, name, len);
    }
}

// Identifier ID gets a definition. When a macro of a waiting declaration depends on it, the unit is compiled again.
static inline void wf_hx_note_change(WfEngine* eng, uint32_t id)
{
    if (eng->hx_on && BUSTER_UNLIKELY(((eng->hx->watch[id >> 6] >> (id & 63u)) & 1u) != 0u))
    {
        eng->hx->again = true;
        eng->hx->change = id;
        wf_fail_cold(eng, "a macro of waiting declarations changed");
    }
}

// Identifier ID loses its definition. The declarations that waited before may need it.
BUSTER_WF_WARM_FE
static void wf_hx_note_undef_cold(WfEngine* eng, uint32_t id)
{
    WfHx* const hx = eng->hx;
    if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u)
    {
        if (hx->past_count < BUSTER_WF_HX_PAST)
        {
            hx->past[hx->past_count] = (WfHxPast){ .id = id, .mid = eng->macro_of_ident[id], .until = eng->macro_count };
            hx->past_count += 1u;
            hx->watch[id >> 6] &= ~(UINT64_C(1) << (id & 63u)); // a new definition is another macro
            memset(hx->classes, 0, sizeof(hx->classes));
        }
        else
        {
            hx->again = true;
            wf_fail_cold(eng, "too many macros of waiting declarations changed");
        }
    }
}

static inline void wf_hx_note_undef(WfEngine* eng, uint32_t id)
{
    if (eng->hx_on && BUSTER_UNLIKELY(((eng->hx->watch[id >> 6] >> (id & 63u)) & 1u) != 0u))
    {
        wf_hx_note_undef_cold(eng, id);
    }
}

// A pragma that changes objects leaves CODE in the stream. A function waits only where no `#pragma pack` holds, and what waits has the default
// visibility: where a pragma gives another one, the unit is compiled again.
BUSTER_WF_WARM_FE
static void wf_hx_note_pragma_cold(WfEngine* eng, uint32_t code)
{
    const uint32_t op = code >> 16;
    const uint8_t value = (code & 0xffffu) != 0xffffu ? (uint8_t)code : eng->hx_pack;
    if ((code & BUSTER_WF_PRAGMA_VIS_BIT) != 0u)
    {
        eng->hx->again = true;
        wf_fail_cold(eng, "a visibility for waiting declarations");
    }
    else if ((code & BUSTER_WF_PRAGMA_WEAK_BIT) == 0u && op <= 2u)
    {
        if (op == 1u)
        {
            eng->hx_packs[eng->hx_pack_n & 15u] = eng->hx_pack;
            eng->hx_pack_n += 1u;
            eng->hx_pack = value;
        }
        else if (op == 2u)
        {
            eng->hx_pack_n -= eng->hx_pack_n != 0u ? 1u : 0u;
            eng->hx_pack = (code & 0xffffu) != 0xffffu ? value : eng->hx_packs[eng->hx_pack_n & 15u];
        }
        else
        {
            eng->hx_pack = value;
        }
    }
}

static inline void wf_hx_note_pragma(WfEngine* eng, uint32_t code)
{
    if (BUSTER_UNLIKELY(eng->hx_on))
    {
        wf_hx_note_pragma_cold(eng, code);
    }
}

BUSTER_WF_WARM_FE static uint32_t wf_hx_stretch(WfEngine* eng, uint32_t count, bool parts);
BUSTER_WF_WARM_FE static void wf_hx_claim_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash);
BUSTER_WF_WARM_FE static void wf_hx_apply_cold(WfEngine* eng, uint32_t code);
static inline bool wf_hx_here(const WfEngine* eng);
