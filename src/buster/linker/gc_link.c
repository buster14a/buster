// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Foreign GC's producer/consumer adapter. Include after linker/convert.c, linker/unwind.c and linker/gc.c.
// foreign_gc_link builds a new compact ForeignLink without modifying input, Foreign, or their section bytes. Names
// and all retained non-zero-fill bytes are copied, so patching the result cannot damage either input. Library/version
// strings and metadata remain borrowed from input and Foreign, which must outlive the result. The two output arenas
// must also outlive it; failure restores their lengths and leaves output unchanged. Input/output must be distinct and all argument
// pointers non-null. The input is an unlaid-out conversion belonging to this Foreign. Use foreign_link_build_for_gc
// when dead strong references need deferred diagnostics; validated ordinary conversion is also accepted.
//
// Unwind graph: each current EH record becomes a temporary atom owning that record's fixups. Original code -> FDE
// and FDE -> CIE edges are added to the marker's CSR dependencies. CIE personality and FDE LSDA references therefore
// participate in the same closure as ordinary code. The original EH atom is a non-root placeholder: an explicit
// reference to it keeps its entire record graph conservatively. Automatic roots also include dynamic exports/init/
// fini, command-line -u, and SHF_GNU_RETAIN. Init/fini fragments and arrays remain the marker's implicit roots.
// An SHF_LINK_ORDER section and its sh_link section are edges of each other (foreign_link_orders, #4305): the metadata
// is no root and lives exactly when its code does, as lld keeps it. An R_X86_64_NONE is an edge too (foreign_gc_link_holds).
//
// After closure, optional ICF moves equivalent symbols before the same compaction. With ICF alone, all input atoms
// start live. foreign_unwind_prune replays the original ELF records with dead code sections removed. It rewrites
// CIE distances and relocation offsets, using the same validated encodings as the COMDAT producer. Current-offset
// maps compose that result with prior COMDAT compaction. References into removed records fail; nonzero fixup addends
// into a changed EH section remain unsupported because their architectural bias has not been recovered. Record-only
// terminators survive without rooting code. Unreferenced unsupported EH formats fail rather than lose unwind data.
//
// Layout: roots, original/current unwind plans, virtual graph, final record plans, compact Link and external maps.

typedef struct ForeignGcFrame ForeignGcFrame;
struct ForeignGcFrame
{
    uint32_t object;
    uint32_t section;
    AtomId atom;
    AtomId first_node;
    ForeignUnwindInput source;
    // Original-object coordinates, from COMDAT pruning when already present, otherwise parsed here.
    const ForeignUnwind* original;
    ForeignUnwind parsed;
    // Current input Link coordinates; index maps these records back to original->records.
    ForeignUnwind current;
    uint32_t* index;
    // The final plan is allocated in the output arena and keeps original-object coordinates.
    ForeignLinkUnwind* final;
};

// The atoms that an R_X86_64_NONE of `holder` keeps.
typedef struct ForeignGcHolds ForeignGcHolds;
struct ForeignGcHolds
{
    AtomId* holder;
    AtomId* held;
    uint32_t count;
};

typedef struct ForeignGcLinkState ForeignGcLinkState;
struct ForeignGcLinkState
{
    ForeignGcFrame** frames;
    bool needs_unwind_graph;
    ForeignGcRoots roots;
    ForeignGcEdges edges;
    // The SHF_LINK_ORDER pairs (foreign_link_orders): each dependent and its linked atom are one another's edges.
    ForeignLinkOrders orders;
    ForeignGcHolds holds;
    Link graph;
    ForeignGc marked;
    AtomId* atoms;
    SymbolId* symbols;
    uint64_t* values;
    uint64_t* sizes;
    LinkCapacity capacity;
};

static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_gc_link(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
                                                                const ForeignGcRoots* roots, Arena* arena, Arena* name_arena);

static ForeignLinkResult foreign_gc_link_failure(ForeignLinkError error, uint32_t object, uint32_t section)
{
    return (ForeignLinkResult){
        .error = error,
        .object = object,
        .import = {
            .section = section,
        },
    };
}

// Whether a symbol is a library's: an export that is one is a function's canonical PLT entry (link_mark_canonical).
static bool foreign_gc_link_is_import(const Link* link, SymbolId symbol)
{
    const uint8_t source = link->symbols.source[symbol];
    return source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
}

static ForeignLinkResult foreign_gc_link_roots(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, const ForeignGcRoots* roots, Arena* arena)
{
    const uint32_t forced = foreign->object_count != 0 ? foreign->objects[0].global_count : 0;
    const uint64_t exports = (uint64_t)roots->export_count + input->dynamic.export_count + forced + 2;
    const uint64_t retained = (uint64_t)roots->retained_count + input->link.atoms.count;
    ForeignLinkResult result = { 0 };
    if (exports >= UINT32_MAX || retained >= UINT32_MAX || (roots->export_count != 0 && roots->exports == 0) ||
        (roots->retained_count != 0 && roots->retained == 0) || (input->dynamic.export_count != 0 && input->dynamic.exports == 0))
    {
        result.error = FOREIGN_LINK_ERROR_INPUT;
    }
    SymbolId* symbols = result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, exports) : 0;
    AtomId* atoms = result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, retained) : 0;
    if (result.error == FOREIGN_LINK_ERROR_NONE && (symbols == 0 || atoms == 0))
    {
        result.error = FOREIGN_LINK_ERROR_MEMORY;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        state->roots = *roots;
        state->roots.exports = symbols;
        state->roots.retained = atoms;
        for (uint32_t i = 0; i < roots->export_count; i += 1)
        {
            symbols[i] = roots->exports[i];
        }
        for (uint32_t i = 0; i < roots->retained_count; i += 1)
        {
            atoms[i] = roots->retained[i];
            if (atoms[i] == 0 || atoms[i] >= input->link.atoms.count)
            {
                // Virtual EH nodes belong only to this adapter; caller IDs always refer to the input Link.
                result.error = FOREIGN_LINK_ERROR_INPUT;
            }
        }
        for (uint32_t i = 0; i < input->dynamic.export_count; i += 1)
        {
            // A canonical PLT entry's export is no root: it goes with the references that need it.
            const SymbolId symbol = input->dynamic.exports[i];
            if (!foreign_gc_link_is_import(&input->link, symbol))
            {
                symbols[state->roots.export_count] = symbol;
                state->roots.export_count += 1;
            }
        }
        if (input->dynamic.init != 0)
        {
            symbols[state->roots.export_count] = input->dynamic.init;
            state->roots.export_count += 1;
        }
        if (input->dynamic.fini != 0)
        {
            symbols[state->roots.export_count] = input->dynamic.fini;
            state->roots.export_count += 1;
        }
        for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < forced; i += 1)
        {
            const uint32_t name = foreign_command_name(foreign, i);
            const SymbolId symbol = name < foreign->names.count ? input->names[name] : 0;
            const bool defined = symbol != 0 && (input->link.symbols.atom[symbol] != 0 || input->link.symbols.source[symbol] != BUSTER_LINK_SOURCE_NONE);
            // An undefined name but the entry's is no root: it may stay undefined (foreign_link_undefined), unless a live
            // relocation refers to it.
            if (defined || (symbol != 0 && i + 1 == foreign->undefined_entry))
            {
                symbols[state->roots.export_count] = symbol;
                state->roots.export_count += 1;
            }
        }
        for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
        {
            const ForeignObject* object = &foreign->objects[id];
            const ImportObject* imported = &input->objects[id];
            for (uint32_t section = 1; object->library == 0 && section < imported->section_count; section += 1)
            {
                const AtomId atom = imported->section_atoms[section];
                const Elf64_Shdr header = import_section_header(&object->elf, section);
                // Nothing refers to a note, which a program finds through PT_NOTE. One of a group stays or goes with its
                // group, as with GNU ld and lld.
                const bool note = header.sh_type == SHT_NOTE && (header.sh_flags & SHF_GROUP) == 0;
                if (atom != 0 && ((header.sh_flags & SHF_GNU_RETAIN) != 0 || note))
                {
                    atoms[state->roots.retained_count] = atom;
                    state->roots.retained_count += 1;
                }
            }
        }
    }
    return result;
}

static ForeignLinkResult foreign_gc_link_frame(ForeignGcFrame* frame, const Foreign* foreign, const ForeignLink* input, Arena* arena)
{
    const ForeignObject* object = &foreign->objects[frame->object];
    const ImportObject* imported = &input->objects[frame->object];
    const Elf64_Shdr section = import_section_header(&object->elf, frame->section);
    frame->source = (ForeignUnwindInput){
        .bytes = import_section_bytes(&object->elf, &section),
        .symbols = &object->symbols,
        .sections = imported->section_atoms,
        .section_count = imported->section_count,
    };
    ForeignLinkResult result = { 0 };
    for (uint32_t i = 0; i < object->relocation_count; i += 1)
    {
        const Elf64_Shdr header = import_section_header(&object->elf, object->relocations[i]);
        if (header.sh_info == frame->section)
        {
            const String8 bytes = import_section_bytes(&object->elf, &header);
            frame->source.relocations = (const Elf64_Rela*)bytes.pointer;
            frame->source.relocation_count = (uint32_t)(bytes.length / sizeof(Elf64_Rela));
        }
    }
    const ForeignLinkUnwind* previous = foreign_link_unwind(input, frame->object, frame->section);
    if (previous != 0)
    {
        frame->original = &previous->plan;
    }
    else
    {
        const ForeignUnwindResult parsed = foreign_unwind_prune(&frame->source, arena, &frame->parsed);
        if (parsed.error != FOREIGN_UNWIND_ERROR_NONE)
        {
            result = foreign_gc_link_failure(parsed.error == FOREIGN_UNWIND_ERROR_MEMORY ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_UNSUPPORTED,
                                             frame->object, frame->section);
            result.import.offset = parsed.offset;
        }
        frame->original = &frame->parsed;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        frame->current.records = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignUnwindRecord, frame->original->record_count);
        frame->index = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, frame->original->record_count);
        result.error = frame->current.records != 0 && frame->index != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        frame->current.old_length = input->link.atoms.size[frame->atom];
        frame->current.bytes = (String8){
            .pointer = (char*)input->link.atoms.bytes[frame->atom],
            .length = frame->current.old_length,
        };
    }
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < frame->original->record_count; i += 1)
    {
        const ForeignUnwindRecord* source = &frame->original->records[i];
        if (previous == 0 || source->new_offset != UINT64_MAX)
        {
            const uint32_t at = frame->current.record_count;
            ForeignUnwindRecord record = *source;
            record.old_offset = previous != 0 ? source->new_offset : source->old_offset;
            record.new_offset = UINT64_MAX;
            if (previous != 0 && record.kind == FOREIGN_UNWIND_FDE && !foreign_unwind_offset(frame->original, source->cie_offset, &record.cie_offset))
            {
                result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_INPUT, frame->object, frame->section);
            }
            frame->current.records[at] = record;
            frame->index[at] = i;
            frame->current.record_count += 1;
        }
    }
    return result;
}

static ForeignLinkResult foreign_gc_link_frames(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena)
{
    const Link* link = &input->link;
    state->frames = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignGcFrame*, link->atoms.count);
    ForeignLinkResult result = { .error = state->frames != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    if (state->frames != 0)
    {
        memset(state->frames, 0, (uint64_t)link->atoms.count * sizeof(ForeignGcFrame*));
    }
    uint64_t nodes = link->atoms.count;
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        const ImportObject* imported = &input->objects[id];
        for (uint32_t section = 1; result.error == FOREIGN_LINK_ERROR_NONE && object->library == 0 && section < imported->section_count; section += 1)
        {
            const AtomId atom = imported->section_atoms[section];
            if (atom != 0 && link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME)
            {
                ForeignGcFrame* frame = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignGcFrame, 1);
                if (frame == 0)
                {
                    result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
                else
                {
                    *frame = (ForeignGcFrame){
                        .object = id,
                        .section = section,
                        .atom = atom,
                        .first_node = (AtomId)nodes,
                    };
                    result = foreign_gc_link_frame(frame, foreign, input, arena);
                    state->frames[atom] = frame;
                    nodes += frame->current.record_count;
                    // An empty EH atom with no fixups is already a non-root leaf. Other frames need
                    // the placeholder rewrite and its fixup checks, even if no records survived COMDAT.
                    state->needs_unwind_graph |= frame->current.record_count != 0 || link->atoms.size[atom] != 0 || link->atoms.fixup_count[atom] != 0;
                    if (nodes >= UINT32_MAX)
                    {
                        result.error = FOREIGN_LINK_ERROR_CAPACITY;
                    }
                }
            }
        }
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < link->atoms.count; atom += 1)
    {
        if (link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME && state->frames[atom] == 0)
        {
            result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
        }
    }
    state->graph = *link;
    state->graph.atoms.count = (uint32_t)nodes;
    state->graph.atoms.capacity = (uint32_t)nodes;
    return result;
}

// Whether some object has a group without GRP_COMDAT whose sections became two or more atoms: its members are
// kept or discarded together under section GC (buster#5048), which needs the edge graph below.
static bool foreign_gc_link_has_group_edges(const Foreign* foreign, const ForeignLink* input)
{
    bool result = false;
    for (uint32_t id = 1; id < foreign->object_count && !result; id += 1)
    {
        const ImportObject* imported = &input->objects[id];
        const ForeignObject* object = &foreign->objects[id];
        for (uint32_t g = 0; object->group_list != 0 && imported->section_atoms != 0 && g < object->group_count && !result; g += 1)
        {
            const ImportGroup* group = &object->group_list[g];
            uint32_t atoms = 0;
            for (uint32_t k = 0; !group->comdat && k < group->count; k += 1)
            {
                atoms += imported->section_atoms[object->group_sections[group->first + k]] != 0 ? 1 : 0;
            }
            result = atoms >= 2;
        }
    }
    return result;
}

// Which of the eight Elf64_Rela at `entries`, or the `count` of them that there are, are an R_X86_64_NONE with a symbol.
static __mmask8 foreign_gc_link_none_lanes(const uint8_t* entries, uint64_t count)
{
    const uint32_t words = count < 8 ? (uint32_t)count * 3 : 24;
    const uint32_t valid = _bzhi_u32(0xffffff, words);
    // The r_info of three, three and two entries: words 1, 4 and 7, then 2 and 5, then 0, 3 and 6 of the three vectors.
    const __m512i type = _mm512_set1_epi64(0xffffffff);
    const __m512i symbol = _mm512_set1_epi64((long long)0xffffffff00000000);
    const __m512i first = _mm512_maskz_loadu_epi64((__mmask8)valid, entries);
    const __m512i second = _mm512_maskz_loadu_epi64((__mmask8)(valid >> 8), entries + 64);
    const __m512i third = _mm512_maskz_loadu_epi64((__mmask8)(valid >> 16), entries + 128);
    const uint32_t none = (uint32_t)_mm512_mask_testn_epi64_mask(_mm512_test_epi64_mask(first, symbol), first, type) |
                          (uint32_t)_mm512_mask_testn_epi64_mask(_mm512_test_epi64_mask(second, symbol), second, type) << 8 |
                          (uint32_t)_mm512_mask_testn_epi64_mask(_mm512_test_epi64_mask(third, symbol), third, type) << 16;
    return (__mmask8)_pext_u32(none, 0x492492);
}

// The atom that an object's symbol is defined in, or 0.
static AtomId foreign_gc_link_symbol_atom(const Foreign* foreign, const ForeignLink* input, uint32_t id, uint32_t index)
{
    const ForeignObject* object = &foreign->objects[id];
    const ImportObject* imported = &input->objects[id];
    AtomId result = 0;
    if (index >= object->first_global && index < imported->symbol_count)
    {
        result = input->link.symbols.atom[imported->symbols[index]];
    }
    else if (index < object->first_global && index < object->symbols.count)
    {
        const Elf64_Sym symbol = import_symbol(&object->symbols, index);
        uint32_t section = 0;
        const bool indexed = import_symbol_section(&object->symbols, index, &symbol, &section);
        const bool reserved = section >= SHN_LORESERVE && symbol.st_shndx != SHN_XINDEX;
        result = indexed && !reserved && section < imported->section_count ? imported->section_atoms[section] : 0;
    }
    return result;
}

// What the R_X86_64_NONE relocations refer to. An assembler's .reloc writes one to say that a section needs another, without a
// field for it, and GNU ld, lld, mold and wild keep the other with the one. The import makes no fixup of them, so only a
// section with fewer fixups than relocations is read, or one that shares its atom with others.
static ForeignLinkResult foreign_gc_link_holds(ForeignGcHolds* holds, const Foreign* foreign, const ForeignLink* input, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    const LinkAtoms* atoms = &input->link.atoms;
    // The first pass counts them.
    for (uint32_t pass = 0; input->has_none && result.error == FOREIGN_LINK_ERROR_NONE && pass < 2; pass += 1)
    {
        uint64_t count = 0;
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            const ForeignObject* object = &foreign->objects[id];
            const ImportObject* imported = &input->objects[id];
            const uint32_t relocations = object->library == 0 && imported->section_atoms != 0 ? object->relocation_count : 0;
            for (uint32_t r = 0; r < relocations; r += 1)
            {
                const uint32_t target = object->reloc_targets[r];
                const AtomId holder = target < imported->section_count ? imported->section_atoms[target] : 0;
                const Elf64_Shdr header = import_section_header(&object->elf, object->relocations[r]);
                const uint64_t entries = header.sh_size / sizeof(Elf64_Rela);
                const bool shared = holder != 0 && atoms->size[holder] != import_section_header(&object->elf, target).sh_size;
                const bool read = holder != 0 && atoms->class[holder] != BUSTER_LINK_CLASS_EH_FRAME && (shared || atoms->fixup_count[holder] < entries);
                const uint8_t* bytes = (const uint8_t*)import_section_bytes(&object->elf, &header).pointer;
                for (uint64_t first = 0; read && first < entries; first += 8)
                {
                    uint32_t lanes = foreign_gc_link_none_lanes(bytes + first * sizeof(Elf64_Rela), entries - first);
                    for (; lanes != 0; lanes &= lanes - 1)
                    {
                        Elf64_Rela relocation;
                        memcpy(&relocation, bytes + (first + (uint64_t)__builtin_ctz(lanes)) * sizeof(relocation), sizeof(relocation));
                        const AtomId held = foreign_gc_link_symbol_atom(foreign, input, id, (uint32_t)ELF64_R_SYM(relocation.r_info));
                        if (pass == 1 && held != 0)
                        {
                            holds->holder[count] = holder;
                            holds->held[count] = held;
                        }
                        count += held != 0 ? 1 : 0;
                    }
                }
            }
        }
        if (pass == 1)
        {
            holds->count = (uint32_t)count;
        }
        else if (count >= UINT32_MAX)
        {
            result.error = FOREIGN_LINK_ERROR_CAPACITY;
        }
        else
        {
            holds->holder = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count + 1);
            holds->held = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count + 1);
            result.error = holds->holder != 0 && holds->held != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        }
    }
    return result;
}

// Only the atom columns and fixup offsets change in this temporary graph. The other immutable Link columns are
// borrowed. Marking follows its edges and ICF compares its records using the record-local fixup offsets.
static ForeignLinkResult foreign_gc_link_graph(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena)
{
    const Link* link = &input->link;
    Link* graph = &state->graph;
    LinkAtoms* atoms = &graph->atoms;
    atoms->class = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, atoms->count);
    atoms->size = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, atoms->count);
    atoms->bytes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t*, atoms->count);
    atoms->fixup_begin = BUSTER_ARENA_PUSH_ARRAY(arena, FixupId, atoms->count);
    atoms->fixup_count = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
    graph->fixups.offset = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->fixups.count);
    uint32_t* offsets = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)atoms->count + 1);
    const bool allocated = atoms->class != 0 && atoms->size != 0 && atoms->bytes != 0 && atoms->fixup_begin != 0 &&
                           atoms->fixup_count != 0 && graph->fixups.offset != 0 && offsets != 0;
    ForeignLinkResult result = { .error = allocated ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    if (allocated)
    {
        memcpy(atoms->class, link->atoms.class, link->atoms.count);
        memcpy(atoms->size, link->atoms.size, (uint64_t)link->atoms.count * sizeof(uint64_t));
        memcpy(atoms->bytes, link->atoms.bytes, (uint64_t)link->atoms.count * sizeof(uint8_t*));
        memcpy(atoms->fixup_begin, link->atoms.fixup_begin, (uint64_t)link->atoms.count * sizeof(FixupId));
        memcpy(atoms->fixup_count, link->atoms.fixup_count, (uint64_t)link->atoms.count * sizeof(uint32_t));
        memcpy(graph->fixups.offset, link->fixups.offset, (uint64_t)link->fixups.count * sizeof(uint32_t));
        memset(offsets, 0, ((uint64_t)atoms->count + 1) * sizeof(uint32_t));
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < link->atoms.count; atom += 1)
    {
        const ForeignGcFrame* frame = state->frames[atom];
        if (frame != 0)
        {
            atoms->class[atom] = BUSTER_LINK_CLASS_RODATA;
            atoms->size[atom] = 0;
            atoms->bytes[atom] = 0;
            atoms->fixup_begin[atom] = 0;
            atoms->fixup_count[atom] = 0;
            const FixupId first = link->atoms.fixup_begin[atom];
            const FixupId end = first + link->atoms.fixup_count[atom];
            FixupId fixup = first;
            for (uint32_t r = 0; r < frame->current.record_count; r += 1)
            {
                const ForeignUnwindRecord* record = &frame->current.records[r];
                const AtomId node = frame->first_node + r;
                atoms->class[node] = BUSTER_LINK_CLASS_RODATA;
                atoms->size[node] = record->length;
                atoms->bytes[node] = link->atoms.bytes[atom] + record->old_offset;
                atoms->fixup_begin[node] = 0;
                atoms->fixup_count[node] = 0;
                while (fixup < end && link->fixups.offset[fixup] < record->old_offset + record->length)
                {
                    if (link->fixups.offset[fixup] < record->old_offset)
                    {
                        result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_INPUT, frame->object, frame->section);
                    }
                    if (atoms->fixup_count[node] == 0)
                    {
                        atoms->fixup_begin[node] = fixup;
                    }
                    graph->fixups.offset[fixup] = (uint32_t)(link->fixups.offset[fixup] - record->old_offset);
                    atoms->fixup_count[node] += 1;
                    fixup += 1;
                }
                offsets[(uint64_t)atom + 1] += 1;
                if (record->kind == FOREIGN_UNWIND_FDE)
                {
                    if (record->atom == 0 || record->atom >= link->atoms.count)
                    {
                        result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_INPUT, frame->object, frame->section);
                    }
                    else
                    {
                        offsets[(uint64_t)record->atom + 1] += 1;
                        offsets[(uint64_t)node + 1] += 1;
                    }
                }
            }
            if (fixup != end)
            {
                result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_INPUT, frame->object, frame->section);
            }
        }
    }
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < state->orders.count; i += 1)
    {
        const AtomId dependent = state->orders.dependent[i];
        const AtomId linked = state->orders.linked[i];
        if (dependent >= link->atoms.count || linked >= link->atoms.count)
        {
            result.error = FOREIGN_LINK_ERROR_INPUT;
        }
        else
        {
            offsets[(uint64_t)dependent + 1] += 1;
            offsets[(uint64_t)linked + 1] += 1;
        }
    }
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < state->holds.count; i += 1)
    {
        offsets[(uint64_t)state->holds.holder[i] + 1] += 1;
    }
    // A group without GRP_COMDAT's members live and die together (buster#5048): edges both ways between
    // successive member atoms, as the link-order edges above.
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ImportObject* imported = &input->objects[id];
        const ForeignObject* object = &foreign->objects[id];
        for (uint32_t g = 0; object->group_list != 0 && imported->section_atoms != 0 && g < object->group_count; g += 1)
        {
            const ImportGroup* group = &object->group_list[g];
            AtomId previous = 0;
            for (uint32_t k = 0; k < group->count; k += 1)
            {
                const AtomId atom = group->comdat ? 0 : imported->section_atoms[object->group_sections[group->first + k]];
                if (atom >= link->atoms.count)
                {
                    result.error = FOREIGN_LINK_ERROR_INPUT;
                }
                else if (atom != 0 && atom != previous)
                {
                    if (previous != 0)
                    {
                        offsets[(uint64_t)previous + 1] += 1;
                        offsets[(uint64_t)atom + 1] += 1;
                    }
                    previous = atom;
                }
            }
        }
    }
    uint64_t edges = 0;
    for (uint32_t atom = 0; result.error == FOREIGN_LINK_ERROR_NONE && atom < atoms->count; atom += 1)
    {
        edges += offsets[(uint64_t)atom + 1];
        if (edges >= UINT32_MAX)
        {
            result.error = FOREIGN_LINK_ERROR_CAPACITY;
        }
        else
        {
            offsets[(uint64_t)atom + 1] = (uint32_t)edges;
        }
    }
    AtomId* targets = result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, edges) : 0;
    uint32_t* cursors = result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count) : 0;
    if (result.error == FOREIGN_LINK_ERROR_NONE && (targets == 0 || cursors == 0))
    {
        result.error = FOREIGN_LINK_ERROR_MEMORY;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        memcpy(cursors, offsets, (uint64_t)atoms->count * sizeof(uint32_t));
        state->edges = (ForeignGcEdges){
            .offsets = offsets,
            .targets = targets,
            .count = (uint32_t)edges,
        };
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < link->atoms.count; atom += 1)
    {
        const ForeignGcFrame* frame = state->frames[atom];
        for (uint32_t r = 0; frame != 0 && r < frame->current.record_count; r += 1)
        {
            const ForeignUnwindRecord* record = &frame->current.records[r];
            const AtomId node = frame->first_node + r;
            targets[cursors[atom]] = node;
            cursors[atom] += 1;
            if (record->kind == FOREIGN_UNWIND_FDE)
            {
                const uint32_t cie = foreign_unwind_record_at(&frame->current, record->cie_offset);
                if (cie >= frame->current.record_count || frame->current.records[cie].kind != FOREIGN_UNWIND_CIE ||
                    frame->current.records[cie].old_offset != record->cie_offset)
                {
                    result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_INPUT, frame->object, frame->section);
                }
                else
                {
                    targets[cursors[record->atom]] = node;
                    cursors[record->atom] += 1;
                    targets[cursors[node]] = frame->first_node + cie;
                    cursors[node] += 1;
                }
            }
        }
    }
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < state->orders.count; i += 1)
    {
        const AtomId dependent = state->orders.dependent[i];
        const AtomId linked = state->orders.linked[i];
        targets[cursors[linked]] = dependent;
        cursors[linked] += 1;
        targets[cursors[dependent]] = linked;
        cursors[dependent] += 1;
    }
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < state->holds.count; i += 1)
    {
        const AtomId holder = state->holds.holder[i];
        targets[cursors[holder]] = state->holds.held[i];
        cursors[holder] += 1;
    }
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ImportObject* imported = &input->objects[id];
        const ForeignObject* object = &foreign->objects[id];
        for (uint32_t g = 0; object->group_list != 0 && imported->section_atoms != 0 && g < object->group_count; g += 1)
        {
            const ImportGroup* group = &object->group_list[g];
            AtomId previous = 0;
            for (uint32_t k = 0; k < group->count; k += 1)
            {
                const AtomId atom = group->comdat ? 0 : imported->section_atoms[object->group_sections[group->first + k]];
                if (atom != 0 && atom != previous)
                {
                    if (previous != 0)
                    {
                        targets[cursors[previous]] = atom;
                        cursors[previous] += 1;
                        targets[cursors[atom]] = previous;
                        cursors[atom] += 1;
                    }
                    previous = atom;
                }
            }
        }
    }
    return result;
}

// Every code atom with an FDE marks that record, and a reference to the EH atom marks every record.
// A freshly validated frame with FDEs and no marked nodes will prune to zero bytes, including its terminator.
static bool foreign_gc_link_dead_frame(const ForeignGcFrame* frame, const ForeignGc* marked)
{
    bool dead = frame->parsed.fde_count != 0 && marked->atoms[frame->atom] == 0;
    for (uint64_t first = 0; dead && first < frame->current.record_count; first += 16)
    {
        const uint32_t left = frame->current.record_count - (uint32_t)first;
        const __mmask16 lanes = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1u);
        const __m512i nodes = _mm512_maskz_loadu_epi32(lanes, marked->atoms + frame->first_node + first);
        dead = _mm512_test_epi32_mask(nodes, nodes) == 0;
    }
    return dead;
}

static ForeignLinkResult foreign_gc_link_plans(ForeignGcLinkState* state, const ForeignLink* input, Arena* arena, Arena* scratch)
{
    ForeignLinkResult result = { 0 };
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < input->link.atoms.count; atom += 1)
    {
        ForeignGcFrame* frame = state->frames[atom];
        if (frame != 0 && foreign_gc_link_dead_frame(frame, &state->marked))
        {
            // The normal atom map drops it. No output plan or offset map for this frame is published.
            state->frames[atom] = 0;
        }
        else if (frame != 0)
        {
            const ImportObject* object = &input->objects[frame->object];
            AtomId* sections = BUSTER_ARENA_PUSH_ARRAY(scratch, AtomId, object->section_count);
            frame->final = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkUnwind, 1);
            if (sections == 0 || frame->final == 0)
            {
                result.error = FOREIGN_LINK_ERROR_MEMORY;
            }
            else
            {
                for (uint32_t section = 0; section < object->section_count; section += 1)
                {
                    const AtomId target = object->section_atoms[section];
                    sections[section] = target != 0 && state->marked.atoms[target] != 0 ? target : 0;
                }
                *frame->final = (ForeignLinkUnwind){ .section = frame->section };
                ForeignUnwindInput source = frame->source;
                source.sections = sections;
                const ForeignUnwindResult pruned = foreign_unwind_prune(&source, arena, &frame->final->plan);
                if (pruned.error != FOREIGN_UNWIND_ERROR_NONE)
                {
                    result = foreign_gc_link_failure(pruned.error == FOREIGN_UNWIND_ERROR_MEMORY ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_UNSUPPORTED,
                                                     frame->object, frame->section);
                    result.import.offset = pruned.offset;
                }
            }
            for (uint32_t r = 0; result.error == FOREIGN_LINK_ERROR_NONE && r < frame->current.record_count; r += 1)
            {
                ForeignUnwindRecord* record = &frame->current.records[r];
                const ForeignUnwindRecord* final = &frame->final->plan.records[frame->index[r]];
                record->new_offset = final->new_offset;
                const bool marked = state->marked.atoms[frame->first_node + r] != 0;
                if (marked && record->kind != FOREIGN_UNWIND_TERMINATOR && final->new_offset == UINT64_MAX)
                {
                    result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_UNSUPPORTED, frame->object, frame->section);
                    result.import.offset = record->old_offset;
                }
            }
            if (result.error == FOREIGN_LINK_ERROR_NONE)
            {
                frame->current.bytes = frame->final->plan.bytes;
            }
        }
    }
    return result;
}

static ForeignLinkResult foreign_gc_link_maps(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena)
{
    const Link* link = &input->link;
    state->atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, link->atoms.count);
    state->symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, link->symbols.count);
    state->values = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->symbols.count);
    state->sizes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->symbols.count);
    uint8_t* section_symbols = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, link->symbols.count);
    ForeignLinkResult result = { .error = state->atoms != 0 && state->symbols != 0 && state->values != 0 && state->sizes != 0 && section_symbols != 0 ?
                                        FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        memset(state->atoms, 0, (uint64_t)link->atoms.count * sizeof(AtomId));
        memset(state->symbols, 0, (uint64_t)link->symbols.count * sizeof(SymbolId));
        memcpy(state->values, link->symbols.value, (uint64_t)link->symbols.count * sizeof(uint64_t));
        memcpy(state->sizes, link->symbols.size, (uint64_t)link->symbols.count * sizeof(uint64_t));
        memset(section_symbols, 0, link->symbols.count);
        state->capacity.names = link->names.count - 1;
    }
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        const ImportObject* imported = &input->objects[id];
        for (uint32_t i = 1; object->library == 0 && i < object->first_global; i += 1)
        {
            const SymbolId symbol = imported->symbols[i];
            const Elf64_Sym original = import_symbol(&object->symbols, i);
            if (symbol != 0 && ELF64_ST_TYPE(original.st_info) == STT_SECTION)
            {
                section_symbols[symbol] = 1;
            }
        }
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < link->atoms.count; atom += 1)
    {
        const ForeignGcFrame* frame = state->frames[atom];
        const bool kept = frame != 0 ? frame->final->plan.bytes.length != 0 || state->marked.atoms[atom] != 0 : state->marked.atoms[atom] != 0;
        if (kept)
        {
            state->capacity.atoms += 1;
            state->atoms[atom] = state->capacity.atoms;
            const FixupId begin = link->atoms.fixup_begin[atom];
            for (uint32_t i = 0; i < link->atoms.fixup_count[atom]; i += 1)
            {
                const FixupId fixup = begin + i;
                if (state->marked.fixups[fixup] != 0)
                {
                    state->capacity.fixups += 1;
                    state->capacity.wide_addends += (link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0 ? 1 : 0;
                }
            }
        }
    }
    uint64_t surviving_shared = 0;
    for (SymbolId symbol = 1; result.error == FOREIGN_LINK_ERROR_NONE && symbol < link->symbols.count; symbol += 1)
    {
        const AtomId atom = link->symbols.atom[symbol];
        const ForeignGcFrame* frame = atom != 0 ? state->frames[atom] : 0;
        bool kept = atom != 0 ? state->atoms[atom] != 0 : state->marked.symbols[symbol] != 0;
        if (kept && frame != 0)
        {
            uint64_t value = 0;
            uint64_t end = 0;
            uint64_t old_end = 0;
            const bool section = section_symbols[symbol] != 0;
            const bool fits = !__builtin_add_overflow(link->symbols.value[symbol], link->symbols.size[symbol], &old_end);
            kept = section || (fits && foreign_unwind_offset(&frame->current, link->symbols.value[symbol], &value) &&
                               foreign_unwind_offset(&frame->current, old_end - (link->symbols.size[symbol] != 0 ? 1 : 0), &end) && end >= value);
            if (!kept && state->marked.symbols[symbol] != 0)
            {
                result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_UNSUPPORTED, frame->object, frame->section);
                result.import.offset = link->symbols.value[symbol];
            }
            state->values[symbol] = value;
            state->sizes[symbol] = section ? 0 : kept ? end - value + (link->symbols.size[symbol] != 0 ? 1 : 0) : 0;
        }
        if (kept)
        {
            const uint8_t binding = link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING;
            const bool shared_undefined = input->dynamic.shared && !input->no_undefined &&
                                          (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_DEFAULT;
            // A static link's __tls_get_addr stays undefined for the writer's TLS relaxation (ExecutableRuntime.tls_get_addr).
            const bool relaxed = symbol == input->runtime.tls_get_addr;
            if (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE && binding != BUSTER_LINK_SYMBOL_WEAK && !shared_undefined && !relaxed)
            {
                result.error = FOREIGN_LINK_ERROR_UNDEFINED;
                for (uint32_t name = 0; name < foreign->names.count; name += 1)
                {
                    if (input->names[name] == symbol)
                    {
                        result.name = name + 1;
                    }
                }
            }
            if (input->defer_copies && input->has_shared_names && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_FOREIGN_SHARED)
            {
                surviving_shared += 1;
            }
            state->capacity.symbols += 1;
            state->symbols[symbol] = state->capacity.symbols;
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && surviving_shared != 0)
    {
        const uint64_t copy_aliases = surviving_shared * BUSTER_FOREIGN_LINK_COPY_ALIASES;
        if (surviving_shared >= UINT32_MAX - state->capacity.atoms || copy_aliases >= UINT32_MAX - state->capacity.names ||
            copy_aliases >= UINT32_MAX - state->capacity.symbols)
        {
            result.error = FOREIGN_LINK_ERROR_CAPACITY;
        }
        else
        {
            state->capacity.atoms += (uint32_t)surviving_shared;
            state->capacity.names += (uint32_t)copy_aliases;
            state->capacity.symbols += (uint32_t)copy_aliases;
        }
    }
    for (uint32_t i = 1; result.error == FOREIGN_LINK_ERROR_NONE && i < link->priorities.count; i += 1)
    {
        state->capacity.priorities += state->atoms[link->priorities.atom[i]] != 0 ? 1 : 0;
    }
    return result;
}

static ForeignLinkResult foreign_gc_link_copy(ForeignLink* output, const ForeignGcLinkState* state, const ForeignLink* input, Arena* arena, Arena* name_arena)
{
    const Link* original = &input->link;
    Link* link = &output->link;
    ForeignLinkResult result = { .error = link_initialize(link, arena, name_arena, state->capacity) ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    for (NameId name = 1; result.error == FOREIGN_LINK_ERROR_NONE && name < original->names.count; name += 1)
    {
        if (link_add_name_hashed(link, original->names.bytes[name], original->names.length[name], original->names.hash[name]) != name)
        {
            result.error = FOREIGN_LINK_ERROR_LINK;
        }
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < original->atoms.count; atom += 1)
    {
        if (state->atoms[atom] != 0)
        {
            const ForeignGcFrame* frame = state->frames[atom];
            const uint64_t size = frame != 0 ? frame->final->plan.bytes.length : original->atoms.size[atom];
            uint8_t* bytes = frame != 0 ? (uint8_t*)frame->final->plan.bytes.pointer : 0;
            if (frame == 0 && !link_class_is_zero_fill(original->atoms.class[atom]))
            {
                bytes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, size);
                if (bytes == 0)
                {
                    result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
                else if (size != 0)
                {
                    memcpy(bytes, original->atoms.bytes[atom], size);
                }
            }
            if (result.error == FOREIGN_LINK_ERROR_NONE && link_add_atom(link, original->atoms.class[atom], original->atoms.alignment_log2[atom],
                                                                        size, bytes, original->atoms.unit[atom]) != state->atoms[atom])
            {
                result.error = FOREIGN_LINK_ERROR_LINK;
            }
            else if (result.error == FOREIGN_LINK_ERROR_NONE)
            {
                // Its input section's type, flags and entry size, by which a script's output section gets its own and
                // --merge-strings finds the constants to merge.
                link->atoms.type[state->atoms[atom]] = original->atoms.type[atom];
                link->atoms.flags[state->atoms[atom]] = original->atoms.flags[atom];
                link->atoms.entsize[state->atoms[atom]] = original->atoms.entsize[atom];
            }
            // Its input section's name, borrowed from the input as the conversion's is: what a __start_ or __stop_ run
            // the writer bounds (a deferred SHF_LINK_ORDER group's) and a note section are found by.
            const String8 section = original->atoms.section[atom];
            if (result.error == FOREIGN_LINK_ERROR_NONE && section.length != 0 && !link_set_atom_section(link, state->atoms[atom], section))
            {
                result.error = FOREIGN_LINK_ERROR_LINK;
            }
        }
    }
    for (SymbolId symbol = 1; result.error == FOREIGN_LINK_ERROR_NONE && symbol < original->symbols.count; symbol += 1)
    {
        if (state->symbols[symbol] != 0)
        {
            const SymbolId mapped = link_add_symbol(link, original->symbols.name[symbol], state->atoms[original->symbols.atom[symbol]], state->values[symbol],
                                                   state->sizes[symbol], original->symbols.flags[symbol], original->symbols.source[symbol]);
            if (mapped != state->symbols[symbol])
            {
                result.error = FOREIGN_LINK_ERROR_LINK;
            }
            else
            {
                link->symbols.version[mapped] = original->symbols.version[symbol];
            }
        }
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < original->atoms.count; atom += 1)
    {
        const FixupId begin = original->atoms.fixup_begin[atom];
        const ForeignGcFrame* frame = state->frames[atom];
        for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && state->atoms[atom] != 0 && i < original->atoms.fixup_count[atom]; i += 1)
        {
            const FixupId fixup = begin + i;
            if (state->marked.fixups[fixup] != 0)
            {
                uint64_t offset = original->fixups.offset[fixup];
                const SymbolId symbol = original->fixups.target[fixup];
                const AtomId target = original->symbols.atom[symbol];
                const ForeignGcFrame* target_frame = target != 0 ? state->frames[target] : 0;
                const int64_t addend = link_fixup_addend(original, fixup);
                const bool changed = target_frame != 0 && target_frame->current.bytes.length != target_frame->current.old_length;
                if (state->symbols[symbol] == 0 || (frame != 0 && !foreign_unwind_offset(&frame->current, offset, &offset)) || (changed && addend != 0))
                {
                    result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
                    result.import.offset = original->fixups.offset[fixup];
                }
                else if (link_add_fixup(link, state->atoms[atom], (uint32_t)offset, original->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND,
                                        state->symbols[symbol], addend) == 0)
                {
                    result.error = FOREIGN_LINK_ERROR_LINK;
                }
                else if (original->fixups.elf_type != 0)
                {
                    link->fixups.elf_type[link->fixups.count - 1] = original->fixups.elf_type[fixup];
                }
            }
        }
    }
    for (uint32_t i = 1; result.error == FOREIGN_LINK_ERROR_NONE && i < original->priorities.count; i += 1)
    {
        const AtomId atom = state->atoms[original->priorities.atom[i]];
        const LinkPriorityRef priority = original->priorities.priority[i];
        if (atom != 0 && !link_add_priority_digits(link, atom, priority.digits, priority.length,
                                                   (priority.flags & BUSTER_LINK_PRIORITY_COMPLEMENT) != 0))
        {
            result.error = FOREIGN_LINK_ERROR_LINK;
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && !input->defer_copies && link_check(link) != LINK_ERROR_NONE)
    {
        result.error = FOREIGN_LINK_ERROR_LINK;
    }
    return result;
}

// The exports of the link that stays, `output`'s, and their versions: every one of the input's but the canonical PLT
// entries that only dropped sections needed. Exported without its stub, such a function would be at address 0, for the
// libraries too.
static ForeignLinkError foreign_gc_link_exports(ForeignLink* output, const ForeignGcLinkState* state, const ForeignLink* input, Arena* arena)
{
    const uint32_t count = input->dynamic.export_count;
    const uint16_t* versions = input->dynamic.export_versions;
    SymbolId* exports = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, count);
    uint16_t* kept_versions = versions != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, count) : 0;
    ForeignLinkError result = exports != 0 && (versions == 0 || kept_versions != 0) ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    uint64_t* canonical = 0;
    uint32_t kept = 0;
    for (uint32_t i = 0; result == FOREIGN_LINK_ERROR_NONE && i < count; i += 1)
    {
        const SymbolId symbol = state->symbols[input->dynamic.exports[i]];
        const bool import = foreign_gc_link_is_import(&input->link, input->dynamic.exports[i]);
        if (import && canonical == 0)
        {
            canonical = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, ((uint64_t)output->link.symbols.count + 63) / 64);
            result = canonical != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
            if (canonical != 0)
            {
                link_mark_canonical(&output->link, canonical);
            }
        }
        if (!import || (canonical != 0 && (canonical[symbol / 64] >> (symbol % 64) & 1) != 0))
        {
            exports[kept] = symbol;
            if (versions != 0)
            {
                kept_versions[kept] = versions[i];
            }
            kept += 1;
        }
    }
    output->dynamic.exports = exports;
    output->dynamic.export_versions = kept_versions;
    output->dynamic.export_count = kept;
    return result;
}

static ForeignLinkResult foreign_gc_link_external(ForeignLink* output, const ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena, bool folded)
{
    output->names = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, foreign->names.count);
    output->objects = BUSTER_ARENA_PUSH_ARRAY(arena, ImportObject, foreign->object_count);
    output->unwind = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkUnwind*, foreign->object_count);
    SymbolId* copies = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, input->dynamic.copy_count);
    const bool has_list_bits = input->dynamic.dynamic_list_bits != 0 && input->dynamic.dynamic_list_words != 0;
    const uint64_t list_words = has_list_bits ? (uint64_t)output->link.symbols.count / 64 + 1 : 0;
    uint64_t* list_bits = has_list_bits ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, list_words) : 0;
    ForeignLinkResult result = { .error = output->names != 0 && output->objects != 0 && output->unwind != 0 && copies != 0 &&
                                          (!has_list_bits || list_bits != 0) ?
                                        FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        memset(output->unwind, 0, (uint64_t)foreign->object_count * sizeof(ForeignLinkUnwind*));
        for (uint32_t name = 0; name < foreign->names.count; name += 1)
        {
            output->names[name] = state->symbols[input->names[name]];
        }
        output->symbolic = input->symbolic;
        output->dynamic = input->dynamic;
        if (has_list_bits)
        {
            memset(list_bits, 0, list_words * sizeof(uint64_t));
            for (SymbolId s = 1; s < input->link.symbols.count; s += 1)
            {
                const SymbolId mapped = state->symbols[s];
                const uint64_t word = s / 64;
                if (mapped != 0 && word < input->dynamic.dynamic_list_words && ((input->dynamic.dynamic_list_bits[word] >> (s % 64)) & 1) != 0)
                {
                    list_bits[mapped / 64] |= 1ull << (mapped % 64);
                }
            }
            output->dynamic.dynamic_list_bits = list_bits;
            output->dynamic.dynamic_list_words = list_words;
        }
        result.error = foreign_gc_link_exports(output, state, input, arena);
        // The copies are exports, roots that stay.
        output->dynamic.copies = copies;
        for (uint32_t i = 0; i < input->dynamic.copy_count; i += 1)
        {
            copies[i] = state->symbols[input->dynamic.copies[i]];
        }
        output->dynamic.init = state->symbols[input->dynamic.init];
        output->dynamic.fini = state->symbols[input->dynamic.fini];
        output->dynamic.tls_get_addr = state->symbols[input->dynamic.tls_get_addr];
        output->runtime = input->runtime;
        output->runtime.tls_get_addr = state->symbols[input->runtime.tls_get_addr];
        output->no_copy_reloc = input->no_copy_reloc;
        output->notext = input->notext;
        output->has_shared_names = input->has_shared_names;
        output->version_node_count = input->version_node_count;
        output->gnu_property = input->gnu_property;
        output->gnu_property_bytes = input->gnu_property_bytes;
        output->library_versions = input->library_versions;
        // The debug sections' parts' bytes and relocations are shared; their objects' symbols' meanings
        // (ExecutableDebugPart.meanings) move to the live symbols, and one that meant a symbol that went then means
        // symbol 0, which gets the writer's tombstone. An object's parts share its table.
        output->debug = input->debug;
        const uint32_t part_count = input->debug.part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS];
        const SymbolId* debug_symbols = state->symbols;
        if (folded && part_count != 0)
        {
            // A folded symbol survives, but its original section's debug range does not. Reuse the
            // finished mark table so ordinary GC keeps its single lookup for each debug reference.
            debug_symbols = state->marked.symbols;
            for (SymbolId s = 0; s < input->link.symbols.count; s += 1)
            {
                const AtomId atom = input->link.symbols.atom[s];
                state->marked.symbols[s] = atom != 0 && state->atoms[atom] == 0 ? 0 : state->symbols[s];
            }
        }
        ExecutableDebugPart* parts = part_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableDebugPart, part_count) : 0;
        uint64_t** moved = part_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t*, foreign->object_count) : 0;
        result.error = part_count != 0 && (parts == 0 || moved == 0) ? FOREIGN_LINK_ERROR_MEMORY : result.error;
        if (parts != 0 && moved != 0)
        {
            memset(moved, 0, (uint64_t)foreign->object_count * sizeof(*moved));
        }
        for (uint32_t p = 0; parts != 0 && moved != 0 && result.error == FOREIGN_LINK_ERROR_NONE && p < part_count; p += 1)
        {
            parts[p] = input->debug.parts[p];
            const uint32_t owner = parts[p].owner;
            if (parts[p].meanings != 0 && owner < foreign->object_count && moved[owner] == 0)
            {
                moved[owner] = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)parts[p].meaning_count + 1);
                result.error = moved[owner] == 0 ? FOREIGN_LINK_ERROR_MEMORY : result.error;
                for (uint32_t index = 0; moved[owner] != 0 && index < parts[p].meaning_count; index += 1)
                {
                    const uint64_t meaning = parts[p].meanings[index];
                    const bool linked = meaning >> BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT == BUSTER_EXECUTABLE_DEBUG_SYMBOL;
                    moved[owner][index] = linked ? BUSTER_EXECUTABLE_DEBUG_SYMBOL << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT | debug_symbols[meaning & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : meaning;
                }
            }
            parts[p].meanings = parts[p].meanings != 0 && owner < foreign->object_count ? moved[owner] : parts[p].meanings;
        }
        output->debug.parts = parts;
    }
    for (uint32_t id = 0; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ImportObject* original = &input->objects[id];
        ImportObject* object = &output->objects[id];
        *object = *original;
        object->section_atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, original->section_count);
        object->symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, original->symbol_count);
        if (object->section_atoms == 0 || object->symbols == 0)
        {
            result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            for (uint32_t section = 0; section < original->section_count; section += 1)
            {
                object->section_atoms[section] = state->atoms[original->section_atoms[section]];
            }
            for (uint32_t symbol = 0; symbol < original->symbol_count; symbol += 1)
            {
                object->symbols[symbol] = state->symbols[original->symbols[symbol]];
            }
        }
    }
    for (AtomId atom = 1; result.error == FOREIGN_LINK_ERROR_NONE && atom < input->link.atoms.count; atom += 1)
    {
        const ForeignGcFrame* frame = state->frames[atom];
        if (frame != 0 && state->atoms[atom] != 0)
        {
            for (uint32_t r = 0; r < frame->final->plan.record_count; r += 1)
            {
                ForeignUnwindRecord* record = &frame->final->plan.records[r];
                record->atom = state->atoms[record->atom];
            }
            frame->final->next = output->unwind[frame->object];
            output->unwind[frame->object] = frame->final;
        }
    }
    return result;
}

#include <buster/linker/icf.c>

// Resolves deferred copy relocations and -no-pie canonical PLT exports (#6627) against the compacted
// Link's surviving fixups, appending any resulting exports and copy records to output->dynamic.
static ForeignLinkResult foreign_gc_link_finish_copies(ForeignLink* output, const Foreign* foreign, Arena* arena)
{
    ForeignLinkResult result = foreign_link_copies(output, foreign, arena, output->has_shared_names,
                                                   output->dynamic.position_dependent ? RUNTIME_KIND_NO_PIE : RUNTIME_KIND_DYNAMIC);
    Scratch scratch = scratch_begin(arena);
    SymbolId* canonical_exports = 0;
    uint32_t canonical_count = 0;
    if (result.error == FOREIGN_LINK_ERROR_NONE && output->dynamic.position_dependent && foreign->names.count != 0)
    {
        const Link* link = &output->link;
        const uint64_t words = ((uint64_t)link->symbols.count + 63) / 64;
        uint64_t* const canonical = words != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words) : 0;
        uint64_t* const exported = words != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words) : 0;
        canonical_exports = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, SymbolId, foreign->names.count);
        if ((words != 0 && (canonical == 0 || exported == 0)) || canonical_exports == 0)
        {
            result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else if (words != 0)
        {
            link_mark_canonical(link, canonical);
            memset(exported, 0, words * sizeof(uint64_t));
            for (uint32_t e = 0; e < output->dynamic.export_count; e += 1)
            {
                const SymbolId symbol = output->dynamic.exports[e];
                exported[symbol / 64] |= 1ull << (symbol % 64);
            }
            for (uint32_t at = 0; at < foreign->names.count; at += 1)
            {
                const uint32_t n = (uint32_t)foreign->names.order[at];
                const SymbolId symbol = output->names[n];
                if (symbol != 0 && foreign->names.resolution[n] == FOREIGN_RESOLUTION_SHARED &&
                    ((canonical[symbol / 64] >> (symbol % 64)) & 1) != 0 && ((exported[symbol / 64] >> (symbol % 64)) & 1) == 0)
                {
                    exported[symbol / 64] |= 1ull << (symbol % 64);
                    canonical_exports[canonical_count++] = symbol;
                }
            }
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && (output->copy_export_count != 0 || canonical_count != 0))
    {
        const uint32_t old_count = output->dynamic.export_count;
        const uint64_t new_count = (uint64_t)old_count + canonical_count + output->copy_export_count;
        SymbolId* const exports = new_count < UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, new_count) : 0;
        uint16_t* const versions = new_count < UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, new_count) : 0;
        if (exports == 0 || versions == 0)
        {
            result.error = new_count >= UINT32_MAX ? FOREIGN_LINK_ERROR_CAPACITY : FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            const LinkSymbols* symbols = &output->link.symbols;
            uint32_t at = 0;
            for (uint32_t e = 0; e < old_count; e += 1)
            {
                exports[at] = output->dynamic.exports[e];
                versions[at] = output->dynamic.export_versions != 0 ? output->dynamic.export_versions[e] : symbols->version[exports[at]];
                at += 1;
            }
            for (uint32_t c = 0; c < canonical_count; c += 1)
            {
                exports[at] = canonical_exports[c];
                versions[at] = symbols->version[exports[at]];
                at += 1;
            }
            for (uint32_t c = 0; c < output->copy_export_count; c += 1)
            {
                exports[at] = output->copy_exports[c];
                versions[at] = symbols->version[exports[at]];
                at += 1;
            }
            output->dynamic.exports = exports;
            output->dynamic.export_count = at;
            output->dynamic.export_versions = versions;
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        output->dynamic.copies = output->copies;
        output->dynamic.copy_count = output->copy_count;
        foreign_link_version_mark_weak(output);
        if (link_check(&output->link) != LINK_ERROR_NONE)
        {
            result.error = FOREIGN_LINK_ERROR_LINK;
        }
    }
    scratch_end(scratch);
    return result;
}

static ForeignLinkResult foreign_gc_link_compact(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
                                                const ForeignGcRoots* roots, Arena* arena, Arena* name_arena, ForeignIcfOptions icf)
{
    const bool arguments = output != 0 && foreign != 0 && input != 0 && roots != 0 && arena != 0 && name_arena != 0 && output != input;
    const uint64_t saved = arena != 0 ? arena->length : 0;
    const uint64_t saved_names = name_arena != 0 ? name_arena->length : 0;
    ForeignLinkResult result = { .error = arguments ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_INPUT };
    if (result.error == FOREIGN_LINK_ERROR_NONE && (!foreign->started || foreign->failure.error != FOREIGN_ERROR_NONE || input->names == 0 || input->objects == 0 ||
                                                  input->link.error != LINK_ERROR_NONE || input->link.atoms.count == 0 || input->link.symbols.count == 0))
    {
        result.error = FOREIGN_LINK_ERROR_INPUT;
    }
    Scratch scratch = result.error == FOREIGN_LINK_ERROR_NONE ? scratch_begin(arena) : (Scratch){ 0 };
    if (result.error == FOREIGN_LINK_ERROR_NONE && (scratch.arena == name_arena || scratch.arena->base == 0))
    {
        result.error = FOREIGN_LINK_ERROR_MEMORY;
    }
    ForeignGcLinkState state = { 0 };
    ForeignLink built = { 0 };
    if (result.error == FOREIGN_LINK_ERROR_NONE && !icf.keep_all)
    {
        result = foreign_gc_link_roots(&state, foreign, input, roots, scratch.arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_gc_link_frames(&state, foreign, input, scratch.arena);
    }
    // An SHF_LINK_ORDER section is no root: it is live exactly when its linked section is, as lld keeps it (GNU ld also
    // keeps every one that a __start_ or __stop_ reference names), and keeps that section live in turn.
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_link_orders(foreign, input->objects, scratch.arena, &state.orders);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && !icf.keep_all)
    {
        result = foreign_gc_link_holds(&state.holds, foreign, input, scratch.arena);
    }
    const ForeignGcEdges* edges = 0;
    if (result.error == FOREIGN_LINK_ERROR_NONE && (state.needs_unwind_graph || state.orders.count != 0 || state.holds.count != 0 || foreign_gc_link_has_group_edges(foreign, input)))
    {
        result = foreign_gc_link_graph(&state, foreign, input, scratch.arena);
        edges = &state.edges;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && icf.keep_all)
    {
        result = foreign_icf_keep_all(&state, scratch.arena);
    }
    else if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        const ForeignGcError marked = foreign_gc_mark_edges(&state.graph, &state.roots, edges, scratch.arena, &state.marked);
        result.error = marked == FOREIGN_GC_ERROR_NONE ? FOREIGN_LINK_ERROR_NONE : marked == FOREIGN_GC_ERROR_MEMORY ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_INPUT;
    }
    ForeignLink moved;
    const ForeignLink* live = input;
    if (result.error == FOREIGN_LINK_ERROR_NONE && icf.lanes != 0)
    {
        moved = *input;
        result = foreign_icf_fold(&state, foreign, input, &moved, icf, scratch.arena);
        live = &moved;
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_gc_link_plans(&state, input, arena, scratch.arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_gc_link_maps(&state, foreign, live, scratch.arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_gc_link_copy(&built, &state, live, arena, name_arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result = foreign_gc_link_external(&built, &state, foreign, input, arena, icf.lanes != 0);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE && input->defer_copies)
    {
        result = foreign_gc_link_finish_copies(&built, foreign, arena);
    }
    if (scratch.arena != 0)
    {
        scratch_end(scratch);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        *output = built;
    }
    else
    {
        if (arena != 0)
        {
            arena_pop_to(arena, saved);
        }
        if (name_arena != 0 && name_arena != arena)
        {
            arena_pop_to(name_arena, saved_names);
        }
    }
    return result;
}

static ForeignLinkResult foreign_gc_link(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
                                         const ForeignGcRoots* roots, Arena* arena, Arena* name_arena)
{
    return foreign_gc_link_compact(output, foreign, input, roots, arena, name_arena, (ForeignIcfOptions){ 0 });
}
