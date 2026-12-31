// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The foreign producer's COMDAT unwind handoff. Included by linker/convert.c after its section/symbol import helpers.
// Only objects with discarded COMDAT or excluded sections, or an FDE that ld.lld -r left without its function (an
// orphan, foreign_unwind_orphans), need filtering. An ordinary conversion doesn't look for orphans: that read of every
// .eh_frame's relocations took 0.5% of a link of 512 objects. If the relocations' import stored fewer fixups than there
// were relocations, some were R_X86_64_NONE, and only then does foreign_link_find_orphans look; if it finds one, the
// conversion is made again with those frames pruned too (foreign_link_build_mode). Original Foreign bytes and headers stay unchanged;
// compact bytes and records live in the output arena. The ordinary importer consumes those records directly.
// foreign_check_tables already guarantees at most one RELA table per target section.
// Symbol import first validates original extents; this adapter then maps retained EH symbols into compact bytes.
// References with nonzero addends to a changed EH fragment are currently refused: their expression's architecture
// bias must be known before mapping an interior address. No stale byte offset is silently retained.

#include <buster/linker/convert.h>
#include <buster/linker/convert_internal.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/resolve.h>
#include <buster/linker/unwind.h>
#include <buster/linker/converted.h>
#include <elf.h>
#include <string.h>
#include <x86intrin.h>

ForeignLinkUnwind* foreign_link_unwind(const ForeignLink* output, uint32_t object, uint32_t section)
{
    ForeignLinkUnwind* found = output->unwind != 0 ? output->unwind[object] : 0;
    while (found != 0 && found->section != section)
    {
        found = found->next;
    }
    return found;
}

// One object's unwind plans: for each of its relocation sections that applies to an .eh_frame atom, the pruned frame
// (foreign_unwind_prune), pushed from `arena` with its record and put first in `*list`. An object without discarded or
// excluded allocated sections has none, but with `prune_orphans` for a frame that may hold an orphan.
ForeignLinkResult foreign_link_object_unwind(const ForeignLink* output, const Foreign* foreign, uint32_t id, bool prune_orphans, Arena* arena, ForeignLinkUnwind** list)
{
    ForeignLinkResult result = { 0 };
    const ForeignObject* input = &foreign->objects[id];
    const ImportObject* object = &output->objects[id];
    const bool dropped = input->discarded != 0 || input->excluded_allocated;
    if (input->library == 0 && (dropped || prune_orphans))
    {
        const uint32_t eh = input->eh_frame_section;
        const bool fast_eh = eh != UINT32_MAX;
        const uint32_t reloc_count = fast_eh ? (eh != 0 && input->eh_frame_rela_section != 0 ? 1 : 0) : input->relocation_count;
        for (uint32_t r = 0; result.error == FOREIGN_LINK_ERROR_NONE && r < reloc_count; r += 1)
        {
            const uint32_t section = fast_eh ? input->eh_frame_rela_section : input->relocations[r];
            const Elf64_Shdr header = import_section_header(&input->elf, section);
            const AtomId atom = object->section_atoms[header.sh_info];
            const bool unwind = atom != 0 && output->link.atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME;
            const String8 relocations = unwind ? import_section_bytes(&input->elf, &header) : (String8){ 0 };
            if (unwind && (dropped || foreign_unwind_orphans(relocations)))
            {
                ForeignLinkUnwind* frame = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkUnwind, 1);
                if (frame == 0)
                {
                    result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
                else
                {
                    *frame = (ForeignLinkUnwind){ .section = header.sh_info };
                    const ForeignUnwindInput source = {
                        .bytes = {
                            .pointer = (char*)output->link.atoms.bytes[atom],
                            .length = output->link.atoms.size[atom],
                        },
                        .relocations = (const Elf64_Rela*)relocations.pointer,
                        .relocation_count = (uint32_t)(relocations.length / sizeof(Elf64_Rela)),
                        .symbols = &input->symbols,
                        .sections = object->section_atoms,
                        .section_count = object->section_count,
                    };
                    const ForeignUnwindResult pruned = foreign_unwind_prune_mode(&source, true, arena, &frame->plan);
                    if (pruned.error != FOREIGN_UNWIND_ERROR_NONE)
                    {
                        result.error = pruned.error == FOREIGN_UNWIND_ERROR_MEMORY ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_UNSUPPORTED;
                        result.import.section = pruned.relocation != 0 ? section : header.sh_info;
                        result.import.relocation = pruned.relocation != 0 ? pruned.relocation - 1 : 0;
                        result.import.offset = pruned.offset;
                    }
                    else
                    {
                        frame->next = *list;
                        *list = frame;
                    }
                }
                result.object = result.error != FOREIGN_LINK_ERROR_NONE ? id : 0;
            }
        }
    }
    return result;
}

// The table of the objects' unwind plans, empty: false without room for it.
bool foreign_link_unwind_table(ForeignLink* output, const Foreign* foreign, Arena* arena)
{
    output->unwind = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkUnwind*, foreign->object_count);
    if (output->unwind != 0)
    {
        memset(output->unwind, 0, (uint64_t)foreign->object_count * sizeof(ForeignLinkUnwind*));
    }
    return output->unwind != 0;
}

ForeignLinkResult foreign_link_prepare_unwind(ForeignLink* output, const Foreign* foreign, bool prune_orphans, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        ForeignLinkUnwind* list = 0;
        result = foreign_link_object_unwind(output, foreign, id, prune_orphans, arena, &list);
        if (result.error == FOREIGN_LINK_ERROR_NONE && list != 0)
        {
            if (output->unwind == 0 && !foreign_link_unwind_table(output, foreign, arena))
            {
                result.error = FOREIGN_LINK_ERROR_MEMORY;
            }
            else
            {
                output->unwind[id] = list;
            }
        }
    }
    return result;
}

// How many bytes foreign_link_unwind_copy pushes for a frame: its record and its plan's three arrays, each from an
// 8-byte boundary (omitting bytes and relocations when borrowed directly from input).
uint64_t foreign_link_unwind_bytes(const ForeignLinkUnwind* frame)
{
    const uint64_t records = (uint64_t)frame->plan.record_count * sizeof(ForeignUnwindRecord);
    const uint64_t relocations = frame->plan.borrowed ? 0 : (uint64_t)frame->plan.relocation_count * sizeof(Elf64_Rela);
    const uint64_t bytes = frame->plan.borrowed ? 0 : (frame->plan.bytes.length + 7) & ~UINT64_C(7);
    return sizeof(ForeignLinkUnwind) + records + relocations + bytes;
}

// A copy of a frame in `arena`, which has room for it (foreign_link_unwind_bytes): what a lane pruned into its scratch,
// kept for the link.
ForeignLinkUnwind* foreign_link_unwind_copy(const ForeignLinkUnwind* frame, Arena* arena)
{
    ForeignLinkUnwind* copy = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkUnwind, 1);
    *copy = *frame;
    copy->next = 0;
    copy->plan.records = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignUnwindRecord, frame->plan.record_count);
    if (frame->plan.record_count != 0)
    {
        memcpy(copy->plan.records, frame->plan.records, (uint64_t)frame->plan.record_count * sizeof(ForeignUnwindRecord));
    }
    if (!frame->plan.borrowed)
    {
        copy->plan.relocations = BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Rela, frame->plan.relocation_count);
        copy->plan.bytes.pointer = arena_push(arena, (frame->plan.bytes.length + 7) & ~UINT64_C(7), 8);
        if (frame->plan.relocation_count != 0)
        {
            memcpy(copy->plan.relocations, frame->plan.relocations, (uint64_t)frame->plan.relocation_count * sizeof(Elf64_Rela));
        }
        if (frame->plan.bytes.length != 0)
        {
            memcpy(copy->plan.bytes.pointer, frame->plan.bytes.pointer, frame->plan.bytes.length);
        }
    }
    return copy;
}

String8 foreign_link_relocation_bytes(const ForeignLink* output, const ForeignObject* input, uint32_t id, const Elf64_Shdr* header)
{
    const ForeignLinkUnwind* frame = foreign_link_unwind(output, id, header->sh_info);
    const String8 result = frame != 0 ? (String8){
        .pointer = (char*)frame->plan.relocations,
        .length = (uint64_t)frame->plan.relocation_count * sizeof(Elf64_Rela),
    } : import_section_bytes(&input->elf, header);
    return result;
}

ForeignLinkResult foreign_link_finish_unwind(ForeignLink* output, const Foreign* foreign, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    Link* link = &output->link;
    bool any_changed = false;
    for (uint32_t id = 1; output->unwind != 0 && !any_changed && id < foreign->object_count; id += 1)
    {
        for (const ForeignLinkUnwind* frame = output->unwind[id]; !any_changed && frame != 0; frame = frame->next)
        {
            any_changed = frame->plan.bytes.length != frame->plan.old_length;
        }
    }
    output->unwind_has_changed = any_changed;
    output->unwind_has_global_changed = false;
    output->unwind_changed_symbol = 0;
    if (any_changed)
    {
        output->unwind_changed_symbol = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, foreign->object_count);
        if (output->unwind_changed_symbol == 0)
        {
            result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            memset(output->unwind_changed_symbol, 0, (uint64_t)foreign->object_count * sizeof(uint32_t));
        }
    }
    for (uint32_t id = 1; output->unwind != 0 && result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* input = &foreign->objects[id];
        ImportObject* object = &output->objects[id];
        for (ForeignLinkUnwind* frame = output->unwind[id]; result.error == FOREIGN_LINK_ERROR_NONE && frame != 0; frame = frame->next)
        {
            const AtomId atom = object->section_atoms[frame->section];
            const bool frame_changed = frame->plan.bytes.length != frame->plan.old_length;
            for (uint32_t index = 1; result.error == FOREIGN_LINK_ERROR_NONE && index < object->symbol_count; index += 1)
            {
                const SymbolId target = object->symbols[index];
                if (target != 0 && link->symbols.atom[target] == atom)
                {
                    const Elf64_Sym symbol = import_symbol(&input->symbols, index);
                    uint32_t section = SHN_UNDEF;
                    const bool indexed = import_symbol_section(&input->symbols, index, &symbol, &section);
                    if (indexed && section == frame->section)
                    {
                        const bool whole_section = ELF64_ST_TYPE(symbol.st_info) == STT_SECTION;
                        uint64_t value = 0;
                        uint64_t end = 0;
                        uint64_t original_end = 0;
                        const bool fits = !__builtin_add_overflow(symbol.st_value, symbol.st_size, &original_end);
                        const bool mapped = whole_section || (fits && foreign_unwind_offset(&frame->plan, symbol.st_value, &value) &&
                                                             foreign_unwind_offset(&frame->plan, original_end - (symbol.st_size != 0 ? 1 : 0), &end) && end >= value);
                        if (mapped)
                        {
                            link->symbols.value[target] = value;
                            link->symbols.size[target] = whole_section ? 0 : end - value + (symbol.st_size != 0 ? 1 : 0);
                        }
                        else if (ELF64_ST_BIND(symbol.st_info) == STB_LOCAL)
                        {
                            // Retained assembler labels can name discarded FDEs. Remove the input mapping so an
                            // actual surviving reference is refused; leave an inert slot to preserve all other IDs.
                            object->symbols[index] = 0;
                            link->symbols.name[target] = 0;
                            link->symbols.atom[target] = 0;
                            link->symbols.value[target] = 0;
                            link->symbols.size[target] = 0;
                            link->symbols.flags[target] = BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_NOTYPE;
                            link->symbols.source[target] = BUSTER_LINK_SOURCE_ABSOLUTE;
                        }
                        else
                        {
                            result.error = FOREIGN_LINK_ERROR_UNSUPPORTED;
                            result.import.symbol = index;
                            result.import.section = frame->section;
                        }
                    }
                    const SymbolId surviving = object->symbols[index];
                    if (frame_changed && result.error == FOREIGN_LINK_ERROR_NONE && surviving != 0 && link->symbols.atom[surviving] == atom)
                    {
                        if (link->atoms.unit[atom] != id || (link->symbols.flags[surviving] & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL)
                        {
                            output->unwind_has_global_changed = true;
                        }
                        else if (output->unwind_changed_symbol[id] == 0)
                        {
                            output->unwind_changed_symbol[id] = index;
                        }
                        else if (output->unwind_changed_symbol[id] != index)
                        {
                            output->unwind_changed_symbol[id] = UINT32_MAX;
                        }
                    }
                }
            }
            link->atoms.bytes[atom] = (uint8_t*)frame->plan.bytes.pointer;
            link->atoms.size[atom] = frame->plan.bytes.length;
            result.object = result.error != FOREIGN_LINK_ERROR_NONE ? id : 0;
        }
    }
    return result;
}

ImportResult foreign_link_unwind_references(const ForeignLink* output, const Foreign* foreign, uint32_t id, uint32_t section, String8 entries)
{
    ImportResult result = { 0 };
    if (output->unwind != 0 && output->unwind_has_changed)
    {
        const Link* link = &output->link;
        const ImportObject* object = &output->objects[id];
        const uint32_t only_local = !output->unwind_has_global_changed && output->unwind_changed_symbol != 0 ? output->unwind_changed_symbol[id] : UINT32_MAX;
        const uint64_t total = entries.length / sizeof(Elf64_Rela);
        if (only_local == 0)
        {
            // No surviving local or global symbol references a resized .eh_frame in this object.
        }
        else if (only_local != UINT32_MAX)
        {
            const __m512i target_sym = _mm512_set1_epi64((long long)only_local);
            const __m512i low32 = _mm512_set1_epi64(BUSTER_IMPORT_LOW32);
            uint64_t first = 0;
            while (result.error == IMPORT_ERROR_NONE && first + BUSTER_IMPORT_BATCH <= total)
            {
                __m512i infos;
                __m512i addends;
                import_load_records3_words12(entries.pointer + first * sizeof(Elf64_Rela), BUSTER_IMPORT_BATCH, &infos, &addends);
                const __m512i syms = _mm512_srli_epi64(infos, 32);
                const __m512i types = _mm512_and_si512(infos, low32);
                const __mmask8 hit = _mm512_cmpeq_epi64_mask(syms, target_sym) & _mm512_test_epi64_mask(types, types) & _mm512_test_epi64_mask(addends, addends);
                if (hit != 0)
                {
                    const uint64_t r = first + (uint32_t)__builtin_ctz(hit);
                    Elf64_Rela relocation;
                    memcpy(&relocation, entries.pointer + r * sizeof(Elf64_Rela), sizeof(relocation));
                    result = import_fail(IMPORT_ERROR_UNSUPPORTED, r * sizeof(Elf64_Rela));
                    result.section = section;
                    result.relocation = (uint32_t)r;
                    result.symbol = (uint32_t)ELF64_R_SYM(relocation.r_info);
                    result.type = (uint32_t)ELF64_R_TYPE(relocation.r_info);
                }
                first += BUSTER_IMPORT_BATCH;
            }
            for (; result.error == IMPORT_ERROR_NONE && first < total; first += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, entries.pointer + first * sizeof(Elf64_Rela), sizeof(relocation));
                const uint32_t type = (uint32_t)ELF64_R_TYPE(relocation.r_info);
                if (relocation.r_addend != 0 && type != R_X86_64_NONE && ELF64_R_SYM(relocation.r_info) == only_local)
                {
                    result = import_fail(IMPORT_ERROR_UNSUPPORTED, first * sizeof(Elf64_Rela));
                    result.section = section;
                    result.relocation = (uint32_t)first;
                    result.symbol = only_local;
                    result.type = type;
                }
            }
        }
        else
        {
            for (uint64_t r = 0; result.error == IMPORT_ERROR_NONE && r < total; r += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, entries.pointer + r * sizeof(Elf64_Rela), sizeof(relocation));
                const uint32_t type = (uint32_t)ELF64_R_TYPE(relocation.r_info);
                if (relocation.r_addend == 0 || type == R_X86_64_NONE)
                {
                    continue;
                }
                const uint64_t index = ELF64_R_SYM(relocation.r_info);
                const SymbolId target = index < object->symbol_count ? object->symbols[index] : 0;
                const AtomId atom = link->symbols.atom[target];
                bool changed = false;
                if (link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME)
                {
                    const uint32_t owner = link->atoms.unit[atom];
                    for (const ForeignLinkUnwind* frame = owner < foreign->object_count ? output->unwind[owner] : 0; frame != 0 && !changed; frame = frame->next)
                    {
                        changed = output->objects[owner].section_atoms[frame->section] == atom && frame->plan.bytes.length != frame->plan.old_length;
                    }
                }
                if (changed)
                {
                    result = import_fail(IMPORT_ERROR_UNSUPPORTED, r * sizeof(Elf64_Rela));
                    result.section = section;
                    result.relocation = (uint32_t)r;
                    result.symbol = (uint32_t)index;
                    result.type = type;
                }
            }
        }
    }
    return result;
}
