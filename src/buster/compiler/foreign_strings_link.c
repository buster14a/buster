// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Consumer of foreign_strings_build's immutable offset map. atom_inputs maps original Link atoms to input index + 1
// (zero means untouched); section_symbols identifies original ELF STT_SECTION symbols, which Link's flags cannot
// distinguish from named locals. Call after reachability and before final executable layout, not before ET_REL
// writing: the pooled Link no longer represents separately linkable input sections. The caller retains the original section
// -> atom map alongside atom_inputs to translate subsequent diagnostic/source offsets; those original atom ids remain
// valid identifiers but no longer own storage after this pass. Symbol ids, names, fixup ids and export lists are stable.
//
// A shared STRINGS atom at unit zero owns the pool. This specific immutable literal pool is allowed as a local
// target across input units by link_check_target. The producer's arrays/pool must live until executable_write returns.
// Failure changes no Link column. Temporary translated symbol values and only the affected section-symbol addends
// are computed before the final stores. Named symbol addends, size expressions and GOT-relative expressions stay
// unchanged; named absolute addresses and data PC64 expressions must stay within their original string. Absolute
// section-symbol expressions map their original S+A. All PC32/CALL and section-symbol PC64 references are
// conservatively unsupported: instruction field-end bias is not retained in Link and can cross a string boundary. The caller may retain
// the unchanged Link on a refusal (foreign_strings_refusal), rather than guessing that bias from a relocation kind alone.

static BUSTER_MAYBE_UNUSED ForeignStringsError foreign_strings_apply(Link* link, const ForeignStrings* strings,
                                                                         const uint32_t* atom_inputs, const uint8_t* section_symbols);

typedef struct ForeignStringsMerge ForeignStringsMerge;
struct ForeignStringsMerge
{
    ForeignStrings strings;
    // Original atom id -> offset-map input index + 1. Original per-object section maps remain identifiers into this
    // column after storage is pooled; use strings' offset map to translate original section offsets.
    uint32_t* atom_inputs;
    uint64_t input_bytes;
    bool applied;
};

static BUSTER_MAYBE_UNUSED ForeignStringsError foreign_strings_merge(ForeignLink* converted, const Foreign* foreign,
                                                                         Arena* arena, ForeignStringsMerge* output);

// Why the consumer left every literal unmerged, for the driver's note (#5845), or null where `error` isn't a refusal:
// it then is a success or a failure of the link.
static BUSTER_MAYBE_UNUSED const char* foreign_strings_refusal(ForeignStringsError error)
{
    const char* reason = 0;
    if (error == FOREIGN_STRINGS_ERROR_PC_RELATIVE)
    {
        reason = "a PC-relative reference reaches one, as in position-independent code";
    }
    else if (error == FOREIGN_STRINGS_ERROR_RELOCATED)
    {
        reason = "a section of them has relocations";
    }
    else if (error == FOREIGN_STRINGS_ERROR_EXPRESSION)
    {
        reason = "a symbol or an address reaches outside its string";
    }
    return reason;
}

static bool foreign_strings_direct(uint8_t kind)
{
    return kind == BUSTER_LINK_FIXUP_ABS64 || kind == BUSTER_LINK_FIXUP_ABS32 || kind == BUSTER_LINK_FIXUP_ABS32S;
}

// Whether foreign_strings_apply refuses every pool of the selected atoms (#3044): a PC32 or CALL fixup targets one,
// which it refuses whatever the pool's offsets. The fixups' kinds are compared 64 at a time; a hit's target atom is
// read by two dependent loads, scalar, and the scan stops at the first hit that refuses. No pool is built then (#5845):
// building one took all but 1% of a refused pass (docs/foreign-string-merging.md).
static bool foreign_strings_refused(const Link* link, const uint32_t* atom_inputs)
{
    const __m512i kinds_mask = _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND);
    const __m512i pc32 = _mm512_set1_epi8(BUSTER_LINK_FIXUP_PC32);
    const __m512i call = _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL);
    bool refused = false;
    for (uint32_t at = 1; !refused && at < link->fixups.count; at += 64)
    {
        const uint32_t left = link->fixups.count - at;
        const __mmask64 valid = left >= 64 ? ~0ull : (1ull << left) - 1;
        const __m512i kinds = _mm512_and_si512(_mm512_maskz_loadu_epi8(valid, link->fixups.kind + at), kinds_mask);
        uint64_t hits = _mm512_mask_cmpeq_epi8_mask(valid, kinds, pc32) | _mm512_mask_cmpeq_epi8_mask(valid, kinds, call);
        while (hits != 0 && !refused)
        {
            const FixupId fixup = at + (uint32_t)__builtin_ctzll(hits);
            refused = atom_inputs[link->symbols.atom[link->fixups.target[fixup]]] != 0;
            hits &= hits - 1;
        }
    }
    return refused;
}

static ForeignStringsError foreign_strings_apply(Link* link, const ForeignStrings* strings,
                                                 const uint32_t* atom_inputs, const uint8_t* section_symbols)
{
    ForeignStringsError error = link == 0 || strings == 0 || atom_inputs == 0 || section_symbols == 0 ?
                                FOREIGN_STRINGS_ERROR_INPUT : FOREIGN_STRINGS_ERROR_NONE;
    AtomId pool = 0;
    uint8_t alignment = 0;
    Scratch scratch = scratch_begin(0);
    uint64_t* values = error == FOREIGN_STRINGS_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, link->symbols.count) : 0;
    if (error == FOREIGN_STRINGS_ERROR_NONE && values == 0)
    {
        error = FOREIGN_STRINGS_ERROR_MEMORY;
    }
    if (error == FOREIGN_STRINGS_ERROR_NONE && strings->size > INT32_MAX)
    {
        error = FOREIGN_STRINGS_ERROR_CAPACITY;
    }
    for (AtomId atom = 1; error == FOREIGN_STRINGS_ERROR_NONE && atom < link->atoms.count; atom += 1)
    {
        const uint32_t input = atom_inputs[atom];
        if (input != 0)
        {
            if (input > strings->input_count || (link->atoms.class[atom] != BUSTER_LINK_CLASS_STRINGS && link->atoms.class[atom] != BUSTER_LINK_CLASS_RODATA) ||
                link->atoms.size[atom] == 0 || link->atoms.size[atom] > UINT32_MAX)
            {
                error = FOREIGN_STRINGS_ERROR_INPUT;
            }
            else if (link->atoms.fixup_count[atom] != 0)
            {
                error = FOREIGN_STRINGS_ERROR_RELOCATED;
            }
            else
            {
                const uint32_t begin = strings->section_begin[input - 1];
                const uint32_t end = strings->section_begin[input];
                const uint64_t size = end > begin ? (uint64_t)strings->input_offset[end - 1] + strings->lengths[end - 1] : 0;
                error = size == link->atoms.size[atom] ? FOREIGN_STRINGS_ERROR_NONE : FOREIGN_STRINGS_ERROR_INPUT;
                pool = pool == 0 ? atom : pool;
                alignment = link->atoms.alignment_log2[atom] > alignment ? link->atoms.alignment_log2[atom] : alignment;
            }
        }
    }
    for (SymbolId symbol = 0; error == FOREIGN_STRINGS_ERROR_NONE && symbol < link->symbols.count; symbol += 1)
    {
        const AtomId atom = link->symbols.atom[symbol];
        const uint32_t input = atom_inputs[atom];
        values[symbol] = link->symbols.value[symbol];
        if (input != 0)
        {
            const uint64_t value = values[symbol];
            const uint64_t size = link->symbols.size[symbol];
            uint32_t entry = 0;
            const bool valid = foreign_strings_entry(strings, input - 1, value, &entry);
            // A named object may not span independently merged entries, including wide-code-unit terminators.
            const bool single = valid && size <= (uint64_t)strings->input_offset[entry] + strings->lengths[entry] - value;
            if (!single)
            {
                error = FOREIGN_STRINGS_ERROR_EXPRESSION;
            }
            else
            {
                values[symbol] = strings->output_offset[entry] + value - strings->input_offset[entry];
            }
        }
    }
    uint32_t changed = 0;
    for (FixupId fixup = 1; error == FOREIGN_STRINGS_ERROR_NONE && fixup < link->fixups.count; fixup += 1)
    {
        const SymbolId symbol = link->fixups.target[fixup];
        const AtomId atom = link->symbols.atom[symbol];
        const uint8_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
        const bool pooled = atom_inputs[atom] != 0;
        const bool section = pooled && section_symbols[symbol] != 0;
        if (pooled && (kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_CALL ||
                       (section && kind == BUSTER_LINK_FIXUP_PC64)))
        {
            error = FOREIGN_STRINGS_ERROR_PC_RELATIVE;
        }
        if (pooled && !section && (foreign_strings_direct(kind) || kind == BUSTER_LINK_FIXUP_PC64))
        {
            const int64_t value = (int64_t)link->symbols.value[symbol];
            const int64_t addend = link_fixup_addend(link, fixup);
            uint32_t source_entry = 0;
            // A named absolute or data-PC64 expression crossing a terminator depends on original adjacency.
            // The symbol pass already proved S's entry. A zero addend needs no lookup; for others, compare the
            // signed addend with that entry's relative bounds without adding it to S or searching for S+A again.
            bool same = addend == 0;
            if (!same && foreign_strings_entry(strings, atom_inputs[atom] - 1, (uint64_t)value, &source_entry))
            {
                const int64_t begin = (int64_t)strings->input_offset[source_entry];
                const int64_t end = begin + strings->lengths[source_entry];
                same = addend >= begin - value && addend < end - value;
            }
            if (!same)
            {
                error = FOREIGN_STRINGS_ERROR_EXPRESSION;
            }
        }
        changed += section && foreign_strings_direct(kind) ? 1 : 0;
    }
    FixupId* ids = error == FOREIGN_STRINGS_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, FixupId, (uint64_t)changed + 1) : 0;
    int32_t* addends = error == FOREIGN_STRINGS_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, int32_t, (uint64_t)changed + 1) : 0;
    if (error == FOREIGN_STRINGS_ERROR_NONE && (ids == 0 || addends == 0))
    {
        error = FOREIGN_STRINGS_ERROR_MEMORY;
    }
    uint32_t next = 0;
    for (FixupId fixup = 1; error == FOREIGN_STRINGS_ERROR_NONE && fixup < link->fixups.count; fixup += 1)
    {
        const SymbolId symbol = link->fixups.target[fixup];
        const AtomId atom = link->symbols.atom[symbol];
        const uint32_t input = atom_inputs[atom];
        const uint8_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
        if (input != 0 && section_symbols[symbol] != 0 && foreign_strings_direct(kind))
        {
            const int64_t value = (int64_t)link->symbols.value[symbol];
            const int64_t addend = link_fixup_addend(link, fixup);
            uint32_t mapped = 0;
            const bool bounded = addend >= -value && addend < (int64_t)link->atoms.size[atom] - value;
            if (!bounded || !foreign_strings_offset(strings, input - 1, (uint64_t)(value + addend), &mapped))
            {
                // A section-relative expression may legally name its endpoint or an address outside its bytes.
                // There is no pooled entry to translate, so retain the original link through normal fallback.
                error = FOREIGN_STRINGS_ERROR_EXPRESSION;
            }
            else
            {
                ids[next] = fixup;
                addends[next] = (int32_t)((int64_t)mapped - (int64_t)values[symbol]);
                next += 1;
            }
        }
    }
    if (error == FOREIGN_STRINGS_ERROR_NONE && pool != 0)
    {
        for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
        {
            if (atom_inputs[link->symbols.atom[symbol]] != 0)
            {
                link->symbols.atom[symbol] = pool;
                link->symbols.value[symbol] = values[symbol];
            }
        }
        for (uint32_t i = 0; i < next; i += 1)
        {
            link->fixups.addend[ids[i]] = addends[i];
            link->fixups.kind[ids[i]] &= BUSTER_LINK_FIXUP_KIND;
        }
        for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
        {
            if (atom_inputs[atom] != 0)
            {
                link->atoms.size[atom] = atom == pool ? strings->size : 0;
                link->atoms.bytes[atom] = atom == pool ? strings->bytes : 0;
                link->atoms.alignment_log2[atom] = atom == pool ? alignment : 0;
                link->atoms.class[atom] = BUSTER_LINK_CLASS_STRINGS;
                link->atoms.unit[atom] = 0;
            }
        }
    }
    scratch_end(scratch);
    return error;
}

// Wide strings import as RODATA. Use the original sections to mark eligible atoms after COMDAT and GC.
// The first eligible section allocates the map; several sections may name the same atom.
static ForeignStringsError foreign_strings_select(const ForeignLink* converted, const Foreign* foreign, Arena* arena, uint32_t** atom_inputs, uint32_t* count)
{
    const Link* link = &converted->link;
    ForeignStringsError error = FOREIGN_STRINGS_ERROR_NONE;
    uint32_t* map = 0;
    uint32_t selected = 0;
    for (uint32_t id = 1; error == FOREIGN_STRINGS_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* original = &foreign->objects[id];
        const ImportObject* imported = &converted->objects[id];
        for (uint32_t section = 1; original->library == 0 && section < imported->section_count; section += 1)
        {
            const AtomId atom = imported->section_atoms[section];
            const uint8_t class = link->atoms.class[atom];
            // A __start_ and __stop_ group's atom (BUSTER_LINK_UNIT_SHARED, foreign_link_bounds_merge) keeps its sections'
            // bytes as they are, between its bounds.
            const bool grouped = link->atoms.unit[atom] == BUSTER_LINK_UNIT_SHARED;
            if (atom != 0 && link->atoms.size[atom] != 0 && !grouped && (class == BUSTER_LINK_CLASS_STRINGS || class == BUSTER_LINK_CLASS_RODATA))
            {
                const Elf64_Shdr header = import_section_header(&original->elf, section);
                const bool strings = header.sh_type == SHT_PROGBITS && (header.sh_entsize == 1 || header.sh_entsize == 2 || header.sh_entsize == 4) &&
                                     (header.sh_flags & (SHF_MERGE | SHF_STRINGS)) == (SHF_MERGE | SHF_STRINGS);
                if (strings)
                {
                    if (map == 0)
                    {
                        map = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->atoms.count);
                        if (map == 0)
                        {
                            error = FOREIGN_STRINGS_ERROR_MEMORY;
                            break;
                        }
                        memset(map, 0, (uint64_t)link->atoms.count * sizeof(*map));
                    }
                    selected += map[atom] == 0;
                    map[atom] = 1;
                }
            }
        }
    }
    *atom_inputs = map;
    *count = selected;
    return error;
}

static ForeignStringsError foreign_strings_plan(const ForeignLink* converted, const Foreign* foreign, uint32_t count, Arena* arena,
                                               ForeignStringsMerge* merged)
{
    const Link* link = &converted->link;
    ForeignStringsError error = FOREIGN_STRINGS_ERROR_NONE;
    Scratch scratch = scratch_begin(arena);
    ForeignStringInput* inputs = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ForeignStringInput, (uint64_t)count + 1);
    String8* names = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, String8, (uint64_t)count + 1);
    uint64_t* flags = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)count + 1);
    uint64_t slots = 1;
    while (slots < 2 * (uint64_t)count)
    {
        slots *= 2;
    }
    uint32_t* groups = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, slots);
    if (inputs == 0 || names == 0 || flags == 0 || groups == 0)
    {
        error = FOREIGN_STRINGS_ERROR_MEMORY;
    }
    if (error == FOREIGN_STRINGS_ERROR_NONE)
    {
        memset(names, 0, ((uint64_t)count + 1) * sizeof(String8));
        memset(groups, 0, slots * sizeof(uint32_t));
    }
    uint32_t next = 0;
    for (AtomId atom = 1; error == FOREIGN_STRINGS_ERROR_NONE && atom < link->atoms.count; atom += 1)
    {
        if (merged->atom_inputs[atom] != 0)
        {
            if (link->atoms.size[atom] > UINT32_MAX)
            {
                error = FOREIGN_STRINGS_ERROR_CAPACITY;
            }
            else if (link->atoms.fixup_count[atom] != 0)
            {
                error = FOREIGN_STRINGS_ERROR_RELOCATED;
            }
            else
            {
                inputs[next] = (ForeignStringInput){
                    .bytes = link->atoms.bytes[atom],
                    .size = (uint32_t)link->atoms.size[atom],
                    .alignment_log2 = link->atoms.alignment_log2[atom],
                };
                merged->input_bytes += link->atoms.size[atom];
                merged->atom_inputs[atom] = next + 1;
                next += 1;
            }
        }
    }
    for (uint32_t id = 1; error == FOREIGN_STRINGS_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* original = &foreign->objects[id];
        const ImportObject* imported = &converted->objects[id];
        for (uint32_t section = 1; original->library == 0 && section < imported->section_count; section += 1)
        {
            const AtomId atom = imported->section_atoms[section];
            const uint32_t index = merged->atom_inputs[atom];
            if (index != 0)
            {
                const Elf64_Shdr header = import_section_header(&original->elf, section);
                const bool valid = header.sh_type == SHT_PROGBITS && (header.sh_entsize == 1 || header.sh_entsize == 2 || header.sh_entsize == 4) &&
                                   (header.sh_flags & (SHF_MERGE | SHF_STRINGS)) == (SHF_MERGE | SHF_STRINGS) &&
                                   import_section_name(&original->elf, &header, &names[index - 1]);
                flags[index - 1] = header.sh_flags;
                inputs[index - 1].unit_log2 = header.sh_entsize == 4 ? 2 : header.sh_entsize == 2 ? 1 : 0;
                error = valid ? error : FOREIGN_STRINGS_ERROR_INPUT;
            }
        }
    }
    for (uint32_t input = 0; error == FOREIGN_STRINGS_ERROR_NONE && input < count; input += 1)
    {
        if (names[input].pointer == 0)
        {
            error = FOREIGN_STRINGS_ERROR_INPUT;
        }
        else
        {
            const uint64_t hash = link_hash((const uint8_t*)names[input].pointer, names[input].length) ^ flags[input] ^ inputs[input].unit_log2;
            uint64_t slot = hash & (slots - 1);
            bool same = false;
            while (groups[slot] != 0 && !same)
            {
                const uint32_t prior = groups[slot] - 1;
                same = flags[prior] == flags[input] && inputs[prior].unit_log2 == inputs[input].unit_log2 && names[prior].length == names[input].length &&
                       memcmp(names[prior].pointer, names[input].pointer, names[input].length) == 0;
                if (!same)
                {
                    slot = (slot + 1) & (slots - 1);
                }
            }
            groups[slot] = same ? groups[slot] : input + 1;
            inputs[input].group = groups[slot];
        }
    }
    if (error == FOREIGN_STRINGS_ERROR_NONE)
    {
        error = foreign_strings_build_below(inputs, count, arena, &merged->strings, merged->input_bytes);
    }
    scratch_end(scratch);
    return error;
}

// Gather the original STT_SECTION flags only when the validated pool will be used. An unsupported expression
// leaves every Link column intact and the caller can write the unmerged executable.
static ForeignStringsError foreign_strings_merge(ForeignLink* converted, const Foreign* foreign, Arena* arena, ForeignStringsMerge* output)
{
    const uint64_t saved = arena->length;
    ForeignStringsMerge merged = { 0 };
    uint32_t count = 0;
    ForeignStringsError error = foreign_strings_select(converted, foreign, arena, &merged.atom_inputs, &count);
    if (error == FOREIGN_STRINGS_ERROR_NONE && count != 0)
    {
        // Before the pool is built: whether it would have saved a byte is then unknown.
        error = foreign_strings_refused(&converted->link, merged.atom_inputs) ? FOREIGN_STRINGS_ERROR_PC_RELATIVE :
                                                                                foreign_strings_plan(converted, foreign, count, arena, &merged);
    }
    if (error == FOREIGN_STRINGS_ERROR_NONE && merged.strings.bytes != 0)
    {
        Scratch scratch = scratch_begin(arena);
        uint8_t* sections = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, converted->link.symbols.count);
        if (sections == 0)
        {
            error = FOREIGN_STRINGS_ERROR_MEMORY;
        }
        else
        {
            memset(sections, 0, converted->link.symbols.count);
            for (uint32_t id = 1; id < foreign->object_count; id += 1)
            {
                const ForeignObject* original = &foreign->objects[id];
                const ImportObject* imported = &converted->objects[id];
                for (uint32_t index = 1; original->library == 0 && index < imported->symbol_count; index += 1)
                {
                    const SymbolId symbol = imported->symbols[index];
                    if (symbol != 0)
                    {
                        const Elf64_Sym value = import_symbol(&original->symbols, index);
                        sections[symbol] |= ELF64_ST_TYPE(value.st_info) == STT_SECTION ? 1 : 0;
                    }
                }
            }
            error = foreign_strings_apply(&converted->link, &merged.strings, merged.atom_inputs, sections);
            merged.applied = error == FOREIGN_STRINGS_ERROR_NONE;
        }
        scratch_end(scratch);
    }
    if (error != FOREIGN_STRINGS_ERROR_NONE || !merged.applied)
    {
        arena_pop_to(arena, saved);
        merged.strings = (ForeignStrings){ 0 };
        merged.atom_inputs = 0;
    }
    if (error == FOREIGN_STRINGS_ERROR_NONE)
    {
        *output = merged;
    }
    return error;
}
