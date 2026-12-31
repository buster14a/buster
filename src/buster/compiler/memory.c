// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// How the engine's memory grows: its tables, the tile, and the text of its headers. tables.c says what tables there are, how large each
// starts for an input and where it lies.
#pragma once

// The engine's tables, each one or more columns with the same capacity. tables.c describes them in this order.
typedef enum WfTableId
{
    WF_TABLE_IDENT,
    WF_TABLE_IDENT_WORD,
    WF_TABLE_MACRO,
    WF_TABLE_STR_POOL,
    WF_TABLE_RELOC,
    WF_TABLE_DATA_RELOC,
    WF_TABLE_PATCH,
    WF_TABLE_SYM,
    WF_TABLE_FN_SIG,
    WF_TABLE_LAZY_PROTO,
    WF_TABLE_STRUCT,
    WF_TABLE_STRUCT_FIELD,
    WF_TABLE_PP_TOK,
    WF_TABLE_LAZY_TOK,
    WF_TABLE_PP_TMPL,
    WF_TABLE_PP_BC,
    WF_TABLE_PP_PLAN_DEP,
    WF_TABLE_LABEL_OFF,
    WF_TABLE_I64,
    WF_TABLE_F64,
    WF_TABLE_ARRAY,
    WF_TABLE_SWITCH_CASE,
    WF_TABLE_ENUM_CONST,
    WF_TABLE_QFN,
    WF_TABLE_QFN_PARAM,
    WF_TABLE_LATE_NAME,
    WF_TABLE_VFS,
    WF_TABLE_HDR,
    WF_TABLE_LINK_LOG,
    WF_TABLE_CONST_OBJECT,
    WF_TABLE_FN_SIG_EXT,
    WF_TABLE_HIDDEN_NAME,
    WF_TABLE_HIDDEN_TAG,
    WF_TABLE_INL_DEF,
    WF_TABLE_INL_TOK,
    WF_TABLE_INL_KIND,
    WF_TABLE_INL_PARAM,
    WF_TABLE_PP_PARAM,
    WF_TABLE_PP_WORK,
    WF_TABLE_PP_SPILL,
    WF_TABLE_DATA,
    WF_TABLE_RODATA,
    WF_TABLE_TDATA,
    WF_TABLE_RAW_BYTES,
    WF_TABLE_RAW_BYTE_BUF,
    WF_TABLE_ELF_WINDOW,
    WF_TABLE_ELF_OUT,
    WF_TABLE_KEPT, // The engine keeps the capacity of those above.
    WF_TABLE_LATE = WF_TABLE_KEPT,
    WF_TABLE_LATE_ROWS,
    WF_TABLE_T1S,
    WF_TABLE_T1,
    WF_TABLE_T1_LONG,
    WF_TABLE_L2,
    WF_TABLE_MEMBER_L1,
    WF_TABLE_MEMBERS,
    WF_TABLE_VFS_HT,
    WF_TABLE_PP_HS,
    WF_TABLE_HDR_HT,
    WF_TABLE_CUR_DIR,
    WF_TABLE_ARRAY_HT,
    WF_TABLE_TILE,
    WF_TABLE_TILE_RAW,
    WF_TABLE_TILE_BLOCK,
    WF_TABLE_SLICES,
    WF_TABLE_SYM_DIRTY,
    WF_TABLE_TAG_DIRTY,
    WF_TABLE_FS_DIRTY,
    WF_TABLE_PREDEF_SNAP,
    WF_TABLE_TYPES,
    WF_TABLE_CONSTANTS,
    WF_TABLE_INIT_STACK,
    WF_TABLE_RO_STR,
    WF_TABLE_COUNT,
} WfTableId;

// The bytes of the last string pool, behind which the pipe writes labels down from the top of 8 MiB.
#define BUSTER_WF_STR_POOL_MOST (7u << 20)
#define BUSTER_WF_STR_POOL_LABELS (1u << 20)

#define BUSTER_WF_ELF_OUT_BYTES (64u << 20)
#define BUSTER_WF_TEXT_MOST (24u << 20)
#define BUSTER_WF_ELF_SOME_BYTES (1u << 20) // a larger object of a unit compiled alone gets BUSTER_WF_ELF_OUT_BYTES
// The second data buffer of the tile, for the raw tokens: it starts 192 bytes behind the start of this.
#define BUSTER_WF_TILE_RAW_BYTES ((BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD) * 4u + 704u)
#define BUSTER_WF_TILE_RAW_SKEW 192u

// How many tokens the columns of a unit compiled alone start with room for, by its plan: a multiple of 512. One with headers has them
// all from the start. And the cache lines that TOKENS of them take (wf_tile_move).
#define BUSTER_WF_TILE_SMALL 512u
#define BUSTER_WF_TILE_MEDIUM 32768u
#define BUSTER_WF_TILE_LARGE 53248u // a large file fills its tiles to 49,152 tokens and the end of a declaration
#define BUSTER_WF_TILE_BATCH 40960u
#define BUSTER_WF_TILE_BATCH_LARGE 61440u
#define BUSTER_WF_TILE_UNITY 69632u
#define BUSTER_WF_TILE_UNITY_LARGE 180224u
#define BUSTER_WF_TILE_BLOCK(tokens) ((2u * ((tokens) / 8u + 64u) + 7u * ((tokens) + BUSTER_WF_TILE_SLACK)) / 64u)

// Room for the deepest frames that most units have, those of a directive's expression with macros, and for the longest text that has its
// place in the front. The name of the main file comes behind it, and what more its strings need goes among the headers' text,
// BUSTER_WF_FRONT_TEXT_STEP at a time.
#define BUSTER_WF_FRONT_STACK_BYTES (112u << 10)
#define BUSTER_WF_FRONT_TEXT_BYTES (72u << 10)
#define BUSTER_WF_FRONT_TEXT_BEHIND (2u * BUSTER_WF_SRC_PAD + 1024u)
#define BUSTER_WF_FRONT_TEXT_STEP 8192u
#define BUSTER_WF_FRONT_TEXT_MORE 1536u // that a second look for an error adds to the text (wf_diag_compile)
#define BUSTER_WF_FRONT_TEXT_ROOM(size) (((uint32_t)(size) + BUSTER_WF_FRONT_TEXT_MORE + BUSTER_WF_FRONT_TEXT_BEHIND + 63u) & ~63u)
#define BUSTER_WF_FRONT_BYTES (UINT32_C(8) << 20)
#define BUSTER_WF_FRONT_SLAB_BYTES (UINT32_C(96) << 20)
// How far behind its engine a unit goes on in 4 KiB pages. One that needs more has another 2 MiB of headers and tables to come more
// often than not, and gets huge pages for it: one costs as much as 43 small ones (wf_front_past_cold).
#define BUSTER_WF_FRONT_SMALL_BYTES (160u << 10)

typedef struct WfTable WfTable;
struct WfTable
{
    uint32_t least;
    uint32_t most;
    uint16_t cap;  // the field's place in the engine, in fours
    uint16_t used; // likewise
    uint16_t also; // likewise: another count of entries in use, which can be the larger one
    uint8_t from1;
    uint8_t slack;
    uint8_t shift;
};

typedef struct WfColumn WfColumn;
struct WfColumn
{
    uint16_t at; // the field's place in the engine, in eights
    uint16_t bytes;
    uint8_t table;
    uint8_t class; // a WfClass (tables.c)
    uint8_t align;
    uint8_t pad;
};
_Static_assert(sizeof(WfColumn) == 8u, "eight columns in a cache line");

// What tables.c describes. The columns are followed by seven of no table, for a vector that reaches behind the last.
struct WfMemoryMap
{
    const WfTable* tables;
    const WfColumn* columns;
    uint32_t column_count;
};

static inline uint32_t* wf_table_field(WfEngine* eng, uint16_t at)
{
    return (uint32_t*)((uint8_t*)eng + (size_t)at * 4u);
}

// The columns of TABLE, a bit each.
static inline __uint128_t wf_table_columns(const WfEngine* eng, uint32_t table)
{
    const __m512i want = _mm512_set1_epi64((int64_t)((uint64_t)table << (8u * offsetof(WfColumn, table))));
    const __mmask64 bytes = UINT64_C(0x0101010101010101) << offsetof(WfColumn, table);
    __uint128_t result = 0u;
    for (uint32_t i = 0u; i < eng->memory_map->column_count; i += 8u)
    {
        const uint64_t hit = _cvtmask64_u64(_mm512_mask_cmpeq_epi8_mask(bytes, _mm512_loadu_si512(&eng->memory_map->columns[i]), want));
        result |= (__uint128_t)_pext_u64(hit, bytes) << i;
    }
    return result;
}

// More headers than the static front has room for: their text goes on behind it, past what else may lie there.
BUSTER_WF_COLD
static bool wf_static_front_map_spill_cold(WfEngine* eng)
{
    bool mapped = false;
    const uint64_t spill_len = (UINT64_C(192) << 20) + BUSTER_WF_HUGE_PAGE;
    // The heap starts at some place up to 1 GiB behind the program, and ends soon. Where it is in the way of the first of these, it is not in
    // the way of the second.
    const uint32_t holes[] = { (uint32_t)BUSTER_WF_HUGE_PAGE, 256u << 20 };
    for (uint32_t i = 0u; !mapped && i < 2u; i += 1u)
    {
        const uint32_t hole = holes[i];
        uint8_t* const spill_addr = eng->src_arena + eng->vfs_base + eng->front_end + hole;
        void* const sp = mmap(spill_addr, spill_len, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | BUSTER_WF_MAP_FIXED_NOREPLACE, -1, 0);
        if (sp == spill_addr)
        {
            (void)madvise(spill_addr, spill_len, MADV_NOHUGEPAGE);
            eng->src_arena_raw = spill_addr;
            eng->src_arena_map_sz = spill_len;
            eng->vfs_hole_start = eng->src_map_limit - eng->vfs_base; // below the headers that are mapped there
            // Text never starts where a mapping does: a string literal's prefix is read back from the bytes before its quote.
            eng->vfs_hole_end = eng->front_end + hole + 64u;
            eng->src_arena_cap = (uint64_t)eng->vfs_base + eng->front_end + hole + spill_len;
            eng->src_map_limit = (uint32_t)eng->src_arena_cap;
            eng->vfs_populate = true;
            eng->vfs_populated = eng->front_end + hole;
            mapped = true;
        }
        else if (sp != MAP_FAILED)
        {
            (void)munmap(sp, spill_len);
        }
    }
    return mapped;
}

// Where the unit goes on that has filled the front up to vfs_hole_start: first behind the engine, in 4 KiB pages, and after
// BUSTER_WF_FRONT_SMALL_BYTES of them in huge pages.
BUSTER_WF_COLD
static uint32_t wf_front_past_cold(WfEngine* eng, uint32_t bytes, uint32_t mask)
{
    const uint32_t behind = eng->front_behind;
    const uint32_t huge = eng->front_huge;
    uint32_t rel = behind;
    if (eng->vfs_hole_end == behind && bytes + 256u <= BUSTER_WF_FRONT_SMALL_BYTES)
    {
        eng->vfs_hole_start = behind + BUSTER_WF_FRONT_SMALL_BYTES;
        eng->vfs_hole_end = huge;
    }
    else
    {
        rel = huge;
        eng->vfs_hole_start = 0u;
        eng->vfs_hole_end = 0u;
        eng->vfs_populate = false;
        (void)madvise(eng->src_arena + BUSTER_WF_VFS_BASE(eng) + huge, BUSTER_WF_FRONT_BYTES - 2u * BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
    }
    return (rel + mask) & ~mask;
}

BUSTER_WF_WARM_FE
static uint32_t wf_vfs_arena_alloc_cold(WfEngine* eng, uint32_t bytes, uint32_t align)
{
    uint32_t result;
    const uint32_t mask = align - 1u;
    uint32_t rel = (eng->vfs_used + mask) & ~mask;
    if (rel < eng->vfs_hole_end && (uint64_t)rel + (uint64_t)bytes + 256u > (uint64_t)eng->vfs_hole_start)
    {
        rel = eng->static_front && eng->src_arena_raw == NULL ? wf_front_past_cold(eng, bytes, mask) : (eng->vfs_hole_end + mask) & ~mask;
    }
    uint64_t abs_off = (uint64_t)BUSTER_WF_VFS_BASE(eng) + (uint64_t)rel;
    if (abs_off + (uint64_t)bytes + 256u > (uint64_t)eng->src_map_limit &&
        eng->static_front && eng->src_arena_raw == NULL &&
        wf_static_front_map_spill_cold(eng))
    {
        if (rel < eng->vfs_hole_end && (uint64_t)rel + (uint64_t)bytes + 256u > (uint64_t)eng->vfs_hole_start)
        {
            rel = (eng->vfs_hole_end + mask) & ~mask;
            abs_off = (uint64_t)BUSTER_WF_VFS_BASE(eng) + (uint64_t)rel;
        }
    }
    if (abs_off + (uint64_t)bytes + 256u > (uint64_t)eng->src_map_limit)
    {
        result = 0u;
    }
    else
    {
        // A string at the start of a text has the byte in front of it for its prefix: what an older text left in the gap doesn't count.
        if (rel - eng->vfs_used - 1u < mask)
        {
            eng->src_arena[abs_off - 1u] = 0u;
        }
        eng->vfs_used = rel + bytes;
        result = (uint32_t)abs_off;
        if (eng->vfs_populate && rel + bytes > eng->vfs_populated && rel < eng->front_huge)
        {
            // read() into unmapped 4 KiB pages faults once a page inside the kernel's copy. One call maps the next
            // stretch for about a quarter of that.
            const uint32_t step = eng->static_front ? BUSTER_WF_FRONT_POPULATE_STEP : BUSTER_WF_VFS_POPULATE_STEP;
            uint32_t upto = (rel + bytes + (step - 1u)) & ~(step - 1u);
            const uint32_t max_rel = eng->src_map_limit > BUSTER_WF_VFS_BASE(eng) ? (eng->src_map_limit - BUSTER_WF_VFS_BASE(eng)) : 0u;
            if (upto > max_rel)
            {
                upto = max_rel;
            }
            if (upto > eng->vfs_populated)
            {
                (void)madvise(eng->src_arena + BUSTER_WF_VFS_BASE(eng) + eng->vfs_populated, (size_t)(upto - eng->vfs_populated),
                              BUSTER_WF_MADV_POPULATE_WRITE);
                eng->vfs_populated = upto;
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_src_arena_alloc_cold(WfEngine* eng, uint32_t bytes)
{
    uint32_t result;
    uint32_t off = (eng->src_arena_used + 7u) & ~7u;
    if (eng->static_front && (uint64_t)off + (uint64_t)bytes + 256u > (uint64_t)eng->src_head_end && bytes < UINT32_MAX / 2u)
    {
        // The front has room for the main file's text alone. What it needs more goes on farther up, still in one piece at a time and in
        // ascending order, so that src_arena_used stays the end of all that has text. Each piece has twice the bytes of the one before, and
        // another look at the same text begins with the last: the hundred that an error can take need hardly more memory than one.
        uint32_t at = eng->src_spare;
        uint32_t more = eng->src_spare_bytes;
        if (eng->src_piece != 0u || bytes + 256u > more)
        {
            const uint32_t twice = more != 0u ? 2u * more : BUSTER_WF_FRONT_TEXT_STEP;
            more = bytes + 256u > twice ? bytes + 256u : twice;
            at = wf_vfs_arena_alloc_cold(eng, more, 8u);
            eng->src_spare = at;
            eng->src_spare_bytes = at != 0u ? more : 0u;
        }
        off = at != 0u ? at : off;
        eng->src_piece = at != 0u ? at : eng->src_piece;
        eng->src_head_end = at != 0u ? at + more : eng->src_head_end;
    }
    if ((uint64_t)off + (uint64_t)bytes + 256u > (uint64_t)eng->src_head_end)
    {
        result = 0u;
        eng->failed = true;
        eng->fail_reason = "source arena exhausted";
    }
    else
    {
        eng->src_arena_used = off + bytes;
        result = off;
    }
    return result;
}

// Memory for something that has outgrown its place: that of the headers' text in a unit that is compiled alone, which is a huge page
// that it has anyway, or lies next to what it touches; or the engine's huge pages, where it has them. A large piece is a mapping of its own.
BUSTER_WF_COLD
static void* wf_grow_alloc_cold(WfEngine* eng, uint64_t bytes)
{
    void* result = NULL;
    const bool large = bytes >= BUSTER_WF_OWN_MEMORY_BYTES;
    if (large)
    {
        // Pages that aren't written cost nothing.
        const uint64_t whole = bytes + sizeof(WfOwnMemory);
        void* const map = mmap(NULL, (size_t)whole, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (map != MAP_FAILED)
        {
            WfOwnMemory* const own = (WfOwnMemory*)map;
            own->before = eng->own_memory;
            own->bytes = whole;
            eng->own_memory = own;
            result = own + 1;
        }
    }
    else if (eng->grow_in_front && bytes <= (eng->static_front ? BUSTER_WF_FRONT_BYTES / 4u : UINT32_C(16) << 20))
    {
        // One byte more, which stays 0: a text that comes behind it may start with a string, whose prefix is read from there.
        const uint32_t room = (uint32_t)bytes + 1u;
        const uint32_t at = wf_vfs_arena_alloc_cold(eng, room, 64u);
        result = at != 0u ? eng->src_arena + at : NULL;
        if (at != 0u)
        {
            // The headers' text may start again behind this, but not before (wf_prepare_unit_cold). Text that was there is cleared.
            const uint32_t rel = at - BUSTER_WF_VFS_BASE(eng);
            eng->vfs_floor = eng->vfs_used;
            if (BUSTER_UNLIKELY(rel < eng->vfs_dirty))
            {
                const uint32_t left = eng->vfs_dirty - rel;
                memset(result, 0, left < room ? left : room);
            }
        }
    }
    else if (eng->use_dense_huge)
    {
        if (eng->grow_slab.base == NULL)
        {
            (void)wf_slab_init_ex(&eng->grow_slab, UINT64_C(16) << 20, true);
        }
        if (eng->grow_slab.base != NULL)
        {
            result = wf_slab_alloc(&eng->grow_slab, bytes, 64u);
        }
    }
    if (result == NULL && !large)
    {
        result = wf_slab_alloc(&eng->slab, bytes, 64u);
    }
    return result;
}

// A table that few units have, with room for NEED entries of SIZE bytes: TABLE, or twice as much as *CAP says or FIRST with its entries. The engine's own
// memory: an allocator would start glibc for it (os.h). NULL without room.
BUSTER_WF_COLD
static void* wf_grow_rare_cold(WfEngine* eng, void* table, uint32_t* cap, uint32_t need, uint32_t first, uint32_t size)
{
    void* result = table;
    if (need > *cap)
    {
        uint64_t room = *cap != 0u ? *cap : first;
        while (room < need)
        {
            room *= 2u;
        }
        result = room <= UINT32_MAX ? wf_grow_alloc_cold(eng, room * size) : NULL;
        if (result != NULL)
        {
            if (table != NULL)
            {
                memcpy(result, table, (size_t)*cap * size);
            }
            *cap = (uint32_t)room;
        }
    }
    return result;
}

// The lanes of the first sixteen of COUNT rows. (_bzhi_u32 would take COUNT modulo 256.)
static inline __mmask16 wf_first_rows(uint32_t count)
{
    return (__mmask16)(count < 16u ? (1u << count) - 1u : 0xffffu);
}

// The place of the first of COUNT words that is WORD, or COUNT.
static inline uint32_t wf_find_word(const uint32_t* words, uint32_t count, uint32_t word)
{
    const __m512i want = _mm512_set1_epi32((int)word);
    uint32_t at = 0u;
    bool here = false; // among the 64 words from at on
    while (!here && count - at >= 64u)
    {
        __mmask16 other = _mm512_cmpneq_epi32_mask(_mm512_loadu_si512((const void*)(words + at)), want);
        other = _mm512_mask_cmpneq_epi32_mask(other, _mm512_loadu_si512((const void*)(words + at + 16u)), want);
        other = _mm512_mask_cmpneq_epi32_mask(other, _mm512_loadu_si512((const void*)(words + at + 32u)), want);
        other = _mm512_mask_cmpneq_epi32_mask(other, _mm512_loadu_si512((const void*)(words + at + 48u)), want);
        here = other != 0xffffu;
        at += here ? 0u : 64u;
    }
    uint32_t found = count;
    for (; found == count && at < count; at += 16u)
    {
        const __mmask16 some = wf_first_rows(count - at);
        const uint32_t same = _mm512_mask_cmpeq_epi32_mask(some, _mm512_maskz_loadu_epi32(some, words + at), want);
        found = same != 0u ? at + (uint32_t)__builtin_ctz(same) : count;
    }
    return found;
}

// What nobody may write behind a column (BUSTER_WF_CHECK_TABLES).
#define BUSTER_WF_TABLE_ZONE (BUSTER_WF_CHECK_TABLES ? 64u : 0u)
#define BUSTER_WF_TABLE_MARK 0xdb

#if BUSTER_WF_CHECK_TABLES
// Overwrites the place that something has left.
static inline void wf_check_leave(void* from, uint64_t bytes)
{
    if (from != NULL)
    {
        memset(from, BUSTER_WF_TABLE_MARK, (size_t)bytes);
    }
}

// Whether nobody wrote behind the ROOM entries of a column.
static void wf_check_zone(const WfEngine* eng, const WfColumn* column, uint64_t room)
{
    const uint8_t* place;
    memcpy(&place, (const uint8_t*)eng + (size_t)column->at * 8u, sizeof(place));
    for (uint32_t i = 0u; place != NULL && i < BUSTER_WF_TABLE_ZONE; i += 1u)
    {
        if (place[room * column->bytes + i] != BUSTER_WF_TABLE_MARK)
        {
            fprintf(stderr, "table %u: a column of %u bytes was written behind its %llu entries\n", (uint32_t)column->table, (uint32_t)column->bytes, (unsigned long long)room);
            __builtin_trap(); // abort would be one of glibc's functions, which a static driver does without
        }
    }
}
#endif

// Places COLUMNS, a bit each, one behind the other from TO on with room for CAP entries, and moves their first LIVE entries there from where they have
// room for OLD. Returns the end. Without a place it only counts.
static inline uint64_t wf_place_columns(WfEngine* eng, __uint128_t columns, uint64_t cap, uint8_t* to, uint64_t live, uint64_t old)
{
    (void)old;
    uint64_t end = 0u;
    for (uint32_t half = 0u; half < 2u; half += 1u)
    {
        for (uint64_t left = (uint64_t)(columns >> (64u * half)); left != 0u; left &= left - 1u)
        {
            const WfColumn* const c = &eng->memory_map->columns[64u * half + (uint32_t)_tzcnt_u64(left)];
            if (to != NULL)
            {
                void* from;
                uint8_t* const field = (uint8_t*)eng + (size_t)c->at * 8u;
                void* const at = to + end;
                memcpy(&from, field, sizeof(from));
                if (live != 0u)
                {
                    memcpy(at, from, (size_t)(live * c->bytes)); // one that has nothing yet can be nowhere
                }
#if BUSTER_WF_CHECK_TABLES
                wf_check_zone(eng, c, old);
                // The texts and plans of macros and the signatures of functions never change, so who holds one while others are made reads on in the old place.
                if (c->table != WF_TABLE_PP_TOK && c->table != WF_TABLE_PP_TMPL && c->table != WF_TABLE_PP_BC && c->table != WF_TABLE_FN_SIG)
                {
                    wf_check_leave(from, old * c->bytes);
                }
                memset((uint8_t*)at + cap * c->bytes, BUSTER_WF_TABLE_MARK, BUSTER_WF_TABLE_ZONE);
#endif
                memcpy(field, &at, sizeof(at));
            }
            end += (cap * c->bytes + BUSTER_WF_TABLE_ZONE + 63u) & ~UINT64_C(63);
        }
    }
    return end;
}

// Gives TABLE room for NEED entries and at least twice what it had. False, with nothing changed, if it can't have that many. Its
// columns move, so no address into one may be kept across this; an entry's number stays valid. Only an entry that never changes may be read on
// where it was, as that place stays.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_cold(WfEngine* eng, WfTableId table, uint32_t need)
{
    const WfTable* const t = &eng->memory_map->tables[table];
    uint32_t* const cap = wf_table_field(eng, t->cap);
    const uint32_t old_cap = *cap;
    bool ok = old_cap < t->most && need <= t->most && !(table == WF_TABLE_STR_POOL && eng->pipe_active);
    if (ok)
    {
        // Where a unit has one huge page for everything, by half: it holds more of them then.
        const uint32_t part = old_cap < 64u ? 16u : 64u;
        const uint32_t least = eng->grow_in_front ? 16u : t->least;
        uint32_t new_cap = eng->grow_in_front ? (old_cap + (eng->batch_mode ? old_cap : old_cap / 2u) + part - 1u) & ~(part - 1u) : old_cap << t->shift;
        // In huge pages what a table doesn't touch costs nothing, and each copy takes new ones.
        const uint64_t bytes = wf_place_columns(eng, wf_table_columns(eng, table), new_cap, NULL, 0u, 0u);
        new_cap *= eng->grow_in_front && eng->use_dense_huge && bytes >= BUSTER_WF_HUGE_PAGE / 2u && bytes <= 4u * BUSTER_WF_HUGE_PAGE ? (uint32_t)(4u * BUSTER_WF_HUGE_PAGE / bytes) : 1u;
        new_cap = new_cap < least ? least : new_cap;
        while (new_cap < need)
        {
            new_cap *= 2u;
        }
#if BUSTER_WF_CHECK_TABLES
        // Room for 16 more at least, as without the check. A large table that grew by so little would fill the memory with its old places.
        new_cap = ((need > old_cap ? need : old_cap) + old_cap / (old_cap < 4096u ? 16u : 4u) + 15u + part) & ~(part - 1u);
#endif
        new_cap = new_cap < t->most ? new_cap : t->most;
        const uint32_t used = *wf_table_field(eng, t->used);
        const uint32_t also = *wf_table_field(eng, t->also);
        const uint32_t live = (used > also ? used : also) + t->from1;
        const bool labels = table == WF_TABLE_STR_POOL && new_cap == BUSTER_WF_STR_POOL_MOST;
        const __uint128_t columns = wf_table_columns(eng, table);
        const uint64_t room = (uint64_t)new_cap + t->slack;
        uint8_t* const to = (uint8_t*)wf_grow_alloc_cold(eng, wf_place_columns(eng, columns, room, NULL, 0u, 0u) + (labels ? BUSTER_WF_STR_POOL_LABELS : 0u));
        ok = to != NULL;
        if (ok)
        {
            (void)wf_place_columns(eng, columns, room, to, live, (uint64_t)old_cap + t->slack);
            *cap = new_cap;
        }
    }
    return ok;
}

// For engine.h's functions.
static bool wf_grow_link_log_cold(WfEngine* eng)
{
    return wf_grow_cold(eng, WF_TABLE_LINK_LOG, eng->link_log_count + 1u);
}

static bool wf_grow_fn_sig_ext_cold(WfEngine* eng, uint32_t need)
{
    return wf_grow_cold(eng, WF_TABLE_FN_SIG_EXT, need);
}

// The columns of the engine's own tile in a unit compiled alone are one block: the masks, the kinds, the lengths or depths of braces, the
// depths of parentheses or raw kinds, and the data, for ROOM tokens each, a multiple of 512.
static inline uint64_t wf_tile_block_bytes(uint32_t room)
{
    return (uint64_t)BUSTER_WF_TILE_BLOCK(room) * 64u;
}

// Moves the columns of TILE, for whichever use each is in now, to a block or, without one, to those of MEMORY.
static void wf_tile_move(WfTile* tile, uint32_t room, uint8_t* block, WfTileMemory* memory)
{
    const uint64_t mask_bytes = (uint64_t)room / 8u + 64u;
    const uint64_t column = (uint64_t)room + BUSTER_WF_TILE_SLACK;
    uint8_t* const kinds = block != NULL ? block + 2u * mask_bytes : memory->kind;
    uint8_t* const lengths = block != NULL ? kinds + column : memory->tok_len;
    uint8_t* const parens = block != NULL ? lengths + column : memory->paren;
    uint32_t* const data = block != NULL ? (uint32_t*)(void*)(parens + column) : memory->data;
    if (tile->cap != 0u)
    {
        const size_t old = (size_t)tile->cap + BUSTER_WF_TILE_SLACK;
        memcpy(kinds, tile->kind_buf0, old);
        memcpy(lengths, tile->tok_len_buf0, old);
        memcpy(parens, tile->paren_buf0, old);
        memcpy(data, tile->base_data, old * sizeof(uint32_t));
    }
    const bool raw = tile->cap != 0u && tile->kind == tile->paren_buf0;
    const bool raw_data = tile->cap != 0u && tile->data == tile->buf1_data;
    tile->semi_buf0 = block != NULL ? (uint64_t*)(void*)block : memory->backing.semis;
    tile->end_buf0 = block != NULL ? (uint64_t*)(void*)(block + mask_bytes) : memory->backing.ends;
    tile->semi_mask = tile->semi_buf0;
    tile->top_end_mask = tile->end_buf0;
    tile->kind_buf0 = kinds;
    tile->tok_len_buf0 = lengths;
    tile->paren_buf0 = parens;
    tile->base_data = data;
    tile->kind = raw ? parens : kinds;
    tile->tok_len = lengths;
    tile->data = raw_data ? tile->buf1_data : data;
    tile->buf1_kind = parens;
    tile->alt_kind = parens;
    tile->cap = room < BUSTER_WF_TILE_FULL ? room : BUSTER_WF_TILE_FULL;
}

// Gives the columns of the engine's own tile room for NEED tokens. They move with everything in them, so that a caller has to read
// their addresses again.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_tile_grow_cold(WfEngine* eng, uint32_t need)
{
    WfTile* const tile = eng->main_tile;
    if (need > tile->cap && tile->cap < BUSTER_WF_TILE_FULL)
    {
        const uint32_t twice = tile->cap < BUSTER_WF_TILE_MEDIUM ? tile->cap * 2u : 0u;
        // What needs more than a batch's first one mostly needs as much as a large batch.
        const uint32_t least = eng->batch_mode && twice < BUSTER_WF_TILE_BATCH_LARGE ? BUSTER_WF_TILE_BATCH_LARGE : twice;
#if BUSTER_WF_CHECK_TABLES
        const uint32_t room = (need + need / (need < BUSTER_WF_TILE_MEDIUM ? 16u : 4u) + 511u) & ~511u;
        (void)least;
        uint8_t* const old = (uint8_t*)tile->semi_buf0;
        uint8_t* const old_raw = tile->paren_buf0;
        const uint64_t old_raw_end = (uint64_t)(old_raw - old) + tile->cap + BUSTER_WF_TILE_SLACK;
        const uint64_t old_bytes = wf_tile_block_bytes(tile->cap & ~511u);
#else
        const uint32_t room = ((need + need / 4u > least ? need + need / 4u : least) + 511u) & ~511u;
#endif
        uint8_t* const block = room < BUSTER_WF_TILE_MAX ? (uint8_t*)wf_grow_alloc_cold(eng, wf_tile_block_bytes(room)) : NULL;
        wf_tile_move(tile, block != NULL ? room : BUSTER_WF_TILE_MAX, block, eng->tile_memory);
#if BUSTER_WF_CHECK_TABLES
        // The raw tokens' kinds, which phase 2 reads on where they were (wf_pp_phase2_grow_cold), stay.
        wf_check_leave(old, (uint64_t)(old_raw - old));
        wf_check_leave(old + old_raw_end, old_bytes - old_raw_end);
#endif
    }
}

// The block of the engine's own tile, which nothing reads any more once the whole unit is lowered, and its BYTES: none if it isn't one.
static inline uint8_t* wf_tile_dead_block(const WfEngine* eng, uint64_t* bytes)
{
    const WfTile* const tile = eng->main_tile;
    const bool block = eng->static_front && tile->cap < BUSTER_WF_TILE_FULL;
    *bytes = block ? wf_tile_block_bytes(tile->cap & ~511u) : 0u;
    return block ? (uint8_t*)tile->semi_mask : NULL;
}

static inline void wf_tile_need(WfEngine* eng, uint32_t need)
{
    if (BUSTER_UNLIKELY(need > eng->tile->cap))
    {
        wf_tile_grow_cold(eng, need);
    }
}

// The same for the data of the raw tokens.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_tile_raw_grow_cold(WfEngine* eng, uint32_t need)
{
    WfTile* const tile = eng->main_tile;
    if (need > tile->raw_cap && tile->raw_cap < BUSTER_WF_TILE_FULL)
    {
        uint32_t cap = tile->raw_cap * 2u;
        while (cap < need)
        {
            cap *= 2u;
        }
        uint32_t* to = cap < BUSTER_WF_TILE_MAX ? (uint32_t*)wf_grow_alloc_cold(eng, ((uint64_t)cap + BUSTER_WF_TILE_SLACK) * sizeof(uint32_t)) : NULL;
        if (to == NULL)
        {
            to = (uint32_t*)(void*)(eng->tile_raw + BUSTER_WF_TILE_RAW_SKEW);
            cap = BUSTER_WF_TILE_FULL;
        }
        const bool in_use = tile->data == tile->buf1_data;
        memcpy(to, tile->buf1_data, ((size_t)tile->raw_cap + BUSTER_WF_TILE_SLACK) * sizeof(uint32_t));
        tile->buf1_data = to;
        tile->alt_data = to;
        tile->data = in_use ? to : tile->data;
        tile->raw_cap = cap;
    }
}

// Where the lexer has to stop on its way from COUNT tokens to LIMIT: where the columns that it writes end. They get longer first if
// they are full.
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_tile_lex_room_cold(WfEngine* eng, uint32_t count, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const bool raw = tile->data == tile->buf1_data;
    if (count + 64u >= tile->cap)
    {
        wf_tile_grow_cold(eng, limit);
    }
    if (raw && count + 64u >= tile->raw_cap)
    {
        wf_tile_raw_grow_cold(eng, limit);
    }
    const uint32_t room = raw && tile->raw_cap < tile->cap ? tile->raw_cap : tile->cap;
    return limit < room ? limit : room;
}
