// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Identical code folding for the fixed layout (#6369). Included by linker/gc_link.c between marking and compaction.
// The graph already has one node per unwind record and edges from code to its FDEs and from each FDE to its CIE.
// The first pass partitions live sections by their exact, fixed properties. Later passes can only split a class,
// by looking up the preceding pass's classes at the corresponding relocation targets. This works even for cycles.
// A class is named by its first input atom. Hashes choose where to compare, never whether to fold.

#include <buster/linker/icf.h>
#include <buster/linker/icf_internal.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/write.h>
#include <buster/linker/resolve.h>
#include <buster/linker/unwind.h>
#include <buster/linker/converted.h>
#include <buster/linker/convert.h>
#include <buster/linker/gc.h>
#include <elf.h>
#include <stdio.h>
#include <string.h>
#include <x86intrin.h>

#define BUSTER_FOREIGN_ICF_VERSION_BLOCK 1024

// Without --gc-sections every original section, symbol and fixup survives. The EH placeholders stand for the
// records individually, as in the marked graph. Dropping the last FDE can still drop its frame.
ForeignLinkResult foreign_icf_keep_all(ForeignGcLinkState* state, Arena* arena)
{
    const Link* graph = &state->graph;
    ForeignGc* marked = &state->marked;
    marked->atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, graph->atoms.count);
    marked->symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, graph->symbols.count);
    marked->fixups = BUSTER_ARENA_PUSH_ARRAY(arena, FixupId, graph->fixups.count);
    ForeignLinkResult result = { 0 };
    if (marked->atoms == 0 || marked->symbols == 0 || marked->fixups == 0)
    {
        result.error = FOREIGN_LINK_ERROR_MEMORY;
    }
    else
    {
        // The adapter uses only zero/nonzero from these maps and numbers the output after pruning.
        memset(marked->atoms, 0xff, (uint64_t)graph->atoms.count * sizeof(AtomId));
        memset(marked->symbols, 0xff, (uint64_t)graph->symbols.count * sizeof(SymbolId));
        memset(marked->fixups, 0xff, (uint64_t)graph->fixups.count * sizeof(FixupId));
        marked->atoms[0] = 0;
        marked->symbols[0] = 0;
        marked->fixups[0] = 0;
    }
    return result;
}

// The resolver can canonicalize two references to name@VER to the same base name. Retain the original
// names on those fixups, in sparse blocks. The current relocation bytes already reflect COMDAT pruning.
static ForeignLinkResult foreign_icf_versions(ForeignIcf* icf, const ForeignObject* object, uint32_t id, Arena* arena)
{
    const Link* link = &icf->input->link;
    const ImportObject* imported = &icf->input->objects[id];
    ForeignLinkResult result = { 0 };
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < object->relocation_count; i += 1)
    {
        const Elf64_Shdr header = import_section_header(&object->elf, object->relocations[i]);
        const AtomId atom = header.sh_info < imported->section_count ? imported->section_atoms[header.sh_info] : 0;
        if (atom == 0 || link->atoms.unit[atom] == BUSTER_LINK_UNIT_SHARED || link->atoms.fixup_count[atom] == 0)
        {
            continue;
        }
        const String8 entries = foreign_link_relocation_bytes(icf->input, object, id, &header);
        for (uint64_t at = 0; at + sizeof(Elf64_Rela) <= entries.length; at += sizeof(Elf64_Rela))
        {
            Elf64_Rela rela;
            memcpy(&rela, entries.pointer + at, sizeof(rela));
            const uint32_t index = (uint32_t)ELF64_R_SYM(rela.r_info);
            if (index < object->first_global || index >= object->symbols.count || ELF64_R_TYPE(rela.r_info) == R_X86_64_NONE)
            {
                continue;
            }
            const Elf64_Sym symbol = import_symbol(&object->symbols, index);
            String8 name = { 0 };
            if (!import_string(object->symbols.names, symbol.st_name, &name) || memchr(name.pointer, '@', name.length) == 0)
            {
                continue;
            }
            FixupId lo = link->atoms.fixup_begin[atom];
            const FixupId end = lo + link->atoms.fixup_count[atom];
            FixupId hi = end;
            while (lo < hi)
            {
                const FixupId mid = lo + (hi - lo) / 2;
                if (link->fixups.offset[mid] < rela.r_offset)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            if (lo < end && link->fixups.offset[lo] == rela.r_offset)
            {
                String8** block = &icf->versions[lo / BUSTER_FOREIGN_ICF_VERSION_BLOCK];
                if (*block == 0)
                {
                    *block = BUSTER_ARENA_PUSH_ARRAY(arena, String8, BUSTER_FOREIGN_ICF_VERSION_BLOCK);
                    if (*block == 0)
                    {
                        result.error = FOREIGN_LINK_ERROR_MEMORY;
                        break;
                    }
                    memset(*block, 0, BUSTER_FOREIGN_ICF_VERSION_BLOCK * sizeof(String8));
                }
                (*block)[lo % BUSTER_FOREIGN_ICF_VERSION_BLOCK] = name;
            }
        }
    }
    return result;
}

static bool foreign_icf_same_version(const ForeignIcf* icf, FixupId x, FixupId y)
{
    const String8* left = icf->versions[x / BUSTER_FOREIGN_ICF_VERSION_BLOCK];
    const String8* right = icf->versions[y / BUSTER_FOREIGN_ICF_VERSION_BLOCK];
    const String8 a = left != 0 ? left[x % BUSTER_FOREIGN_ICF_VERSION_BLOCK] : (String8){ 0 };
    const String8 b = right != 0 ? right[y % BUSTER_FOREIGN_ICF_VERSION_BLOCK] : (String8){ 0 };
    return a.length == b.length && (a.length == 0 || memcmp(a.pointer, b.pointer, a.length) == 0);
}

// The address of a constant may be observed through any of its names. Protect its whole input section.
// Under --icf=all a function is still eligible even if another module can see its address.
static void foreign_icf_observed(ForeignIcf* icf, SymbolId symbol)
{
    const Link* link = &icf->input->link;
    const AtomId atom = link->symbols.atom[symbol];
    if (link->atoms.class[atom] == BUSTER_LINK_CLASS_RODATA)
    {
        icf->next[atom] = 1;
    }
}

// An address-significance entry names an input symbol, possibly defined in another object. Use the resolved
// definition. An object without a usable table can observe the addresses of all the constants it names.
static ForeignLinkResult foreign_icf_metadata(ForeignIcf* icf, const Foreign* foreign, Arena* arena)
{
    const ForeignLink* input = icf->input;
    ForeignLinkResult result = { 0 };
    // A consumer of the output need not appear in any input's .llvm_addrsig.
    for (uint32_t i = 0; i < input->dynamic.export_count; i += 1)
    {
        foreign_icf_observed(icf, input->dynamic.exports[i]);
    }
    for (uint32_t id = 1; result.error == FOREIGN_LINK_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        const ImportObject* imported = &input->objects[id];
        if (object->library != 0)
        {
            continue;
        }
        if (object->symbols.names.length != 0 && memchr(object->symbols.names.pointer, '@', object->symbols.names.length) != 0)
        {
            result = foreign_icf_versions(icf, object, id, arena);
        }
        bool found = false;
        for (uint32_t s = 1; result.error == FOREIGN_LINK_ERROR_NONE && s < imported->section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&object->elf, s);
            if (header.sh_type != BUSTER_IMPORT_SHT_LLVM_ADDRSIG || header.sh_link == 0 || header.sh_link != object->symbols.section)
            {
                continue;
            }
            found = true;
            const String8 table = import_section_bytes(&object->elf, &header);
            uint64_t cursor = 0;
            while (cursor < table.length)
            {
                const uint64_t start = cursor;
                uint64_t index = 0;
                uint32_t shift = 0;
                uint8_t byte = 0;
                do
                {
                    byte = (uint8_t)table.pointer[cursor++];
                    index |= (uint64_t)(byte & 127) << shift;
                    shift += 7;
                } while ((byte & 128) != 0 && shift < 35 && cursor < table.length);
                if ((byte & 128) != 0 || index >= imported->symbol_count)
                {
                    result = foreign_gc_link_failure(FOREIGN_LINK_ERROR_INPUT, id, s);
                    result.import.offset = start;
                    break;
                }
                foreign_icf_observed(icf, imported->symbols[index]);
            }
        }
        for (uint32_t i = 1; !found && i < imported->symbol_count; i += 1)
        {
            foreign_icf_observed(icf, imported->symbols[i]);
        }
    }
    return result;
}

static uint32_t foreign_icf_edge(const ForeignIcf* icf, AtomId atom)
{
    const uint32_t* offsets = icf->gc->edges.offsets;
    return offsets != 0 ? offsets[atom] : 0;
}

// A plain group or a link-order dependency ties the section to another real atom. Keep the pair intact.
// Edges to virtual atoms, by contrast, are the ordered unwind records compared below.
static bool foreign_icf_candidate(const ForeignIcf* icf, AtomId atom)
{
    const LinkAtoms* atoms = &icf->input->link.atoms;
    const uint64_t flags = atoms->flags[atom];
    const String8 name = atoms->section[atom];
    const uint64_t excluded = SHF_WRITE | SHF_TLS | SHF_MERGE | SHF_LINK_ORDER | SHF_GNU_RETAIN;
    bool ok = icf->gc->marked.atoms[atom] != 0 && icf->next[atom] == 0 &&
              atoms->type[atom] == SHT_PROGBITS && (flags & (SHF_ALLOC | excluded)) == SHF_ALLOC &&
              atoms->unit[atom] != BUSTER_LINK_UNIT_SHARED && !link_c_identifier((const uint8_t*)name.pointer, name.length);
    const uint32_t end = foreign_icf_edge(icf, atom + 1);
    for (uint32_t e = foreign_icf_edge(icf, atom); ok && e < end; e += 1)
    {
        ok = icf->gc->edges.targets[e] >= atoms->count;
    }
    return ok;
}

// Record-local fixup offsets are already in the virtual graph. Only the FDE's CIE distance varies with
// record placement. Compare the CIE itself instead. The initial-PC relocation names the owning section at
// the same offset. Other unwind references (in particular the personality and LSDA) retain symbol identity.
static bool foreign_icf_record_equal(const ForeignIcf* icf, AtomId a, AtomId b, bool fde)
{
    const Link* graph = &icf->gc->graph;
    const LinkAtoms* atoms = &graph->atoms;
    const LinkFixups* fixups = &graph->fixups;
    const uint32_t skip = fde ? 8 : 0;
    const uint32_t count = atoms->fixup_count[a];
    bool same = atoms->size[a] == atoms->size[b] && count == atoms->fixup_count[b] &&
                memcmp(atoms->bytes[a] + skip, atoms->bytes[b] + skip, atoms->size[a] - skip) == 0;
    for (uint32_t i = 0; same && i < count; i += 1)
    {
        const FixupId x = atoms->fixup_begin[a] + i;
        const FixupId y = atoms->fixup_begin[b] + i;
        const SymbolId left = fixups->target[x];
        const SymbolId right = fixups->target[y];
        const bool pc = fde && fixups->offset[x] == 8;
        same = fixups->offset[x] == fixups->offset[y] && (fixups->kind[x] & BUSTER_LINK_FIXUP_KIND) == (fixups->kind[y] & BUSTER_LINK_FIXUP_KIND) &&
               (fixups->elf_type == 0 || fixups->elf_type[x] == fixups->elf_type[y]) &&
               link_fixup_addend(graph, x) == link_fixup_addend(graph, y) && foreign_icf_same_version(icf, x, y) &&
               (pc ? graph->symbols.value[left] == graph->symbols.value[right] : left == right);
    }
    return same;
}

static bool foreign_icf_unwind_equal(const ForeignIcf* icf, AtomId a, AtomId b)
{
    const ForeignGcEdges edges = icf->gc->edges;
    const uint32_t first = foreign_icf_edge(icf, a);
    const uint32_t second = foreign_icf_edge(icf, b);
    const uint32_t count = foreign_icf_edge(icf, a + 1) - first;
    bool same = count == foreign_icf_edge(icf, b + 1) - second;
    for (uint32_t i = 0; same && i < count; i += 1)
    {
        const AtomId x = edges.targets[first + i];
        const AtomId y = edges.targets[second + i];
        same = foreign_icf_record_equal(icf, x, y, true) &&
               foreign_icf_record_equal(icf, edges.targets[edges.offsets[x]], edges.targets[edges.offsets[y]], false);
    }
    return same;
}

// Match the writer's decision about which definitions a shared library can replace. Imports and other
// fixed targets retain their resolved SymbolId, with any explicit version checked separately.
static AtomId foreign_icf_target(const ForeignIcf* icf, SymbolId symbol)
{
    const ForeignLink* input = icf->input;
    const Link* link = &input->link;
    const AtomId atom = link->symbols.atom[symbol];
    const uint8_t type = link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE;
    const bool local = icf->group[atom] != 0 && type != BUSTER_LINK_SYMBOL_IFUNC && type != BUSTER_LINK_SYMBOL_TLS &&
                       (!input->dynamic.shared || executable_relocation_class(link, symbol, BUSTER_EXECUTABLE_SCOPE_SHARED, input->dynamic.symbolic,
                                                                              input->dynamic.dynamic_list_bits, input->dynamic.dynamic_list_words) == BUSTER_EXECUTABLE_RELOCATION_RELATIVE);
    return local ? atom : 0;
}

static uint64_t foreign_icf_mix(uint64_t hash, uint64_t value)
{
    const uint64_t mixed = (hash ^ value) * BUSTER_LINK_HASH_MULTIPLIER;
    return mixed ^ (mixed >> 32);
}

// The first key includes bytes, fixup shapes, and the fixed parts of their destinations. Thereafter the
// old class stands for all that work. Only a change of destination class can separate two remaining peers.
static uint64_t foreign_icf_hash(const ForeignIcf* icf, AtomId atom, bool first)
{
    const Link* link = &icf->input->link;
    const LinkAtoms* atoms = &link->atoms;
    const LinkFixups* fixups = &link->fixups;
    uint64_t hash = icf->group[atom];
    if (first)
    {
        hash = foreign_icf_mix(icf->hashes[atom], atoms->flags[atom]);
        const uint32_t end = foreign_icf_edge(icf, atom + 1);
        for (uint32_t e = foreign_icf_edge(icf, atom); e < end; e += 1)
        {
            const AtomId fde = icf->gc->edges.targets[e];
            const LinkAtoms* records = &icf->gc->graph.atoms;
            hash = foreign_icf_mix(hash, link_hash(records->bytes[fde] + 8, records->size[fde] - 8));
        }
    }
    const FixupId begin = atoms->fixup_begin[atom];
    const FixupId end = begin + atoms->fixup_count[atom];
    for (FixupId f = begin; f < end; f += 1)
    {
        const SymbolId symbol = fixups->target[f];
        const AtomId target = icf->targets[symbol];
        if (first)
        {
            hash = foreign_icf_mix(hash, (uint64_t)fixups->offset[f] << 8 | (fixups->kind[f] & BUSTER_LINK_FIXUP_KIND));
            hash = foreign_icf_mix(hash, (uint64_t)link_fixup_addend(link, f));
            hash = foreign_icf_mix(hash, target != 0 ? link->symbols.value[symbol] : symbol);
        }
        hash = foreign_icf_mix(hash, icf->group[target]);
    }
    return link_hash_finish(hash);
}

static bool foreign_icf_equal(const ForeignIcf* icf, AtomId a, AtomId b, bool first)
{
    const Link* link = &icf->input->link;
    const LinkAtoms* atoms = &link->atoms;
    const LinkFixups* fixups = &link->fixups;
    const uint32_t count = atoms->fixup_count[a];
    bool same = icf->group[a] == icf->group[b];
    if (first && same)
    {
        same = atoms->class[a] == atoms->class[b] && atoms->flags[a] == atoms->flags[b] && atoms->alignment_log2[a] == atoms->alignment_log2[b] &&
               atoms->entsize[a] == atoms->entsize[b] && atoms->size[a] == atoms->size[b] && count == atoms->fixup_count[b] &&
               (atoms->size[a] == 0 || memcmp(atoms->bytes[a], atoms->bytes[b], atoms->size[a]) == 0) && foreign_icf_unwind_equal(icf, a, b);
    }
    for (uint32_t i = 0; same && i < count; i += 1)
    {
        const FixupId x = atoms->fixup_begin[a] + i;
        const FixupId y = atoms->fixup_begin[b] + i;
        const SymbolId left = fixups->target[x];
        const SymbolId right = fixups->target[y];
        const AtomId target = icf->targets[left];
        const uint8_t kind = fixups->kind[x] & BUSTER_LINK_FIXUP_KIND;
        same = left == right || (target != 0 && icf->group[target] == icf->group[icf->targets[right]]);
        if (first && same)
        {
            const bool size = kind == BUSTER_LINK_FIXUP_SIZE32 || kind == BUSTER_LINK_FIXUP_SIZE64;
            same = fixups->offset[x] == fixups->offset[y] && kind == (fixups->kind[y] & BUSTER_LINK_FIXUP_KIND) &&
                   link_fixup_addend(link, x) == link_fixup_addend(link, y) && link->symbols.value[left] == link->symbols.value[right] &&
                   (!size || link->symbols.size[left] == link->symbols.size[right]) && foreign_icf_same_version(icf, x, y) &&
                   (fixups->elf_type == 0 || fixups->elf_type[x] == fixups->elf_type[y]);
        }
    }
    return same;
}

// In each bucket the input order is stable. A slot contains the first atom with that exact key. Even
// identical full hashes may occupy different slots. All writes here belong to the bucket's one lane.
bool foreign_icf_split(ForeignIcf* icf, ForeignIcfBucket bucket, bool first)
{
    AtomId* slots = icf->slots + 2ull * bucket.begin;
    const uint64_t capacity = 2ull * bucket.count;
    memset(slots, 0, capacity * sizeof(AtomId));
    bool changed = false;
    for (uint32_t i = bucket.begin; i < bucket.begin + bucket.count; i += 1)
    {
        const AtomId atom = icf->order[i];
        const uint64_t hash = first ? icf->hashes[atom] : foreign_icf_hash(icf, atom, false);
        icf->hashes[atom] = hash;
        uint64_t at = ((uint64_t)(uint32_t)(hash >> 32) * bucket.count) >> 31;
        while (slots[at] != 0 && (icf->hashes[slots[at]] != hash || !foreign_icf_equal(icf, atom, slots[at], first)))
        {
            at = at + 1 == capacity ? 0 : at + 1;
        }
        const bool duplicate = slots[at] != 0;
        const AtomId leader = duplicate ? slots[at] : atom;
        slots[at] = leader;
        icf->multiple[leader] = duplicate;
        icf->next[atom] = leader;
        changed |= icf->group[atom] != leader;
    }
    return changed;
}

// Hash eight sections at a time with the linker's bounded byte hash. A non-candidate contributes no
// loads. Sections beyond the batch kernel's 32-bit lengths use the same hash over their full size.
static void foreign_icf_bodies(ForeignIcf* icf, Range64 range)
{
    const LinkAtoms* atoms = &icf->input->link.atoms;
    for (uint64_t first = range.begin; first < range.end; first += BUSTER_LINK_HASH_BATCH)
    {
        const uint64_t left = range.end - first;
        const uint32_t count = left < BUSTER_LINK_HASH_BATCH ? (uint32_t)left : BUSTER_LINK_HASH_BATCH;
        uint32_t lengths[BUSTER_LINK_HASH_BATCH];
        const uint8_t* bytes[BUSTER_LINK_HASH_BATCH];
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint64_t size = atoms->size[first + i];
            lengths[i] = icf->group[first + i] != 0 && size <= UINT32_MAX ? (uint32_t)size : 0;
            bytes[i] = atoms->bytes[first + i];
        }
        link_hash_names(bytes, lengths, count, icf->hashes + first);
        for (uint32_t i = 0; i < count; i += 1)
        {
            if (icf->group[first + i] != 0 && atoms->size[first + i] > UINT32_MAX)
            {
                icf->hashes[first + i] = link_hash(bytes[i], atoms->size[first + i]);
            }
        }
    }
}

void foreign_icf_lane(void* argument)
{
    ForeignIcf* icf = argument;
    const Link* link = &icf->input->link;
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    ForeignIcfLane* mine = &icf->lanes[lane];
    const Range64 atoms = lane_range(link->atoms.count);
    const Range64 symbols = lane_range(link->symbols.count);
    memset(mine->offsets, 0, sizeof(mine->offsets));
    memset(icf->group + atoms.begin, 0, (atoms.end - atoms.begin) * sizeof(AtomId));
    for (uint64_t i = atoms.begin; i < atoms.end; i += 64)
    {
        const uint64_t left = atoms.end - i;
        const __mmask64 tail = _bzhi_u64(~0ull, left < 64 ? (uint32_t)left : 64);
        const __m512i classes = _mm512_maskz_loadu_epi8(tail, link->atoms.class + i);
        const uint64_t code = _mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_LINK_CLASS_TEXT));
        const uint64_t data = _mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_LINK_CLASS_RODATA));
        for (uint64_t bits = code | data; bits != 0; bits &= bits - 1)
        {
            const AtomId atom = (AtomId)(i + (uint32_t)__builtin_ctzll(bits));
            icf->group[atom] = foreign_icf_candidate(icf, atom);
        }
    }
    foreign_icf_bodies(icf, atoms);
    lane_sync();
    for (uint64_t s = symbols.begin; s < symbols.end; s += 1)
    {
        icf->targets[s] = foreign_icf_target(icf, (SymbolId)s);
    }
    lane_sync();
    for (uint64_t a = atoms.begin; a < atoms.end; a += 1)
    {
        if (icf->group[a] != 0)
        {
            const uint64_t hash = foreign_icf_hash(icf, (AtomId)a, true);
            icf->hashes[a] = hash;
            mine->offsets[hash % BUSTER_FOREIGN_ICF_BUCKETS] += 1;
        }
    }
    lane_sync();
    // Prefix the lane ranges in input order. Changing the lane count changes the range boundaries alone.
    if (lane == 0)
    {
        uint32_t offset = 0;
        for (uint32_t b = 0; b < BUSTER_FOREIGN_ICF_BUCKETS; b += 1)
        {
            icf->buckets[b].begin = offset;
            for (uint32_t l = 0; l < lanes; l += 1)
            {
                const uint32_t count = icf->lanes[l].offsets[b];
                icf->lanes[l].offsets[b] = offset;
                offset += count;
            }
            icf->buckets[b].count = offset - icf->buckets[b].begin;
        }
    }
    lane_sync();
    for (uint64_t a = atoms.begin; a < atoms.end; a += 1)
    {
        if (icf->group[a] != 0)
        {
            const uint32_t b = icf->hashes[a] % BUSTER_FOREIGN_ICF_BUCKETS;
            icf->order[mine->offsets[b]] = (AtomId)a;
            mine->offsets[b] += 1;
        }
    }
    lane_sync();
    bool again = true;
    bool first = true;
    while (again)
    {
        mine->changed = false;
        for (uint32_t b = lane; b < BUSTER_FOREIGN_ICF_BUCKETS; b += lanes)
        {
            mine->changed |= foreign_icf_split(icf, icf->buckets[b], first);
        }
        // No reader of the previous partition may be left when the new one is published. Singletons and
        // classes without outgoing fixups are final, but their names remain visible to the other buckets.
        lane_sync();
        for (uint32_t b = lane; b < BUSTER_FOREIGN_ICF_BUCKETS; b += lanes)
        {
            ForeignIcfBucket* bucket = &icf->buckets[b];
            uint32_t out = bucket->begin;
            const uint32_t end = out + bucket->count;
            for (uint32_t i = out; i < end; i += 1)
            {
                const AtomId atom = icf->order[i];
                const AtomId leader = icf->next[atom];
                icf->group[atom] = leader;
                if (icf->multiple[leader] != 0 && link->atoms.fixup_count[atom] != 0)
                {
                    icf->order[out] = atom;
                    out += 1;
                }
            }
            bucket->count = out - bucket->begin;
        }
        bool changed = false;
        for (uint32_t l = 0; lane == 0 && l < lanes; l += 1)
        {
            changed |= icf->lanes[l].changed;
        }
        again = lane_broadcast(changed, 0) != 0;
        first = false;
    }
}

static void foreign_icf_print(ForeignIcf* icf, const Foreign* foreign)
{
    const ForeignLink* input = icf->input;
    const LinkAtoms* atoms = &input->link.atoms;
    AtomId* next = icf->next;
    uint32_t* sections = icf->order;
    memset(next, 0, (uint64_t)atoms->count * sizeof(AtomId));
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        const ImportObject* object = &input->objects[id];
        for (uint32_t s = 1; s < object->section_count; s += 1)
        {
            sections[object->section_atoms[s]] = s;
        }
    }
    for (AtomId a = atoms->count - 1; a != 0; a -= 1)
    {
        const AtomId leader = icf->group[a];
        if (leader != 0 && leader != a)
        {
            next[a] = next[leader];
            next[leader] = a;
        }
    }
    for (AtomId a = 1; a < atoms->count; a += 1)
    {
        if (icf->group[a] == a && next[a] != 0)
        {
            for (AtomId member = a; member != 0; member = next[member])
            {
                const uint32_t id = atoms->unit[member];
                const ImportElf* elf = &foreign->objects[id].elf;
                const Elf64_Shdr header = import_section_header(elf, sections[member]);
                String8 name = { 0 };
                import_section_name(elf, &header, &name);
                fputs(member == a ? "selected section " : "  removing identical section ", stdout);
                foreign_driver_map_object(stdout, foreign, id);
                printf(":(%.*s)\n", (int)name.length, name.pointer);
            }
        }
    }
}

// A frame losing a function loses all of that function's FDEs. Rebuild just the CIE marks for those
// frames so a CIE shared with a surviving FDE and its personality fixup are kept.
static void foreign_icf_prune(ForeignGcLinkState* state, const ForeignGcFrame* frame)
{
    const ForeignGcEdges edges = state->edges;
    const LinkAtoms* nodes = &state->graph.atoms;
    const uint32_t count = frame->current.record_count;
    for (uint32_t r = 0; r < count; r += 1)
    {
        const ForeignUnwindRecord* record = &frame->current.records[r];
        if (record->kind == FOREIGN_UNWIND_CIE || (record->kind == FOREIGN_UNWIND_FDE && state->marked.atoms[record->atom] == 0))
        {
            state->marked.atoms[frame->first_node + r] = 0;
        }
    }
    for (uint32_t r = 0; r < count; r += 1)
    {
        const AtomId node = frame->first_node + r;
        if (frame->current.records[r].kind == FOREIGN_UNWIND_FDE && state->marked.atoms[node] != 0)
        {
            state->marked.atoms[edges.targets[edges.offsets[node]]] = 1;
        }
    }
    for (uint32_t r = 0; r < count; r += 1)
    {
        const AtomId node = frame->first_node + r;
        if (state->marked.atoms[node] == 0)
        {
            memset(state->marked.fixups + nodes->fixup_begin[node], 0, (uint64_t)nodes->fixup_count[node] * sizeof(FixupId));
        }
    }
}

// Give compaction a view with the losing symbols moved to the first definition. Keep the original section
// map for pruning and the original symbol ownership for debug tombstones. Neither input table is modified.
static void foreign_icf_redirect(ForeignIcf* icf, ForeignGcLinkState* state, ForeignLink* moved)
{
    const Link* original = &icf->input->link;
    Link* link = &moved->link;
    link->atoms.unit = icf->order;
    link->symbols.atom = icf->targets;
    memcpy(link->atoms.unit, original->atoms.unit, (uint64_t)original->atoms.count * sizeof(uint32_t));
    for (AtomId a = 1; a < original->atoms.count; a += 1)
    {
        const AtomId leader = icf->group[a];
        if (leader != 0 && a != leader)
        {
            state->marked.atoms[a] = 0;
            if (original->atoms.unit[a] != original->atoms.unit[leader])
            {
                link->atoms.unit[leader] = BUSTER_LINK_UNIT_SHARED;
            }
        }
    }
    for (SymbolId s = 0; s < original->symbols.count; s += 1)
    {
        const AtomId a = original->symbols.atom[s];
        link->symbols.atom[s] = icf->group[a] != 0 ? icf->group[a] : a;
    }
    for (AtomId a = 1; a < original->atoms.count; a += 1)
    {
        const ForeignGcFrame* frame = state->frames[a];
        if (frame != 0)
        {
            foreign_icf_prune(state, frame);
        }
    }
}

ForeignLinkResult foreign_icf_fold(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, ForeignLink* moved, ForeignIcfOptions options, Arena* arena)
{
    const uint32_t count = input->link.atoms.count;
    const uint32_t blocks = 1 + input->link.fixups.count / BUSTER_FOREIGN_ICF_VERSION_BLOCK;
    ForeignIcf icf = {
        .gc = state,
        .input = input,
        .lanes = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignIcfLane, options.lanes),
        .group = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count),
        .next = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count),
        .targets = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, input->link.symbols.count),
        .versions = BUSTER_ARENA_PUSH_ARRAY(arena, String8*, blocks),
        .hashes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count),
        .order = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count),
        .slots = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, 2ull * count),
        .multiple = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, count),
    };
    ForeignLinkResult result = { 0 };
    if (icf.lanes == 0 || icf.group == 0 || icf.next == 0 || icf.targets == 0 || icf.hashes == 0 || icf.order == 0 || icf.slots == 0 || icf.multiple == 0 || icf.versions == 0)
    {
        result.error = FOREIGN_LINK_ERROR_MEMORY;
    }
    else
    {
        memset(icf.next, 0, (uint64_t)count * sizeof(AtomId));
        memset(icf.versions, 0, (uint64_t)blocks * sizeof(String8*));
        result = foreign_icf_metadata(&icf, foreign, arena);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        lane_flow_round_begin(foreign->flow, FOREIGN_FLOW_ICF, &icf, options.lanes);
        foreign_icf_lane(&icf);
        lane_flow_round_end(foreign->flow);
        if (options.print)
        {
            foreign_icf_print(&icf, foreign);
        }
        foreign_icf_redirect(&icf, state, moved);
    }
    return result;
}

ForeignLinkResult foreign_gc_link_compact(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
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

ForeignLinkResult foreign_gc_link(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
                                         const ForeignGcRoots* roots, Arena* arena, Arena* name_arena)
{
    return foreign_gc_link_compact(output, foreign, input, roots, arena, name_arena, (ForeignIcfOptions){ 0 });
}
