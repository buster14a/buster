// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
//
// Partial linking (-r, #5034): the selected input objects merged into one relocatable object, as GNU ld's and
// lld's -r write it: sections merged by name, type, flags and entry size in first-appearance order, each input's
// contribution at its alignment (commons allocated into .bss; .eh_frame's of either type in the inputs' order, its padding
// inside the record before it, and another .eh_frame section after a terminator and at an empty one, #6598), defined
// globals and undefined symbols kept by
// name, locals kept under each of their input's FILE symbols (relocations to them folded to the merged section
// symbol, as GNU ld folds them, except a named local in an SHF_MERGE section, which stays the target), and the
// merged relocations written back per section, every one of them (the imported fixups for atom sections, the
// inputs' own relocations for the rest, debug sections included), with a .note.gnu.build-id for --build-id. A compressed input section is decompressed into the
// output. Clang's .llvm_addrsig is dropped (#5909): it names symbols by the input's indices, and a later link
// without one takes every address as significant. So is its .llvm.call-graph-profile with its relocations (#6305), which
// the import doesn't read: it only orders code. Refused by name: any other SHF_EXCLUDE section (the import gives
// none an atom) but one discarded with its COMDAT group. Refused without a name: a merged section offered both atom and input
// contributions, and an atom no walk places. A linker script places
// sections by the same first-match rule as a final link (/DISCARD/ honored; SORT ordering is not). The driver's -r
// refuses --gc-sections, --dedup-unwind, --merge-strings, stripping and an incremental link with it
// (linker/driver.c). Global symbol order is the link's id order, not GNU ld's hash order; the output relinks either way.
//
// Layout map: RelinkMerged (a merged section), RelinkPart (one contribution: an atom's or an input section's
// bytes at an offset in it), then foreign_relink_write, which places, resolves symbols and relocations, and
// writes the file. linker/convert.c converts the inputs first (ForeignLinkOptions.relink: undefined deferred,
// IFUNCs carried), so the Link's canonical symbols and fixups are the resolution this writer renames into.

// Whether a symbol is local in the merged object: by its binding alone. A hidden or internal one, which an image's writer
// also makes local (linker/write_impl.c), is still a global here, as GNU ld -r and lld -r keep it: the final link resolves it
// by name, against the other objects' references, and may take another object's copy of its COMDAT group.
static bool relink_symbol_is_local(uint8_t flags)
{
    return (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
}

// -r --build-id's note (#5200), as the driver's LinkerOptions gives it: the style (0 the own hash, 1 sha1, 2 md5,
// 3 uuid, 4 the given bytes) and the given bytes.
typedef struct ForeignRelinkBuildId ForeignRelinkBuildId;
struct ForeignRelinkBuildId
{
    uint32_t style;
    const uint8_t* bytes;
    uint32_t length;
};

typedef struct RelinkPart RelinkPart;
struct RelinkPart
{
    uint32_t merged;
    uint64_t offset;
    uint64_t size;
    AtomId atom;
    uint32_t object;
    uint32_t section;
    const uint8_t* bytes;
    // An .eh_frame contribution's last record, and the padding after the contribution that joins it (relink_join_frames).
    uint64_t last_record;
    uint64_t padding;
};

// Which contributions may join a merged section, besides its name's, type's, flags' and entry size's.
typedef enum RelinkMergedKind
{
    RELINK_MERGED_ANY,
    // .eh_frame's, of either type (GNU as's SHT_PROGBITS, clang's SHT_X86_64_UNWIND), so that they keep the inputs' order;
    // no other section's bytes come between them, even if a script gives both one name.
    RELINK_MERGED_FRAMES,
    // None: a COMDAT group's member. Groups' members may have one name (.debug_types), but a section can be in one group.
    RELINK_MERGED_ALONE,
} RelinkMergedKind;

typedef struct RelinkMerged RelinkMerged;
struct RelinkMerged
{
    String8 name;
    uint32_t type;
    uint64_t flags;
    uint64_t entsize;
    uint64_t key_hash;
    uint64_t align;
    uint64_t size;
    uint64_t cursor;
    bool has_atoms;
    bool has_inputs;
    RelinkMergedKind kind;
    // Whether .eh_frame's section takes no more, so that the next contribution starts another one; and 1 plus the last
    // part with records, or 0 (relink_join_frames).
    bool ended;
    // Position in RelinkState.merged_live for live indexed sections, or UINT32_MAX when retired or unindexed.
    uint32_t live_pos;
    uint32_t frame_part;
    uint64_t rela_count;
    // A kept COMDAT group section (.group): its ImportGroup, whose members' merged sections it names.
    const ImportGroup* group;
    uint32_t group_object;
    uint32_t group_signature;
    uint32_t group_flags;
    // Whether a kept group lists the section's relocation section, which then has SHF_GROUP too.
    bool rela_grouped;
};

// 16-slot SIMD hash bucket group for merged-section lookup: 32-bit hash tags paired with 1-based indices into
// RelinkState.merged (0 = empty, UINT32_MAX = retired ended .eh_frame slot reusable on insert without breaking
// probe chains). SHT_GROUP and RELINK_MERGED_ALONE sections stay out of the table.
typedef struct RelinkMergedBucket RelinkMergedBucket;
struct RelinkMergedBucket
{
    uint32_t tags[16];
    uint32_t indices[16];
};

typedef struct RelinkScriptExtra RelinkScriptExtra;
struct RelinkScriptExtra
{
    String8 name;
    uint32_t merged;
    uint64_t value;
    uint32_t sym_index;
    bool hidden;
};

typedef struct RelinkState RelinkState;
struct RelinkState
{
    Arena* arena;
    const Link* link;
    const Foreign* foreign;
    const ForeignLink* converted;
    RelinkMerged* merged;
    uint32_t merged_count;
    uint32_t merged_capacity;
    RelinkMergedBucket* merged_buckets;
    uint32_t merged_bucket_count;
    uint32_t* merged_live;
    uint32_t merged_live_count;
    uint32_t merged_live_capacity;
    uint32_t merged_bucket_used;
    uint64_t merged_rebuild_scans;
    RelinkPart* parts;
    uint32_t part_count;
    uint32_t part_capacity;
    uint64_t* atom_offset;
    uint32_t* atom_merged;
    uint64_t* section_offset;
    uint32_t* section_merged;
    // Precomputed starting slot in section_merged/section_offset for each object id.
    uint64_t* object_slot_base;
    uint32_t section_slots;
    bool failed;
    // By symbol, its name with its version where it has one (relink_whole_names), or 0 for a link without any. And the default
    // versions' definitions that no symbol of the link stands for.
    String8* whole_names;
    ForeignSymver* extra;
    uint32_t extra_count;
    // The object with the SHF_EXCLUDE section the merge refuses (0 for none), and that section's name.
    uint32_t excluded_object;
    String8 excluded_section;
    // The merged .note.gnu.property placed (conversion folded every input's into one note).
    bool gnu_property_emitted;
    // The .note.gnu.build-id merged section (UINT32_MAX for none), the new note's offset in it and its
    // descriptor's size.
    uint32_t build_id_merged;
    uint32_t build_id_bytes;
    uint64_t build_id_offset;
    // Evaluated -T linker-script symbol overrides (#6399): kind 0 none, 1 SHN_ABS, 2 section-relative (merged).
    uint8_t* script_sym_kind;
    uint32_t* script_sym_merged;
    uint64_t* script_sym_value;
    RelinkScriptExtra* script_extra;
    uint32_t script_extra_count;
    String8 script_error_name;
    String8 script_error_reason;
};

static bool relink_script_defined(const RelinkState* state, SymbolId symbol)
{
    return state->script_sym_kind != 0 && state->script_sym_kind[symbol] != 0;
}

static uint64_t relink_merged_hash(String8 name, uint32_t type, uint64_t flags, uint64_t entsize, RelinkMergedKind kind)
{
    const uint8_t* const pointer = name.length != 0 ? (const uint8_t*)name.pointer : (const uint8_t*)"";
    const uint32_t key_type = kind == RELINK_MERGED_FRAMES ? 0u : type;
    const uint64_t name_hash = link_hash(pointer, name.length);
    uint64_t h = name_hash ^ ((((uint64_t)kind << 32) | (uint64_t)key_type) * BUSTER_LINK_HASH_MULTIPLIER);
    h = link_hash_finish(h ^ flags);
    h = link_hash_finish(h ^ entsize);
    return h;
}

static inline bool relink_merged_matches(const RelinkMerged* merged, String8 name, uint32_t type, uint64_t flags, uint64_t entsize, RelinkMergedKind kind, uint64_t key_hash)
{
    return !merged->ended && merged->key_hash == key_hash && merged->kind == kind &&
           (kind == RELINK_MERGED_FRAMES || merged->type == type) && merged->flags == flags && merged->entsize == entsize &&
           merged->name.length == name.length && (name.length == 0 || memcmp(merged->name.pointer, name.pointer, name.length) == 0);
}

static void relink_index_insert(RelinkMergedBucket* buckets, uint32_t bucket_mask, uint64_t key_hash, uint32_t merged_index)
{
    const uint32_t tag = (uint32_t)(key_hash >> 32);
    const __m512i zero = _mm512_setzero_si512();
    uint32_t bucket_at = (uint32_t)key_hash & bucket_mask;
    for (uint32_t probe = 0; probe <= bucket_mask; probe += 1)
    {
        RelinkMergedBucket* const bucket = &buckets[bucket_at];
        const __m512i indices = _mm512_loadu_si512((const __m512i*)bucket->indices);
        const uint32_t empties = (uint32_t)_mm512_cmpeq_epi32_mask(indices, zero);
        if (empties != 0)
        {
            const uint32_t slot = (uint32_t)__builtin_ctz(empties);
            bucket->tags[slot] = tag;
            bucket->indices[slot] = merged_index + 1;
            break;
        }
        bucket_at = (bucket_at + 1) & bucket_mask;
    }
}

static void relink_index_rebuild(RelinkState* state, uint32_t target_live)
{
    uint32_t new_buckets = 4;
    while (new_buckets <= UINT32_MAX / 2 && (uint64_t)new_buckets * 6 <= target_live)
    {
        new_buckets *= 2;
    }
    RelinkMergedBucket* const grown_buckets = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkMergedBucket, new_buckets);
    state->failed = state->failed || grown_buckets == 0;
    if (!state->failed)
    {
        memset(grown_buckets, 0, sizeof(RelinkMergedBucket) * new_buckets);
        const uint32_t new_mask = new_buckets - 1;
        const RelinkMerged* const merged_list = state->merged;
        const uint32_t* const live_list = state->merged_live;
        const uint32_t live_count = state->merged_live_count;
        for (uint32_t i = 0; i < live_count; i += 1)
        {
            const uint32_t idx = live_list[i];
            relink_index_insert(grown_buckets, new_mask, merged_list[idx].key_hash, idx);
        }
        state->merged_rebuild_scans += live_count;
        state->merged_buckets = grown_buckets;
        state->merged_bucket_count = new_buckets;
        state->merged_bucket_used = live_count;
    }
}

// Mark a merged section ended, swap-remove it from merged_live, and retire its hash slot to UINT32_MAX so subsequent
// lookups skip it in O(1), rebuilds scan only live entries, and inserts reuse its slot without breaking probe chains.
static void relink_retire_merged(RelinkState* state, uint32_t merged_index)
{
    RelinkMerged* const merged = &state->merged[merged_index];
    if (!merged->ended)
    {
        merged->ended = true;
        if (merged->group == 0 && merged->kind != RELINK_MERGED_ALONE)
        {
            if (merged->live_pos < state->merged_live_count && state->merged_live[merged->live_pos] == merged_index)
            {
                const uint32_t pos = merged->live_pos;
                const uint32_t last_pos = state->merged_live_count - 1;
                const uint32_t last_index = state->merged_live[last_pos];
                state->merged_live[pos] = last_index;
                state->merged[last_index].live_pos = pos;
                state->merged_live_count = last_pos;
                merged->live_pos = UINT32_MAX;
            }
            if (state->merged_bucket_count != 0)
            {
                const uint32_t target = merged_index + 1;
                const uint32_t bucket_mask = state->merged_bucket_count - 1;
                const __m512i zero = _mm512_setzero_si512();
                const __m512i target_vec = _mm512_set1_epi32((int)target);
                RelinkMergedBucket* const buckets = state->merged_buckets;
                uint32_t bucket_at = (uint32_t)merged->key_hash & bucket_mask;
                for (uint32_t probe = 0; probe <= bucket_mask; probe += 1)
                {
                    RelinkMergedBucket* const bucket = &buckets[bucket_at];
                    const __m512i indices = _mm512_loadu_si512((const __m512i*)bucket->indices);
                    const uint32_t hit = (uint32_t)_mm512_cmpeq_epi32_mask(indices, target_vec);
                    if (hit != 0)
                    {
                        const uint32_t slot = (uint32_t)__builtin_ctz(hit);
                        bucket->indices[slot] = UINT32_MAX;
                        break;
                    }
                    if (_mm512_cmpeq_epi32_mask(indices, zero) != 0)
                    {
                        break;
                    }
                    bucket_at = (bucket_at + 1) & bucket_mask;
                }
            }
        }
    }
}

static uint32_t relink_find_merged(RelinkState* state, String8 name, uint32_t type, uint64_t flags, uint64_t entsize, RelinkMergedKind kind)
{
    uint32_t result = UINT32_MAX;
    if (!state->failed)
    {
        const bool indexed = kind != RELINK_MERGED_ALONE;
        const uint64_t key_hash = indexed ? relink_merged_hash(name, type, flags, entsize, kind) : 0;
        const uint32_t tag = (uint32_t)(key_hash >> 32);
        uint32_t free_bucket = UINT32_MAX;
        uint32_t free_slot = 0;
        bool free_is_empty = false;
        if (indexed && state->merged_bucket_count == 0 && state->merged_live_count != 0)
        {
            relink_index_rebuild(state, state->merged_live_count);
        }
        if (!state->failed && indexed && state->merged_bucket_count != 0)
        {
            const RelinkMergedBucket* const buckets = state->merged_buckets;
            const RelinkMerged* const merged_list = state->merged;
            const uint32_t bucket_mask = state->merged_bucket_count - 1;
            const __m512i zero = _mm512_setzero_si512();
            const __m512i retired_vec = _mm512_set1_epi32((int)UINT32_MAX);
            const __m512i tag_vec = _mm512_set1_epi32((int)tag);
            uint32_t bucket_at = (uint32_t)key_hash & bucket_mask;
            for (uint32_t probe = 0; probe <= bucket_mask; probe += 1)
            {
                const RelinkMergedBucket* const bucket = &buckets[bucket_at];
                const __m512i indices = _mm512_loadu_si512((const __m512i*)bucket->indices);
                const __m512i tags = _mm512_loadu_si512((const __m512i*)bucket->tags);
                const uint32_t empties = (uint32_t)_mm512_cmpeq_epi32_mask(indices, zero);
                const uint32_t retired = (uint32_t)_mm512_cmpeq_epi32_mask(indices, retired_vec);
                const __mmask16 live = (__mmask16)~(empties | retired);
                uint32_t matches = (uint32_t)_mm512_mask_cmpeq_epi32_mask(live, tags, tag_vec);
                while (matches != 0)
                {
                    const uint32_t slot = (uint32_t)__builtin_ctz(matches);
                    matches &= matches - 1;
                    const uint32_t idx = bucket->indices[slot] - 1;
                    if (relink_merged_matches(&merged_list[idx], name, type, flags, entsize, kind, key_hash))
                    {
                        result = idx;
                        break;
                    }
                }
                if (result != UINT32_MAX)
                {
                    break;
                }
                if (free_bucket == UINT32_MAX && (retired | empties) != 0)
                {
                    const uint32_t pick = retired != 0 ? retired : empties;
                    free_bucket = bucket_at;
                    free_slot = (uint32_t)__builtin_ctz(pick);
                    free_is_empty = retired == 0;
                }
                if (empties != 0)
                {
                    break;
                }
                bucket_at = (bucket_at + 1) & bucket_mask;
            }
        }
        if (!state->failed && result == UINT32_MAX)
        {
            if (state->merged_count >= UINT32_MAX - 1)
            {
                state->failed = true;
            }
            if (!state->failed && state->merged_count == state->merged_capacity)
            {
                const uint32_t capacity = state->merged_capacity != 0 ? state->merged_capacity * 2 : 16;
                RelinkMerged* grown = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkMerged, capacity);
                state->failed = grown == 0;
                if (!state->failed)
                {
                    if (state->merged_count != 0)
                    {
                        memcpy(grown, state->merged, sizeof(RelinkMerged) * state->merged_count);
                    }
                    state->merged = grown;
                    state->merged_capacity = capacity;
                }
            }
            if (!state->failed && indexed && state->merged_live_count == state->merged_live_capacity)
            {
                const uint32_t capacity = state->merged_live_capacity != 0 ? state->merged_live_capacity * 2 : 16;
                uint32_t* const grown = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint32_t, capacity);
                state->failed = grown == 0;
                if (!state->failed)
                {
                    if (state->merged_live_count != 0)
                    {
                        memcpy(grown, state->merged_live, sizeof(uint32_t) * state->merged_live_count);
                    }
                    state->merged_live = grown;
                    state->merged_live_capacity = capacity;
                }
            }
            if (!state->failed && indexed)
            {
                const bool need_rebuild = state->merged_bucket_count == 0 || free_bucket == UINT32_MAX ||
                                          (free_is_empty && state->merged_bucket_used >= (uint64_t)state->merged_bucket_count * 8);
                if (need_rebuild)
                {
                    relink_index_rebuild(state, state->merged_live_count + 1);
                    free_bucket = UINT32_MAX;
                }
            }
            if (!state->failed)
            {
                result = state->merged_count;
                const uint32_t live_pos = indexed ? state->merged_live_count : UINT32_MAX;
                state->merged[state->merged_count] = (RelinkMerged){
                    .name = name,
                    .type = type,
                    .flags = flags,
                    .entsize = entsize,
                    .key_hash = key_hash,
                    .kind = kind,
                    .live_pos = live_pos,
                };
                state->merged_count += 1;
                if (indexed)
                {
                    state->merged_live[live_pos] = result;
                    state->merged_live_count += 1;
                    if (free_bucket != UINT32_MAX)
                    {
                        state->merged_buckets[free_bucket].tags[free_slot] = tag;
                        state->merged_buckets[free_bucket].indices[free_slot] = result + 1;
                        state->merged_bucket_used += free_is_empty ? 1 : 0;
                    }
                    else
                    {
                        relink_index_insert(state->merged_buckets, state->merged_bucket_count - 1, key_hash, result);
                        state->merged_bucket_used += 1;
                    }
                }
            }
        }
    }
    return result;
}

static uint64_t relink_align_up(uint64_t value, uint64_t alignment)
{
    const uint64_t modulus = alignment != 0 ? value % alignment : 0;
    return modulus == 0 ? value : value + alignment - modulus;
}

static void relink_place(RelinkState* state, uint32_t merged_index, uint64_t alignment, uint64_t size, uint64_t* offset)
{
    RelinkMerged* merged = &state->merged[merged_index];
    merged->cursor = relink_align_up(merged->cursor, alignment != 0 ? alignment : 1);
    merged->align = merged->align < alignment ? alignment : merged->align;
    *offset = merged->cursor;
    merged->cursor += size;
    merged->size = merged->cursor;
}

static bool relink_add_part(RelinkState* state, RelinkPart part)
{
    bool result = !state->failed;
    if (result && state->part_count == state->part_capacity)
    {
        const uint32_t capacity = state->part_capacity != 0 ? state->part_capacity * 2 : 64;
        RelinkPart* grown = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkPart, capacity);
        result = grown != 0;
        if (result)
        {
            if (state->part_count != 0)
            {
                memcpy(grown, state->parts, sizeof(RelinkPart) * state->part_count);
            }
            state->parts = grown;
            state->part_capacity = capacity;
        }
    }
    if (result)
    {
        state->parts[state->part_count] = part;
        state->part_count += 1;
    }
    state->failed = state->failed || ((!result));
    return result;
}

// Where the last record of an .eh_frame contribution starts, if its records run to its end: UINT64_MAX for one that has a
// terminator, at its end or before it, or bytes that aren't a record. Each record's length gives the next one's place.
static uint64_t relink_last_record(const uint8_t* bytes, uint64_t size)
{
    uint64_t last = UINT64_MAX;
    uint64_t at = 0;
    bool records = bytes != 0;
    while (records && at < size)
    {
        uint32_t length = 0;
        records = size - at >= sizeof(length);
        if (records)
        {
            memcpy(&length, bytes + at, sizeof(length));
            records = length >= 4 && length <= size - at - sizeof(length);
        }
        last = records ? at : UINT64_MAX;
        at += sizeof(length) + (uint64_t)length;
    }
    return last;
}

// Joins the .eh_frame contribution just added, the last part, to the ones before it in its merged section, which ended at
// `end`, so that a reader finds the records it would find in the inputs. The zeros that align the part would read as a
// terminator, where a reader stops: they go into the record before them, as DW_CFA_nops at its end, as GNU ld -r has
// them. After a part that doesn't end with a record, such as crtend.o's terminator, the section takes no more: a
// terminator then ends the records it ended in its own object, and no others.
static void relink_join_frames(RelinkState* state, uint64_t end)
{
    RelinkPart* part = &state->parts[state->part_count - 1];
    RelinkMerged* merged = &state->merged[part->merged];
    if (merged->frame_part != 0)
    {
        state->parts[merged->frame_part - 1].padding += part->offset - end;
    }
    if (part->size != 0)
    {
        part->last_record = relink_last_record(state->link->atoms.bytes[part->atom], part->size);
        if (part->last_record == UINT64_MAX)
        {
            relink_retire_merged(state, part->merged);
        }
        merged->frame_part = state->part_count;
    }
}

static inline uint64_t relink_slot_base(const RelinkState* state, uint32_t object)
{
    return object < state->foreign->object_count ? state->object_slot_base[object] : 0;
}

// An input section's bytes for the merge: its own, or decompressed (SHF_COMPRESSED) into the arena at the
// header's size. `size` takes the merged contribution's size.
static const uint8_t* relink_section_bytes(RelinkState* state, const ForeignObject* input, const Elf64_Shdr* header, uint64_t* size, uint64_t* alignment)
{
    const String8 contents = import_section_bytes(&input->elf, header);
    const uint8_t* result = (const uint8_t*)contents.pointer;
    *size = header->sh_type == SHT_NOBITS ? header->sh_size : contents.length;
    *alignment = header->sh_addralign;
    if (header->sh_type != SHT_NOBITS && (header->sh_flags & SHF_COMPRESSED) != 0)
    {
        Elf64_Chdr compression = { 0 };
        if (contents.length < sizeof(compression))
        {
            state->failed = true;
        }
        else
        {
            memcpy(&compression, contents.pointer, sizeof(compression));
            uint8_t* buffer = compression.ch_size != 0 ? BUSTER_ARENA_PUSH_ARRAY(state->arena, uint8_t, compression.ch_size) : 0;
            const uint8_t* stream = (const uint8_t*)contents.pointer + sizeof(compression);
            const size_t stream_size = contents.length - sizeof(compression);
            const bool inflated = compression.ch_type == ELFCOMPRESS_ZSTD ? zstd_decompress(stream, stream_size, buffer, compression.ch_size) == ZSTD_ERROR_NONE :
                                                                          compression.ch_type == ELFCOMPRESS_ZLIB &&
                                                                          inflate_zlib(stream, stream_size, buffer, compression.ch_size) == INFLATE_ERROR_NONE;
            state->failed = state->failed || ((!inflated || (compression.ch_size != 0 && buffer == 0)));
            result = buffer;
            *size = compression.ch_size;
            *alignment = compression.ch_addralign;
        }
    }
    return result;
}

// The output section a script places input section `name` in (the name itself where no SECTIONS pattern
// claims it, `discarded` for /DISCARD/): the first matching pattern wins, as GNU ld places it. SORT
// pattern order is not honored (contributions keep walk order, which the consumers here tolerate).
static String8 relink_script_place(const LinkerScript* script, String8 name, bool* discarded)
{
    String8 result = name;
    if (script != NULL)
    {
        for (uint32_t i = 0; result.pointer == name.pointer && i < script->item_count; i += 1)
        {
            const LinkerScriptItem* item = &script->items[i];
            if (item->kind != BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
            {
                continue;
            }
            for (uint32_t t = 0; t < item->stmt_count; t += 1)
            {
                const LinkerScriptStmt* stmt = &item->stmts[t];
                if (stmt->kind != BUSTER_LINKER_SCRIPT_STMT_SECTION)
                {
                    continue;
                }
                const LinkerScriptSection* section = &stmt->section;
                for (uint32_t c = 0; c < section->content_count; c += 1)
                {
                    const LinkerScriptContent* content = &section->contents[c];
                    if (content->kind != BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
                    {
                        continue;
                    }
                    for (uint32_t p = 0; p < content->pattern_count; p += 1)
                    {
                        if (linker_script_glob(content->patterns[p].text, name))
                        {
                            *discarded = section->name.length == 9 && memcmp(section->name.pointer, "/DISCARD/", 9) == 0;
                            result = section->name;
                            break;
                        }
                    }
                    if (result.pointer != name.pointer || *discarded)
                    {
                        break;
                    }
                }
                if (result.pointer != name.pointer || *discarded)
                {
                    break;
                }
            }
        }
    }
    return result;
}

// Place every kept contribution: the objects' sections in order (an atom-backed section places its atom, an
// atomless one its own bytes), then the atomless common atoms into .bss. False (state->failed) on the refused
// shapes the header comment names.
static void relink_place_all(RelinkState* state)
{
    const Link* link = state->link;
    for (uint32_t id = 1; !state->failed && id < state->foreign->object_count; id += 1)
    {
        const ForeignObject* input = &state->foreign->objects[id];
        const ImportObject* imported = &state->converted->objects[id];
        if (imported->section_atoms == 0 || input->library != 0)
        {
            continue;
        }
        const uint64_t slot_base = relink_slot_base(state, id);
        uint32_t group_at = 0;
        for (uint32_t section = 1; !state->failed && section < input->elf.section_count; section += 1)
        {
            const Elf64_Shdr header = import_section_header(&input->elf, section);
            if (header.sh_type == SHT_GROUP)
            {
                const uint32_t ordinal = group_at++;
                BUSTER_UNUSED(ordinal);
                // A kept group is its own output section (several groups share the name): the signature's
                // symbol index and the members' header indices, filled at assembly (relink_group_bytes).
                if (input->discarded != 0 && input->discarded[section] != 0)
                {
                    continue;
                }
                // The groups are in section order in the object's list, discarded ones among them. A losing
                // group's own section is not marked discarded, its members are: kept iff a member survives.
                const ImportGroup* group = ordinal < input->group_count ? &input->group_list[ordinal] : 0;
                const bool group_discarded = group == 0 ||
                                             (input->discarded != 0 && group->count != 0 && input->discarded[input->group_sections[group->first]] != 0);
                if (group_discarded)
                {
                    continue;
                }
                if (state->merged_count == state->merged_capacity)
                {
                    const uint32_t capacity = state->merged_capacity != 0 ? state->merged_capacity * 2 : 16;
                    RelinkMerged* grown = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkMerged, capacity);
                    state->failed = state->failed || ((grown == 0));
                    if (!state->failed)
                    {
                        if (state->merged_count != 0)
                        {
                            memcpy(grown, state->merged, sizeof(RelinkMerged) * state->merged_count);
                        }
                        state->merged = grown;
                        state->merged_capacity = capacity;
                    }
                }
                state->failed = state->failed || ((group == 0));
                if (!state->failed)
                {
                    const uint32_t merged = state->merged_count;
                    const String8 group_bytes = import_section_bytes(&input->elf, &header);
                    uint32_t group_flags = 0;
                    state->failed = state->failed || ((group_bytes.length < sizeof(uint32_t)));
                    if (group_bytes.length >= sizeof(uint32_t))
                    {
                        memcpy(&group_flags, group_bytes.pointer, sizeof(group_flags));
                    }
                    state->merged[state->merged_count++] = (RelinkMerged){
                        .name = (String8){ .pointer = (char*)".group", .length = 6 },
                        .type = SHT_GROUP,
                        .flags = 0,
                        .entsize = 4,
                        .align = 4,
                        .size = (1 + group->count) * sizeof(uint32_t),
                        .live_pos = UINT32_MAX,
                        .group = group,
                        .group_object = id,
                        .group_signature = header.sh_info,
                        .group_flags = group_flags,
                    };
                    relink_add_part(state, (RelinkPart){ .merged = merged, .offset = 0, .size = state->merged[merged].size, .object = id, .section = section });
                }
                continue;
            }
            if (header.sh_type == SHT_NULL || header.sh_type == SHT_SYMTAB || header.sh_type == SHT_SYMTAB_SHNDX || header.sh_type == SHT_STRTAB ||
                header.sh_type == SHT_RELA || import_type_is_unread_relocations(header.sh_type) || header.sh_type == BUSTER_IMPORT_SHT_LLVM_ADDRSIG ||
                header.sh_type == BUSTER_IMPORT_SHT_LLVM_CALL_GRAPH_PROFILE || (input->discarded != 0 && input->discarded[section] != 0))
            {
                continue;
            }
            if ((header.sh_flags & SHF_EXCLUDE) != 0 && imported->section_atoms[section] == 0)
            {
                state->failed = true;
                state->excluded_object = id;
                (void)import_section_name(&input->elf, &header, &state->excluded_section);
                continue;
            }
            const AtomId atom = imported->section_atoms[section];
            const uint32_t slot = (uint32_t)(slot_base + section);
            const char* name_at = header.sh_name < input->elf.section_names.length ? input->elf.section_names.pointer + header.sh_name : "";
            String8 name = { .pointer = (char*)name_at, .length = strlen(name_at) };
            bool script_discarded = false;
            const String8 input_name = name;
            name = relink_script_place(state->converted->script, name, &script_discarded);
            // A script-mapped section merges into its output section whatever its input flags and entry
            // size, as GNU ld collects *(.rodata*) into one .rodata (merge/string flags and all).
            const bool script_mapped = name.length != input_name.length || (name.length != 0 && memcmp(name.pointer, input_name.pointer, name.length) != 0);
            const uint64_t key_flags = script_mapped ? ~(uint64_t)(SHF_MERGE | SHF_STRINGS) : ~(uint64_t)0;
            const uint64_t key_entsize = script_mapped ? 0 : header.sh_entsize;
            // Where a script places a group's member, it goes with the others there.
            const bool grouped = (header.sh_flags & SHF_GROUP) != 0 && !script_mapped;
            if (script_discarded)
            {
                continue;
            }
            if (name.length == 18 && memcmp(name.pointer, ".note.gnu.property", 18) == 0)
            {
                if (!state->gnu_property_emitted && state->converted->gnu_property != 0)
                {
                    const uint32_t merged = relink_find_merged(state, name, SHT_NOTE, SHF_ALLOC, 0, RELINK_MERGED_ANY);
                    state->failed = state->failed || merged == UINT32_MAX;
                    if (!state->failed)
                    {
                        uint64_t offset = 0;
                        relink_place(state, merged, 8, state->converted->gnu_property_bytes, &offset);
                        state->section_merged[slot] = merged;
                        state->section_offset[slot] = offset;
                        relink_add_part(state, (RelinkPart){ .merged = merged, .offset = offset, .size = state->converted->gnu_property_bytes, .object = id, .section = section,
                                                             .bytes = state->converted->gnu_property });
                        state->gnu_property_emitted = true;
                    }
                }
                continue;
            }

            if (atom != 0)
            {
                if (state->atom_merged[atom] != UINT32_MAX)
                {
                    // An atom that the import shares between sections, which another of them has placed. The bounds of
                    // __start_ and __stop_ merge none here: a partial link has no plan of them (foreign_link_bounds_plan).
                    state->section_merged[slot] = state->atom_merged[atom];
                    state->section_offset[slot] = state->atom_offset[atom];
                    continue;
                }
                // The input section's own name (through the script's placement), type, flags and entry size
                // key the merge (the atom's are the import's class shorthand: unnamed for the standard
                // sections, and unset by the vector pass). A compressed section (a libsubcmd .debug_info)
                // merges by its decompressed bytes like an atom-less section below, its atom still mapping
                // the section for the rela fill.
                const bool compressed = (header.sh_flags & SHF_COMPRESSED) != 0;
                uint64_t size = link->atoms.size[atom];
                uint64_t alignment = 1ull << link->atoms.alignment_log2[atom];
                const uint8_t* bytes = 0;
                if (compressed)
                {
                    bytes = relink_section_bytes(state, input, &header, &size, &alignment);
                }
                const bool frames = !compressed && link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME;
                const RelinkMergedKind kind = grouped ? RELINK_MERGED_ALONE : frames ? RELINK_MERGED_FRAMES : RELINK_MERGED_ANY;
                const uint64_t flags = header.sh_flags & ~(uint64_t)(SHF_GROUP | (compressed ? SHF_COMPRESSED : 0)) & key_flags;
                uint32_t merged = relink_find_merged(state, name, header.sh_type, flags, key_entsize, kind);
                if (frames && header.sh_size == 0 && merged != UINT32_MAX && state->merged[merged].frame_part != 0)
                {
                    // An empty .eh_frame's symbol is where the records after it start (crtbeginT.o's __EH_FRAME_BEGIN__). It
                    // starts another section with them: after records, the padding that aligns the next ones, by whatever
                    // they ask, could come between the symbol and them.
                    relink_retire_merged(state, merged);
                    merged = relink_find_merged(state, name, header.sh_type, flags, key_entsize, kind);
                }
                state->failed = state->failed || ((merged == UINT32_MAX || (compressed && bytes == 0 && size != 0)));
                if (!state->failed)
                {
                    if (compressed ? state->merged[merged].has_atoms : state->merged[merged].has_inputs)
                    {
                        state->failed = true;
                    }
                    state->merged[merged].has_atoms = state->merged[merged].has_atoms || !compressed;
                    state->merged[merged].has_inputs = compressed || state->merged[merged].has_inputs;
                    const uint64_t end = state->merged[merged].cursor;
                    uint64_t offset = 0;
                    relink_place(state, merged, alignment, size, &offset);
                    state->atom_merged[atom] = merged;
                    state->atom_offset[atom] = offset;
                    state->section_merged[slot] = merged;
                    state->section_offset[slot] = offset;
                    const bool added = relink_add_part(state, (RelinkPart){ .merged = merged, .offset = offset, .size = size, .atom = compressed ? 0 : atom, .object = id, .section = section, .bytes = bytes });
                    if (added && frames)
                    {
                        relink_join_frames(state, end);
                    }
                }
            }
            else
            {
                if (name.length == 0)
                {
                    continue;
                }
                uint64_t size = 0;
                uint64_t alignment = 1;
                const uint8_t* bytes = relink_section_bytes(state, input, &header, &size, &alignment);
                const uint32_t merged = relink_find_merged(state, name, header.sh_type,
                                                           header.sh_flags & ~(uint64_t)(SHF_GROUP | SHF_COMPRESSED) & key_flags, key_entsize,
                                                           grouped ? RELINK_MERGED_ALONE : RELINK_MERGED_ANY);
                state->failed = state->failed || ((merged == UINT32_MAX || (bytes == 0 && size != 0 && header.sh_type != SHT_NOBITS)));
                if (!state->failed)
                {
                    if (state->merged[merged].has_atoms)
                    {
                        state->failed = true;
                    }
                    state->merged[merged].has_inputs = true;
                    uint64_t offset = 0;
                    relink_place(state, merged, alignment, size, &offset);
                    state->section_merged[slot] = merged;
                    state->section_offset[slot] = offset;
                    relink_add_part(state, (RelinkPart){ .merged = merged, .offset = offset, .size = size, .object = id, .section = section, .bytes = bytes });
                }
            }
        }
    }
    // The common atoms (no section of their own) into .bss, and any atom still unplaced refused.
    for (AtomId atom = 1; !state->failed && atom < link->atoms.count; atom += 1)
    {
        if (state->atom_merged[atom] != UINT32_MAX)
        {
            continue;
        }
        const bool common_atom = link->atoms.section[atom].length == 0 && link->atoms.class[atom] == BUSTER_LINK_CLASS_BSS;
        if (!common_atom)
        {
            // An atom of a section the script discards (module.lds's /DISCARD/ of .export_symbol) stays
            // unplaced by design, as GNU ld leaves it out of a relinked module.
            bool discarded = false;
            (void)relink_script_place(state->converted->script, link->atoms.section[atom], &discarded);
            state->failed = !discarded && link->atoms.size[atom] != 0;
            continue;
        }
        const uint32_t merged = relink_find_merged(state, (String8){ .pointer = (char*)".bss", .length = 4 }, SHT_NOBITS, SHF_WRITE | SHF_ALLOC, 0, RELINK_MERGED_ANY);
        state->failed = state->failed || ((merged == UINT32_MAX || state->merged[merged].has_inputs));
        if (!state->failed)
        {
            state->merged[merged].has_atoms = true;
            uint64_t offset = 0;
            relink_place(state, merged, 1ull << link->atoms.alignment_log2[atom], link->atoms.size[atom], &offset);
            state->atom_merged[atom] = merged;
            state->atom_offset[atom] = offset;
            relink_add_part(state, (RelinkPart){ .merged = merged, .offset = offset, .size = link->atoms.size[atom], .atom = atom });
        }
    }
    // The kept groups' member sections carry SHF_GROUP in the output, as GNU ld writes them.
    for (uint32_t merged = 0; !state->failed && merged < state->merged_count; merged += 1)
    {
        const RelinkMerged* group_section = &state->merged[merged];
        if (group_section->group == 0)
        {
            continue;
        }
        const ForeignObject* group_input = &state->foreign->objects[group_section->group_object];
        const uint64_t slot_base = relink_slot_base(state, group_section->group_object);
        for (uint32_t at = 0; at < group_section->group->count; at += 1)
        {
            const uint32_t member = group_input->group_sections[group_section->group->first + at];
            // A rela member names its target's generated rela section, which follows the target's own header.
            const Elf64_Shdr member_header = import_section_header(&group_input->elf, member);
            const bool rela_member = member_header.sh_type == SHT_RELA || member_header.sh_type == SHT_REL;
            const uint32_t base_member = rela_member ? member_header.sh_info : member;
            const uint32_t target = base_member < state->foreign->objects[group_section->group_object].elf.section_count
                                        ? state->section_merged[slot_base + base_member]
                                        : UINT32_MAX;
            state->failed = state->failed || ((target == UINT32_MAX));
            if (target != UINT32_MAX)
            {
                state->merged[target].flags |= SHF_GROUP;
                state->merged[target].rela_grouped = state->merged[target].rela_grouped || rela_member;
            }
        }
    }
}

// -r --build-id's .note.gnu.build-id (#5200): one NT_GNU_BUILD_ID note, its descriptor zero until the file is
// written (relink_build_id_fill), placed after .note.gnu.property, or first without one, as GNU ld places it. The
// merged sections after it move up by one; the placement's maps follow.
static void relink_place_build_id(RelinkState* state, const ForeignRelinkBuildId* build_id)
{
    const uint32_t descriptor = build_id->style == 1 ? 20 : build_id->style == 4 ? build_id->length : BUSTER_EXECUTABLE_BUILD_ID_BYTES;
    const uint64_t size = sizeof(Elf64_Nhdr) + 4 + relink_align_up(descriptor, 4);
    uint8_t* const note = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint8_t, size);
    state->failed = state->failed || note == 0 || descriptor == 0;
    uint32_t at = 0;
    for (uint32_t merged = 0; merged < state->merged_count; merged += 1)
    {
        const RelinkMerged* section = &state->merged[merged];
        at = section->type == SHT_NOTE && section->name.length == 18 && memcmp(section->name.pointer, ".note.gnu.property", 18) == 0 ? merged + 1 : at;
    }
    // An input's own build-id notes (a chained -r) keep their merged section, the new note after them, as GNU ld
    // appends it (a part of bytes beside their atoms: it has no relocations, so it stays out of the atom-or-input
    // rule the relocations' passes need); otherwise relink_find_merged appends a section at the end, which then moves to `at`.
    const uint32_t before = state->merged_count;
    const uint32_t appended = !state->failed ? relink_find_merged(state, (String8){ .pointer = (char*)".note.gnu.build-id", .length = 18 }, SHT_NOTE, SHF_ALLOC, 0, RELINK_MERGED_ANY) : UINT32_MAX;
    state->failed = state->failed || appended == UINT32_MAX;
    at = state->merged_count == before ? appended : at;
    if (!state->failed && state->merged_count != before)
    {
        const RelinkMerged section = state->merged[appended];
        memmove(&state->merged[at + 1], &state->merged[at], sizeof(RelinkMerged) * (appended - at));
        state->merged[at] = section;
        for (AtomId atom = 1; atom < state->link->atoms.count; atom += 1)
        {
            state->atom_merged[atom] += state->atom_merged[atom] != UINT32_MAX && state->atom_merged[atom] >= at ? 1 : 0;
        }
        for (uint64_t slot = 0; slot < state->section_slots; slot += 1)
        {
            state->section_merged[slot] += state->section_merged[slot] != UINT32_MAX && state->section_merged[slot] >= at ? 1 : 0;
        }
        for (uint32_t part = 0; part < state->part_count; part += 1)
        {
            state->parts[part].merged += state->parts[part].merged >= at ? 1 : 0;
        }
        for (uint32_t live = 0; live < state->merged_live_count; live += 1)
        {
            const uint32_t idx = state->merged_live[live];
            state->merged_live[live] = idx == appended ? at : idx >= at ? idx + 1 : idx;
        }
        state->merged_buckets = 0;
        state->merged_bucket_count = 0;
        state->merged_bucket_used = 0;
    }
    if (!state->failed)
    {
        const Elf64_Nhdr header = { .n_namesz = 4, .n_descsz = descriptor, .n_type = NT_GNU_BUILD_ID };
        memset(note, 0, size);
        memcpy(note, &header, sizeof(header));
        memcpy(note + sizeof(header), "GNU", 4);
        uint64_t offset = 0;
        relink_place(state, at, 4, size, &offset);
        relink_add_part(state, (RelinkPart){ .merged = at, .offset = offset, .size = size, .bytes = note });
        state->build_id_merged = at;
        state->build_id_bytes = descriptor;
        state->build_id_offset = offset;
    }
}

// The build-id note's descriptor over the written file (`descriptor` its offset): sha1 (20 bytes) or md5 (the
// own hash's 16 and md5's) over the whole file with the descriptor read as zeros, as a final link's --build-id
// digests its output; uuid's random bytes; or the given bytes.
static bool relink_build_id_fill(const ForeignRelinkBuildId* build_id, const char* path, uint64_t file_size, uint64_t descriptor, uint32_t descriptor_bytes)
{
    // The most bytes a descriptor takes: --build-id=0xHEX's 1,024 (LinkerOptions.build_id).
    uint8_t digest[1024] = { 0 };
    const int file = os_open(path, O_RDWR, 0);
    bool result = file >= 0 && descriptor_bytes <= sizeof(digest);
    if (result && build_id->style == 4)
    {
        memcpy(digest, build_id->bytes, descriptor_bytes);
    }
    else if (result && build_id->style == 3)
    {
        const int random = os_open("/dev/urandom", O_RDONLY, 0);
        result = random >= 0 && os_read(random, digest, descriptor_bytes) == (long)descriptor_bytes;
        if (random >= 0)
        {
            os_close(random);
        }
    }
    else if (result)
    {
        // The file read back a buffer at a time (linker/write_impl.c's own digest of a written file is not in every
        // unit this one is), the descriptor's bytes still the zeros the writer put there.
        ExecutableSha1 sha1;
        ExecutableMd5 md5;
        const bool sha = build_id->style == 1;
        if (sha)
        {
            executable_sha1_begin(&sha1);
        }
        else
        {
            executable_md5_begin(&md5);
        }
        uint8_t buffer[8192];
        uint64_t at = 0;
        while (result && at < file_size)
        {
            const uint64_t wanted = file_size - at < sizeof(buffer) ? file_size - at : sizeof(buffer);
            const long took = os_pread(file, buffer, wanted, (off_t)at);
            result = took > 0;
            if (result && sha)
            {
                executable_sha1_bytes(&sha1, buffer, (uint64_t)took);
            }
            else if (result)
            {
                executable_md5_bytes(&md5, buffer, (uint64_t)took);
            }
            at += result ? (uint64_t)took : 0;
        }
        if (sha)
        {
            executable_sha1_end(&sha1, digest);
        }
        else
        {
            executable_md5_end(&md5, digest);
        }
    }
    result = result && os_pwrite(file, digest, descriptor_bytes, (off_t)descriptor) == (long)descriptor_bytes;
    if (file >= 0)
    {
        result = os_close(file) == 0 && result;
    }
    return result;
}

// The output symbol table's layout: a null entry, the merged sections' symbols, absolute locals, then per
// input its symbol table's FILE symbols and kept locals in their input order (an input that is itself an -r
// output holds one FILE symbol per file it merged, each followed by that file's locals, and GNU ld keeps every
// one, #5200), then any kept local no input entry names, then the globals in link id order. `sym_index` (per link
// symbol, 0 for none emitted) and the counts are filled here; the bytes are built by the writer, which walks the
// inputs the same way (relink_local_walk).
typedef struct RelinkSymtab RelinkSymtab;
struct RelinkSymtab
{
    uint32_t* sym_index;
    // Per merged section: a group signature symbol the conversion dropped (a NOTYPE local in a .group
    // section has no link symbol), its index among the locals, or 0 where the signature has one.
    uint32_t* signature_index;
    // The input symbol index each signature_index entry was laid out from: the words pass overwrites
    // RelinkMerged.group_signature with the output index, after which the input index is gone.
    uint32_t* signature_input;
    uint32_t count;
    // The first input-walk entry (relink_local_walk): after the section, signature and absolute local symbols.
    uint32_t first_local;
    uint32_t first_global;
    uint64_t strtab_size;
};

// An input whose sections and locals the merge takes (a shared library's are not).
static String8 relink_input_name(const Foreign* foreign, uint32_t object, uint32_t symbol)
{
    String8 result = { 0 };
    const ImportSymbols* symbols = &foreign->objects[object].symbols;
    return import_string(symbols->names, import_symbol(symbols, symbol).st_name, &result) ? result : (String8){ 0 };
}

// The name with its default version of the definition that won the name of `record`, or no name if that is a plain one. The
// resolution has the definition's symbol: another one at the same place may have another name, version or binding.
static String8 relink_winner_name(const Foreign* foreign, const ForeignSymver* record)
{
    const uint32_t symbol = foreign->names.symbol[record->name - 1];
    const uint32_t id = foreign->names.winner[record->name - 1].object;
    const ForeignObject* object = &foreign->objects[id];
    const String8 name = relink_input_name(foreign, id, object->first_global + (symbol - object->global_begin));
    return name.length > record->base.length ? name : (String8){ 0 };
}

// The names with versions, as the inputs have them: the link's symbols have the names without, since every other output has the
// versions in tables of their own. A reference or definition name@VERSION is a name of its own in the resolution. One
// name@@VERSION is the bare name's definition, unless another one won that name: then it's an extra symbol.
static void relink_whole_names(RelinkState* state)
{
    const Foreign* foreign = state->foreign;
    const Link* link = state->link;
    const uint32_t total = foreign_link_symver_scan(foreign, 0);
    if (total != 0 || foreign->version_references)
    {
        state->extra = BUSTER_ARENA_PUSH_ARRAY(state->arena, ForeignSymver, (uint64_t)total + 1);
        state->whole_names = BUSTER_ARENA_PUSH_ARRAY(state->arena, String8, link->symbols.count);
        state->failed = state->failed || state->extra == 0 || state->whole_names == 0;
        if (!state->failed)
        {
            memset(state->whole_names, 0, link->symbols.count * sizeof(String8));
            for (uint32_t name = 0; name < foreign->names.count; name += 1)
            {
                const SymbolId symbol = state->converted->names[name];
                if (symbol != 0 && foreign_name_versioned(&foreign->names, name))
                {
                    state->whole_names[symbol] = foreign_name_text(&foreign->names, name);
                }
            }
            const uint32_t count = foreign_link_symver_scan(foreign, state->extra);
            for (uint32_t r = 0; r < count; r += 1)
            {
                const ForeignSymver record = state->extra[r];
                const SymbolId symbol = state->converted->names[record.name - 1];
                if (symbol != 0 && !record.hidden)
                {
                    const String8 name = relink_input_name(foreign, record.object, record.symbol);
                    const String8 won = relink_winner_name(foreign, &record);
                    state->whole_names[symbol] = won;
                    if (!foreign_link_same_text(&won, &name))
                    {
                        state->extra[state->extra_count] = record;
                        state->extra_count += 1;
                    }
                }
            }
        }
    }
}

// A symbol's name in the output.
static String8 relink_symbol_name(const RelinkState* state, SymbolId symbol)
{
    const LinkNames* names = &state->link->names;
    const NameId name = state->link->symbols.name[symbol];
    const String8 whole = state->whole_names != 0 ? state->whole_names[symbol] : (String8){ 0 };
    return whole.length != 0 ? whole : (String8){ .pointer = (char*)names->bytes[name], .length = names->length[name] };
}

static bool relink_object_kept(const RelinkState* state, uint32_t id)
{
    return state->converted->objects[id].section_atoms != 0 && state->foreign->objects[id].library == 0;
}

// A named local link symbol in a placed input's atom: one the output's locals keep.
static bool relink_local_kept(const RelinkState* state, SymbolId symbol)
{
    const Link* link = state->link;
    const AtomId atom = link->symbols.atom[symbol];
    return relink_symbol_is_local(link->symbols.flags[symbol]) && atom != 0 && link->names.length[link->symbols.name[symbol]] != 0 &&
           link->atoms.unit[atom] < state->foreign->object_count && relink_object_kept(state, link->atoms.unit[atom]);
}

// Input `id`'s symbol `at` in the locals' walk: a FILE symbol (its basename in `file_name`), or the kept local it
// converted to (0 for every other entry). Two entries may name one local: the first takes it.
static SymbolId relink_local_walk(const RelinkState* state, uint32_t id, uint32_t at, const char** file_name)
{
    const ForeignObject* input = &state->foreign->objects[id];
    const ImportObject* imported = &state->converted->objects[id];
    const Elf64_Sym symbol = import_symbol(&input->symbols, at);
    SymbolId result = 0;
    *file_name = 0;
    if (ELF64_ST_TYPE(symbol.st_info) == STT_FILE)
    {
        const char* name = symbol.st_name < input->symbols.names.length ? input->symbols.names.pointer + symbol.st_name : "";
        const char* slash = strrchr(name, '/');
        *file_name = slash != 0 ? slash + 1 : name;
    }
    else if (ELF64_ST_BIND(symbol.st_info) == STB_LOCAL && at < imported->symbol_count)
    {
        const SymbolId converted = imported->symbols[at];
        result = converted != 0 && relink_local_kept(state, converted) ? converted : 0;
    }
    return result;
}

// Linker-script assignment and ASSERT evaluation for -r -T (#6399): multi-pass in script order (matching
// GNU ld and lld), tracking absolute and section-relative values, with an explicit stack (no recursion).
#define BUSTER_RELINK_SCRIPT_OK 0
#define BUSTER_RELINK_SCRIPT_PENDING 1
#define BUSTER_RELINK_SCRIPT_ERROR 2
#define BUSTER_RELINK_SCRIPT_EVAL_STACK 2048
#define BUSTER_RELINK_SCRIPT_MAX_PASSES 128

typedef struct RelinkScriptValue RelinkScriptValue;
struct RelinkScriptValue
{
    uint64_t value;
    // Merged section index (0 .. state->merged_count - 1), or UINT32_MAX for SHN_ABS.
    uint32_t section;
};

typedef struct RelinkScriptVar RelinkScriptVar;
struct RelinkScriptVar
{
    String8 name;
    RelinkScriptValue prev;
    RelinkScriptValue cur;
    bool has_prev;
    bool has_cur;
    bool plain;
    bool written;
    bool active;
    bool locked;
    bool hidden;
    SymbolId emit_sym;
};

typedef struct RelinkScriptOp RelinkScriptOp;
struct RelinkScriptOp
{
    // 0 assignment/PROVIDE, 1 ASSERT statement, 2 location-counter assignment ('.' = ...).
    uint8_t kind;
    String8 name;
    uint32_t var;
    bool plus;
    bool conditional;
    bool hidden;
    const LinkerScriptExpr* expr;
    RelinkScriptValue dot;
    bool dot_valid;
};

typedef struct RelinkScriptEvalFrame RelinkScriptEvalFrame;
struct RelinkScriptEvalFrame
{
    const LinkerScriptExpr* expr;
    uint8_t stage;
    RelinkScriptValue first;
};

typedef struct RelinkScriptCtx RelinkScriptCtx;
struct RelinkScriptCtx
{
    RelinkState* state;
    const LinkerScript* script;
    RelinkScriptOp* ops;
    uint32_t op_count;
    RelinkScriptVar* vars;
    uint32_t var_count;
    RelinkScriptEvalFrame* stack;
    bool activated;
    bool check_asserts;
};

static RelinkScriptValue relink_script_val(uint64_t value, uint32_t section)
{
    return (RelinkScriptValue){
        .value = value,
        .section = section,
    };
}

static bool relink_script_same_name(String8 a, String8 b)
{
    return a.length == b.length && (a.length == 0 || memcmp(a.pointer, b.pointer, a.length) == 0);
}

static String8 relink_script_lit(const char* text)
{
    return (String8){
        .pointer = (char*)text,
        .length = strlen(text),
    };
}

static void relink_script_fail(RelinkState* state, String8 name, const char* reason)
{
    if (!state->failed)
    {
        state->failed = true;
        state->script_error_name = name;
        state->script_error_reason = relink_script_lit(reason);
    }
}

static bool relink_script_is_override_locked(const RelinkState* state, String8 name)
{
    bool locked = false;
    for (uint32_t d = 0; !locked && d < state->converted->defsym_count; d += 1)
    {
        locked = relink_script_same_name(state->converted->defsyms[d].name, name);
    }
    for (uint32_t a = 0; !locked && a < state->foreign->script_assignment_count; a += 1)
    {
        const ImportScriptAssignment* candidate = &state->foreign->script_assignments[a];
        if (relink_script_same_name(candidate->name, name))
        {
            const uint32_t id = foreign_link_name_id(state->foreign, name);
            const uint8_t res = id != 0 ? state->foreign->names.resolution[id - 1] : FOREIGN_RESOLUTION_UNDEFINED;
            const bool obj_defined = res == FOREIGN_RESOLUTION_STRONG || res == FOREIGN_RESOLUTION_WEAK || res == FOREIGN_RESOLUTION_COMMON;
            locked = res != FOREIGN_RESOLUTION_SHARED && (!candidate->provide || !obj_defined);
        }
    }
    return locked;
}

static SymbolId relink_script_find_symbol(const RelinkState* state, String8 name)
{
    const Link* link = state->link;
    SymbolId found = 0;
    for (SymbolId s = 1; found == 0 && s < link->symbols.count; s += 1)
    {
        const bool obj_local = link->symbols.atom[s] != 0 && (link->symbols.flags[s] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
        const NameId nid = link->symbols.name[s];
        if (!obj_local && nid != 0 && nid < link->names.count && link->names.length[nid] == name.length &&
            (name.length == 0 || memcmp(link->names.bytes[nid], name.pointer, name.length) == 0))
        {
            found = s;
        }
    }
    return found;
}

// Unique merged section index for `name`, UINT32_MAX if absent, or UINT32_MAX - 1 if split across sections.
static uint32_t relink_script_find_merged(const RelinkState* state, String8 name)
{
    uint32_t found = UINT32_MAX;
    uint32_t matches = 0;
    for (uint32_t m = 0; m < state->merged_count; m += 1)
    {
        if (state->merged[m].group == 0 && relink_script_same_name(state->merged[m].name, name))
        {
            found = m;
            matches += 1;
        }
    }
    return matches == 1 ? found : matches == 0 ? UINT32_MAX : UINT32_MAX - 1;
}

static bool relink_script_declares_section(const LinkerScript* script, String8 name)
{
    bool found = false;
    for (uint32_t i = 0; !found && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        for (uint32_t t = 0; !found && item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS && t < item->stmt_count; t += 1)
        {
            found = item->stmts[t].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && relink_script_same_name(item->stmts[t].section.name, name);
        }
    }
    return found;
}

// Pre-existing (non-placeholder) definition of `name`: object atom, object SHN_ABS, --defsym, or implicit script.
static bool relink_script_predefined(const RelinkScriptCtx* ctx, String8 name, RelinkScriptValue* out)
{
    const RelinkState* state = ctx->state;
    const Link* link = state->link;
    const SymbolId sym = relink_script_find_symbol(state, name);
    bool found = false;
    if (sym != 0)
    {
        const AtomId atom = link->symbols.atom[sym];
        if (atom != 0 && state->atom_merged[atom] != UINT32_MAX)
        {
            *out = relink_script_val(state->atom_offset[atom] + link->symbols.value[sym], state->atom_merged[atom]);
            found = true;
        }
        else if (atom == 0 && link->symbols.source[sym] == BUSTER_LINK_SOURCE_ABSOLUTE &&
                 (relink_script_is_override_locked(state, name) || !linker_script_defines(ctx->script, name)))
        {
            *out = relink_script_val(link->symbols.value[sym], UINT32_MAX);
            found = true;
        }
    }
    return found;
}

static uint32_t relink_script_find_var(const RelinkScriptCtx* ctx, String8 name)
{
    uint32_t found = UINT32_MAX;
    for (uint32_t i = 0; found == UINT32_MAX && i < ctx->var_count; i += 1)
    {
        if (relink_script_same_name(ctx->vars[i].name, name))
        {
            found = i;
        }
    }
    return found;
}

static uint32_t relink_script_intern_var(RelinkScriptCtx* ctx, String8 name, bool conditional, bool plus)
{
    uint32_t idx = relink_script_find_var(ctx, name);
    if (idx == UINT32_MAX)
    {
        idx = ctx->var_count++;
        ctx->vars[idx] = (RelinkScriptVar){
            .name = name,
        };
    }
    RelinkScriptVar* var = &ctx->vars[idx];
    const SymbolId sym = relink_script_find_symbol(ctx->state, name);
    RelinkScriptValue ignored = relink_script_val(0, UINT32_MAX);
    const bool override_locked = relink_script_is_override_locked(ctx->state, name);
    const bool predef = relink_script_predefined(ctx, name, &ignored);
    var->plain = var->plain || (!conditional && !plus);
    var->written = var->written || !conditional;
    var->locked = var->written ? override_locked : (override_locked || predef);
    var->active = var->active || var->written || (!var->locked && sym != 0);
    var->emit_sym = !var->locked ? sym : 0;
    return idx;
}

static void relink_script_push_op(RelinkScriptCtx* ctx, uint8_t kind, String8 name, bool plus, bool conditional, bool hidden,
                                  const LinkerScriptExpr* expr, RelinkScriptValue dot, bool dot_valid)
{
    const bool is_dot = kind == 0 && linker_script_name_is(name, ".");
    const uint32_t var = (kind == 0 && !is_dot) ? relink_script_intern_var(ctx, name, conditional, plus) : UINT32_MAX;
    ctx->ops[ctx->op_count++] = (RelinkScriptOp){
        .kind = is_dot ? 2 : kind,
        .name = name,
        .var = var,
        .plus = plus,
        .conditional = conditional,
        .hidden = hidden,
        .expr = expr,
        .dot = dot,
        .dot_valid = dot_valid,
    };
}

static uint8_t relink_script_lookup(RelinkScriptCtx* ctx, String8 name, RelinkScriptValue* out, const char** reason)
{
    uint8_t status = BUSTER_RELINK_SCRIPT_ERROR;
    const uint32_t v = relink_script_find_var(ctx, name);
    if (v != UINT32_MAX)
    {
        RelinkScriptVar* var = &ctx->vars[v];
        if (var->has_cur || var->has_prev)
        {
            *out = var->has_cur ? var->cur : var->prev;
            status = BUSTER_RELINK_SCRIPT_OK;
        }
        else if (var->locked && relink_script_predefined(ctx, name, out))
        {
            status = BUSTER_RELINK_SCRIPT_OK;
        }
        else
        {
            ctx->activated = ctx->activated || !var->active;
            var->active = true;
            status = BUSTER_RELINK_SCRIPT_PENDING;
        }
    }
    else if (relink_script_predefined(ctx, name, out))
    {
        status = BUSTER_RELINK_SCRIPT_OK;
    }
    else
    {
        *reason = "undefined symbol in expression";
    }
    return status;
}

static bool relink_script_apply_binary(uint32_t op, RelinkScriptValue left, RelinkScriptValue right, RelinkScriptValue* out, const char** reason)
{
    bool ok = false;
    *out = relink_script_val(0, UINT32_MAX);
    const bool left_abs = left.section == UINT32_MAX;
    const bool right_abs = right.section == UINT32_MAX;
    if (left_abs && right_abs)
    {
        ok = linker_script_apply(op, left.value, right.value, &out->value);
        *reason = ok ? *reason : ((op == '/' || op == '%') ? "division by zero" : "unsupported binary operator");
    }
    else if (op == '+' && left_abs != right_abs)
    {
        *out = relink_script_val(left.value + right.value, left_abs ? right.section : left.section);
        ok = true;
    }
    else if (op == '-' && !left_abs && (right_abs || left.section == right.section))
    {
        *out = relink_script_val(left.value - right.value, right_abs ? left.section : UINT32_MAX);
        ok = true;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_LAND || op == BUSTER_LINKER_SCRIPT_TOKEN_LOR)
    {
        const bool truth = op == BUSTER_LINKER_SCRIPT_TOKEN_LAND ? (left.value != 0 && right.value != 0) : (left.value != 0 || right.value != 0);
        *out = relink_script_val(truth ? 1 : 0, UINT32_MAX);
        ok = true;
    }
    else if (!left_abs && !right_abs && left.section == right.section &&
             (op == BUSTER_LINKER_SCRIPT_TOKEN_EQ || op == BUSTER_LINKER_SCRIPT_TOKEN_NE || op == '<' || op == '>' ||
              op == BUSTER_LINKER_SCRIPT_TOKEN_LE || op == BUSTER_LINKER_SCRIPT_TOKEN_GE))
    {
        ok = linker_script_apply(op, left.value, right.value, &out->value);
    }
    else
    {
        *reason = op == '-' ? "cannot subtract values from different sections in -r" : "unsupported arithmetic on section-relative value in -r";
    }
    return ok;
}

static bool relink_script_align_value(const RelinkState* state, RelinkScriptValue target, RelinkScriptValue align_val, RelinkScriptValue* out, const char** reason)
{
    bool ok = false;
    if (align_val.section != UINT32_MAX || align_val.value == 0)
    {
        *reason = "invalid ALIGN argument";
    }
    else if (target.section != UINT32_MAX && target.value % align_val.value != 0 &&
             (state->merged[target.section].align == 0 || state->merged[target.section].align % align_val.value != 0))
    {
        *reason = "cannot ALIGN section-relative value past section alignment in -r";
    }
    else
    {
        *out = relink_script_val(relink_align_up(target.value, align_val.value), target.section);
        ok = true;
    }
    return ok;
}

static uint8_t relink_script_push(RelinkScriptCtx* ctx, uint32_t* sp, const LinkerScriptExpr* child, const char** reason)
{
    uint8_t status = BUSTER_RELINK_SCRIPT_ERROR;
    if (child == NULL)
    {
        *reason = "malformed expression";
    }
    else if (*sp >= BUSTER_RELINK_SCRIPT_EVAL_STACK)
    {
        *reason = "expression too deep";
    }
    else
    {
        ctx->stack[(*sp)++] = (RelinkScriptEvalFrame){
            .expr = child,
        };
        status = BUSTER_RELINK_SCRIPT_OK;
    }
    return status;
}

// Iterative expression evaluator (explicit stack, no recursion).
static uint8_t relink_script_eval(RelinkScriptCtx* ctx, const LinkerScriptExpr* root, RelinkScriptValue dot, bool dot_valid,
                                  RelinkScriptValue* out, const char** reason)
{
    uint32_t sp = 0;
    *reason = "unsupported expression in -r";
    uint8_t status = relink_script_push(ctx, &sp, root, reason);
    RelinkScriptValue last = relink_script_val(0, UINT32_MAX);
    while (status == BUSTER_RELINK_SCRIPT_OK && sp != 0)
    {
        RelinkScriptEvalFrame* frame = &ctx->stack[sp - 1];
        const LinkerScriptExpr* expr = frame->expr;
        if (frame->stage == 0)
        {
            if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_NUMBER)
            {
                last = relink_script_val(expr->number, UINT32_MAX);
                sp -= 1;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_DOT)
            {
                status = dot_valid ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                *reason = dot_valid ? *reason : "location counter '.' is not known here in -r";
                last = dot;
                sp -= dot_valid ? 1 : 0;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_SYMBOL)
            {
                status = relink_script_lookup(ctx, expr->name, &last, reason);
                sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_UNARY || expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY ||
                     expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
            {
                frame->stage = 1;
                status = relink_script_push(ctx, &sp, expr->a, reason);
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL)
            {
                if (linker_script_name_is(expr->name, "SIZEOF"))
                {
                    const uint32_t m = relink_script_find_merged(ctx->state, expr->text);
                    const bool declared = m == UINT32_MAX && relink_script_declares_section(ctx->script, expr->text);
                    status = (m < ctx->state->merged_count || declared) ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                    *reason = m == UINT32_MAX ? "unknown section in SIZEOF" : "ambiguous split section in SIZEOF";
                    last = relink_script_val(declared ? 0 : (m < ctx->state->merged_count ? ctx->state->merged[m].size : 0), UINT32_MAX);
                    sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
                }
                else if (linker_script_name_is(expr->name, "ADDR"))
                {
                    const uint32_t m = relink_script_find_merged(ctx->state, expr->text);
                    status = m < ctx->state->merged_count ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                    *reason = m < ctx->state->merged_count ? *reason : "section has no unique output for ADDR in -r";
                    last = relink_script_val(0, m);
                    sp -= m < ctx->state->merged_count ? 1 : 0;
                }
                else if (linker_script_name_is(expr->name, "LOADADDR"))
                {
                    *reason = "LOADADDR is not supported in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else if (linker_script_name_is(expr->name, "CONSTANT"))
                {
                    last = relink_script_val(0x1000, UINT32_MAX);
                    sp -= 1;
                }
                else if (linker_script_name_is(expr->name, "DEFINED"))
                {
                    const uint32_t v = relink_script_find_var(ctx, expr->text);
                    RelinkScriptValue ignored = relink_script_val(0, UINT32_MAX);
                    const bool is_def = v != UINT32_MAX ? (ctx->vars[v].locked ? relink_script_predefined(ctx, expr->text, &ignored) : ctx->vars[v].has_cur)
                                                        : relink_script_predefined(ctx, expr->text, &ignored);
                    last = relink_script_val(is_def ? 1 : 0, UINT32_MAX);
                    sp -= 1;
                }
                else
                {
                    frame->stage = 1;
                    status = relink_script_push(ctx, &sp, expr->a, reason);
                }
            }
            else
            {
                *reason = expr->kind == BUSTER_LINKER_SCRIPT_EXPR_HEADERS ? "SIZEOF_HEADERS is not supported in -r" : *reason;
                status = BUSTER_RELINK_SCRIPT_ERROR;
            }
        }
        else if (frame->stage == 1)
        {
            if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_UNARY)
            {
                if (expr->op == '!')
                {
                    last = relink_script_val(last.value == 0 ? 1 : 0, UINT32_MAX);
                    sp -= 1;
                }
                else
                {
                    status = last.section == UINT32_MAX ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                    *reason = last.section == UINT32_MAX ? *reason : "unary operator on section-relative value in -r";
                    last.value = expr->op == '-' ? 0 - last.value : ~last.value;
                    sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY)
            {
                frame->first = last;
                frame->stage = 2;
                status = relink_script_push(ctx, &sp, expr->b, reason);
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
            {
                frame->stage = 2;
                status = relink_script_push(ctx, &sp, last.value != 0 ? expr->b : expr->c, reason);
            }
            else if (linker_script_name_is(expr->name, "SEGMENT_START"))
            {
                sp -= 1;
            }
            else if (linker_script_name_is(expr->name, "ABSOLUTE"))
            {
                last.section = UINT32_MAX;
                sp -= 1;
            }
            else if (linker_script_name_is(expr->name, "ASSERT"))
            {
                status = (ctx->check_asserts && last.value == 0) ? BUSTER_RELINK_SCRIPT_ERROR : BUSTER_RELINK_SCRIPT_OK;
                *reason = status == BUSTER_RELINK_SCRIPT_ERROR ? "assertion failed" : *reason;
                sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
            }
            else if (linker_script_name_is(expr->name, "ALIGN") && expr->b == NULL)
            {
                if (!dot_valid)
                {
                    *reason = "one-argument ALIGN requires known '.' in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    status = relink_script_align_value(ctx->state, dot, last, &last, reason) ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                    sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
                }
            }
            else
            {
                frame->first = last;
                frame->stage = 2;
                status = relink_script_push(ctx, &sp, expr->b, reason);
            }
        }
        else
        {
            if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
            {
                sp -= 1;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY)
            {
                status = relink_script_apply_binary(expr->op, frame->first, last, &last, reason) ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
            }
            else if (linker_script_name_is(expr->name, "ALIGN"))
            {
                status = relink_script_align_value(ctx->state, frame->first, last, &last, reason) ? BUSTER_RELINK_SCRIPT_OK : BUSTER_RELINK_SCRIPT_ERROR;
                sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
            }
            else if (linker_script_name_is(expr->name, "MAX") || linker_script_name_is(expr->name, "MIN"))
            {
                if (frame->first.section != last.section)
                {
                    *reason = "MAX/MIN across different sections in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    const bool is_max = linker_script_name_is(expr->name, "MAX");
                    last.value = is_max ? (frame->first.value > last.value ? frame->first.value : last.value)
                                        : (frame->first.value < last.value ? frame->first.value : last.value);
                    sp -= 1;
                }
            }
            else
            {
                status = BUSTER_RELINK_SCRIPT_ERROR;
            }
        }
    }
    *out = status == BUSTER_RELINK_SCRIPT_OK ? last : relink_script_val(0, UINT32_MAX);
    return status;
}

static void relink_script_collect(RelinkScriptCtx* ctx)
{
    RelinkState* state = ctx->state;
    const LinkerScript* script = ctx->script;
    const RelinkScriptValue no_dot = relink_script_val(0, UINT32_MAX);
    for (uint32_t i = 0; !state->failed && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_INSERTED)
        {
            relink_script_fail(state, item->name, "INSERT script is not supported with -r");
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSIGN || item->kind == BUSTER_LINKER_SCRIPT_ITEM_PROVIDE)
        {
            relink_script_push_op(ctx, 0, item->name, item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSIGN && item->plus,
                                  item->kind == BUSTER_LINKER_SCRIPT_ITEM_PROVIDE && item->conditional, item->hidden, item->expr, no_dot, false);
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSERT)
        {
            relink_script_push_op(ctx, 1, relink_script_lit("ASSERT"), false, false, false, item->expr, no_dot, false);
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
        {
            RelinkScriptValue dot = no_dot;
            bool dot_valid = false;
            for (uint32_t t = 0; !state->failed && t < item->stmt_count; t += 1)
            {
                const LinkerScriptStmt* stmt = &item->stmts[t];
                if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN || stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE)
                {
                    relink_script_push_op(ctx, 0, stmt->name, stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN && stmt->plus,
                                          stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE && stmt->conditional, stmt->hidden, stmt->expr, dot, dot_valid);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSERT)
                {
                    relink_script_push_op(ctx, 1, relink_script_lit("ASSERT"), false, false, false, stmt->expr, dot, dot_valid);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION)
                {
                    const LinkerScriptSection* section = &stmt->section;
                    const uint32_t sec_idx = relink_script_find_merged(state, section->name);
                    uint32_t first_input = UINT32_MAX;
                    uint32_t last_input = 0;
                    bool layout_changed = false;
                    for (uint32_t c = 0; c < section->content_count; c += 1)
                    {
                        const uint8_t ck = section->contents[c].kind;
                        if (ck == BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
                        {
                            first_input = first_input == UINT32_MAX ? c : first_input;
                            last_input = c;
                        }
                        else if (ck == BUSTER_LINKER_SCRIPT_CONTENT_DATA || ck == BUSTER_LINKER_SCRIPT_CONTENT_FILL ||
                                 ck == BUSTER_LINKER_SCRIPT_CONTENT_CONSTRUCTORS)
                        {
                            layout_changed = true;
                        }
                    }
                    const bool unique_sec = sec_idx < state->merged_count && !layout_changed;
                    for (uint32_t c = 0; c < section->content_count; c += 1)
                    {
                        const LinkerScriptContent* content = &section->contents[c];
                        const bool at_start = first_input == UINT32_MAX || c < first_input;
                        const bool at_end = first_input != UINT32_MAX && c > last_input;
                        const bool c_dot_valid = unique_sec && (at_start || at_end);
                        const RelinkScriptValue c_dot = c_dot_valid ? relink_script_val(at_end ? state->merged[sec_idx].size : 0, sec_idx) : no_dot;
                        if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN || content->kind == BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE)
                        {
                            relink_script_push_op(ctx, 0, content->name, content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN && content->plus,
                                                  content->kind == BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE && content->conditional, content->hidden, content->expr,
                                                  c_dot, c_dot_valid);
                        }
                        else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSERT)
                        {
                            relink_script_push_op(ctx, 1, relink_script_lit("ASSERT"), false, false, false, content->expr, c_dot, c_dot_valid);
                        }
                    }
                    dot_valid = unique_sec;
                    dot = unique_sec ? relink_script_val(state->merged[sec_idx].size, sec_idx) : no_dot;
                }
            }
        }
    }
}

static void relink_script_evaluate(RelinkState* state)
{
    const LinkerScript* script = state->converted->script;
    const uint32_t sym_count = state->link->symbols.count != 0 ? state->link->symbols.count : 1;
    uint32_t max_ops = script->item_count + 1;
    for (uint32_t i = 0; i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        for (uint32_t t = 0; item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS && t < item->stmt_count; t += 1)
        {
            max_ops += 1 + (item->stmts[t].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION ? item->stmts[t].section.content_count : 0);
        }
    }
    state->script_sym_kind = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint8_t, sym_count);
    state->script_sym_merged = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint32_t, sym_count);
    state->script_sym_value = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint64_t, sym_count);
    RelinkScriptCtx ctx = {
        .state = state,
        .script = script,
        .ops = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkScriptOp, max_ops),
        .vars = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkScriptVar, max_ops),
        .stack = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkScriptEvalFrame, BUSTER_RELINK_SCRIPT_EVAL_STACK),
    };
    if (state->script_sym_kind == 0 || state->script_sym_merged == 0 || state->script_sym_value == 0 ||
        ctx.ops == 0 || ctx.vars == 0 || ctx.stack == 0)
    {
        relink_script_fail(state, relink_script_lit("script"), "out of memory");
    }
    else
    {
        memset(state->script_sym_kind, 0, sizeof(uint8_t) * sym_count);
        memset(state->script_sym_merged, 0xff, sizeof(uint32_t) * sym_count);
        memset(state->script_sym_value, 0, sizeof(uint64_t) * sym_count);
        relink_script_collect(&ctx);
    }
    const uint32_t bound = ctx.var_count + 4 < BUSTER_RELINK_SCRIPT_MAX_PASSES ? ctx.var_count + 4 : BUSTER_RELINK_SCRIPT_MAX_PASSES;
    bool converged = false;
    bool final_pass = false;
    for (uint32_t pass = 0; !state->failed && !converged; pass += 1)
    {
        for (uint32_t v = 0; v < ctx.var_count; v += 1)
        {
            ctx.vars[v].has_cur = false;
        }
        ctx.activated = false;
        ctx.check_asserts = final_pass;
        bool unresolved = false;
        uint32_t first_unresolved = UINT32_MAX;
        for (uint32_t i = 0; !state->failed && i < ctx.op_count; i += 1)
        {
            const RelinkScriptOp* op = &ctx.ops[i];
            RelinkScriptVar* var = op->kind == 0 ? &ctx.vars[op->var] : 0;
            if (var != 0 && op->conditional && (var->plain || var->locked || !var->active || var->has_cur))
            {
                continue;
            }
            const char* reason = "unsupported expression in -r";
            RelinkScriptValue base = relink_script_val(0, UINT32_MAX);
            RelinkScriptValue val = relink_script_val(0, UINT32_MAX);
            const uint8_t base_st = (var != 0 && op->plus) ? relink_script_lookup(&ctx, op->name, &base, &reason) : BUSTER_RELINK_SCRIPT_OK;
            const uint8_t st = base_st == BUSTER_RELINK_SCRIPT_OK ? relink_script_eval(&ctx, op->expr, op->dot, op->dot_valid, &val, &reason) : base_st;
            if (st == BUSTER_RELINK_SCRIPT_ERROR)
            {
                relink_script_fail(state, op->name, reason);
            }
            else if (st == BUSTER_RELINK_SCRIPT_PENDING)
            {
                unresolved = true;
                first_unresolved = first_unresolved == UINT32_MAX ? i : first_unresolved;
            }
            else if (op->kind == 1)
            {
                if (final_pass && val.value == 0)
                {
                    relink_script_fail(state, op->name, "assertion failed");
                }
            }
            else if (op->kind == 2)
            {
                if (final_pass)
                {
                    bool unchanged = false;
                    if (op->dot_valid)
                    {
                        const bool combined = !op->plus || relink_script_apply_binary('+', op->dot, val, &val, &reason);
                        unchanged = combined && val.section == op->dot.section && val.value == op->dot.value;
                    }
                    else
                    {
                        unchanged = !op->plus && val.section == UINT32_MAX && val.value == 0;
                    }
                    if (!unchanged)
                    {
                        relink_script_fail(state, op->name, "location counter assignment moves layout in -r");
                    }
                }
            }
            else if (op->plus && !relink_script_apply_binary('+', base, val, &val, &reason))
            {
                relink_script_fail(state, op->name, reason);
            }
            else
            {
                var->cur = val;
                var->has_cur = true;
                var->hidden = var->hidden || op->hidden;
            }
        }
        bool changed = false;
        for (uint32_t v = 0; !state->failed && v < ctx.var_count; v += 1)
        {
            RelinkScriptVar* var = &ctx.vars[v];
            const bool diff = var->has_cur != var->has_prev ||
                              (var->has_cur && (var->cur.value != var->prev.value || var->cur.section != var->prev.section));
            changed = changed || diff;
            var->has_prev = var->has_cur;
            var->prev = var->cur;
        }
        if (!state->failed)
        {
            if (final_pass)
            {
                converged = true;
            }
            else if (!unresolved && !changed && !ctx.activated)
            {
                final_pass = true;
            }
            else if (!changed && !ctx.activated)
            {
                relink_script_fail(state, ctx.ops[first_unresolved].name, "unresolved or circular symbol reference");
            }
            else if (pass >= bound)
            {
                relink_script_fail(state, relink_script_lit("script"), "script assignments did not converge");
            }
        }
    }
    uint32_t extra_needed = 0;
    for (uint32_t v = 0; !state->failed && v < ctx.var_count; v += 1)
    {
        const RelinkScriptVar* var = &ctx.vars[v];
        if (var->emit_sym != 0 && var->has_cur)
        {
            state->script_sym_kind[var->emit_sym] = var->cur.section == UINT32_MAX ? 1 : 2;
            state->script_sym_merged[var->emit_sym] = var->cur.section;
            state->script_sym_value[var->emit_sym] = var->cur.value;
        }
        else if (var->emit_sym == 0 && !var->locked && var->active && var->has_cur)
        {
            extra_needed += 1;
        }
    }
    if (!state->failed && extra_needed != 0)
    {
        state->script_extra = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkScriptExtra, extra_needed);
        if (state->script_extra == 0)
        {
            relink_script_fail(state, relink_script_lit("script"), "out of memory");
        }
        else
        {
            for (uint32_t v = 0; v < ctx.var_count; v += 1)
            {
                const RelinkScriptVar* var = &ctx.vars[v];
                if (var->emit_sym == 0 && !var->locked && var->active && var->has_cur)
                {
                    state->script_extra[state->script_extra_count++] = (RelinkScriptExtra){
                        .name = var->name,
                        .merged = var->cur.section,
                        .value = var->cur.value,
                        .hidden = var->hidden,
                    };
                }
            }
        }
    }
}

static void relink_symtab_layout(RelinkState* state, RelinkSymtab* layout)
{
    const Link* link = state->link;
    uint32_t next = 1;
    uint64_t names = 1;
    for (uint32_t i = 0; i < state->merged_count; i += 1)
    {
        next += 1;
    }
    for (uint32_t merged = 0; merged < state->merged_count; merged += 1)
    {
        const RelinkMerged* group_section = &state->merged[merged];
        if (group_section->group == 0 || group_section->group_object == 0 || group_section->group_object >= state->foreign->object_count ||
            group_section->group_signature == 0 ||
            group_section->group_signature >= state->converted->objects[group_section->group_object].symbol_count ||
            state->converted->objects[group_section->group_object].symbols[group_section->group_signature] != 0)
        {
            continue;
        }
        const ForeignObject* input = &state->foreign->objects[group_section->group_object];
        const Elf64_Sym in_symbol = import_symbol(&input->symbols, group_section->group_signature);
        const char* in_name = in_symbol.st_name < input->symbols.names.length ? input->symbols.names.pointer + in_symbol.st_name : "";
        layout->signature_index[merged] = next++;
        layout->signature_input[merged] = group_section->group_signature;
        names += strlen(in_name) + 1;
    }
    for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
    {
        if (relink_symbol_is_local(link->symbols.flags[symbol]) && link->symbols.atom[symbol] == 0 &&
            (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE || relink_script_defined(state, symbol)))
        {
            layout->sym_index[symbol] = next++;
            names += link->names.length[link->symbols.name[symbol]] + 1;
        }
    }
    for (uint32_t e = 0; e < state->script_extra_count; e += 1)
    {
        if (state->script_extra[e].hidden)
        {
            state->script_extra[e].sym_index = next++;
            names += state->script_extra[e].name.length + 1;
        }
    }
    layout->first_local = next;
    for (uint32_t id = 1; id < state->foreign->object_count; id += 1)
    {
        for (uint32_t at = 1; relink_object_kept(state, id) && at < state->foreign->objects[id].symbols.count; at += 1)
        {
            const char* file_name = 0;
            const SymbolId symbol = relink_local_walk(state, id, at, &file_name);
            if (file_name != 0)
            {
                next += 1;
                names += strlen(file_name) + 1;
            }
            else if (symbol != 0 && layout->sym_index[symbol] == 0)
            {
                layout->sym_index[symbol] = next++;
                names += link->names.length[link->symbols.name[symbol]] + 1;
            }
        }
    }
    for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
    {
        if (relink_local_kept(state, symbol) && layout->sym_index[symbol] == 0)
        {
            layout->sym_index[symbol] = next++;
            names += link->names.length[link->symbols.name[symbol]] + 1;
        }
    }
    layout->first_global = next;
    // First the definitions that gave way: GNU ld takes a weak default version in front of a strong one, and refuses it behind.
    for (uint32_t e = 0; e < state->extra_count; e += 1)
    {
        next += 1;
        names += relink_input_name(state->foreign, state->extra[e].object, state->extra[e].symbol).length + 1;
    }
    for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
    {
        const String8 global_name = { .pointer = (char*)link->names.bytes[link->symbols.name[symbol]],
                                      .length = link->names.length[link->symbols.name[symbol]] };
        const bool got_symbol = global_name.length == 21 && memcmp(global_name.pointer, "_GLOBAL_OFFSET_TABLE_", 21) == 0;
        // A hidden undefined (a script-defined name the final link provides, __pi__text among them) is no
        // pass's local either: it stands here as the undefined global it is.
        if ((!relink_symbol_is_local(link->symbols.flags[symbol]) || got_symbol || link->symbols.atom[symbol] == 0) && layout->sym_index[symbol] == 0)
        {
            layout->sym_index[symbol] = next++;
            names += relink_symbol_name(state, symbol).length + 1;
        }
    }
    for (uint32_t e = 0; e < state->script_extra_count; e += 1)
    {
        if (!state->script_extra[e].hidden)
        {
            state->script_extra[e].sym_index = next++;
            names += state->script_extra[e].name.length + 1;
        }
    }
    layout->count = next;
    layout->strtab_size = names;
}

// One output symbol's value and section index from its link symbol (`header_index` maps merged sections to
// their section-header indices in the final list). Returns true when `*shndx` is a real section index (as
// opposed to special `SHN_ABS` or `SHN_UNDEF`, which must not be encoded via `SHN_XINDEX`).
static bool relink_symbol_place(const RelinkState* state, const uint32_t* header_index, SymbolId symbol, uint32_t* shndx, uint64_t* value)
{
    const Link* link = state->link;
    const AtomId atom = link->symbols.atom[symbol];
    bool is_section = false;
    if (relink_script_defined(state, symbol))
    {
        const bool sectioned = state->script_sym_kind[symbol] == 2;
        *shndx = sectioned ? header_index[state->script_sym_merged[symbol]] : SHN_ABS;
        *value = state->script_sym_value[symbol];
        is_section = sectioned;
    }
    else if (atom != 0 && state->atom_merged[atom] != UINT32_MAX)
    {
        *shndx = header_index[state->atom_merged[atom]];
        *value = state->atom_offset[atom] + link->symbols.value[symbol];
        is_section = true;
    }
    else if (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE)
    {
        *shndx = SHN_ABS;
        *value = link->symbols.value[symbol];
    }
    else
    {
        *shndx = SHN_UNDEF;
        *value = 0;
    }
    return is_section;
}

// Encodes a symbol's section index into `Elf64_Sym.st_shndx`, writing the full 32-bit index to
// `symtab_shndx[sym_at]` when `is_section` and `shndx >= SHN_LORESERVE` (#6674). Special indices (`SHN_UNDEF`,
// `SHN_ABS`) pass `is_section = false` so `SHN_ABS` (0xfff1) is never mistaken for section 65521.
static uint16_t relink_encode_shndx(uint32_t shndx, bool is_section, uint32_t* symtab_shndx, uint32_t sym_at)
{
    uint16_t encoded = (uint16_t)shndx;
    if (is_section && shndx >= SHN_LORESERVE)
    {
        encoded = SHN_XINDEX;
        if (symtab_shndx != 0)
        {
            symtab_shndx[sym_at] = shndx;
        }
    }
    return encoded;
}

// The merged relocations of one merged section, as counts first (the caller then fills): from the placed
// atoms' imported fixups, and from the inputs' relocations of their atomless sections. `count` only counts;
// the fill recomputes the same resolutions into buffers of these counts.
static void relink_count_relas(RelinkState* state)
{
    const Link* link = state->link;
    for (AtomId atom = 1; !state->failed && atom < link->atoms.count; atom += 1)
    {
        const uint32_t merged = state->atom_merged[atom];
        if (merged == UINT32_MAX)
        {
            continue;
        }
        const uint32_t begin = link->atoms.fixup_begin[atom];
        for (uint32_t at = 0; at < link->atoms.fixup_count[atom]; at += 1)
        {
            const FixupId fixup = begin + at;
            if (link->fixups.elf_type[fixup] == 0)
            {
                continue;
            }
            // Every relocation is kept, a PC-relative one folded into its own section's symbol among them (#5200):
            // the field's bytes are the input's, unresolved, so the relocation is all that places it. Only
            // --emit-relocs, whose fields are already relocated, may drop those.
            const SymbolId target = link->fixups.target[fixup];
            const bool folded = relink_symbol_is_local(link->symbols.flags[target]) && link->symbols.atom[target] != 0;
            const uint32_t target_merged = folded ? state->atom_merged[link->symbols.atom[target]] : UINT32_MAX;
            state->failed = state->failed || (((target_merged == UINT32_MAX && folded)));
            if (!state->failed)
            {
                state->merged[merged].rela_count += 1;
            }
        }
    }
    for (uint32_t id = 1; !state->failed && id < state->foreign->object_count; id += 1)
    {
        const ForeignObject* input = &state->foreign->objects[id];
        if (state->converted->objects[id].section_atoms == 0 || input->library != 0)
        {
            continue;
        }
        const uint64_t slot_base = relink_slot_base(state, id);
        for (uint32_t at = 0; at < input->relocation_count; at += 1)
        {
            const uint32_t target = input->reloc_targets[at];
            if (target >= input->elf.section_count || state->section_merged[slot_base + target] == UINT32_MAX)
            {
                continue;
            }
            if (state->converted->objects[id].section_atoms[target] != 0)
            {
                continue;
            }
            state->merged[state->section_merged[slot_base + target]].rela_count += input->reloc_sizes[at] / sizeof(Elf64_Rela);
        }
    }
}

// Fill the merged relocations (buffers of the counted sizes, one per merged section), sorted by offset.
static void relink_fill_relas(RelinkState* state, const RelinkSymtab* symtab_layout, Elf64_Rela** buffers)
{
    const Link* link = state->link;
    uint64_t* filled = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint64_t, state->merged_count != 0 ? state->merged_count : 1);
    state->failed = state->failed || ((filled == 0));
    if (!state->failed)
    {
        memset(filled, 0, sizeof(uint64_t) * state->merged_count);
    }
    for (AtomId atom = 1; !state->failed && atom < link->atoms.count; atom += 1)
    {
        const uint32_t merged = state->atom_merged[atom];
        if (merged == UINT32_MAX)
        {
            continue;
        }
        const uint32_t begin = link->atoms.fixup_begin[atom];
        for (uint32_t at = 0; !state->failed && at < link->atoms.fixup_count[atom]; at += 1)
        {
            const FixupId fixup = begin + at;
            const uint32_t elf_type = link->fixups.elf_type[fixup];
            if (elf_type == 0)
            {
                continue;
            }
            const SymbolId target = link->fixups.target[fixup];
            const bool folded = relink_symbol_is_local(link->symbols.flags[target]) && link->symbols.atom[target] != 0;
            const uint32_t target_atom = link->symbols.atom[target];
            const uint32_t target_merged = folded ? state->atom_merged[target_atom] : UINT32_MAX;
            uint32_t index = 0;
            int64_t addend = link_fixup_addend(link, fixup);
            // A named local in a merged-strings or -constants section stays the target, as GNU ld keeps it: the
            // section's symbol plus an addend outside it (`.LC0 - 4` of a PC-relative load) is a place a later
            // merge cannot map, and GNU ld refuses it.
            if (folded && (state->merged[target_merged].flags & SHF_MERGE) != 0 && symtab_layout->sym_index[target] != 0)
            {
                index = symtab_layout->sym_index[target];
            }
            else if (folded)
            {
                index = target_merged + 1;
                addend += (int64_t)(link->symbols.value[target] + state->atom_offset[target_atom]);
            }
            else
            {
                index = symtab_layout->sym_index[target];
            }
            state->failed = state->failed || ((index == 0 || filled[merged] >= state->merged[merged].rela_count));
            if (!state->failed)
            {
                buffers[merged][filled[merged]] = (Elf64_Rela){
                    .r_offset = state->atom_offset[atom] + link->fixups.offset[fixup],
                    .r_info = ELF64_R_INFO(index, elf_type),
                    .r_addend = addend,
                };
                filled[merged] += 1;
            }
        }
    }
    for (uint32_t id = 1; !state->failed && id < state->foreign->object_count; id += 1)
    {
        const ForeignObject* input = &state->foreign->objects[id];
        const ImportObject* imported = &state->converted->objects[id];
        if (imported->section_atoms == 0 || input->library != 0)
        {
            continue;
        }
        const uint64_t slot_base = relink_slot_base(state, id);
        for (uint32_t at = 0; !state->failed && at < input->relocation_count; at += 1)
        {
            const uint32_t target = input->reloc_targets[at];
            if (target >= input->elf.section_count || state->section_merged[slot_base + target] == UINT32_MAX ||
                imported->section_atoms[target] != 0)
            {
                continue;
            }
            const Elf64_Shdr rela_header = import_section_header(&input->elf, input->relocations[at]);
            const String8 entries = import_section_bytes(&input->elf, &rela_header);
            const uint32_t merged = state->section_merged[slot_base + target];
            const uint64_t field_base = state->section_offset[slot_base + target];
            const uint64_t count = entries.length / sizeof(Elf64_Rela);
            for (uint64_t entry_at = 0; !state->failed && entry_at < count; entry_at += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, entries.pointer + entry_at * sizeof(Elf64_Rela), sizeof(relocation));
                const uint64_t input_symbol = ELF64_R_SYM(relocation.r_info);
                const Elf64_Sym symbol = input_symbol < input->symbols.count ? import_symbol(&input->symbols, (uint32_t)input_symbol) : (Elf64_Sym){ 0 };
                const SymbolId link_symbol = input_symbol != 0 && input_symbol < imported->symbol_count ? imported->symbols[input_symbol] : 0;
                uint32_t index = 0;
                int64_t addend = relocation.r_addend;
                if (input_symbol == 0)
                {
                    index = 0;
                }
                else if (ELF64_ST_TYPE(symbol.st_info) == STT_SECTION ||
                         (link_symbol != 0 && relink_symbol_is_local(link->symbols.flags[link_symbol]) && link->symbols.atom[link_symbol] != 0))
                {
                    const AtomId atom = link_symbol != 0 && relink_symbol_is_local(link->symbols.flags[link_symbol]) ? link->symbols.atom[link_symbol] : 0;
                    if (atom != 0 && state->atom_merged[atom] != UINT32_MAX)
                    {
                        index = state->atom_merged[atom] + 1;
                        addend += (int64_t)(state->atom_offset[atom] + link->symbols.value[link_symbol]);
                    }
                    else
                    {
                        uint32_t sym_section = 0;
                        const bool indexed = import_symbol_section(&input->symbols, (uint32_t)input_symbol, &symbol, &sym_section) &&
                                             (sym_section < SHN_LORESERVE || symbol.st_shndx == SHN_XINDEX);
                        if (indexed && sym_section != SHN_UNDEF && sym_section < input->elf.section_count &&
                            state->section_merged[slot_base + sym_section] != UINT32_MAX)
                        {
                            index = state->section_merged[slot_base + sym_section] + 1;
                            addend += (int64_t)(state->section_offset[slot_base + sym_section] + symbol.st_value);
                        }
                    }
                }
                else if (link_symbol != 0)
                {
                    index = symtab_layout->sym_index[link_symbol];
                }
                state->failed = state->failed || ((filled[merged] >= state->merged[merged].rela_count));
                if (!state->failed)
                {
                    buffers[merged][filled[merged]] = (Elf64_Rela){
                        .r_offset = field_base + relocation.r_offset,
                        .r_info = ELF64_R_INFO(index, (uint32_t)ELF64_R_TYPE(relocation.r_info)),
                        .r_addend = addend,
                    };
                    filled[merged] += 1;
                }
            }
        }
    }
    for (uint32_t merged = 0; !state->failed && merged < state->merged_count; merged += 1)
    {
        const uint64_t count = state->merged[merged].rela_count;
        state->failed = state->failed || ((filled[merged] != count));
        if (!state->failed && count > 1)
        {
            uint32_t* const order = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint32_t, count);
            uint32_t* const spare = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint32_t, count);
            Elf64_Rela* const sorted = BUSTER_ARENA_PUSH_ARRAY(state->arena, Elf64_Rela, count);
            state->failed = state->failed || ((order == 0 || spare == 0 || sorted == 0));
            if (!state->failed)
            {
                for (uint64_t at = 0; at < count; at += 1)
                {
                    order[at] = (uint32_t)at;
                }
                const String8 entries = { .pointer = (char*)buffers[merged], .length = count * sizeof(Elf64_Rela) };
                const uint32_t* const indices = import_sort_relocations(entries, order, spare, count);
                for (uint64_t at = 0; at < count; at += 1)
                {
                    sorted[at] = buffers[merged][indices[at]];
                }
                memcpy(buffers[merged], sorted, count * sizeof(Elf64_Rela));
            }
        }
    }
}

// One kept symbol's entry, its name appended to the string table at `*name_at`.
static void relink_write_local(const RelinkState* state, const uint32_t* header_index, SymbolId symbol, Elf64_Sym* entry, uint32_t* symtab_shndx,
                               uint32_t sym_at, uint8_t* strings, uint64_t* name_at)
{
    const Link* link = state->link;
    const String8 name = { .pointer = (char*)link->names.bytes[link->symbols.name[symbol]], .length = link->names.length[link->symbols.name[symbol]] };
    memcpy(strings + *name_at, name.pointer, name.length);
    uint32_t shndx = SHN_UNDEF;
    uint64_t value = 0;
    const bool is_section = relink_symbol_place(state, header_index, symbol, &shndx, &value);
    *entry = (Elf64_Sym){
        .st_name = (uint32_t)*name_at,
        .st_info = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
        .st_other = (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
        .st_shndx = relink_encode_shndx(shndx, is_section, symtab_shndx, sym_at),
        .st_value = value,
        .st_size = link->symbols.size[symbol],
    };
    *name_at += name.length + 1;
}

// The output .symtab, optional .symtab_shndx, and .strtab bytes in the layout's order (relink_symtab_layout),
// `header_index` giving each merged section's header index. FILE symbols take their input's first FILE symbol's
// name, basenamed.
static void relink_build_symtab(RelinkState* state, const RelinkSymtab* layout, const uint32_t* header_index, bool need_shndx,
                                Elf64_Sym** symtab_out, uint32_t** symtab_shndx_out, uint8_t** strtab_out)
{
    const Link* link = state->link;
    Elf64_Sym* const symbols = BUSTER_ARENA_PUSH_ARRAY(state->arena, Elf64_Sym, layout->count);
    uint32_t* const symtab_shndx = need_shndx ? BUSTER_ARENA_PUSH_ARRAY(state->arena, uint32_t, layout->count) : 0;
    uint8_t* const strings = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint8_t, layout->strtab_size);
    state->failed = state->failed || ((symbols == 0 || strings == 0 || (need_shndx && symtab_shndx == 0)));
    if (!state->failed)
    {
        memset(symbols, 0, sizeof(Elf64_Sym) * layout->count);
        if (symtab_shndx != 0)
        {
            memset(symtab_shndx, 0, sizeof(uint32_t) * layout->count);
        }
        memset(strings, 0, layout->strtab_size);
        uint32_t at = 1;
        for (uint32_t merged = 0; merged < state->merged_count; merged += 1)
        {
            const uint32_t sym_at = at++;
            symbols[sym_at] = (Elf64_Sym){
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
                .st_shndx = relink_encode_shndx(header_index[merged], true, symtab_shndx, sym_at),
            };
        }
        uint64_t name_at = 1;
        for (uint32_t merged = 0; merged < state->merged_count; merged += 1)
        {
            if (layout->signature_index[merged] == 0)
            {
                continue;
            }
            const RelinkMerged* group_section = &state->merged[merged];
            const ForeignObject* input = &state->foreign->objects[group_section->group_object];
            const Elf64_Sym in_symbol = import_symbol(&input->symbols, layout->signature_input[merged]);
            const char* in_name = in_symbol.st_name < input->symbols.names.length ? input->symbols.names.pointer + in_symbol.st_name : "";
            const uint64_t length = strlen(in_name);
            memcpy(strings + name_at, in_name, length);
            const uint32_t sig_at = layout->signature_index[merged];
            symbols[sig_at] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = in_symbol.st_info,
                .st_other = in_symbol.st_other,
                .st_shndx = relink_encode_shndx(header_index[merged], true, symtab_shndx, sig_at),
                .st_value = in_symbol.st_value,
                .st_size = in_symbol.st_size,
            };
            name_at += length + 1;
        }
        const uint32_t* const sym_index = layout->sym_index;
        for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
        {
            if (sym_index[symbol] == 0 || link->symbols.atom[symbol] != 0 ||
                (link->symbols.source[symbol] != BUSTER_LINK_SOURCE_ABSOLUTE && !relink_script_defined(state, symbol)))
            {
                continue;
            }
            const String8 name = relink_symbol_name(state, symbol);
            const uint32_t sym_at = sym_index[symbol];
            uint32_t shndx = SHN_ABS;
            uint64_t value = link->symbols.value[symbol];
            const bool is_section = relink_symbol_place(state, header_index, symbol, &shndx, &value);
            memcpy(strings + name_at, name.pointer, name.length);
            symbols[sym_at] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
                .st_other = (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
                .st_shndx = relink_encode_shndx(shndx, is_section, symtab_shndx, sym_at),
                .st_value = value,
                .st_size = link->symbols.size[symbol],
            };
            name_at += name.length + 1;
        }
        for (uint32_t e = 0; e < state->script_extra_count; e += 1)
        {
            const RelinkScriptExtra* extra = &state->script_extra[e];
            const bool sectioned = extra->merged != UINT32_MAX;
            const uint32_t shndx = sectioned ? header_index[extra->merged] : SHN_ABS;
            memcpy(strings + name_at, extra->name.pointer, extra->name.length);
            symbols[extra->sym_index] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = ELF64_ST_INFO(extra->hidden ? STB_LOCAL : STB_GLOBAL, STT_NOTYPE),
                .st_other = extra->hidden ? STV_HIDDEN : STV_DEFAULT,
                .st_shndx = relink_encode_shndx(shndx, sectioned, symtab_shndx, extra->sym_index),
                .st_value = extra->value,
            };
            name_at += extra->name.length + 1;
        }
        // The inputs' FILE symbols and locals in their walk's order (relink_symtab_layout's), then the kept locals
        // no input entry named. A walk's local is the entry the layout gave the next index.
        uint32_t local_at = layout->first_local;
        for (uint32_t id = 1; id < state->foreign->object_count; id += 1)
        {
            for (uint32_t at_sym = 1; relink_object_kept(state, id) && at_sym < state->foreign->objects[id].symbols.count; at_sym += 1)
            {
                const char* file_name = 0;
                const SymbolId walked = relink_local_walk(state, id, at_sym, &file_name);
                if (file_name != 0)
                {
                    const uint64_t length = strlen(file_name);
                    memcpy(strings + name_at, file_name, length);
                    symbols[local_at++] = (Elf64_Sym){
                        .st_name = (uint32_t)name_at,
                        .st_info = ELF64_ST_INFO(STB_LOCAL, STT_FILE),
                        .st_shndx = SHN_ABS,
                    };
                    name_at += length + 1;
                }
                else if (walked != 0 && sym_index[walked] == local_at)
                {
                    const uint32_t sym_at = local_at++;
                    relink_write_local(state, header_index, walked, &symbols[sym_at], symtab_shndx, sym_at, strings, &name_at);
                }
            }
        }
        for (SymbolId symbol_id = 1; symbol_id < link->symbols.count; symbol_id += 1)
        {
            if (sym_index[symbol_id] != 0 && sym_index[symbol_id] == local_at && local_at < layout->first_global)
            {
                const uint32_t sym_at = local_at++;
                relink_write_local(state, header_index, symbol_id, &symbols[sym_at], symtab_shndx, sym_at, strings, &name_at);
            }
        }
        state->failed = state->failed || local_at != layout->first_global;
        for (SymbolId symbol_id = 1; symbol_id < link->symbols.count; symbol_id += 1)
        {
            const String8 name = relink_symbol_name(state, symbol_id);
            const bool got_symbol = name.length == 21 && memcmp(name.pointer, "_GLOBAL_OFFSET_TABLE_", 21) == 0;
            // An absolute or script-evaluated symbol was already written above (its name counted once, in the
            // layout's pass): writing it again here would overrun the string table by its name.
            const bool absolute = link->symbols.atom[symbol_id] == 0 &&
                                  (link->symbols.source[symbol_id] == BUSTER_LINK_SOURCE_ABSOLUTE || relink_script_defined(state, symbol_id));
            if (sym_index[symbol_id] == 0 || absolute || sym_index[symbol_id] < layout->first_global)
            {
                continue;
            }
            memcpy(strings + name_at, name.pointer, name.length);
            uint32_t shndx = SHN_UNDEF;
            uint64_t value = 0;
            const bool is_section = relink_symbol_place(state, header_index, symbol_id, &shndx, &value);
            const uint32_t sym_at = sym_index[symbol_id];
            symbols[sym_at] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = (uint8_t)(link->symbols.flags[symbol_id] & BUSTER_LINK_SYMBOL_INFO),
                // The GOT symbol is UND with default visibility in a relocatable, as GNU ld and lld write it.
                .st_other = got_symbol ? 0 : (uint8_t)(link->symbols.flags[symbol_id] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
                .st_shndx = relink_encode_shndx(shndx, is_section, symtab_shndx, sym_at),
                .st_value = value,
                .st_size = link->symbols.size[symbol_id],
            };
            name_at += name.length + 1;
        }
        for (uint32_t e = 0; e < state->extra_count; e += 1)
        {
            const uint32_t object = state->extra[e].object;
            const Elf64_Sym defined = import_symbol(&state->foreign->objects[object].symbols, state->extra[e].symbol);
            const String8 name = relink_input_name(state->foreign, object, state->extra[e].symbol);
            const ImportObject* imported = &state->converted->objects[object];
            uint32_t section = 0;
            const bool indexed = import_symbol_section(&state->foreign->objects[object].symbols, state->extra[e].symbol, &defined, &section) &&
                                 (section < SHN_LORESERVE || defined.st_shndx == SHN_XINDEX);
            const AtomId atom = indexed && section < imported->section_count ? imported->section_atoms[section] : 0;
            const bool placed = atom != 0 && state->atom_merged[atom] != UINT32_MAX;
            memcpy(strings + name_at, name.pointer, name.length);
            const uint32_t extra_at = layout->first_global + e;
            const uint32_t extra_shndx = placed ? header_index[state->atom_merged[atom]] : defined.st_shndx == SHN_ABS ? SHN_ABS : SHN_UNDEF;
            symbols[extra_at] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = defined.st_info,
                .st_other = defined.st_other,
                .st_shndx = relink_encode_shndx(extra_shndx, placed, symtab_shndx, extra_at),
                .st_value = defined.st_value + (placed ? state->atom_offset[atom] : 0),
                .st_size = defined.st_size,
            };
            name_at += name.length + 1;
        }
        state->failed = state->failed || ((name_at != layout->strtab_size));
    }
    *symtab_out = symbols;
    *symtab_shndx_out = symtab_shndx;
    *strtab_out = strings;
}

// The merged object: place, count and fill the relocations, build the tables, and write the file (sections in
// merged order, each followed by its .rela, then .symtab, .strtab, .shstrtab), with a .note.gnu.build-id when
// `build_id` asks for one. The `required` symbols are those that nothing defined before (link-foreign's --require-defined):
// the script has to, or the write fails before it opens the output. False-ish failures come back as ForeignLinkResult
// (undefined with the name of a required symbol, unsupported for a refused shape, memory for an allocation or write failure).
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_relink_write(const ForeignLink* converted, const Foreign* foreign, String8 output, const ForeignRelinkBuildId* build_id,
                                                                      const SymbolId* required, uint32_t required_count, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    const Link* link = &converted->link;
    RelinkState state = { .arena = arena, .link = link, .foreign = foreign, .converted = converted, .build_id_merged = UINT32_MAX };
    state.object_slot_base = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, foreign->object_count != 0 ? foreign->object_count : 1);
    uint64_t total_sections = 0;
    if (state.object_slot_base != 0)
    {
        state.object_slot_base[0] = 0;
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            state.object_slot_base[id] = total_sections;
            total_sections += foreign->objects[id].elf.section_count;
        }
    }
    state.atom_offset = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->atoms.count != 0 ? link->atoms.count : 1);
    state.atom_merged = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->atoms.count != 0 ? link->atoms.count : 1);
    state.section_offset = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, total_sections != 0 ? total_sections : 1);
    state.section_merged = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, total_sections != 0 ? total_sections : 1);
    state.section_slots = (uint32_t)total_sections;
    state.failed = state.object_slot_base == 0 || total_sections > UINT32_MAX || state.atom_offset == 0 || state.atom_merged == 0 ||
                   state.section_offset == 0 || state.section_merged == 0;
    if (!state.failed)
    {
        memset(state.atom_merged, 0xff, sizeof(uint32_t) * link->atoms.count);
        memset(state.section_merged, 0xff, sizeof(uint32_t) * total_sections);
        memset(state.atom_offset, 0, sizeof(uint64_t) * link->atoms.count);
        memset(state.section_offset, 0, sizeof(uint64_t) * total_sections);
    }
    relink_whole_names(&state);
    relink_place_all(&state);
    if (!state.failed && build_id != NULL)
    {
        relink_place_build_id(&state, build_id);
    }
    if (!state.failed && state.converted->script != NULL)
    {
        relink_script_evaluate(&state);
    }
    SymbolId missing = 0;
    for (uint32_t i = 0; !state.failed && i < required_count; i += 1)
    {
        state.failed = !relink_script_defined(&state, required[i]);
        missing = state.failed ? required[i] : 0;
    }
    RelinkSymtab symtab_layout = { 0 };
    symtab_layout.sym_index = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count != 0 ? link->symbols.count : 1) : 0;
    symtab_layout.signature_index = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, state.merged_count != 0 ? state.merged_count : 1) : 0;
    symtab_layout.signature_input = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, state.merged_count != 0 ? state.merged_count : 1) : 0;
    if (!state.failed)
    {
        memset(symtab_layout.signature_index, 0, sizeof(uint32_t) * (state.merged_count != 0 ? state.merged_count : 1));
        memset(symtab_layout.signature_input, 0, sizeof(uint32_t) * (state.merged_count != 0 ? state.merged_count : 1));
    }
    state.failed = state.failed || symtab_layout.sym_index == 0 || symtab_layout.signature_index == 0 || symtab_layout.signature_input == 0;
    if (!state.failed)
    {
        memset(symtab_layout.sym_index, 0, sizeof(uint32_t) * link->symbols.count);
        relink_symtab_layout(&state, &symtab_layout);
        relink_count_relas(&state);
    }
    // The final section list and header indices.
    uint32_t header_count = 1;
    uint32_t* const header_index = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, state.merged_count != 0 ? state.merged_count : 1) : 0;
    Elf64_Rela** const rela_buffers = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Rela*, state.merged_count != 0 ? state.merged_count : 1) : 0;
    uint8_t** const contents = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t*, state.merged_count != 0 ? state.merged_count : 1) : 0;
    state.failed = state.failed || ((header_index == 0 || rela_buffers == 0 || contents == 0));
    if (!state.failed)
    {
        memset(header_index, 0, sizeof(uint32_t) * state.merged_count);
        memset(rela_buffers, 0, sizeof(Elf64_Rela*) * state.merged_count);
        memset(contents, 0, sizeof(uint8_t*) * state.merged_count);
        for (uint32_t merged = 0; merged < state.merged_count; merged += 1)
        {
            header_index[merged] = header_count++;
            if (state.merged[merged].rela_count != 0)
            {
                header_count += 1;
                rela_buffers[merged] = BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Rela, state.merged[merged].rela_count);
                state.failed = state.failed || ((rela_buffers[merged] == 0));
            }
            if (state.merged[merged].type != SHT_NOBITS && state.merged[merged].size != 0)
            {
                // Aligned for a .group's words, which are written in place.
                contents[merged] = arena_push(arena, state.merged[merged].size, sizeof(uint32_t));
                state.failed = state.failed || ((contents[merged] == 0));
                if (contents[merged] != 0)
                {
                    memset(contents[merged], 0, state.merged[merged].size);
                }
            }
        }
    }
    const bool need_shndx = !state.failed && state.merged_count != 0 && header_index[state.merged_count - 1] >= SHN_LORESERVE;
    if (!state.failed)
    {
        header_count += need_shndx ? 4 : 3;
    }
    const uint32_t symtab_index = !state.failed ? header_count - (need_shndx ? 4 : 3) : 0;
    const uint32_t strtab_index = !state.failed ? header_count - 2 : 0;
    const uint32_t shstrtab_index = !state.failed ? header_count - 1 : 0;
    if (!state.failed)
    {
        for (uint32_t merged = 0; !state.failed && merged < state.merged_count; merged += 1)
        {
            const RelinkMerged* group_section = &state.merged[merged];
            if (group_section->group == 0)
            {
                continue;
            }
            const ForeignObject* group_input = &state.foreign->objects[group_section->group_object];
            const ImportObject* imported = &state.converted->objects[group_section->group_object];
            const SymbolId signature = group_section->group_signature != 0 && group_section->group_signature < imported->symbol_count
                                           ? imported->symbols[group_section->group_signature]
                                           : 0;
            const uint64_t slot_base = relink_slot_base(&state, group_section->group_object);
            uint32_t* words = (uint32_t*)contents[merged];
            const uint32_t signature_at = signature != 0 ? symtab_layout.sym_index[signature] : symtab_layout.signature_index[merged];
            state.failed = state.failed || (signature_at == 0 || words == 0);
            if (!state.failed)
            {
                words[0] = group_section->group_flags;
                for (uint32_t at = 0; at < group_section->group->count; at += 1)
                {
                    const uint32_t member = group_input->group_sections[group_section->group->first + at];
                    const Elf64_Shdr member_header = import_section_header(&group_input->elf, member);
                    const bool rela_member = member_header.sh_type == SHT_RELA || member_header.sh_type == SHT_REL;
                    const uint32_t base_member = rela_member ? member_header.sh_info : member;
                    const uint32_t target = base_member < foreign->objects[group_section->group_object].elf.section_count
                                                ? state.section_merged[slot_base + base_member]
                                                : UINT32_MAX;
                    state.failed = state.failed || (target == UINT32_MAX);
                    if (target != UINT32_MAX)
                    {
                        words[1 + at] = header_index[target] + (rela_member ? 1 : 0);
                    }
                }
                state.merged[merged].group_signature = signature_at;
            }
        }
        for (uint32_t part = 0; part < state.part_count; part += 1)
        {
            const RelinkPart* piece = &state.parts[part];
            if (piece->atom != 0)
            {
                if (link->atoms.bytes[piece->atom] != 0 && contents[piece->merged] != 0)
                {
                    uint8_t* bytes = contents[piece->merged] + piece->offset;
                    memcpy(bytes, link->atoms.bytes[piece->atom], piece->size);
                    if (piece->padding != 0)
                    {
                        // The zeros after the contribution become its last record's.
                        uint32_t length;
                        memcpy(&length, bytes + piece->last_record, sizeof(length));
                        length += (uint32_t)piece->padding;
                        memcpy(bytes + piece->last_record, &length, sizeof(length));
                    }
                }
            }
            else if (piece->bytes != 0 && contents[piece->merged] != 0)
            {
                memcpy(contents[piece->merged] + piece->offset, piece->bytes, piece->size);
            }
        }
        relink_fill_relas(&state, &symtab_layout, rela_buffers);
    }
    Elf64_Sym* symtab = 0;
    uint32_t* symtab_shndx = 0;
    uint8_t* strtab = 0;
    if (!state.failed)
    {
        relink_build_symtab(&state, &symtab_layout, header_index, need_shndx, &symtab, &symtab_shndx, &strtab);
    }
    // .shstrtab over the final list's names.
    uint8_t* shstrtab = 0;
    uint64_t shstrtab_size = 0;
    uint32_t* const name_offsets = !state.failed ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, header_count) : 0;
    if (!state.failed)
    {
        uint64_t size = 1;
        for (uint32_t merged = 0; merged < state.merged_count; merged += 1)
        {
            size += state.merged[merged].name.length + 1;
            if (state.merged[merged].rela_count != 0)
            {
                size += 5 + state.merged[merged].name.length + 1;
            }
        }
        size += sizeof(".symtab") + (need_shndx ? sizeof(".symtab_shndx") : 0) + sizeof(".strtab") + sizeof(".shstrtab");
        shstrtab_size = size;
        shstrtab = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, size);
        state.failed = state.failed || ((shstrtab == 0 || name_offsets == 0));
        if (!state.failed)
        {
            memset(shstrtab, 0, size);
            memset(name_offsets, 0, sizeof(uint32_t) * header_count);
            uint64_t at = 1;
            uint32_t header_at = 1;
            for (uint32_t merged = 0; merged < state.merged_count; merged += 1)
            {
                name_offsets[header_at++] = (uint32_t)at;
                memcpy(shstrtab + at, state.merged[merged].name.pointer, state.merged[merged].name.length);
                at += state.merged[merged].name.length + 1;
                if (state.merged[merged].rela_count != 0)
                {
                    name_offsets[header_at++] = (uint32_t)at;
                    memcpy(shstrtab + at, ".rela", 5);
                    memcpy(shstrtab + at + 5, state.merged[merged].name.pointer, state.merged[merged].name.length);
                    at += 5 + state.merged[merged].name.length + 1;
                }
            }
            name_offsets[header_at++] = (uint32_t)at;
            memcpy(shstrtab + at, ".symtab", sizeof(".symtab"));
            at += sizeof(".symtab");
            if (need_shndx)
            {
                name_offsets[header_at++] = (uint32_t)at;
                memcpy(shstrtab + at, ".symtab_shndx", sizeof(".symtab_shndx"));
                at += sizeof(".symtab_shndx");
            }
            name_offsets[header_at++] = (uint32_t)at;
            memcpy(shstrtab + at, ".strtab", sizeof(".strtab"));
            at += sizeof(".strtab");
            name_offsets[header_at] = (uint32_t)at;
            memcpy(shstrtab + at, ".shstrtab", sizeof(".shstrtab"));
            at += sizeof(".shstrtab");
            state.failed = state.failed || ((at != size || header_at != shstrtab_index));
        }
    }
    if (!state.failed)
    {
        char* path = BUSTER_ARENA_PUSH_ARRAY(arena, char, output.length + 1);
        state.failed = path == 0;
        if (!state.failed)
        {
            memcpy(path, output.pointer, output.length);
            path[output.length] = 0;
            FILE* file = fopen(path, "wb");
            state.failed = file == 0;
            uint64_t cursor = sizeof(Elf64_Ehdr);
            uint64_t build_id_descriptor = 0;
            uint64_t file_size = 0;
            uint64_t* const offsets = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, header_count);
            Elf64_Shdr* const headers = BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Shdr, header_count);
            state.failed = state.failed || ((offsets == 0 || headers == 0));
            if (!state.failed)
            {
                memset(offsets, 0, sizeof(uint64_t) * header_count);
                memset(headers, 0, sizeof(Elf64_Shdr) * header_count);
                const uint8_t zeros[4096] = { 0 };
                uint64_t header_at = 1;
                state.failed = fwrite(zeros, 1, sizeof(Elf64_Ehdr), file) != sizeof(Elf64_Ehdr);
                for (uint32_t merged = 0; !state.failed && merged < state.merged_count; merged += 1)
                {
                    const RelinkMerged* section = &state.merged[merged];
                    const uint64_t alignment = section->align != 0 ? section->align : 1;
                    const uint64_t aligned = relink_align_up(cursor, alignment);
                    while (!state.failed && cursor < aligned)
                    {
                        const uint64_t chunk = aligned - cursor < sizeof(zeros) ? aligned - cursor : sizeof(zeros);
                        state.failed = fwrite(zeros, 1, chunk, file) != chunk;
                        cursor += chunk;
                    }
                    offsets[header_at] = cursor;
                    build_id_descriptor = merged == state.build_id_merged ? cursor + state.build_id_offset + sizeof(Elf64_Nhdr) + 4 : build_id_descriptor;
                    headers[header_at] = (Elf64_Shdr){
                        .sh_name = name_offsets[header_at],
                        .sh_type = section->type,
                        .sh_flags = section->flags,
                        .sh_offset = cursor,
                        .sh_size = section->size,
                        .sh_link = section->group != 0 ? symtab_index : 0,
                        .sh_info = section->group != 0 ? section->group_signature : 0,
                        .sh_addralign = alignment,
                        .sh_entsize = section->entsize,
                    };
                    header_at += 1;
                    if (section->type != SHT_NOBITS && section->size != 0)
                    {
                        state.failed = fwrite(contents[merged], 1, section->size, file) != section->size;
                        cursor += section->size;
                    }
                    if (section->rela_count != 0)
                    {
                        const uint64_t rela_aligned = relink_align_up(cursor, 8);
                        while (!state.failed && cursor < rela_aligned)
                        {
                            const uint64_t chunk = rela_aligned - cursor < sizeof(zeros) ? rela_aligned - cursor : sizeof(zeros);
                            state.failed = fwrite(zeros, 1, chunk, file) != chunk;
                            cursor += chunk;
                        }
                        offsets[header_at] = cursor;
                        headers[header_at] = (Elf64_Shdr){
                            .sh_name = name_offsets[header_at],
                            .sh_type = SHT_RELA,
                            .sh_flags = SHF_INFO_LINK | (section->rela_grouped ? SHF_GROUP : 0),
                            .sh_offset = cursor,
                            .sh_size = section->rela_count * sizeof(Elf64_Rela),
                            .sh_link = symtab_index,
                            .sh_info = header_index[merged],
                            .sh_addralign = 8,
                            .sh_entsize = sizeof(Elf64_Rela),
                        };
                        header_at += 1;
                        state.failed = state.failed || ((fwrite(rela_buffers[merged], sizeof(Elf64_Rela), section->rela_count, file) != section->rela_count));
                        cursor += section->rela_count * sizeof(Elf64_Rela);
                    }
                }
                const uint32_t table_count = need_shndx ? 4 : 3;
                const uint64_t table_alignment[4] = {
                    8,
                    need_shndx ? 4 : 1,
                    1,
                    1,
                };
                const uint8_t* const table_bytes[4] = {
                    (const uint8_t*)symtab,
                    need_shndx ? (const uint8_t*)symtab_shndx : strtab,
                    need_shndx ? strtab : shstrtab,
                    shstrtab,
                };
                const uint64_t sizes[4] = {
                    (uint64_t)symtab_layout.count * sizeof(Elf64_Sym),
                    need_shndx ? (uint64_t)symtab_layout.count * sizeof(uint32_t) : symtab_layout.strtab_size,
                    need_shndx ? symtab_layout.strtab_size : shstrtab_size,
                    shstrtab_size,
                };
                const uint32_t types[4] = {
                    SHT_SYMTAB,
                    need_shndx ? SHT_SYMTAB_SHNDX : SHT_STRTAB,
                    SHT_STRTAB,
                    SHT_STRTAB,
                };
                const uint32_t links[4] = {
                    strtab_index,
                    need_shndx ? symtab_index : 0,
                    0,
                    0,
                };
                const uint32_t infos[4] = {
                    symtab_layout.first_global,
                    0,
                    0,
                    0,
                };
                const uint64_t entsizes[4] = {
                    sizeof(Elf64_Sym),
                    need_shndx ? sizeof(uint32_t) : 0,
                    0,
                    0,
                };
                for (uint32_t table = 0; !state.failed && table < table_count; table += 1)
                {
                    const uint64_t aligned = relink_align_up(cursor, table_alignment[table]);
                    while (!state.failed && cursor < aligned)
                    {
                        const uint64_t chunk = aligned - cursor < sizeof(zeros) ? aligned - cursor : sizeof(zeros);
                        state.failed = fwrite(zeros, 1, chunk, file) != chunk;
                        cursor += chunk;
                    }
                    offsets[header_at] = cursor;
                    headers[header_at] = (Elf64_Shdr){
                        .sh_name = name_offsets[header_at],
                        .sh_type = types[table],
                        .sh_offset = cursor,
                        .sh_size = sizes[table],
                        .sh_link = links[table],
                        .sh_info = infos[table],
                        .sh_addralign = table_alignment[table],
                        .sh_entsize = entsizes[table],
                    };
                    header_at += 1;
                    state.failed = state.failed || ((fwrite(table_bytes[table], 1, sizes[table], file) != sizes[table]));
                    cursor += sizes[table];
                }
                headers[0].sh_size = header_count >= SHN_LORESERVE ? header_count : 0;
                headers[0].sh_link = shstrtab_index >= SHN_LORESERVE ? shstrtab_index : 0;
                const uint64_t shoff = relink_align_up(cursor, 8);
                while (!state.failed && cursor < shoff)
                {
                    const uint64_t chunk = shoff - cursor < sizeof(zeros) ? shoff - cursor : sizeof(zeros);
                    state.failed = fwrite(zeros, 1, chunk, file) != chunk;
                    cursor += chunk;
                }
                state.failed = state.failed || ((fwrite(headers, sizeof(Elf64_Shdr), header_count, file) != header_count));
                file_size = shoff + (uint64_t)header_count * sizeof(Elf64_Shdr);
                if (!state.failed)
                {
                    Elf64_Ehdr ehdr = { 0 };
                    memcpy(ehdr.e_ident, ELFMAG, SELFMAG);
                    ehdr.e_ident[EI_CLASS] = ELFCLASS64;
                    ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
                    ehdr.e_ident[EI_VERSION] = EV_CURRENT;
                    ehdr.e_ident[EI_OSABI] = ELFOSABI_SYSV;
                    ehdr.e_type = ET_REL;
                    ehdr.e_machine = EM_X86_64;
                    ehdr.e_version = EV_CURRENT;
                    ehdr.e_ehsize = sizeof(Elf64_Ehdr);
                    ehdr.e_shentsize = sizeof(Elf64_Shdr);
                    ehdr.e_shnum = header_count >= SHN_LORESERVE ? 0 : (uint16_t)header_count;
                    ehdr.e_shstrndx = shstrtab_index >= SHN_LORESERVE ? SHN_XINDEX : (uint16_t)shstrtab_index;
                    ehdr.e_shoff = shoff;
                    state.failed = fseek(file, 0, SEEK_SET) != 0 || fwrite(&ehdr, 1, sizeof(ehdr), file) != sizeof(ehdr);
                }
            }
            if (file != 0)
            {
                const bool close_failed = fclose(file) != 0;
                state.failed = state.failed || close_failed;
            }
            if (!state.failed && state.build_id_merged != UINT32_MAX)
            {
                state.failed = !relink_build_id_fill(build_id, path, file_size, build_id_descriptor, state.build_id_bytes);
            }
        }
    }
    if (missing != 0)
    {
        const NameId name = link->symbols.name[missing];
        result.error = FOREIGN_LINK_ERROR_UNDEFINED;
        result.symbol_name = (String8){ .pointer = (char*)link->names.bytes[name], .length = link->names.length[name] };
    }
    else if (state.failed)
    {
        result.error = state.excluded_object != 0 ? FOREIGN_LINK_ERROR_EXCLUDED : FOREIGN_LINK_ERROR_UNSUPPORTED;
        result.object = state.excluded_object;
        result.symbol_name = state.script_error_name;
        result.place_section = state.excluded_object != 0 ? state.excluded_section : state.script_error_reason;
    }
    return result;
}
