// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
//
// Partial linking (-r, #5034): the selected input objects merged into one relocatable object, as GNU ld's and
// lld's -r write it: sections merged by name, type, flags and entry size in first-appearance order, each input's
// contribution at its alignment (commons allocated into .bss), defined globals and undefined symbols kept by
// name, locals kept under each of their input's FILE symbols (relocations to them folded to the merged section
// symbol, as GNU ld folds them, except a named local in an SHF_MERGE section, which stays the target), and the
// merged relocations written back per section, every one of them (the imported fixups for atom sections, the
// inputs' own relocations for the rest, debug sections included), with a .note.gnu.build-id for --build-id. A compressed input section is decompressed into the
// output. Clang's .llvm_addrsig is dropped (#5909): it names symbols by the input's indices, and a later link
// without one takes every address as significant. So is its .llvm.call-graph-profile with its relocations (#6305), which
// the import doesn't read: it only orders code. Refused by name: any other SHF_EXCLUDE section (the import gives
// none an atom) but one discarded with its COMDAT group. Refused without a name: a merged section offered both atom and input
// contributions, and an atom no walk places. A linker script places sections by the same first-match rule
// as a final link (/DISCARD/ honored; SORT ordering is not). The driver's -r refuses --gc-sections,
// --dedup-unwind, --merge-strings, stripping and an incremental link with it (linker/driver.c). Global
// symbol order is the link's id order, not GNU ld's hash order; the output relinks either way.
//
// Layout map: RelinkMerged (a merged section), RelinkPart (one contribution: an atom's or an input section's
// bytes at an offset in it), then foreign_relink_write, which places, resolves symbols and relocations, and
// writes the file. linker/convert.c converts the inputs first (ForeignLinkOptions.relink: undefined deferred,
// IFUNCs carried), so the Link's canonical symbols and fixups are the resolution this writer renames into.

// linker/write_impl.c's local test, restated (the pieces keep that one file-local): local binding, or hidden/internal.
static bool relink_symbol_is_local(uint8_t flags)
{
    const uint8_t visibility = flags & BUSTER_LINK_SYMBOL_VISIBILITY;
    return (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL || visibility == BUSTER_LINK_SYMBOL_HIDDEN || visibility == BUSTER_LINK_SYMBOL_INTERNAL;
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
};

typedef struct RelinkMerged RelinkMerged;
struct RelinkMerged
{
    String8 name;
    uint32_t type;
    uint64_t flags;
    uint64_t entsize;
    uint64_t align;
    uint64_t size;
    uint64_t cursor;
    bool has_atoms;
    bool has_inputs;
    uint64_t rela_count;
    // A kept COMDAT group section (.group): its ImportGroup, whose members' merged sections it names.
    const ImportGroup* group;
    uint32_t group_object;
    uint32_t group_signature;
    uint32_t group_flags;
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
    RelinkPart* parts;
    uint32_t part_count;
    uint32_t part_capacity;
    uint64_t* atom_offset;
    uint32_t* atom_merged;
    uint64_t* section_offset;
    uint32_t* section_merged;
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
    String8 script_error_name;
    String8 script_error_reason;
};

static bool relink_script_defined(const RelinkState* state, SymbolId symbol)
{
    return state->script_sym_kind != 0 && state->script_sym_kind[symbol] != 0;
}

static uint32_t relink_find_merged(RelinkState* state, String8 name, uint32_t type, uint64_t flags, uint64_t entsize)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0; i < state->merged_count; i += 1)
    {
        const RelinkMerged* merged = &state->merged[i];
        if (merged->type == type && merged->flags == flags && merged->entsize == entsize && merged->name.length == name.length &&
            (name.length == 0 || memcmp(merged->name.pointer, name.pointer, name.length) == 0))
        {
            result = i;
        }
    }
    if (result == UINT32_MAX && !state->failed)
    {
        if (state->merged_count == state->merged_capacity)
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
        if (!state->failed)
        {
            result = state->merged_count;
            state->merged[state->merged_count] = (RelinkMerged){ .name = name, .type = type, .flags = flags, .entsize = entsize };
            state->merged_count += 1;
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

static uint64_t relink_slot_base(const RelinkState* state, uint32_t object)
{
    uint64_t base = 0;
    for (uint32_t id = 1; id < object; id += 1)
    {
        base += state->foreign->objects[id].elf.section_count;
    }
    return base;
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
        uint64_t slot_base = 0;
        for (uint32_t other = 1; other < id; other += 1)
        {
            slot_base += state->foreign->objects[other].elf.section_count;
        }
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
                        .group = group,
                        .group_object = id,
                        .group_signature = header.sh_info,
                        .group_flags = group_flags,
                    };
                    relink_add_part(state, (RelinkPart){ .merged = merged, .offset = 0, .size = state->merged[merged].size, .object = id, .section = section });
                }
                continue;
            }
            if (header.sh_type == SHT_NULL || header.sh_type == SHT_SYMTAB || header.sh_type == SHT_STRTAB || header.sh_type == SHT_RELA ||
                import_type_is_unread_relocations(header.sh_type) || header.sh_type == BUSTER_IMPORT_SHT_LLVM_ADDRSIG ||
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
            if (script_discarded)
            {
                continue;
            }
            if (name.length == 18 && memcmp(name.pointer, ".note.gnu.property", 18) == 0)
            {
                if (!state->gnu_property_emitted && state->converted->gnu_property != 0)
                {
                    const uint32_t merged = relink_find_merged(state, name, SHT_NOTE, SHF_ALLOC, 0);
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
                const uint32_t merged = relink_find_merged(state, name, header.sh_type,
                                                           header.sh_flags & ~(uint64_t)(SHF_GROUP | (compressed ? SHF_COMPRESSED : 0)) & key_flags,
                                                           key_entsize);
                state->failed = state->failed || ((merged == UINT32_MAX || (compressed && bytes == 0 && size != 0)));
                if (!state->failed)
                {
                    if (compressed ? state->merged[merged].has_atoms : state->merged[merged].has_inputs)
                    {
                        state->failed = true;
                    }
                    state->merged[merged].has_atoms = state->merged[merged].has_atoms || !compressed;
                    state->merged[merged].has_inputs = compressed || state->merged[merged].has_inputs;
                    uint64_t offset = 0;
                    relink_place(state, merged, alignment, size, &offset);
                    state->atom_merged[atom] = merged;
                    state->atom_offset[atom] = offset;
                    state->section_merged[slot] = merged;
                    state->section_offset[slot] = offset;
                    relink_add_part(state, (RelinkPart){ .merged = merged, .offset = offset, .size = size, .atom = compressed ? 0 : atom, .object = id, .section = section, .bytes = bytes });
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
                                                           header.sh_flags & ~(uint64_t)(SHF_GROUP | SHF_COMPRESSED) & key_flags, key_entsize);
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
        const uint32_t merged = relink_find_merged(state, (String8){ .pointer = (char*)".bss", .length = 4 }, SHT_NOBITS, SHF_WRITE | SHF_ALLOC, 0);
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
            const uint32_t base_member = member_header.sh_type == SHT_RELA || member_header.sh_type == SHT_REL ? member_header.sh_info : member;
            const uint32_t target = base_member < state->foreign->objects[group_section->group_object].elf.section_count
                                        ? state->section_merged[slot_base + base_member]
                                        : UINT32_MAX;
            state->failed = state->failed || ((target == UINT32_MAX));
            if (target != UINT32_MAX)
            {
                state->merged[target].flags |= SHF_GROUP;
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
    const uint32_t appended = !state->failed ? relink_find_merged(state, (String8){ .pointer = (char*)".note.gnu.build-id", .length = 18 }, SHT_NOTE, SHF_ALLOC, 0) : UINT32_MAX;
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
    const int file = open(path, O_RDWR);
    bool result = file >= 0 && descriptor_bytes <= sizeof(digest);
    if (result && build_id->style == 4)
    {
        memcpy(digest, build_id->bytes, descriptor_bytes);
    }
    else if (result && build_id->style == 3)
    {
        const int random = open("/dev/urandom", O_RDONLY);
        result = random >= 0 && read(random, digest, descriptor_bytes) == (ssize_t)descriptor_bytes;
        if (random >= 0)
        {
            close(random);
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
            const ssize_t took = pread(file, buffer, wanted, (off_t)at);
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
    result = result && pwrite(file, digest, descriptor_bytes, (off_t)descriptor) == (ssize_t)descriptor_bytes;
    if (file >= 0)
    {
        result = close(file) == 0 && result;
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

// Linker-script assignment and ASSERT evaluation for -r -T (#6399): evaluates constant expressions,
// symbol/forward references, SIZEOF, ADDR, and section-relative '.' where the merged section layout
// uniquely determines them, and refuses anything that cannot be evaluated instead of writing 0.
#define BUSTER_RELINK_SCRIPT_OK 0
#define BUSTER_RELINK_SCRIPT_PENDING 1
#define BUSTER_RELINK_SCRIPT_ERROR 2
#define BUSTER_RELINK_SCRIPT_EVAL_STACK 2048

typedef struct RelinkScriptValue RelinkScriptValue;
struct RelinkScriptValue
{
    uint64_t value;
    // Merged section index (0 .. state->merged_count - 1), or UINT32_MAX for absolute (SHN_ABS).
    uint32_t section;
};

typedef struct RelinkScriptVar RelinkScriptVar;
struct RelinkScriptVar
{
    String8 name;
    RelinkScriptValue value;
};

typedef struct RelinkScriptOp RelinkScriptOp;
struct RelinkScriptOp
{
    // 0 assignment/provide, 1 ASSERT statement.
    uint8_t kind;
    String8 name;
    bool plus;
    bool conditional;
    bool active;
    bool done;
    SymbolId emit_sym;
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
    uint32_t op_capacity;
    RelinkScriptVar* vars;
    uint32_t var_count;
    uint32_t var_capacity;
    RelinkScriptEvalFrame* stack;
    bool activated;
};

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

// Returns merged section index if unique, UINT32_MAX if absent, or UINT32_MAX - 1 if multiple merged sections share `name`.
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
        if (item->kind != BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
        {
            continue;
        }
        for (uint32_t t = 0; !found && t < item->stmt_count; t += 1)
        {
            const LinkerScriptStmt* stmt = &item->stmts[t];
            found = stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && relink_script_same_name(stmt->section.name, name);
        }
    }
    return found;
}

static bool relink_script_add_op(RelinkScriptCtx* ctx, RelinkScriptOp op)
{
    bool ok = true;
    if (ctx->op_count == ctx->op_capacity)
    {
        const uint32_t capacity = ctx->op_capacity != 0 ? ctx->op_capacity * 2 : 32;
        RelinkScriptOp* grown = BUSTER_ARENA_PUSH_ARRAY(ctx->state->arena, RelinkScriptOp, capacity);
        ok = grown != 0;
        if (ok)
        {
            if (ctx->op_count != 0)
            {
                memcpy(grown, ctx->ops, sizeof(RelinkScriptOp) * ctx->op_count);
            }
            ctx->ops = grown;
            ctx->op_capacity = capacity;
        }
    }
    if (ok)
    {
        ctx->ops[ctx->op_count++] = op;
    }
    else
    {
        relink_script_fail(ctx->state, op.name, "out of memory");
    }
    return ok;
}

static bool relink_script_var_get(const RelinkScriptCtx* ctx, String8 name, RelinkScriptValue* out)
{
    bool found = false;
    for (uint32_t i = 0; !found && i < ctx->var_count; i += 1)
    {
        if (relink_script_same_name(ctx->vars[i].name, name))
        {
            *out = ctx->vars[i].value;
            found = true;
        }
    }
    return found;
}

static bool relink_script_var_set(RelinkScriptCtx* ctx, String8 name, RelinkScriptValue value)
{
    bool ok = true;
    bool updated = false;
    for (uint32_t i = 0; !updated && i < ctx->var_count; i += 1)
    {
        if (relink_script_same_name(ctx->vars[i].name, name))
        {
            ctx->vars[i].value = value;
            updated = true;
        }
    }
    if (!updated)
    {
        if (ctx->var_count == ctx->var_capacity)
        {
            const uint32_t capacity = ctx->var_capacity != 0 ? ctx->var_capacity * 2 : 32;
            RelinkScriptVar* grown = BUSTER_ARENA_PUSH_ARRAY(ctx->state->arena, RelinkScriptVar, capacity);
            ok = grown != 0;
            if (ok)
            {
                if (ctx->var_count != 0)
                {
                    memcpy(grown, ctx->vars, sizeof(RelinkScriptVar) * ctx->var_count);
                }
                ctx->vars = grown;
                ctx->var_capacity = capacity;
            }
        }
        if (ok)
        {
            ctx->vars[ctx->var_count++] = (RelinkScriptVar){
                .name = name,
                .value = value,
            };
        }
    }
    return ok;
}

// Pre-existing (non-placeholder) definition of `name` in the link's symbols: an object's placed atom,
// an object's SHN_ABS, a --defsym, or an implicit-script assignment.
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
            *out = (RelinkScriptValue){
                .value = state->atom_offset[atom] + link->symbols.value[sym],
                .section = state->atom_merged[atom],
            };
            found = true;
        }
        else if (atom == 0 && link->symbols.source[sym] == BUSTER_LINK_SOURCE_ABSOLUTE)
        {
            const bool placeholder = !relink_script_is_override_locked(state, name) && linker_script_defines(ctx->script, name);
            if (!placeholder)
            {
                *out = (RelinkScriptValue){
                    .value = link->symbols.value[sym],
                    .section = UINT32_MAX,
                };
                found = true;
            }
        }
    }
    return found;
}

static uint8_t relink_script_lookup(RelinkScriptCtx* ctx, String8 name, RelinkScriptValue* out, const char** reason)
{
    uint8_t status = BUSTER_RELINK_SCRIPT_ERROR;
    if (relink_script_var_get(ctx, name, out) || relink_script_predefined(ctx, name, out))
    {
        status = BUSTER_RELINK_SCRIPT_OK;
    }
    else
    {
        bool pending = false;
        for (uint32_t i = 0; !pending && i < ctx->op_count; i += 1)
        {
            RelinkScriptOp* op = &ctx->ops[i];
            if (op->kind == 0 && !op->done && relink_script_same_name(op->name, name))
            {
                if (op->active)
                {
                    pending = true;
                }
                else if (op->conditional)
                {
                    // Unreferenced PROVIDE needed by another active script expression: evaluate into vars only.
                    op->active = true;
                    ctx->activated = true;
                    pending = true;
                }
            }
        }
        if (pending)
        {
            status = BUSTER_RELINK_SCRIPT_PENDING;
        }
        else
        {
            *reason = "undefined symbol in expression";
        }
    }
    return status;
}

static bool relink_script_apply_binary(uint32_t op, RelinkScriptValue left, RelinkScriptValue right, RelinkScriptValue* out, const char** reason)
{
    bool ok = false;
    *out = (RelinkScriptValue){
        .value = 0,
        .section = UINT32_MAX,
    };
    const bool left_abs = left.section == UINT32_MAX;
    const bool right_abs = right.section == UINT32_MAX;
    if (op == BUSTER_LINKER_SCRIPT_TOKEN_LAND || op == BUSTER_LINKER_SCRIPT_TOKEN_LOR)
    {
        if (left_abs && right_abs)
        {
            out->value = right.value != 0 ? 1 : 0;
            ok = true;
        }
        else
        {
            *reason = "logical operator on section-relative value in -r";
        }
    }
    else if (left_abs && right_abs)
    {
        ok = linker_script_apply(op, left.value, right.value, &out->value);
        if (!ok)
        {
            *reason = (op == '/' || op == '%') ? "division by zero" : "unsupported binary operator";
        }
    }
    else if (op == '+')
    {
        if (!left_abs && right_abs)
        {
            *out = (RelinkScriptValue){
                .value = left.value + right.value,
                .section = left.section,
            };
            ok = true;
        }
        else if (left_abs && !right_abs)
        {
            *out = (RelinkScriptValue){
                .value = left.value + right.value,
                .section = right.section,
            };
            ok = true;
        }
        else
        {
            *reason = "cannot add two section-relative values in -r";
        }
    }
    else if (op == '-')
    {
        if (!left_abs && right_abs)
        {
            *out = (RelinkScriptValue){
                .value = left.value - right.value,
                .section = left.section,
            };
            ok = true;
        }
        else if (!left_abs && !right_abs && left.section == right.section)
        {
            *out = (RelinkScriptValue){
                .value = left.value - right.value,
                .section = UINT32_MAX,
            };
            ok = true;
        }
        else
        {
            *reason = "cannot subtract values from different sections in -r";
        }
    }
    else if (!left_abs && !right_abs && left.section == right.section &&
             (op == BUSTER_LINKER_SCRIPT_TOKEN_EQ || op == BUSTER_LINKER_SCRIPT_TOKEN_NE || op == '<' || op == '>' ||
              op == BUSTER_LINKER_SCRIPT_TOKEN_LE || op == BUSTER_LINKER_SCRIPT_TOKEN_GE))
    {
        ok = linker_script_apply(op, left.value, right.value, &out->value);
    }
    else
    {
        *reason = "unsupported arithmetic on section-relative value in -r";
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
    else if (target.section != UINT32_MAX && align_val.value > 1 &&
             (state->merged[target.section].align == 0 || state->merged[target.section].align % align_val.value != 0))
    {
        *reason = "cannot ALIGN section-relative value past section alignment in -r";
    }
    else
    {
        *out = (RelinkScriptValue){
            .value = relink_align_up(target.value, align_val.value),
            .section = target.section,
        };
        ok = true;
    }
    return ok;
}

// Iterative expression evaluator (explicit stack, no recursion).
static uint8_t relink_script_eval(RelinkScriptCtx* ctx, const LinkerScriptExpr* root, RelinkScriptValue dot, bool dot_valid,
                                  RelinkScriptValue* out, const char** reason)
{
    uint8_t status = BUSTER_RELINK_SCRIPT_OK;
    *out = (RelinkScriptValue){
        .value = 0,
        .section = UINT32_MAX,
    };
    *reason = "unsupported expression in -r";
    if (root == NULL)
    {
        status = BUSTER_RELINK_SCRIPT_ERROR;
    }
    uint32_t sp = 0;
    RelinkScriptValue last = {
        .value = 0,
        .section = UINT32_MAX,
    };
    if (status == BUSTER_RELINK_SCRIPT_OK)
    {
        ctx->stack[sp++] = (RelinkScriptEvalFrame){
            .expr = root,
            .stage = 0,
        };
    }
    while (status == BUSTER_RELINK_SCRIPT_OK && sp != 0)
    {
        RelinkScriptEvalFrame* frame = &ctx->stack[sp - 1];
        const LinkerScriptExpr* expr = frame->expr;
        if (frame->stage == 0)
        {
            if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_NUMBER)
            {
                last = (RelinkScriptValue){
                    .value = expr->number,
                    .section = UINT32_MAX,
                };
                sp -= 1;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_DOT)
            {
                if (!dot_valid)
                {
                    *reason = "location counter '.' is not known here in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    last = dot;
                    sp -= 1;
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_HEADERS)
            {
                *reason = "SIZEOF_HEADERS is not supported in -r";
                status = BUSTER_RELINK_SCRIPT_ERROR;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_SYMBOL)
            {
                status = relink_script_lookup(ctx, expr->name, &last, reason);
                sp -= status == BUSTER_RELINK_SCRIPT_OK ? 1 : 0;
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_UNARY || expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY ||
                     expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
            {
                if (expr->a == NULL || sp >= BUSTER_RELINK_SCRIPT_EVAL_STACK)
                {
                    *reason = expr->a == NULL ? "malformed expression" : "expression too deep";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    frame->stage = 1;
                    ctx->stack[sp++] = (RelinkScriptEvalFrame){
                        .expr = expr->a,
                        .stage = 0,
                    };
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL)
            {
                if (linker_script_name_is(expr->name, "SIZEOF"))
                {
                    const uint32_t m = relink_script_find_merged(ctx->state, expr->text);
                    if (m < ctx->state->merged_count)
                    {
                        last = (RelinkScriptValue){
                            .value = ctx->state->merged[m].size,
                            .section = UINT32_MAX,
                        };
                        sp -= 1;
                    }
                    else if (m == UINT32_MAX && relink_script_declares_section(ctx->script, expr->text))
                    {
                        last = (RelinkScriptValue){
                            .value = 0,
                            .section = UINT32_MAX,
                        };
                        sp -= 1;
                    }
                    else
                    {
                        *reason = m == UINT32_MAX ? "unknown section in SIZEOF" : "ambiguous split section in SIZEOF";
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                }
                else if (linker_script_name_is(expr->name, "ADDR"))
                {
                    const uint32_t m = relink_script_find_merged(ctx->state, expr->text);
                    if (m < ctx->state->merged_count)
                    {
                        last = (RelinkScriptValue){
                            .value = 0,
                            .section = m,
                        };
                        sp -= 1;
                    }
                    else
                    {
                        *reason = "section has no unique output for ADDR in -r";
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                }
                else if (linker_script_name_is(expr->name, "LOADADDR"))
                {
                    *reason = "LOADADDR is not supported in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else if (linker_script_name_is(expr->name, "CONSTANT"))
                {
                    last = (RelinkScriptValue){
                        .value = 0x1000,
                        .section = UINT32_MAX,
                    };
                    sp -= 1;
                }
                else if (linker_script_name_is(expr->name, "DEFINED"))
                {
                    RelinkScriptValue ignored = { 0 };
                    const bool is_def = relink_script_var_get(ctx, expr->text, &ignored) || relink_script_predefined(ctx, expr->text, &ignored);
                    last = (RelinkScriptValue){
                        .value = is_def ? 1 : 0,
                        .section = UINT32_MAX,
                    };
                    sp -= 1;
                }
                else if (expr->a != NULL && sp < BUSTER_RELINK_SCRIPT_EVAL_STACK)
                {
                    frame->stage = 1;
                    ctx->stack[sp++] = (RelinkScriptEvalFrame){
                        .expr = expr->a,
                        .stage = 0,
                    };
                }
                else
                {
                    *reason = expr->a == NULL ? "unsupported call in -r" : "expression too deep";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
            }
            else
            {
                status = BUSTER_RELINK_SCRIPT_ERROR;
            }
        }
        else if (frame->stage == 1)
        {
            if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_UNARY)
            {
                if (last.section != UINT32_MAX)
                {
                    *reason = "unary operator on section-relative value in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    last.value = expr->op == '-' ? 0 - last.value : expr->op == '~' ? ~last.value : (last.value == 0 ? 1 : 0);
                    sp -= 1;
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY)
            {
                if ((expr->op == BUSTER_LINKER_SCRIPT_TOKEN_LAND || expr->op == BUSTER_LINKER_SCRIPT_TOKEN_LOR) && last.section != UINT32_MAX)
                {
                    *reason = "logical operator on section-relative value in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else if (expr->op == BUSTER_LINKER_SCRIPT_TOKEN_LAND && last.value == 0)
                {
                    last = (RelinkScriptValue){
                        .value = 0,
                        .section = UINT32_MAX,
                    };
                    sp -= 1;
                }
                else if (expr->op == BUSTER_LINKER_SCRIPT_TOKEN_LOR && last.value != 0)
                {
                    last = (RelinkScriptValue){
                        .value = 1,
                        .section = UINT32_MAX,
                    };
                    sp -= 1;
                }
                else if (expr->b == NULL || sp >= BUSTER_RELINK_SCRIPT_EVAL_STACK)
                {
                    *reason = expr->b == NULL ? "malformed binary expression" : "expression too deep";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    frame->first = last;
                    frame->stage = 2;
                    ctx->stack[sp++] = (RelinkScriptEvalFrame){
                        .expr = expr->b,
                        .stage = 0,
                    };
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
            {
                const LinkerScriptExpr* branch = last.value != 0 ? expr->b : expr->c;
                if (last.section != UINT32_MAX)
                {
                    *reason = "ternary condition is section-relative in -r";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else if (branch == NULL || sp >= BUSTER_RELINK_SCRIPT_EVAL_STACK)
                {
                    *reason = branch == NULL ? "malformed ternary expression" : "expression too deep";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    frame->stage = 2;
                    ctx->stack[sp++] = (RelinkScriptEvalFrame){
                        .expr = branch,
                        .stage = 0,
                    };
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL)
            {
                if (linker_script_name_is(expr->name, "SEGMENT_START"))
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
                    if (last.section != UINT32_MAX || last.value == 0)
                    {
                        *reason = "assertion failed";
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                    else if (!dot_valid)
                    {
                        *reason = "ASSERT expression requires known '.' in -r";
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                    else
                    {
                        last = dot;
                        sp -= 1;
                    }
                }
                else if (linker_script_name_is(expr->name, "ALIGN") && expr->b == NULL)
                {
                    if (!dot_valid)
                    {
                        *reason = "one-argument ALIGN requires known '.' in -r";
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                    else if (!relink_script_align_value(ctx->state, dot, last, &last, reason))
                    {
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                    else
                    {
                        sp -= 1;
                    }
                }
                else if (expr->b != NULL && sp < BUSTER_RELINK_SCRIPT_EVAL_STACK)
                {
                    frame->first = last;
                    frame->stage = 2;
                    ctx->stack[sp++] = (RelinkScriptEvalFrame){
                        .expr = expr->b,
                        .stage = 0,
                    };
                }
                else
                {
                    *reason = expr->b == NULL ? "unsupported call in -r" : "expression too deep";
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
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
                if (!relink_script_apply_binary(expr->op, frame->first, last, &last, reason))
                {
                    status = BUSTER_RELINK_SCRIPT_ERROR;
                }
                else
                {
                    sp -= 1;
                }
            }
            else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL)
            {
                if (linker_script_name_is(expr->name, "ALIGN"))
                {
                    if (!relink_script_align_value(ctx->state, frame->first, last, &last, reason))
                    {
                        status = BUSTER_RELINK_SCRIPT_ERROR;
                    }
                    else
                    {
                        sp -= 1;
                    }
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
    }
    if (status == BUSTER_RELINK_SCRIPT_OK)
    {
        *out = last;
    }
    return status;
}

static void relink_script_add_assign_op(RelinkScriptCtx* ctx, String8 name, bool plus, bool conditional, const LinkerScriptExpr* expr,
                                        RelinkScriptValue dot, bool dot_valid)
{
    if (linker_script_name_is(name, "."))
    {
        relink_script_fail(ctx->state, name, "cannot assign location counter in -r");
    }
    else
    {
        const RelinkState* state = ctx->state;
        const Link* link = state->link;
        const SymbolId sym = relink_script_find_symbol(state, name);
        const bool locked = relink_script_is_override_locked(state, name);
        bool active = false;
        bool done = false;
        SymbolId emit_sym = 0;
        if (!conditional)
        {
            active = true;
            emit_sym = !locked ? sym : 0;
        }
        else
        {
            const bool already_defined = locked || linker_script_defines(ctx->script, name) ||
                                         (sym != 0 && (link->symbols.atom[sym] != 0 || link->symbols.source[sym] == BUSTER_LINK_SOURCE_ABSOLUTE));
            if (already_defined)
            {
                done = true;
            }
            else if (sym != 0)
            {
                active = true;
                emit_sym = sym;
            }
        }
        (void)relink_script_add_op(ctx, (RelinkScriptOp){
            .kind = 0,
            .name = name,
            .plus = plus,
            .conditional = conditional,
            .active = active,
            .done = done,
            .emit_sym = emit_sym,
            .expr = expr,
            .dot = dot,
            .dot_valid = dot_valid,
        });
    }
}

static void relink_script_evaluate(RelinkState* state)
{
    const LinkerScript* script = state->converted->script;
    const uint32_t sym_count = state->link->symbols.count != 0 ? state->link->symbols.count : 1;
    state->script_sym_kind = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint8_t, sym_count);
    state->script_sym_merged = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint32_t, sym_count);
    state->script_sym_value = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint64_t, sym_count);
    RelinkScriptEvalFrame* stack = BUSTER_ARENA_PUSH_ARRAY(state->arena, RelinkScriptEvalFrame, BUSTER_RELINK_SCRIPT_EVAL_STACK);
    if (state->script_sym_kind == 0 || state->script_sym_merged == 0 || state->script_sym_value == 0 || stack == 0)
    {
        relink_script_fail(state, relink_script_lit("script"), "out of memory");
    }
    else
    {
        memset(state->script_sym_kind, 0, sizeof(uint8_t) * sym_count);
        memset(state->script_sym_merged, 0xff, sizeof(uint32_t) * sym_count);
        memset(state->script_sym_value, 0, sizeof(uint64_t) * sym_count);
    }
    RelinkScriptCtx ctx = {
        .state = state,
        .script = script,
        .stack = stack,
    };
    const RelinkScriptValue no_dot = {
        .value = 0,
        .section = UINT32_MAX,
    };
    for (uint32_t i = 0; !state->failed && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_INSERTED)
        {
            relink_script_fail(state, item->name, "INSERT script is not supported with -r");
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSIGN)
        {
            relink_script_add_assign_op(&ctx, item->name, item->plus, false, item->expr, no_dot, false);
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_PROVIDE)
        {
            relink_script_add_assign_op(&ctx, item->name, false, item->conditional, item->expr, no_dot, false);
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSERT)
        {
            (void)relink_script_add_op(&ctx, (RelinkScriptOp){
                .kind = 1,
                .name = relink_script_lit("ASSERT"),
                .active = true,
                .expr = item->expr,
                .dot = no_dot,
                .dot_valid = false,
            });
        }
        else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
        {
            RelinkScriptValue dot = no_dot;
            bool dot_valid = false;
            for (uint32_t t = 0; !state->failed && t < item->stmt_count; t += 1)
            {
                const LinkerScriptStmt* stmt = &item->stmts[t];
                if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN)
                {
                    relink_script_add_assign_op(&ctx, stmt->name, stmt->plus, false, stmt->expr, dot, dot_valid);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE)
                {
                    relink_script_add_assign_op(&ctx, stmt->name, false, stmt->conditional, stmt->expr, dot, dot_valid);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSERT)
                {
                    (void)relink_script_add_op(&ctx, (RelinkScriptOp){
                        .kind = 1,
                        .name = relink_script_lit("ASSERT"),
                        .active = true,
                        .expr = stmt->expr,
                        .dot = dot,
                        .dot_valid = dot_valid,
                    });
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION)
                {
                    const LinkerScriptSection* section = &stmt->section;
                    const uint32_t sec_idx = relink_script_find_merged(state, section->name);
                    uint32_t first_input = UINT32_MAX;
                    uint32_t last_input = 0;
                    bool layout_changed = false;
                    for (uint32_t c = 0; !state->failed && c < section->content_count; c += 1)
                    {
                        const LinkerScriptContent* content = &section->contents[c];
                        if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
                        {
                            first_input = first_input == UINT32_MAX ? c : first_input;
                            last_input = c;
                        }
                        else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_DATA || content->kind == BUSTER_LINKER_SCRIPT_CONTENT_FILL ||
                                 content->kind == BUSTER_LINKER_SCRIPT_CONTENT_CONSTRUCTORS)
                        {
                            layout_changed = true;
                        }
                        else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN && linker_script_name_is(content->name, "."))
                        {
                            relink_script_fail(state, content->name, "cannot assign location counter in -r");
                        }
                    }
                    const bool unique_sec = sec_idx < state->merged_count && !layout_changed;
                    for (uint32_t c = 0; !state->failed && c < section->content_count; c += 1)
                    {
                        const LinkerScriptContent* content = &section->contents[c];
                        const bool at_start = first_input == UINT32_MAX || c < first_input;
                        const bool at_end = first_input != UINT32_MAX && c > last_input;
                        const bool c_dot_valid = unique_sec && (at_start || at_end);
                        const RelinkScriptValue c_dot = c_dot_valid
                                                            ? (RelinkScriptValue){
                                                                  .value = at_end ? state->merged[sec_idx].size : 0,
                                                                  .section = sec_idx,
                                                              }
                                                            : no_dot;
                        if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN)
                        {
                            relink_script_add_assign_op(&ctx, content->name, content->plus, false, content->expr, c_dot, c_dot_valid);
                        }
                        else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE)
                        {
                            relink_script_add_assign_op(&ctx, content->name, false, content->conditional, content->expr, c_dot, c_dot_valid);
                        }
                        else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSERT)
                        {
                            (void)relink_script_add_op(&ctx, (RelinkScriptOp){
                                .kind = 1,
                                .name = relink_script_lit("ASSERT"),
                                .active = true,
                                .expr = content->expr,
                                .dot = c_dot,
                                .dot_valid = c_dot_valid,
                            });
                        }
                    }
                    if (unique_sec)
                    {
                        dot = (RelinkScriptValue){
                            .value = state->merged[sec_idx].size,
                            .section = sec_idx,
                        };
                        dot_valid = true;
                    }
                    else
                    {
                        dot = no_dot;
                        dot_valid = false;
                    }
                }
            }
        }
    }
    bool more = !state->failed;
    while (more && !state->failed)
    {
        bool progressed = false;
        bool remaining = false;
        uint32_t first_stuck = UINT32_MAX;
        ctx.activated = false;
        for (uint32_t i = 0; !state->failed && i < ctx.op_count; i += 1)
        {
            RelinkScriptOp* op = &ctx.ops[i];
            if (op->done || !op->active)
            {
                continue;
            }
            const char* reason = "unsupported expression in -r";
            RelinkScriptValue val = no_dot;
            if (op->kind == 1)
            {
                const uint8_t st = relink_script_eval(&ctx, op->expr, op->dot, op->dot_valid, &val, &reason);
                if (st == BUSTER_RELINK_SCRIPT_OK)
                {
                    if (val.section != UINT32_MAX || val.value == 0)
                    {
                        relink_script_fail(state, op->name, "assertion failed");
                    }
                    else
                    {
                        op->done = true;
                        progressed = true;
                    }
                }
                else if (st == BUSTER_RELINK_SCRIPT_ERROR)
                {
                    relink_script_fail(state, op->name, reason);
                }
                else
                {
                    remaining = true;
                    first_stuck = first_stuck == UINT32_MAX ? i : first_stuck;
                }
            }
            else
            {
                RelinkScriptValue base_val = no_dot;
                uint8_t base_st = BUSTER_RELINK_SCRIPT_OK;
                if (op->plus)
                {
                    base_st = relink_script_lookup(&ctx, op->name, &base_val, &reason);
                }
                if (base_st == BUSTER_RELINK_SCRIPT_ERROR)
                {
                    relink_script_fail(state, op->name, reason);
                }
                else if (base_st == BUSTER_RELINK_SCRIPT_PENDING)
                {
                    remaining = true;
                    first_stuck = first_stuck == UINT32_MAX ? i : first_stuck;
                }
                else
                {
                    const uint8_t st = relink_script_eval(&ctx, op->expr, op->dot, op->dot_valid, &val, &reason);
                    if (st == BUSTER_RELINK_SCRIPT_OK)
                    {
                        bool combined = true;
                        if (op->plus)
                        {
                            combined = relink_script_apply_binary('+', base_val, val, &val, &reason);
                        }
                        if (!combined)
                        {
                            relink_script_fail(state, op->name, reason);
                        }
                        else if (!relink_script_var_set(&ctx, op->name, val))
                        {
                            relink_script_fail(state, op->name, "out of memory");
                        }
                        else
                        {
                            if (op->emit_sym != 0)
                            {
                                state->script_sym_kind[op->emit_sym] = val.section == UINT32_MAX ? 1 : 2;
                                state->script_sym_merged[op->emit_sym] = val.section;
                                state->script_sym_value[op->emit_sym] = val.value;
                            }
                            op->done = true;
                            progressed = true;
                        }
                    }
                    else if (st == BUSTER_RELINK_SCRIPT_ERROR)
                    {
                        relink_script_fail(state, op->name, reason);
                    }
                    else
                    {
                        remaining = true;
                        first_stuck = first_stuck == UINT32_MAX ? i : first_stuck;
                    }
                }
            }
        }
        progressed = progressed || ctx.activated;
        if (!state->failed && remaining && !progressed)
        {
            relink_script_fail(state, ctx.ops[first_stuck].name, "unresolved or circular symbol reference");
        }
        more = remaining && progressed;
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
        const bool stray_entry = link->symbols.atom[symbol] == 0 && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE && global_name.length == 6 &&
                                 memcmp(global_name.pointer, "_start", 6) == 0;
        const bool got_symbol = global_name.length == 21 && memcmp(global_name.pointer, "_GLOBAL_OFFSET_TABLE_", 21) == 0;
        // A hidden undefined (a script-defined name the final link provides, __pi__text among them) is no
        // pass's local either: it stands here as the undefined global it is.
        if ((!relink_symbol_is_local(link->symbols.flags[symbol]) || got_symbol || link->symbols.atom[symbol] == 0) && !stray_entry &&
            layout->sym_index[symbol] == 0)
        {
            layout->sym_index[symbol] = next++;
            names += relink_symbol_name(state, symbol).length + 1;
        }
    }
    layout->count = next;
    layout->strtab_size = names;
}

// One output symbol's value and section index from its link symbol (`header_index` maps merged sections to
// their section-header indices in the final list).
static void relink_symbol_place(const RelinkState* state, const uint32_t* header_index, SymbolId symbol, uint32_t* shndx, uint64_t* value)
{
    const Link* link = state->link;
    const AtomId atom = link->symbols.atom[symbol];
    if (relink_script_defined(state, symbol))
    {
        *shndx = state->script_sym_kind[symbol] == 2 ? header_index[state->script_sym_merged[symbol]] : SHN_ABS;
        *value = state->script_sym_value[symbol];
    }
    else if (atom != 0 && state->atom_merged[atom] != UINT32_MAX)
    {
        *shndx = header_index[state->atom_merged[atom]];
        *value = state->atom_offset[atom] + link->symbols.value[symbol];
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
        for (uint32_t at = 0; at < input->relocation_count; at += 1)
        {
            const uint32_t target = input->reloc_targets[at];
            if (target >= input->elf.section_count || state->section_merged[relink_slot_base(state, id) + target] == UINT32_MAX)
            {
                continue;
            }
            if (state->converted->objects[id].section_atoms[target] != 0)
            {
                continue;
            }
            state->merged[state->section_merged[relink_slot_base(state, id) + target]].rela_count += input->reloc_sizes[at] / sizeof(Elf64_Rela);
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
                    else if (symbol.st_shndx != SHN_UNDEF && symbol.st_shndx < input->elf.section_count &&
                             state->section_merged[slot_base + symbol.st_shndx] != UINT32_MAX)
                    {
                        index = state->section_merged[slot_base + symbol.st_shndx] + 1;
                        addend += (int64_t)(state->section_offset[slot_base + symbol.st_shndx] + symbol.st_value);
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
static void relink_write_local(const RelinkState* state, const uint32_t* header_index, SymbolId symbol, Elf64_Sym* entry, uint8_t* strings, uint64_t* name_at)
{
    const Link* link = state->link;
    const String8 name = { .pointer = (char*)link->names.bytes[link->symbols.name[symbol]], .length = link->names.length[link->symbols.name[symbol]] };
    memcpy(strings + *name_at, name.pointer, name.length);
    uint32_t shndx = SHN_UNDEF;
    uint64_t value = 0;
    relink_symbol_place(state, header_index, symbol, &shndx, &value);
    *entry = (Elf64_Sym){
        .st_name = (uint32_t)*name_at,
        .st_info = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
        .st_other = (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
        .st_shndx = (uint16_t)shndx,
        .st_value = value,
        .st_size = link->symbols.size[symbol],
    };
    *name_at += name.length + 1;
}

// The output .symtab and .strtab bytes in the layout's order (relink_symtab_layout), `header_index` giving each
// merged section's header index. FILE symbols take their input's first FILE symbol's name, basenamed.
static void relink_build_symtab(RelinkState* state, const RelinkSymtab* layout, const uint32_t* header_index, Elf64_Sym** symtab_out, uint8_t** strtab_out)
{
    const Link* link = state->link;
    Elf64_Sym* const symbols = BUSTER_ARENA_PUSH_ARRAY(state->arena, Elf64_Sym, layout->count);
    uint8_t* const strings = BUSTER_ARENA_PUSH_ARRAY(state->arena, uint8_t, layout->strtab_size);
    state->failed = state->failed || ((symbols == 0 || strings == 0));
    if (!state->failed)
    {
        memset(symbols, 0, sizeof(Elf64_Sym) * layout->count);
        memset(strings, 0, layout->strtab_size);
        uint64_t at = 1;
        for (uint32_t merged = 0; merged < state->merged_count; merged += 1)
        {
            symbols[at++] = (Elf64_Sym){
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
                .st_shndx = (uint16_t)header_index[merged],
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
            symbols[layout->signature_index[merged]] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = in_symbol.st_info,
                .st_other = in_symbol.st_other,
                .st_shndx = (uint16_t)header_index[merged],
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
            uint32_t shndx = SHN_ABS;
            uint64_t value = link->symbols.value[symbol];
            relink_symbol_place(state, header_index, symbol, &shndx, &value);
            memcpy(strings + name_at, name.pointer, name.length);
            symbols[sym_index[symbol]] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
                .st_other = (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
                .st_shndx = (uint16_t)shndx,
                .st_value = value,
                .st_size = link->symbols.size[symbol],
            };
            name_at += name.length + 1;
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
                    relink_write_local(state, header_index, walked, &symbols[local_at++], strings, &name_at);
                }
            }
        }
        for (SymbolId symbol_id = 1; symbol_id < link->symbols.count; symbol_id += 1)
        {
            if (sym_index[symbol_id] != 0 && sym_index[symbol_id] == local_at && local_at < layout->first_global)
            {
                relink_write_local(state, header_index, symbol_id, &symbols[local_at++], strings, &name_at);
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
            relink_symbol_place(state, header_index, symbol_id, &shndx, &value);
            symbols[sym_index[symbol_id]] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = (uint8_t)(link->symbols.flags[symbol_id] & BUSTER_LINK_SYMBOL_INFO),
                // The GOT symbol is UND with default visibility in a relocatable, as GNU ld and lld write it.
                .st_other = got_symbol ? 0 : (uint8_t)(link->symbols.flags[symbol_id] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
                .st_shndx = (uint16_t)shndx,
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
            symbols[layout->first_global + e] = (Elf64_Sym){
                .st_name = (uint32_t)name_at,
                .st_info = defined.st_info,
                .st_other = defined.st_other,
                .st_shndx = placed ? (uint16_t)header_index[state->atom_merged[atom]] : defined.st_shndx == SHN_ABS ? SHN_ABS : SHN_UNDEF,
                .st_value = defined.st_value + (placed ? state->atom_offset[atom] : 0),
                .st_size = defined.st_size,
            };
            name_at += name.length + 1;
        }
        state->failed = state->failed || ((name_at != layout->strtab_size));
    }
    *symtab_out = symbols;
    *strtab_out = strings;
}

// The merged object: place, count and fill the relocations, build the tables, and write the file (sections in
// merged order, each followed by its .rela, then .symtab, .strtab, .shstrtab), with a .note.gnu.build-id when
// `build_id` asks for one. False-ish failures come back as ForeignLinkResult (unsupported for a refused shape,
// memory for an allocation or write failure).
static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_relink_write(const ForeignLink* converted, const Foreign* foreign, String8 output, const ForeignRelinkBuildId* build_id,
                                                                      Arena* arena)
{
    ForeignLinkResult result = { 0 };
    const Link* link = &converted->link;
    RelinkState state = { .arena = arena, .link = link, .foreign = foreign, .converted = converted, .build_id_merged = UINT32_MAX };
    uint64_t total_sections = 0;
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        total_sections += foreign->objects[id].elf.section_count;
    }
    state.atom_offset = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->atoms.count != 0 ? link->atoms.count : 1);
    state.atom_merged = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->atoms.count != 0 ? link->atoms.count : 1);
    state.section_offset = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, total_sections != 0 ? total_sections : 1);
    state.section_merged = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, total_sections != 0 ? total_sections : 1);
    state.section_slots = (uint32_t)total_sections;
    state.failed = state.atom_offset == 0 || state.atom_merged == 0 || state.section_offset == 0 || state.section_merged == 0;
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
                contents[merged] = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, state.merged[merged].size);
                state.failed = state.failed || ((contents[merged] == 0));
                if (contents[merged] != 0)
                {
                    memset(contents[merged], 0, state.merged[merged].size);
                }
            }
        }
        header_count += 3;
    }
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
                    memcpy(contents[piece->merged] + piece->offset, link->atoms.bytes[piece->atom], piece->size);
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
    uint8_t* strtab = 0;
    if (!state.failed)
    {
        relink_build_symtab(&state, &symtab_layout, header_index, &symtab, &strtab);
    }
    // .shstrtab over the final list's names.
    uint8_t* shstrtab = 0;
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
        size += sizeof(".symtab") + sizeof(".strtab") + sizeof(".shstrtab");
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
            name_offsets[header_at++] = (uint32_t)at;
            memcpy(shstrtab + at, ".strtab", sizeof(".strtab"));
            at += sizeof(".strtab");
            name_offsets[header_at] = (uint32_t)at;
            memcpy(shstrtab + at, ".shstrtab", sizeof(".shstrtab"));
            at += sizeof(".shstrtab");
            state.failed = state.failed || ((at != size));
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
                        .sh_link = section->group != 0 ? header_count - 3 : 0,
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
                            .sh_flags = SHF_INFO_LINK,
                            .sh_offset = cursor,
                            .sh_size = section->rela_count * sizeof(Elf64_Rela),
                            .sh_link = header_count - 3,
                            .sh_info = header_index[merged],
                            .sh_addralign = 8,
                            .sh_entsize = sizeof(Elf64_Rela),
                        };
                        header_at += 1;
                        state.failed = state.failed || ((fwrite(rela_buffers[merged], sizeof(Elf64_Rela), section->rela_count, file) != section->rela_count));
                        cursor += section->rela_count * sizeof(Elf64_Rela);
                    }
                }
                const uint64_t table_alignment[3] = { 8, 1, 1 };
                const uint8_t* const table_bytes[3] = { (const uint8_t*)symtab, strtab, shstrtab };
                const uint64_t table_sizes[3] = { (uint64_t)symtab_layout.count * sizeof(Elf64_Sym), symtab_layout.strtab_size, 0 };
                uint64_t shstrtab_size = 1;
                for (uint32_t merged = 0; merged < state.merged_count; merged += 1)
                {
                    shstrtab_size += state.merged[merged].name.length + 1;
                    if (state.merged[merged].rela_count != 0)
                    {
                        shstrtab_size += 5 + state.merged[merged].name.length + 1;
                    }
                }
                shstrtab_size += sizeof(".symtab") + sizeof(".strtab") + sizeof(".shstrtab");
                const uint64_t sizes[3] = { table_sizes[0], table_sizes[1], shstrtab_size };
                const uint32_t types[3] = { SHT_SYMTAB, SHT_STRTAB, SHT_STRTAB };
                const char* const table_names[3] = { ".symtab", ".strtab", ".shstrtab" };
                BUSTER_UNUSED(table_names);
                for (uint32_t table = 0; !state.failed && table < 3; table += 1)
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
                        .sh_link = table == 0 ? header_count - 2 : 0,
                        .sh_info = table == 0 ? symtab_layout.first_global : 0,
                        .sh_addralign = table_alignment[table],
                        .sh_entsize = table == 0 ? sizeof(Elf64_Sym) : 0,
                    };
                    header_at += 1;
                    state.failed = state.failed || ((fwrite(table_bytes[table], 1, sizes[table], file) != sizes[table]));
                    cursor += sizes[table];
                }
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
                    ehdr.e_shnum = (uint16_t)header_count;
                    ehdr.e_shstrndx = (uint16_t)(header_count - 1);
                    ehdr.e_shoff = shoff;
                    state.failed = fseek(file, 0, SEEK_SET) != 0 || fwrite(&ehdr, 1, sizeof(ehdr), file) != sizeof(ehdr);
                }
                state.failed = state.failed || ((fclose(file) != 0));
                if (!state.failed && state.build_id_merged != UINT32_MAX)
                {
                    state.failed = !relink_build_id_fill(build_id, path, file_size, build_id_descriptor, state.build_id_bytes);
                }
            }
        }
    }
    if (state.failed)
    {
        result.error = state.excluded_object != 0 ? FOREIGN_LINK_ERROR_EXCLUDED : FOREIGN_LINK_ERROR_UNSUPPORTED;
        result.object = state.excluded_object;
        result.symbol_name = state.script_error_name;
        result.place_section = state.excluded_object != 0 ? state.excluded_section : state.script_error_reason;
    }
    return result;
}
