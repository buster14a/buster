// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft: the cache a recorded compile leaves behind (docs/commands/graft.md).
//
// One index file per unit and command line, written once by the recording compile and patched in place by later
// ones, beside a copy of the unit's object. The index holds, by section:
//   FILES, SEGS   every file the compile read, cut into segments that tile it: the bytes of each function body, and
//                 the bytes between bodies. Each segment has its length, a 128-bit hash and its newline count.
//   ITEMS         one record per top-level item: what it declared and used, its text after preprocessing, and the
//                 lengths of what it added to each section of the object.
//   NAMES         every identifier, with the items that declare it, its macro history and its symbol.
//   MACROS        every #define and #undef that ran, with the clock value that orders it against the bodies.
//   SYMS          the object's symbols in the order the engine created them.
#ifndef BUSTER_C_WAVEFRONT_GRAFT_CACHE_C
#define BUSTER_C_WAVEFRONT_GRAFT_CACHE_C

#include <immintrin.h>
#include <sys/stat.h>

#define WFG_CACHE_MAGIC UINT64_C(0x3254464152474657)
#define WFG_CACHE_VERSION 7u

#define WFG_UNIT_NO_SPLICE 0x0001u   // the object cannot be patched by function: see the reason bits
#define WFG_UNIT_HAS_TIME 0x0002u    // __DATE__ or __TIME__ was expanded
#define WFG_UNIT_HAS_COUNTER 0x0004u // __COUNTER__ was expanded
#define WFG_UNIT_HAS_TLS 0x0008u     // thread-local sections: kept as they are, a target may not add to them
#define WFG_UNIT_R_TILING 0x0100u    // function symbols do not tile .text in lowering order
#define WFG_UNIT_R_ALIAS 0x0200u     // symbol aliases
#define WFG_UNIT_R_PRAGMA 0x0400u    // push_macro, pop_macro or a pragma this prototype does not know
#define WFG_UNIT_R_DYN 0x0800u       // a dynamic builtin expanded at an unknown place
#define WFG_UNIT_R_TLS 0x1000u       // thread-local sections
#define WFG_UNIT_R_LAYOUT 0x2000u    // a section's bytes are not the sum of the items' recorded ranges
#define WFG_UNIT_R_RELOC 0x4000u     // text relocations are not ordered by offset
#define WFG_UNIT_R_RECORDER 0x8000u  // the recorder ran out of room
#define WFG_UNIT_R_ESCAPE 0x10000u   // a branch lands outside its own function: a body the parser did not understand

#define WFG_FILE_MAIN 0x1u
#define WFG_FILE_HAS_LINE 0x2u // a #line directive ran in it
#define WFG_FILE_MULTI 0x4u    // read more than once

#define WFG_SEG_DYN_LINE 0x1u // __LINE__ expanded in a segment that is not a body

#define WFG_NO_ITEM UINT32_MAX

enum
{
    WFG_S_FILES = 0,
    WFG_S_SEGS,
    WFG_S_ITEMS,
    WFG_S_IDS,
    WFG_S_NAMES,
    WFG_S_NAME_HT,
    WFG_S_DEF_ITEMS,
    WFG_S_MACROS,
    WFG_S_MACRO_ORDER,
    WFG_S_SYMS,
    WFG_S_LEAKS,
    WFG_S_TEXT,
    WFG_S_COUNT,
};

typedef struct WfgSection WfgSection;
struct WfgSection
{
    uint64_t off;
    uint64_t count;
    uint64_t cap;
};

typedef struct WfgHeader WfgHeader;
struct WfgHeader
{
    uint64_t magic;
    uint32_t version;
    uint32_t unit_flags;
    WfgHash key;
    uint64_t total_size;
    uint32_t dirty;
    uint32_t generation;
    int64_t time_pin;
    uint64_t obj_size;
    WfgHash obj_hash;
    uint64_t out_dev;
    uint64_t out_ino;
    int64_t out_mtime_ns;
    int64_t out_ctime_ns;
    uint64_t out_size;
    uint32_t text_size;
    uint32_t rodata_size;
    uint32_t data_size;
    uint32_t bss_size;
    uint32_t nrel;
    uint32_t ndrel;
    uint32_t nsym;
    uint32_t inline_emitted;
    WfgSection sec[WFG_S_COUNT];
};

typedef struct WfgFile WfgFile;
struct WfgFile
{
    uint32_t path_off;
    uint32_t path_len;
    uint32_t seg0;
    uint32_t seg_n;
    uint64_t size;
    int64_t mtime_ns;
    uint64_t ino;
    uint64_t dev;
    uint32_t flags;
    uint32_t pad;
};

typedef struct WfgSeg WfgSeg;
struct WfgSeg
{
    WfgHash hash;
    uint32_t len;
    uint32_t item;
    uint32_t nl;
    uint32_t flags;
};

typedef struct WfgItem WfgItem;
struct WfgItem
{
    uint32_t kind;
    uint32_t flags;
    uint32_t name;
    uint32_t seg;
    uint32_t env_off;
    uint32_t env_len;
    uint32_t use_off;
    uint32_t use_n;
    uint32_t def_off;
    uint32_t def_n;
    uint64_t clock;
    uint32_t pack;
    uint32_t order;
    uint32_t text_len;
    uint32_t nrel;
    uint32_t rod_len;
    uint32_t dat_len;
    uint32_t bss_len;
    uint32_t ndrel;
    uint32_t nsym;
    uint32_t file;
    uint32_t buse_n;
    uint64_t dir_hash;
    uint32_t buse_off; // the names the body's tokens hold, in IDS
    uint32_t pad;
};

// A name some body left changed at file scope, and the item that did it.
typedef struct WfgLeak WfgLeak;
struct WfgLeak
{
    uint32_t item; // UINT32_MAX: not a body (a taint)
    uint32_t name;
    uint32_t kind;  // WFG_LEAK_*
    uint32_t flags; // WFG_LEAK_OPAQUE
    uint64_t hash;
};

typedef struct WfgName WfgName;
struct WfgName
{
    uint32_t str_off;
    uint32_t str_len;
    uint32_t def0;
    uint32_t def_n;
    uint32_t mac0;
    uint32_t mac_n;
    uint32_t sym;
    uint32_t mentions; // how many items name it, in their signature or body
};

typedef struct WfgMacro WfgMacro;
struct WfgMacro
{
    uint64_t clock;
    uint32_t name;
    uint32_t text_off;
    uint32_t text_len;
    uint32_t kind;
};

typedef struct WfgSym WfgSym;
struct WfgSym
{
    uint32_t name;
    uint32_t creator;
    uint32_t elf;
    uint32_t pad;
};

static inline uint32_t wfg_name_hash(const uint8_t* s, uint32_t n)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325) ^ n;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        h = (h ^ s[i]) * UINT64_C(0x100000001b3);
    }
    h ^= h >> 29;
    h *= UINT64_C(0xbf58476d1ce4e5b9);
    h ^= h >> 32;
    return (uint32_t)h;
}

// --- Directive text ------------------------------------------------------------------------------------------------

static inline bool wfg_is_ident_byte(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// From the `#` of a directive to just past the newline that ends it: line splices, comments that run over lines.
BUSTER_WF_COLD
static uint32_t wfg_directive_end(const uint8_t* src, uint32_t off, uint32_t limit)
{
    uint32_t i = off;
    uint32_t end = limit;
    while (i < limit)
    {
        const uint8_t c = src[i];
        if (c == '\\' && i + 1u < limit && src[i + 1u] == '\n') { i += 2u; continue; }
        if (c == '\\' && i + 2u < limit && src[i + 1u] == '\r' && src[i + 2u] == '\n') { i += 3u; continue; }
        if (c == '\n') { end = i + 1u; break; }
        if (c == '/' && i + 1u < limit && src[i + 1u] == '*')
        {
            i += 2u;
            while (i + 1u < limit && !(src[i] == '*' && src[i + 1u] == '/')) i += 1u;
            i = i + 2u <= limit ? i + 2u : limit;
            continue;
        }
        if (c == '"' || c == '\'')
        {
            i += 1u;
            while (i < limit && src[i] != c && src[i] != '\n')
            {
                if (src[i] == '\\' && i + 1u < limit && src[i + 1u] != '\n') i += 1u;
                i += 1u;
            }
            if (i < limit && src[i] == c) i += 1u;
            continue;
        }
        i += 1u;
    }
    return end;
}

#define WFG_DIR_CONDITIONAL 1u
#define WFG_DIR_DEFINE 2u
#define WFG_DIR_UNDEF 3u
#define WFG_DIR_INCLUDE 4u
#define WFG_DIR_LINE 5u
#define WFG_DIR_PRAGMA_OK 6u
#define WFG_DIR_PRAGMA_OTHER 7u
#define WFG_DIR_OTHER 8u
#define WFG_DIR_NULL 9u
#define WFG_DIR_PRAGMA_MACRO 10u

static inline bool wfg_word_is(const uint8_t* s, uint32_t n, const char* w)
{
    return strlen(w) == n && memcmp(s, w, n) == 0;
}

// Classifies the directive whose `#` is at `off`. For a define or an undef, gives the macro's name.
BUSTER_WF_COLD
static uint32_t wfg_directive_kind(const uint8_t* src, uint32_t off, uint32_t end, uint32_t* out_name_off, uint32_t* out_name_len)
{
    uint32_t i = off + 1u;
    while (i < end && (src[i] == ' ' || src[i] == '\t')) i += 1u;
    const uint32_t kw = i;
    while (i < end && wfg_is_ident_byte(src[i])) i += 1u;
    const uint32_t kn = i - kw;
    const uint8_t* const k = src + kw;
    uint32_t kind = WFG_DIR_OTHER;
    *out_name_off = 0u;
    *out_name_len = 0u;
    if (kn == 0u)
    {
        kind = (kw < end && src[kw] != '\n' && src[kw] != '\r') ? WFG_DIR_OTHER : WFG_DIR_NULL;
    }
    else if (wfg_word_is(k, kn, "if") || wfg_word_is(k, kn, "ifdef") || wfg_word_is(k, kn, "ifndef") || wfg_word_is(k, kn, "elif") ||
             wfg_word_is(k, kn, "else") || wfg_word_is(k, kn, "endif") || wfg_word_is(k, kn, "elifdef") || wfg_word_is(k, kn, "elifndef"))
    {
        kind = WFG_DIR_CONDITIONAL;
    }
    else if (wfg_word_is(k, kn, "define") || wfg_word_is(k, kn, "undef"))
    {
        while (i < end && (src[i] == ' ' || src[i] == '\t')) i += 1u;
        const uint32_t ns = i;
        while (i < end && wfg_is_ident_byte(src[i])) i += 1u;
        *out_name_off = ns;
        *out_name_len = i - ns;
        kind = kn == 6u ? WFG_DIR_DEFINE : WFG_DIR_UNDEF;
        if (i == ns) kind = WFG_DIR_OTHER;
    }
    else if (wfg_word_is(k, kn, "include") || wfg_word_is(k, kn, "include_next") || wfg_word_is(k, kn, "import") || wfg_word_is(k, kn, "embed"))
    {
        kind = WFG_DIR_INCLUDE;
    }
    else if (wfg_word_is(k, kn, "line") || (k[0] >= '0' && k[0] <= '9'))
    {
        kind = WFG_DIR_LINE;
    }
    else if (wfg_word_is(k, kn, "pragma"))
    {
        while (i < end && (src[i] == ' ' || src[i] == '\t')) i += 1u;
        const uint32_t ps = i;
        while (i < end && wfg_is_ident_byte(src[i])) i += 1u;
        const uint32_t pn = i - ps;
        const uint8_t* const pw = src + ps;
        kind = WFG_DIR_PRAGMA_OTHER;
        if (wfg_word_is(pw, pn, "push_macro") || wfg_word_is(pw, pn, "pop_macro"))
        {
            // #pragma push_macro("NAME"): the name's history is no longer the #define and #undef lines alone.
            while (i < end && src[i] != '"') i += 1u;
            const uint32_t ns = i + 1u;
            uint32_t ne = ns;
            while (ne < end && wfg_is_ident_byte(src[ne])) ne += 1u;
            if (ns < end && ne > ns)
            {
                *out_name_off = ns;
                *out_name_len = ne - ns;
                kind = WFG_DIR_PRAGMA_MACRO;
            }
        }
        else if (wfg_word_is(pw, pn, "once") || wfg_word_is(pw, pn, "pack") || wfg_word_is(pw, pn, "GCC") || wfg_word_is(pw, pn, "clang") ||
            wfg_word_is(pw, pn, "message") || wfg_word_is(pw, pn, "region") || wfg_word_is(pw, pn, "endregion") ||
            wfg_word_is(pw, pn, "warning") || wfg_word_is(pw, pn, "comment") || wfg_word_is(pw, pn, "STDC") ||
            wfg_word_is(pw, pn, "optimize") || wfg_word_is(pw, pn, "intrinsic") || wfg_word_is(pw, pn, "function"))
        {
            kind = WFG_DIR_PRAGMA_OK;
        }
    }
    return kind;
}

// Walks a body's raw text.
//   Directives: every `#` that only white space and comments precede on its line counts as one, whatever state the
//   text around it is in. Conditionals may stand in a body. #define and #undef lines may stand there too, and
//   their text is hashed so that a later compile can tell they did not change. Anything else gives false.
//   Parentheses: outside comments and literals they must balance whichever branches of the body's conditionals
//   are compiled: every branch ends at the depth its #if stood at, the depth is never negative, and it is zero at
//   the end and at every #define and #undef. An open one could be a macro call that goes on collecting arguments
//   past the body's `}`, into text this path takes to be unchanged.
// (The engine reads no digraphs or trigraphs, so `#` is the only spelling.)
BUSTER_WF_COLD
static bool wfg_body_scan(const uint8_t* p, uint32_t n, uint64_t* out_dir_hash, bool* out_has_define)
{
    bool ok = true;
    int32_t if_depth = 0;
    int32_t paren = 0;
    int32_t pack_depth = 0;
    int32_t if_paren[64];
    int32_t if_pack[64];
    uint32_t line = 0u;
    WfgHash acc = { 0u, 0u };
    bool has_define = false;
    uint32_t i = 0u;
    while (i < n && ok)
    {
        const uint8_t c = p[i];
        if (c == '\n')
        {
            line = i + 1u;
            i += 1u;
        }
        else if (c == '(')
        {
            paren += 1;
            i += 1u;
        }
        else if (c == ')')
        {
            paren -= 1;
            if (paren < 0) ok = false;
            i += 1u;
        }
        else if (c == '"' || c == '\'')
        {
            i += 1u;
            while (i < n && p[i] != c && p[i] != '\n')
            {
                if (p[i] == '\\' && i + 1u < n)
                {
                    i += 1u;
                    if (p[i] == '\n') line = i + 1u;
                }
                i += 1u;
            }
            if (i < n && p[i] == c) i += 1u;
        }
        else if (c == '/' && i + 1u < n && p[i + 1u] == '*')
        {
            i += 2u;
            while (i + 1u < n && !(p[i] == '*' && p[i + 1u] == '/'))
            {
                if (p[i] == '\n') line = i + 1u;
                i += 1u;
            }
            i = i + 2u <= n ? i + 2u : n;
        }
        else if (c == '/' && i + 1u < n && p[i + 1u] == '/')
        {
            while (i < n && p[i] != '\n')
            {
                if (p[i] == '\\' && i + 1u < n && p[i + 1u] == '\n') i += 1u;
                i += 1u;
            }
        }
        else if (c == '#')
        {
            bool candidate = true;
            uint32_t j = line;
            while (j < i && candidate)
            {
                const uint8_t d = p[j];
                if (d == ' ' || d == '\t' || d == '\r' || d == '\f' || d == '\v')
                {
                    j += 1u;
                }
                else
                {
                    // Anything else must be comment text that ends before the `#`.
                    uint32_t k = i;
                    bool closes = false;
                    while (k > j + 1u)
                    {
                        if (p[k - 2u] == '*' && p[k - 1u] == '/')
                        {
                            closes = true;
                            break;
                        }
                        if (p[k - 1u] != ' ' && p[k - 1u] != '\t') break;
                        k -= 1u;
                    }
                    candidate = closes;
                    j = i;
                }
            }
            if (candidate)
            {
                const uint32_t end = wfg_directive_end(p, i, n);
                uint32_t name_off = 0u;
                uint32_t name_len = 0u;
                const uint32_t kind = wfg_directive_kind(p, i, end, &name_off, &name_len);
                if (kind == WFG_DIR_CONDITIONAL)
                {
                    uint32_t w = i + 1u;
                    while (w < end && (p[w] == ' ' || p[w] == '\t')) w += 1u;
                    if (w + 1u < end && p[w] == 'i' && p[w + 1u] == 'f')
                    {
                        if (if_depth >= 64)
                        {
                            ok = false;
                        }
                        else
                        {
                            if_paren[if_depth] = paren;
                            if_pack[if_depth] = pack_depth;
                        }
                        if_depth += 1;
                    }
                    else
                    {
                        // #elif, #else, #endif: the branch that ends here left the depths where it found them.
                        if (if_depth <= 0 || if_depth > 64 || if_paren[if_depth - 1] != paren || if_pack[if_depth - 1] != pack_depth) ok = false;
                        if (w + 4u < end && memcmp(p + w, "endif", 5u) == 0) if_depth -= 1;
                    }
                    if (if_depth < 0) ok = false;
                }
                else if (paren != 0)
                {
                    ok = false;
                }
                else if (kind == WFG_DIR_DEFINE || kind == WFG_DIR_UNDEF)
                {
                    has_define = true;
                    acc = wfg_hash_mix(acc, wfg_hash_bytes(p + i, end - i, NULL));
                }
                else if (kind == WFG_DIR_PRAGMA_OK)
                {
                    // #pragma pack may stand in a body where it leaves the packing as it found it, whatever that
                    // was: every pop closes a push of this body, in the same branch of the body's conditionals.
                    uint32_t w = i + 1u;
                    while (w < end && (p[w] == ' ' || p[w] == '\t')) w += 1u;
                    w += 6u; // "pragma"
                    while (w < end && (p[w] == ' ' || p[w] == '\t')) w += 1u;
                    if (w + 4u <= end && memcmp(p + w, "pack", 4u) == 0 && (w + 4u == end || !wfg_is_ident_byte(p[w + 4u])))
                    {
                        w += 4u;
                        while (w < end && (p[w] == ' ' || p[w] == '\t' || p[w] == '(')) w += 1u;
                        const int32_t floor = if_depth > 0 && if_depth <= 64 ? if_pack[if_depth - 1] : 0;
                        if (w + 4u <= end && memcmp(p + w, "push", 4u) == 0) pack_depth += 1;
                        else if (w + 3u <= end && memcmp(p + w, "pop", 3u) == 0) pack_depth -= 1;
                        else if (pack_depth <= floor) ok = false;
                        if (pack_depth < floor) ok = false;
                    }
                }
                else if (kind == WFG_DIR_OTHER)
                {
                    // #error and #warning hold no state: where one runs, this compile and a full one fail alike.
                    uint32_t w = i + 1u;
                    while (w < end && (p[w] == ' ' || p[w] == '\t')) w += 1u;
                    const bool is_error = w + 5u <= end && memcmp(p + w, "error", 5u) == 0;
                    const bool is_warning = w + 7u <= end && memcmp(p + w, "warning", 7u) == 0;
                    if (!is_error && !is_warning) ok = false;
                }
                else if (kind != WFG_DIR_NULL)
                {
                    ok = false;
                }
                i = end > i ? end : i + 1u;
                line = i;
            }
            else
            {
                i += 1u;
            }
        }
        else
        {
            i += 1u;
        }
    }
    *out_dir_hash = acc.lo;
    *out_has_define = has_define;
    return ok && if_depth == 0 && paren == 0 && pack_depth == 0;
}

// qsort, unless the array is in order already (the recorder logs most things in the order they are wanted).
BUSTER_WF_COLD
static void wfg_sort(void* base, size_t n, size_t size, int (*cmp)(const void*, const void*))
{
    bool sorted = true;
    const uint8_t* const p = (const uint8_t*)base;
    for (size_t i = 1u; i < n && sorted; i += 1u) sorted = cmp(p + (i - 1u) * size, p + i * size) <= 0;
    if (!sorted) qsort(base, n, size, cmp);
}

// --- Building the index from a recording ----------------------------------------------------------------------------

typedef struct WfgOut WfgOut;
struct WfgOut
{
    WfgHeader h;
    WfgBuf sec[WFG_S_COUNT];
    uint32_t elem[WFG_S_COUNT];
    bool failed;
    const char* fail_reason;
};

typedef struct WfgArenaFile WfgArenaFile;
struct WfgArenaFile
{
    uint32_t start;
    uint32_t end;
    uint32_t path_off;
    uint32_t path_len;
    uint32_t pushes;
    uint32_t index;
};

typedef struct WfgDirInfo WfgDirInfo;
struct WfgDirInfo
{
    uint32_t off;
    uint32_t end;
    uint32_t kind;
    uint32_t name_off;
    uint32_t name_len;
    uint32_t pad;
    uint64_t clock;
};

static int wfg_cmp_arena_file(const void* a, const void* b)
{
    const WfgArenaFile* const x = (const WfgArenaFile*)a;
    const WfgArenaFile* const y = (const WfgArenaFile*)b;
    return x->start < y->start ? -1 : (x->start > y->start ? 1 : 0);
}

static int wfg_cmp_dir_info(const void* a, const void* b)
{
    const WfgDirInfo* const x = (const WfgDirInfo*)a;
    const WfgDirInfo* const y = (const WfgDirInfo*)b;
    return x->off < y->off ? -1 : (x->off > y->off ? 1 : 0);
}

static int wfg_cmp_dyn(const void* a, const void* b)
{
    const WfgRecDyn* const x = (const WfgRecDyn*)a;
    const WfgRecDyn* const y = (const WfgRecDyn*)b;
    return x->off < y->off ? -1 : (x->off > y->off ? 1 : 0);
}

static int wfg_cmp_u32_pair(const void* a, const void* b)
{
    const uint32_t* const x = (const uint32_t*)a;
    const uint32_t* const y = (const uint32_t*)b;
    int r = x[0] < y[0] ? -1 : (x[0] > y[0] ? 1 : 0);
    if (r == 0) r = x[1] < y[1] ? -1 : (x[1] > y[1] ? 1 : 0);
    return r;
}

static inline uint32_t wfg_file_of(const WfgArenaFile* files, uint32_t n, uint32_t off)
{
    uint32_t lo = 0u;
    uint32_t hi = n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) >> 1;
        if (files[mid].start <= off) lo = mid + 1u;
        else hi = mid;
    }
    uint32_t r = UINT32_MAX;
    if (lo != 0u && off < files[lo - 1u].end) r = lo - 1u;
    return r;
}

static inline uint32_t wfg_lower_bound_dir(const WfgDirInfo* d, uint32_t n, uint32_t off)
{
    uint32_t lo = 0u;
    uint32_t hi = n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) >> 1;
        if (d[mid].off < off) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
}

static inline uint32_t wfg_lower_bound_dyn(const WfgRecDyn* d, uint32_t n, uint32_t off)
{
    uint32_t lo = 0u;
    uint32_t hi = n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) >> 1;
        if (d[mid].off < off) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
}

static inline void* wfg_out_push(WfgOut* o, uint32_t s, const void* src, uint64_t bytes)
{
    WfgBuf* const b = &o->sec[s];
    void* r = NULL;
    if (b->used + bytes <= b->cap)
    {
        r = b->p + b->used;
        if (src != NULL && bytes != 0u) memcpy(r, src, (size_t)bytes);
        b->used += bytes;
    }
    else if (!o->failed)
    {
        o->failed = true;
        o->fail_reason = "graft index section exhausted";
    }
    return r;
}

static inline uint32_t wfg_out_text(WfgOut* o, const void* src, uint32_t n)
{
    const uint32_t off = (uint32_t)o->sec[WFG_S_TEXT].used;
    (void)wfg_out_push(o, WFG_S_TEXT, src, n);
    return off;
}

static inline uint32_t wfg_align16(uint32_t v)
{
    return (v + 15u) & ~15u;
}

// Scratch for building one index: zeroed like a fresh mapping, given back when the next index is begun.
static uint8_t* wfg_tmp_base;
static uint64_t wfg_tmp_used;

BUSTER_WF_COLD
static void* wfg_tmp(uint64_t bytes)
{
    const uint64_t cap = UINT64_C(16) << 30;
    void* r = NULL;
    if (wfg_tmp_base == NULL) wfg_tmp_base = (uint8_t*)wfg_reserve(cap);
    const uint64_t need = (bytes + 63u) & ~UINT64_C(63);
    if (wfg_tmp_base != NULL && wfg_tmp_used + need <= cap)
    {
        r = wfg_tmp_base + wfg_tmp_used;
        wfg_tmp_used += need;
        memset(r, 0, (size_t)need);
    }
    return r;
}

BUSTER_WF_COLD
static bool wfg_out_create(WfgOut* o)
{
    static const uint32_t elem[WFG_S_COUNT] = {
        [WFG_S_FILES] = sizeof(WfgFile),       [WFG_S_SEGS] = sizeof(WfgSeg),     [WFG_S_ITEMS] = sizeof(WfgItem),
        [WFG_S_IDS] = sizeof(uint32_t),        [WFG_S_NAMES] = sizeof(WfgName),   [WFG_S_NAME_HT] = sizeof(uint32_t),
        [WFG_S_DEF_ITEMS] = sizeof(uint32_t),  [WFG_S_MACROS] = sizeof(WfgMacro), [WFG_S_MACRO_ORDER] = sizeof(uint32_t),
        [WFG_S_SYMS] = sizeof(WfgSym),         [WFG_S_LEAKS] = sizeof(WfgLeak),   [WFG_S_TEXT] = 1u,
    };
    // The buffers are kept from one index to the next (a batch builds one per unit).
    uint8_t* kept[WFG_S_COUNT];
    for (uint32_t s = 0u; s < WFG_S_COUNT; s += 1u) kept[s] = o->sec[s].p;
    memset(o, 0, sizeof(*o));
    bool ok = true;
    for (uint32_t s = 0u; s < WFG_S_COUNT; s += 1u)
    {
        o->elem[s] = elem[s];
        o->sec[s].cap = UINT64_C(1) << 30;
        o->sec[s].p = kept[s] != NULL ? kept[s] : (uint8_t*)wfg_reserve(o->sec[s].cap);
        if (o->sec[s].p == NULL) ok = false;
    }
    wfg_tmp_used = 0u;
    return ok;
}

// Turns a finished recording into the index's sections. `eng` is as the compile left it.
BUSTER_WF_COLD
static bool wfg_finalize(WfEngine* eng, WfgOut* o)
{
    WfGraft* const g = eng->graft;
    const uint8_t* const src = eng->src;
    uint32_t unit_flags = 0u;
    if (g->failed) unit_flags |= WFG_UNIT_R_RECORDER;
    if (g->escape_count != 0u || g->depth_faults != 0u) unit_flags |= WFG_UNIT_R_ESCAPE;
    if (g->dyn_unknown != 0u) unit_flags |= WFG_UNIT_R_DYN;
    if (eng->sym_alias_count != 0u) unit_flags |= WFG_UNIT_R_ALIAS;
    if (eng->tdata_used != 0u || eng->tbss_used != 0u) unit_flags |= WFG_UNIT_HAS_TLS;
    if (eng->cli_include_count != 0u) unit_flags |= WFG_UNIT_R_PRAGMA;

    // Names: every identifier of the compile keeps its id; the spellings are one block of TEXT.
    const uint32_t nnames = eng->ident_count + 1u;
    const uint32_t pool_off = wfg_out_text(o, eng->str_pool, eng->str_pool_used);
    WfgName* const names = (WfgName*)wfg_out_push(o, WFG_S_NAMES, NULL, (uint64_t)nnames * sizeof(WfgName));
    uint32_t ht_cap = 1024u;
    while (ht_cap < (nnames + 4096u) * 2u) ht_cap <<= 1;
    uint32_t* const ht = (uint32_t*)wfg_out_push(o, WFG_S_NAME_HT, NULL, (uint64_t)ht_cap * sizeof(uint32_t));
    if (names == NULL || ht == NULL) return false;
    memset(names, 0, (size_t)nnames * sizeof(WfgName));
    memset(ht, 0, (size_t)ht_cap * sizeof(uint32_t));
    for (uint32_t id = 1u; id < nnames; id += 1u)
    {
        names[id].str_off = pool_off + eng->ident_str_off[id];
        names[id].str_len = eng->ident_str_len[id];
        uint32_t slot = wfg_name_hash(eng->str_pool + eng->ident_str_off[id], eng->ident_str_len[id]) & (ht_cap - 1u);
        while (ht[slot] != 0u) slot = (slot + 1u) & (ht_cap - 1u);
        ht[slot] = id;
    }

    // Files, by where they sit in the source arena: the unit's own, every file the engine keeps for reuse, and every
    // other file it opened (it keeps none for a file reached by #include_next, which is how the compiler's stdint.h
    // and limits.h reach the C library's).
    uint32_t nfiles = eng->vfs_count + 1u;
    WfgArenaFile* const af = (WfgArenaFile*)wfg_tmp((uint64_t)(nfiles + eng->hdr_cache_count) * sizeof(WfgArenaFile));
    if (af == NULL) return false;
    af[0] = (WfgArenaFile){
        .start = eng->inc_stack[0].src_start,
        .end = eng->inc_stack[0].src_start + (uint32_t)eng->src_len,
        .path_off = eng->inc_stack[0].file_path_off,
        .path_len = eng->inc_stack[0].file_path_len,
        .pushes = 1u,
        .index = 0u,
    };
    for (uint32_t v = 0u; v < eng->vfs_count; v += 1u)
    {
        const WfVfsEntry* const ve = &eng->vfs_entries[v];
        af[v + 1u] = (WfgArenaFile){
            .start = ve->src_start,
            .end = ve->src_end,
            .path_off = ve->path_off,
            .path_len = ve->path_len,
            .pushes = 0u,
            .index = v + 1u,
        };
    }
    for (uint32_t hc = 0u; hc < eng->hdr_cache_count; hc += 1u)
    {
        const WfHdrCacheEntry* const ce = &eng->hdr_cache[hc];
        bool known = false;
        for (uint32_t k = 0u; k < nfiles && !known; k += 1u) known = af[k].start == ce->src_start;
        if (!known)
        {
            af[nfiles] = (WfgArenaFile){
                .start = ce->src_start,
                .end = ce->src_end,
                .path_off = ce->path_off,
                .path_len = ce->path_len,
                .pushes = 0u,
                .index = nfiles,
            };
            nfiles += 1u;
        }
    }
    wfg_sort(af, nfiles, sizeof(WfgArenaFile), wfg_cmp_arena_file);
    for (uint32_t s = 1u; s < g->seg_count; s += 1u)
    {
        if (g->segs[s].depth > g->segs[s - 1u].depth)
        {
            const uint32_t f = wfg_file_of(af, nfiles, g->segs[s].arena_start);
            if (f != UINT32_MAX && g->segs[s].arena_start == af[f].start) af[f].pushes += 1u;
        }
    }

    // Directives, by offset: where each ends, what it is, and the macro history.
    WfgDirInfo* const dirs = (WfgDirInfo*)wfg_tmp((uint64_t)(g->dir_count + 1u) * sizeof(WfgDirInfo));
    if (dirs == NULL) return false;
    uint32_t* const file_flags = (uint32_t*)wfg_tmp((uint64_t)nfiles * sizeof(uint32_t));
    if (file_flags == NULL) return false;
    uint32_t nmacros = 0u;
    for (uint32_t d = 0u; d < g->dir_count; d += 1u)
    {
        const uint32_t off = g->dirs[d].off;
        const uint32_t f = wfg_file_of(af, nfiles, off);
        // A directive in no known file cannot be read back: nothing of this unit is then compiled alone.
        if (f == UINT32_MAX) unit_flags |= WFG_UNIT_NO_SPLICE;
        const uint32_t limit = f != UINT32_MAX ? af[f].end : off + 1u;
        const uint32_t end = wfg_directive_end(src, off, limit);
        uint32_t name_off = 0u;
        uint32_t name_len = 0u;
        const uint32_t kind = wfg_directive_kind(src, off, end, &name_off, &name_len);
        dirs[d] = (WfgDirInfo){ .off = off, .end = end, .kind = kind, .name_off = name_off, .name_len = name_len, .clock = g->dirs[d].clock };
        if (kind == WFG_DIR_LINE && f != UINT32_MAX) file_flags[f] |= WFG_FILE_HAS_LINE;
        if (kind == WFG_DIR_PRAGMA_OTHER)
        {
            unit_flags |= WFG_UNIT_R_PRAGMA;
            if (getenv("WFG_DEBUG") != NULL) fprintf(stderr, "wfg: pragma other: %.*s\n", (int)(end - off > 80u ? 80u : end - off), (const char*)(src + off));
        }
        if (kind == WFG_DIR_DEFINE || kind == WFG_DIR_UNDEF) nmacros += 1u;
    }
    // Macro events stay in clock order, which is the order they were logged in.
    WfgMacro* const macros = (WfgMacro*)wfg_out_push(o, WFG_S_MACROS, NULL, (uint64_t)nmacros * sizeof(WfgMacro));
    uint32_t* const mac_pairs = (uint32_t*)wfg_tmp((uint64_t)(nmacros + 1u) * 2u * sizeof(uint32_t));
    if (macros == NULL || mac_pairs == NULL) return false;
    uint32_t mi = 0u;
    for (uint32_t d = 0u; d < g->dir_count; d += 1u)
    {
        if (dirs[d].kind == WFG_DIR_PRAGMA_MACRO)
        {
            uint32_t slot = wfg_name_hash(src + dirs[d].name_off, dirs[d].name_len) & (ht_cap - 1u);
            while (ht[slot] != 0u)
            {
                const uint32_t cand = ht[slot];
                const WfgName* const all_names = (const WfgName*)o->sec[WFG_S_NAMES].p;
                if (all_names[cand].str_len == dirs[d].name_len &&
                    memcmp(o->sec[WFG_S_TEXT].p + all_names[cand].str_off, src + dirs[d].name_off, dirs[d].name_len) == 0)
                {
                    const WfgLeak lk = { .item = UINT32_MAX, .name = cand, .kind = WFG_LEAK_TAINT, .flags = WFG_LEAK_OPAQUE, .hash = 0u };
                    (void)wfg_out_push(o, WFG_S_LEAKS, &lk, sizeof(lk));
                    break;
                }
                slot = (slot + 1u) & (ht_cap - 1u);
            }
        }
        if (dirs[d].kind == WFG_DIR_DEFINE || dirs[d].kind == WFG_DIR_UNDEF)
        {
            uint32_t id = 0u;
            uint32_t slot = wfg_name_hash(src + dirs[d].name_off, dirs[d].name_len) & (ht_cap - 1u);
            while (ht[slot] != 0u)
            {
                const uint32_t cand = ht[slot];
                if (names[cand].str_len == dirs[d].name_len &&
                    memcmp(o->sec[WFG_S_TEXT].p + names[cand].str_off, src + dirs[d].name_off, dirs[d].name_len) == 0)
                {
                    id = cand;
                    break;
                }
                slot = (slot + 1u) & (ht_cap - 1u);
            }
            if (id == 0u)
            {
                // A name the engine never interned (an #undef of something unseen): it joins the table here.
                WfgName nn;
                memset(&nn, 0, sizeof(nn));
                nn.str_off = wfg_out_text(o, src + dirs[d].name_off, dirs[d].name_len);
                nn.str_len = dirs[d].name_len;
                (void)wfg_out_text(o, "", 1u);
                id = (uint32_t)(o->sec[WFG_S_NAMES].used / sizeof(WfgName));
                (void)wfg_out_push(o, WFG_S_NAMES, &nn, sizeof(nn));
                uint32_t ins = wfg_name_hash(src + dirs[d].name_off, dirs[d].name_len) & (ht_cap - 1u);
                while (ht[ins] != 0u) ins = (ins + 1u) & (ht_cap - 1u);
                ht[ins] = id;
            }
            uint32_t text_off = 0u;
            uint32_t text_len = 0u;
            if (dirs[d].kind == WFG_DIR_DEFINE)
            {
                text_len = dirs[d].end - dirs[d].off;
                text_off = wfg_out_text(o, src + dirs[d].off, text_len);
                if (text_len == 0u || src[dirs[d].end - 1u] != '\n')
                {
                    (void)wfg_out_text(o, "\n", 1u);
                    text_len += 1u;
                }
            }
            macros[mi] = (WfgMacro){
                .clock = dirs[d].clock,
                .name = id,
                .text_off = text_off,
                .text_len = text_len,
                .kind = dirs[d].kind == WFG_DIR_DEFINE ? 1u : 2u,
            };
            mac_pairs[mi * 2u] = id;
            mac_pairs[mi * 2u + 1u] = mi;
            mi += 1u;
        }
    }
    wfg_sort(mac_pairs, nmacros, 2u * sizeof(uint32_t), wfg_cmp_u32_pair);
    uint32_t* const mac_order = (uint32_t*)wfg_out_push(o, WFG_S_MACRO_ORDER, NULL, (uint64_t)nmacros * sizeof(uint32_t));
    if (mac_order == NULL) return false;
    for (uint32_t k = 0u; k < nmacros; k += 1u)
    {
        const uint32_t id = mac_pairs[k * 2u];
        mac_order[k] = mac_pairs[k * 2u + 1u];
        if (id != 0u)
        {
            WfgName* const all_names = (WfgName*)o->sec[WFG_S_NAMES].p;
            if (all_names[id].mac_n == 0u) all_names[id].mac0 = k;
            all_names[id].mac_n += 1u;
        }
    }
    // A check on the log itself: what the directives say about each name at the end of the unit must be what the
    // engine holds. A #define or #undef that never reached the log (a file the recorder could not see) shows here,
    // and nothing of the unit is then compiled alone. Names that #pragma push_macro or pop_macro touched are left
    // out (they are refused one by one), and a name defined with no directive must be predefined or from -D.
    {
        const WfgName* const all_names = (const WfgName*)o->sec[WFG_S_NAMES].p;
        const WfgLeak* const taints = (const WfgLeak*)o->sec[WFG_S_LEAKS].p;
        const uint32_t ntaints = (uint32_t)(o->sec[WFG_S_LEAKS].used / sizeof(WfgLeak));
        uint32_t disagree = 0u;
        for (uint32_t id = 1u; id < eng->ident_count; id += 1u)
        {
            const bool defined = ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u;
            const WfgName* const nm = &all_names[id];
            bool ok = true;
            if (nm->mac_n != 0u)
            {
                ok = (macros[mac_order[nm->mac0 + nm->mac_n - 1u]].kind == 1u) == defined;
            }
            else if (defined)
            {
                ok = (id < 64u * (uint32_t)(sizeof(wf_baked_is_macro_bits) / sizeof(wf_baked_is_macro_bits[0])) &&
                      ((wf_baked_is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ||
                     (g->defined_at_begin != NULL && ((g->defined_at_begin[id >> 6] >> (id & 63u)) & 1u) != 0u);
                const uint8_t* const str = eng->str_pool + eng->ident_str_off[id];
                const uint32_t len = eng->ident_str_len[id];
                for (uint32_t k = 0u; k < eng->cli_define_count && !ok; k += 1u)
                {
                    const char* const d = eng->cli_defines[k];
                    ok = strncmp(d, (const char*)str, len) == 0 && (d[len] == '\0' || d[len] == '=' || d[len] == '(');
                }
                if (!ok && len == 15u && memcmp(str, "__STRICT_ANSI__", 15u) == 0) ok = eng->pp_strict_ansi;
            }
            for (uint32_t k = 0u; k < ntaints && !ok; k += 1u) ok = taints[k].kind == WFG_LEAK_TAINT && taints[k].name == id;
            if (!ok)
            {
                disagree += 1u;
                if (getenv("WFG_DEBUG") != NULL)
                {
                    fprintf(stderr, "wfg: macro %.*s: the engine has it %s, the log %s\n", (int)eng->ident_str_len[id],
                            (const char*)(eng->str_pool + eng->ident_str_off[id]), defined ? "defined" : "undefined",
                            nm->mac_n != 0u ? "says otherwise" : "has no directive for it");
                }
            }
        }
        if (disagree != 0u) unit_flags |= WFG_UNIT_NO_SPLICE;
    }
    wfg_sort(dirs, g->dir_count, sizeof(WfgDirInfo), wfg_cmp_dir_info);
    wfg_sort(g->dyns, g->dyn_count, sizeof(WfgRecDyn), wfg_cmp_dyn);
    for (uint32_t d = 0u; d < g->dyn_count; d += 1u)
    {
        if (g->dyns[d].kind == 3u) unit_flags |= WFG_UNIT_HAS_COUNTER;
        if (g->dyns[d].kind == 4u || g->dyns[d].kind == 5u) unit_flags |= WFG_UNIT_HAS_TIME;
    }
    if (g->time_used) unit_flags |= WFG_UNIT_HAS_TIME;

    // Items.
    const uint32_t nitems = g->item_count;
    WfgItem* const items = (WfgItem*)wfg_out_push(o, WFG_S_ITEMS, NULL, (uint64_t)nitems * sizeof(WfgItem));
    if (items == NULL) return false;
    (void)wfg_out_push(o, WFG_S_IDS, g->ids.p, g->ids.used);
    const uint32_t env_base = wfg_out_text(o, g->env.p, (uint32_t)g->env.used);
    uint32_t* const item_file = (uint32_t*)wfg_tmp((uint64_t)(nitems + 1u) * sizeof(uint32_t));
    uint32_t* const last_rb = (uint32_t*)wfg_tmp((uint64_t)nfiles * sizeof(uint32_t));
    uint32_t* const def_pairs = (uint32_t*)wfg_tmp((uint64_t)(g->ids.used / 4u + 1u) * 2u * sizeof(uint32_t));
    if (item_file == NULL || last_rb == NULL || def_pairs == NULL) return false;
    uint32_t ndef_pairs = 0u;
    uint32_t inline_emitted = 0u;
    for (uint32_t i = 0u; i < nitems; i += 1u)
    {
        const WfgRecItem* const r = &g->items[i];
        WfgItem it;
        memset(&it, 0, sizeof(it));
        it.kind = r->kind;
        it.flags = r->flags;
        it.name = r->name_id;
        it.seg = WFG_NO_ITEM;
        it.env_off = env_base + r->env_off;
        it.env_len = r->env_len;
        it.use_off = r->use_off;
        it.use_n = r->use_n;
        it.buse_off = r->body_use_off;
        it.buse_n = r->body_use_n;
        {
            // One mention per item for each name its signature or body holds.
            const uint32_t* const all_ids = (const uint32_t*)g->ids.p;
            WfgName* const all_names = (WfgName*)o->sec[WFG_S_NAMES].p;
            const uint32_t epoch = ++g->seen_epoch;
            for (uint32_t k = 0u; k < r->use_n; k += 1u)
            {
                const uint32_t id = all_ids[r->use_off + k];
                if (id < nnames && g->seen[id] != epoch) { g->seen[id] = epoch; all_names[id].mentions += 1u; }
            }
            for (uint32_t k = 0u; k < r->body_use_n; k += 1u)
            {
                const uint32_t id = all_ids[r->body_use_off + k];
                if (id < nnames && g->seen[id] != epoch) { g->seen[id] = epoch; all_names[id].mentions += 1u; }
            }
        }
        it.def_off = r->def_off;
        it.def_n = r->def_n;
        it.pack = r->pack;
        it.order = r->kind == WFG_ITEM_INLINE ? (r->emit_seq != UINT32_MAX ? nitems + r->emit_seq : UINT32_MAX) : i;
        it.file = UINT32_MAX;
        if (r->kind == WFG_ITEM_INLINE && r->emit_seq != UINT32_MAX) inline_emitted += 1u;
        item_file[i] = UINT32_MAX;
        const bool emits = r->kind == WFG_ITEM_FUNC || (r->kind == WFG_ITEM_INLINE && r->emit_seq != UINT32_MAX);
        if (emits && r->fn_sym != 0u && r->fn_sym < eng->sym_count)
        {
            it.text_len = eng->syms[r->fn_sym].size;
        }
        if (r->kind != WFG_ITEM_INLINE || r->emit_seq != UINT32_MAX)
        {
            it.rod_len = r->rod1 - r->rod0;
            it.dat_len = r->dat1 != r->dat0 ? r->dat1 - wfg_align16(r->dat0) : 0u;
            it.bss_len = r->bss1 != r->bss0 ? r->bss1 - wfg_align16(r->bss0) : 0u;
            it.ndrel = r->drel1 - r->drel0;
            it.nsym = r->sym1 - r->sym0;
        }
        if (r->kind == WFG_ITEM_FUNC || r->kind == WFG_ITEM_INLINE)
        {
            // A body can be cut out of its file only when both braces are raw bytes of one file read once, outside
            // any directive, after the body before it.
            const uint32_t f = wfg_file_of(af, nfiles, r->lbrace_off);
            bool regular = f != UINT32_MAX && wfg_file_of(af, nfiles, r->rbrace_off) == f && r->lbrace_off < r->rbrace_off &&
                           src[r->lbrace_off] == '{' && src[r->rbrace_off] == '}' && af[f].pushes == 1u;
            if (regular)
            {
                const uint32_t dl = wfg_lower_bound_dir(dirs, g->dir_count, r->lbrace_off + 1u);
                if (dl != 0u && dirs[dl - 1u].end > r->lbrace_off) regular = false;
                const uint32_t dr = wfg_lower_bound_dir(dirs, g->dir_count, r->rbrace_off + 1u);
                if (dr != 0u && dirs[dr - 1u].end > r->rbrace_off) regular = false;
                for (uint32_t d = dl; d < dr && d < g->dir_count; d += 1u)
                {
                    if (dirs[d].kind == WFG_DIR_DEFINE || dirs[d].kind == WFG_DIR_UNDEF) it.flags |= WFG_F_DIR_DEFINE;
                    else if (dirs[d].kind != WFG_DIR_CONDITIONAL && dirs[d].kind != WFG_DIR_NULL && dirs[d].kind != WFG_DIR_PRAGMA_OK) it.flags |= WFG_F_DIRECTIVE;
                }
                // The body's text is walked here only when it holds a `#`: without one it has no directive, and
                // whether its parentheses balance is asked when it becomes a target (its text is at hand then).
                bool has_define = false;
                const uint32_t body_len = r->rbrace_off + 1u - r->lbrace_off;
                if (memchr(src + r->lbrace_off, '#', body_len) != NULL && !wfg_body_scan(src + r->lbrace_off, body_len, &it.dir_hash, &has_define))
                {
                    it.flags |= WFG_F_DIRECTIVE;
                }
                if (has_define) it.flags |= WFG_F_DIR_DEFINE;
                if (last_rb[f] != 0u && r->lbrace_off <= last_rb[f]) regular = false;
            }
            if (regular)
            {
                last_rb[f] = r->rbrace_off;
                item_file[i] = f;
                it.file = af[f].index;
                const WfgRecSeg* cs = NULL;
                for (uint32_t s = g->seg_count; s > 0u; s -= 1u)
                {
                    const WfgRecSeg* const c = &g->segs[s - 1u];
                    if (c->arena_start <= r->lbrace_off && r->lbrace_off < c->arena_end && c->arena_start >= af[f].start &&
                        c->arena_start < af[f].end)
                    {
                        cs = c;
                        break;
                    }
                }
                if (cs != NULL) it.clock = cs->clock_base + (uint64_t)(r->lbrace_off - cs->arena_start);
                else regular = false;
            }
            if (regular)
            {
                const uint32_t y0 = wfg_lower_bound_dyn(g->dyns, g->dyn_count, r->lbrace_off);
                for (uint32_t y = y0; y < g->dyn_count && g->dyns[y].off <= r->rbrace_off; y += 1u)
                {
                    const uint32_t k = g->dyns[y].kind;
                    if (k == 1u) it.flags |= WFG_F_LINE;
                    else if (k == 3u) it.flags |= WFG_F_COUNTER;
                    else if (k == 4u || k == 5u) it.flags |= WFG_F_TIME;
                }
            }
            else
            {
                it.flags |= WFG_F_IRREGULAR;
                item_file[i] = UINT32_MAX;
                it.file = UINT32_MAX;
            }
        }
        items[i] = it;
        const uint32_t* const ids = (const uint32_t*)g->ids.p;
        for (uint32_t k = 0u; k < r->def_n; k += 1u)
        {
            def_pairs[ndef_pairs * 2u] = ids[r->def_off + k];
            def_pairs[ndef_pairs * 2u + 1u] = i;
            ndef_pairs += 1u;
        }
    }
    wfg_sort(def_pairs, ndef_pairs, 2u * sizeof(uint32_t), wfg_cmp_u32_pair);
    uint32_t* const def_items = (uint32_t*)wfg_out_push(o, WFG_S_DEF_ITEMS, NULL, (uint64_t)ndef_pairs * sizeof(uint32_t));
    if (def_items == NULL) return false;
    for (uint32_t k = 0u; k < ndef_pairs; k += 1u)
    {
        const uint32_t id = def_pairs[k * 2u];
        def_items[k] = def_pairs[k * 2u + 1u];
        if (id < nnames)
        {
            if (names[id].def_n == 0u) names[id].def0 = k;
            names[id].def_n += 1u;
        }
    }

    // Lowering order: the items in order, then the deferred inline bodies as they were emitted. In that order the
    // function symbols must tile .text, and each section must be the items' ranges end to end.
    const uint32_t norder = nitems + inline_emitted;
    uint32_t* const order = (uint32_t*)wfg_tmp((uint64_t)(norder + 1u) * sizeof(uint32_t));
    if (order == NULL) return false;
    for (uint32_t i = 0u; i < norder; i += 1u) order[i] = UINT32_MAX;
    for (uint32_t i = 0u; i < nitems; i += 1u)
    {
        if (items[i].order != UINT32_MAX && items[i].order < norder) order[items[i].order] = i;
    }
    uint32_t text_cur = 0u;
    uint32_t rod_cur = 0u;
    uint32_t dat_cur = 0u;
    uint32_t bss_cur = 0u;
    uint32_t rel_cur = 0u;
    uint32_t drel_cur = 0u;
    uint32_t sym_cur = 1u;
    bool rel_sorted = true;
    for (uint32_t r = 1u; r < eng->reloc_count; r += 1u)
    {
        if (eng->relocs[r].offset < eng->relocs[r - 1u].offset) rel_sorted = false;
    }
    if (!rel_sorted) unit_flags |= WFG_UNIT_R_RELOC;
    for (uint32_t oi = 0u; oi < norder; oi += 1u)
    {
        const uint32_t i = order[oi];
        if (i == UINT32_MAX) continue;
        const WfgRecItem* const r = &g->items[i];
        WfgItem* const it = &items[i];
        if (it->text_len != 0u || (r->fn_sym != 0u && (r->kind == WFG_ITEM_FUNC || r->kind == WFG_ITEM_INLINE)))
        {
            if (eng->syms[r->fn_sym].value != text_cur) unit_flags |= WFG_UNIT_R_TILING;
            const uint32_t t1 = text_cur + it->text_len;
            uint32_t n = 0u;
            while (rel_cur + n < eng->reloc_count && eng->relocs[rel_cur + n].offset < t1) n += 1u;
            it->nrel = n;
            rel_cur += n;
            text_cur = t1;
        }
        if (r->rod0 != rod_cur || r->drel0 != drel_cur || r->sym0 != sym_cur) unit_flags |= WFG_UNIT_R_LAYOUT;
        if (r->dat0 != dat_cur || r->bss0 != bss_cur) unit_flags |= WFG_UNIT_R_LAYOUT;
        rod_cur = r->rod1;
        dat_cur = r->dat1;
        bss_cur = r->bss1;
        drel_cur = r->drel1;
        sym_cur = r->sym1;
    }
    if (text_cur != eng->text_used || rel_cur != eng->reloc_count) unit_flags |= WFG_UNIT_R_TILING;
    if (rod_cur != eng->rodata_used || dat_cur != eng->data_used || bss_cur != eng->bss_used || drel_cur != eng->data_reloc_count)
    {
        unit_flags |= WFG_UNIT_R_LAYOUT;
    }

    // Symbols, in creation order.
    const uint32_t nsym = eng->sym_count;
    WfgSym* const syms = (WfgSym*)wfg_out_push(o, WFG_S_SYMS, NULL, (uint64_t)nsym * sizeof(WfgSym));
    if (syms == NULL) return false;
    for (uint32_t s = 0u; s < nsym; s += 1u)
    {
        syms[s] = (WfgSym){ .name = s != 0u ? g->sym_ident[s] : 0u, .creator = WFG_NO_ITEM, .elf = s != 0u ? eng->sym_remap[s] : 0u };
        if (s != 0u && g->sym_ident[s] != 0u && g->sym_ident[s] < nnames) names[g->sym_ident[s]].sym = s;
    }
    for (uint32_t i = 0u; i < nitems; i += 1u)
    {
        const WfgRecItem* const r = &g->items[i];
        if (r->kind == WFG_ITEM_INLINE && r->emit_seq == UINT32_MAX) continue;
        for (uint32_t s = r->sym0; s < r->sym1 && s < nsym; s += 1u) syms[s].creator = i;
    }
    if (sym_cur != nsym) unit_flags |= WFG_UNIT_R_LAYOUT;

    for (uint32_t k = 0u; k < g->leak_count; k += 1u)
    {
        const WfgLeak lk = {
            .item = g->leaks[k].item,
            .name = g->leaks[k].name_id,
            .kind = g->leaks[k].kind,
            .flags = g->leaks[k].flags,
            .hash = g->leaks[k].hash,
        };
        (void)wfg_out_push(o, WFG_S_LEAKS, &lk, sizeof(lk));
    }

    // Files and their segments: bodies, and the bytes between them.
    WfgFile* const files = (WfgFile*)wfg_out_push(o, WFG_S_FILES, NULL, (uint64_t)nfiles * sizeof(WfgFile));
    if (files == NULL) return false;
    uint32_t* const first_item = (uint32_t*)wfg_tmp((uint64_t)(nitems + 1u) * sizeof(uint32_t));
    if (first_item == NULL) return false;
    // Items of one file, in offset order: they were recorded in that order (a file is read once).
    uint32_t nseg_total = 0u;
    for (uint32_t fa = 0u; fa < nfiles; fa += 1u)
    {
        const WfgArenaFile* const a = &af[fa];
        WfgFile* const wf = &files[a->index];
        memset(wf, 0, sizeof(*wf));
        wf->path_off = wfg_out_text(o, src + a->path_off, a->path_len);
        wf->path_len = a->path_len;
        (void)wfg_out_text(o, "", 1u);
        wf->size = (uint64_t)(a->end - a->start);
        {
            // The file's identity, for builds that trust stat: taken only when the file is plainly older than this
            // compile, so that it names the bytes that were compiled and not an edit made while they were read.
            struct stat st;
            if (stat((const char*)(o->sec[WFG_S_TEXT].p + wf->path_off), &st) == 0 && (uint64_t)st.st_size == wf->size)
            {
                const int64_t mtime_ns = (int64_t)st.st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st.st_mtim.tv_nsec;
                if (mtime_ns + INT64_C(10000000) < g->begin_ns)
                {
                    wf->mtime_ns = mtime_ns;
                    wf->ino = (uint64_t)st.st_ino;
                    wf->dev = (uint64_t)st.st_dev;
                }
            }
        }
        wf->flags = file_flags[fa] | (a->index == 0u ? WFG_FILE_MAIN : 0u) | (a->pushes > 1u ? WFG_FILE_MULTI : 0u);
        wf->seg0 = nseg_total;
        uint32_t cursor = a->start;
        for (uint32_t i = 0u; i < nitems; i += 1u)
        {
            if (item_file[i] != fa) continue;
            const WfgRecItem* const r = &g->items[i];
            WfgSeg gap;
            memset(&gap, 0, sizeof(gap));
            gap.len = r->lbrace_off - cursor;
            gap.item = WFG_NO_ITEM;
            gap.hash = wfg_hash_bytes(src + cursor, gap.len, &gap.nl);
            const uint32_t y0 = wfg_lower_bound_dyn(g->dyns, g->dyn_count, cursor);
            for (uint32_t y = y0; y < g->dyn_count && g->dyns[y].off < r->lbrace_off; y += 1u)
            {
                if (g->dyns[y].kind == 1u) gap.flags |= WFG_SEG_DYN_LINE;
            }
            (void)wfg_out_push(o, WFG_S_SEGS, &gap, sizeof(gap));
            WfgSeg body;
            memset(&body, 0, sizeof(body));
            body.len = r->rbrace_off + 1u - r->lbrace_off;
            body.item = i;
            body.hash = wfg_hash_bytes(src + r->lbrace_off, body.len, &body.nl);
            (void)wfg_out_push(o, WFG_S_SEGS, &body, sizeof(body));
            items[i].seg = nseg_total + 1u;
            nseg_total += 2u;
            cursor = r->rbrace_off + 1u;
        }
        WfgSeg tail;
        memset(&tail, 0, sizeof(tail));
        tail.len = a->end - cursor;
        tail.item = WFG_NO_ITEM;
        tail.hash = wfg_hash_bytes(src + cursor, tail.len, &tail.nl);
        const uint32_t y0 = wfg_lower_bound_dyn(g->dyns, g->dyn_count, cursor);
        for (uint32_t y = y0; y < g->dyn_count && g->dyns[y].off < a->end; y += 1u)
        {
            if (g->dyns[y].kind == 1u) tail.flags |= WFG_SEG_DYN_LINE;
        }
        (void)wfg_out_push(o, WFG_S_SEGS, &tail, sizeof(tail));
        nseg_total += 1u;
        wf->seg_n = nseg_total - wf->seg0;
    }

    if (getenv("WFG_DEBUG") != NULL)
    {
        const WfgSeg* const segs = (const WfgSeg*)o->sec[WFG_S_SEGS].p;
        for (uint32_t f = 0u; f < nfiles; f += 1u)
        {
            uint32_t line = 1u;
            for (uint32_t q = files[f].seg0; q < files[f].seg0 + files[f].seg_n; q += 1u)
            {
                if (segs[q].item == WFG_NO_ITEM && (segs[q].flags & WFG_SEG_DYN_LINE) != 0u)
                {
                    fprintf(stderr, "wfg: __LINE__ outside a body: %s line %u (%u bytes)\n", (const char*)(o->sec[WFG_S_TEXT].p + files[f].path_off), line, segs[q].len);
                }
                else if (segs[q].item != WFG_NO_ITEM && (items[segs[q].item].flags & WFG_F_LINE) != 0u && (items[segs[q].item].flags & ~(WFG_F_LINE)) != 0u)
                {
                    fprintf(stderr, "wfg: __LINE__ in a body that cannot be a target: %.*s flags=%x line %u\n", (int)eng->ident_str_len[items[segs[q].item].name],
                            (const char*)(eng->str_pool + eng->ident_str_off[items[segs[q].item].name]), items[segs[q].item].flags, line);
                }
                line += segs[q].nl;
            }
        }
    }
    if ((unit_flags & 0xffff00u) != 0u) unit_flags |= WFG_UNIT_NO_SPLICE;
    memset(&o->h, 0, sizeof(o->h));
    o->h.magic = WFG_CACHE_MAGIC;
    o->h.version = WFG_CACHE_VERSION;
    o->h.unit_flags = unit_flags;
    o->h.text_size = eng->text_used;
    o->h.rodata_size = eng->rodata_used;
    o->h.data_size = eng->data_used;
    o->h.bss_size = eng->bss_used;
    o->h.nrel = eng->reloc_count;
    o->h.ndrel = eng->data_reloc_count;
    o->h.nsym = nsym;
    o->h.inline_emitted = inline_emitted;
    return !o->failed;
}

#endif
