// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `relink` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/convert.h>
#include <buster/linker/relink.h>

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

void relink_retire_merged(RelinkState* state, uint32_t merged_index);

uint32_t relink_find_merged(RelinkState* state, String8 name, uint32_t type, uint64_t flags, uint64_t entsize, RelinkMergedKind kind);
