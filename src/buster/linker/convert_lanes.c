// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The conversion on lanes (#87): with the vector path and a resolution on more than one lane, foreign_link_build_mode
// runs its costly passes on that many lanes, and the rest on lane 0 between syncs, as the exact path runs all of them
// on the calling thread. On a link of synth's shape the passes took 25 to 31 ms on one thread (on the 7940HS): the
// global names' symbols 10 to 13 (each name's winner, its round and its name's bytes are three reads that miss),
// link_check 7 to 8, the relocations 5 to 6, the rest under 3.
//   - The objects' sections and locals (foreign_link_objects_lanes, #4273): the link's tables have room for every
//     section and local symbol of every object (foreign_link_capacity), so each lane takes the room of its objects, a
//     range of the link's order, and imports them there through a view by the vector passes
//     (foreign_link_object_vector), the objects' maps placed by lane 0 in one push. Lane 0 then moves each lane's
//     records down after those of the lanes before it (link_move_*), and each lane takes that distance off the ids its
//     records hold of one another (link_rebase_ids): the tables come out as the calling thread's pass fills them. A lane
//     that meets an object the vector passes leave to the exact path stops, and the calling thread's pass takes every
//     object, since the exact path pushes names from the link's one arena.
//   - The objects' unwind plans (foreign_link_unwind_lanes): each lane prunes its objects' frames in its scratch, and
//     copies them into its part of one push that lane 0 makes once the lanes' bytes are known.
//   - The names (foreign_link_names_lanes): each lane decides its range of the names (foreign_link_decide_name) and
//     counts what it keeps, its common symbols' atoms and its names' bytes; lane 0 places the lanes' ranges in name
//     order and pushes the names' bytes once; then each lane adds its names' atoms, names and symbols through a view of
//     the link (foreign_link_view): the columns, with each table's count and capacity those of the lane's range, and a
//     slice of the names' bytes as its names' arena. The ids and every column come out as the exact path's.
//   - The relocations (foreign_link_relocations_lanes): each object's fixups are counted first (its relocations but
//     R_X86_64_NONE's, in the sections that have atoms), and placed in object order; then each lane imports its
//     objects' relocations through a view whose fixups are the object's range. The vector reader needs room for every
//     entry of a section in the wide addends too, so each object's range of them is its entries' count: the side
//     table has gaps, which nothing reads (a wide fixup holds its addend's index), where the exact path's is dense.
//   - link_check_lanes, link.c's.
//   - The debug sections' streams and their relocations' check (linker/debug.c), after lane 0's plan, each lane taking
//     items; then their strings merged (linker/debug_strings.c).
// A view's counts must end where they were placed to end; one that doesn't fails the conversion (which no input the
// exact path takes can make) rather than leave a gap among the fixups. Each lane's first failure is the smallest name or
// object of its range, and the lanes' smallest is the one reported, as the exact path reports its first.
//
// linker/convert.c includes this file before foreign_link_build_mode.

// A view of `link`: its columns, with one table's count and capacity set by the caller.
static Link foreign_link_view(const Link* link)
{
    return *link;
}

#define BUSTER_FOREIGN_RELOC_SLICE_MIN 16384

typedef struct ForeignRelocTask ForeignRelocTask;
struct ForeignRelocTask
{
    uint32_t object;
    uint32_t reloc_begin;
    uint32_t reloc_end;
    uint32_t slice_index;
    uint32_t slice_total;
    uint64_t entry_begin;
    uint64_t entry_end;
    uint64_t fixup_begin;
    uint64_t fixup_count;
    uint64_t fixup_actual;
    uint64_t wide_begin;
    uint64_t wide_count;
    uint64_t wide_actual;
    uint64_t first_offset;
    uint64_t last_end;
    bool slice_failed;
};

// What the conversion's lanes share: the steps' state (lane 0's, between syncs), and the passes'.
typedef struct ForeignLinkLanes ForeignLinkLanes;
struct ForeignLinkLanes
{
    ForeignLinkBuild* build;
    ForeignLinkName* decisions;
    // Each lane's range's counts and first failure, then its bases.
    uint64_t kept[BUSTER_LANE_MAX_COUNT];
    uint64_t commons[BUSTER_LANE_MAX_COUNT];
    uint32_t failed_at[BUSTER_LANE_MAX_COUNT];
    uint32_t failed_reloc[BUSTER_LANE_MAX_COUNT];
    ForeignLinkError failure[BUSTER_LANE_MAX_COUNT];
    ImportResult import_failure[BUSTER_LANE_MAX_COUNT];
    uint64_t name_base[BUSTER_LANE_MAX_COUNT];
    uint64_t symbol_base[BUSTER_LANE_MAX_COUNT];
    uint64_t atom_base[BUSTER_LANE_MAX_COUNT];
    // The objects' pass (foreign_link_objects_lanes): each lane's cost, room, base, old base, added/moved counts, and refusal flags.
    uint64_t* object_costs;
    LinkCapacity object_room[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_base[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_old_base[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_added[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_moved[BUSTER_LANE_MAX_COUNT];
    bool object_refused[BUSTER_LANE_MAX_COUNT];
    bool object_named[BUSTER_LANE_MAX_COUNT];
    bool objects_serial;
    // The unwind plans' pass (foreign_link_unwind_lanes): prefix costs, the bytes each lane's frames take in the link's
    // arena, where they go, and each lane's first failure.
    uint64_t* unwind_costs;
    uint64_t unwind_bytes[BUSTER_LANE_MAX_COUNT];
    uint8_t* unwind_base[BUSTER_LANE_MAX_COUNT];
    ForeignLinkResult unwind_failure[BUSTER_LANE_MAX_COUNT];
    // Cost-balanced and slice-sharded relocation tasks (foreign_link_relocations_lanes).
    ForeignRelocTask* reloc_tasks;
    uint64_t* reloc_costs;
    uint64_t* reloc_obj_bytes;
    uint32_t reloc_task_count;
    uint64_t reloc_fixup_end;
    uint64_t reloc_wide_end;
    // Bound sections' compact atom-merge map across lanes.
    AtomId* bounds_merged;
    uint64_t* bounds_bases;
    uint32_t bounds_min_old;
    uint32_t bounds_max_old;
    ForeignLinkBoundCopy* bounds_copies;
    uint32_t bounds_copy_count;
    uint64_t bounds_copy_bytes;
    // Parallel copy-relocation marking bitmap and fused check state.
    SymbolId global_sym_begin;
    SymbolId lane_min_local_special[BUSTER_LANE_MAX_COUNT];
    SymbolId lane_max_local_special[BUSTER_LANE_MAX_COUNT];
    SymbolId lane_min_global_special[BUSTER_LANE_MAX_COUNT];
    SymbolId lane_max_global_special[BUSTER_LANE_MAX_COUNT];
    SymbolId min_special_sym;
    SymbolId max_special_sym;
    SymbolId min_local_special;
    SymbolId max_local_special;
    SymbolId min_global_special;
    SymbolId max_global_special;
    uint32_t* special_bits;
    uint32_t* shared_func_bits;
    ImportFixupObjSpecial* reloc_obj_special;
    uint8_t* reloc_obj_special_state;
    bool prepare_ok;
    bool sym_check_failed[BUSTER_LANE_MAX_COUNT];
    bool reloc_checked[BUSTER_LANE_MAX_COUNT];
    bool reloc_all_checked;
    bool check_skipped;
    uint32_t* copied;
    uint64_t copied_words;
    // Parallel dynamic export mark/collect buffers.
    uint8_t* export_marked;
    uint64_t* canonical_bits;
    SymbolId* exports;
    uint16_t* export_versions;
    uint64_t export_marked_any[BUSTER_LANE_MAX_COUNT];
    uint32_t export_counts[BUSTER_LANE_MAX_COUNT];
    // For each undefined symbol, the ordinal of its first typed reference.
    ForeignUntypedUndefs lane_untyped[BUSTER_LANE_MAX_COUNT];
    ForeignUntypedUndefs untyped;
    uint32_t first_typed_small[8];
    uint32_t* first_typed;
    // The debug sections' plan, when the output keeps them (linker/debug.c).
    ForeignDebugPlan debug_plan;
    bool debug;
};

// Whether every lane goes on: lane 0 decides from the conversion's result and every lane gets its answer. Only lane 0
// reads the result: it writes it in the steps it takes alone, and another lane's read before the broadcast's barrier
// would race with those writes, though the broadcast only keeps lane 0's answer.
static bool foreign_link_lanes_proceed(ForeignLinkLanes* state)
{
    const bool proceed = lane_index() == 0 && state->build->result.error == FOREIGN_LINK_ERROR_NONE;
    return lane_broadcast(proceed, 0) != 0;
}

// The global names' symbols on lanes (see the file's comment). Every lane calls it; lane 0 sets build->result.
static void foreign_link_names_lanes(ForeignLinkLanes* state)
{
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const ForeignNames* names = &foreign->names;
    const Range64 range = lane_range(names->count);
    uint64_t kept = 0;
    uint64_t commons = 0;
    uint32_t failed_at = UINT32_MAX;
    ForeignLinkError failure = FOREIGN_LINK_ERROR_NONE;
    for (uint64_t at = range.begin; failed_at == UINT32_MAX && at < range.end; at += 1)
    {
        if (at + 16 < range.end)
        {
            const uint32_t pf = (uint32_t)names->order[at + 16];
            __builtin_prefetch(&names->resolution[pf], 0, 3);
            __builtin_prefetch(&names->winner[pf], 0, 3);
            __builtin_prefetch(&names->visibility[pf], 0, 3);
            __builtin_prefetch(&names->flags[pf], 0, 3);
            __builtin_prefetch(&names->definitions[pf], 0, 3);
        }
        const uint32_t name = (uint32_t)names->order[at];
        const ForeignLinkName decision = foreign_link_decide_name(output, foreign, build->required, &build->bounds, build->kind, build->defer_undefined, (uint32_t)name);
        state->decisions[at] = decision;
        kept += decision.kept ? 1 : 0;
        commons += decision.kept && decision.common_class != 0 ? 1 : 0;
        failed_at = decision.error != FOREIGN_LINK_ERROR_NONE ? (uint32_t)at : failed_at;
        failure = decision.error;
    }
    state->kept[lane] = kept;
    state->commons[lane] = commons;
    state->failed_at[lane] = failed_at;
    state->failure[lane] = failure;
    lane_sync();
    if (lane == 0)
    {
        // The first failure in name order, else each lane's place: its names, symbols and common atoms after the lanes
        // before it. Global names borrow mapped input bytes without copying into name_arena (#4273).
        uint32_t first = UINT32_MAX;
        uint64_t name_at = output->link.names.count;
        uint64_t symbol_at = output->link.symbols.count;
        uint64_t atom_at = output->link.atoms.count;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            if (state->failed_at[other] < first)
            {
                first = state->failed_at[other];
                build->result.error = state->failure[other];
                foreign_link_name_failure(&build->result, build->foreign, (uint32_t)names->order[first], &state->decisions[first]);
            }
            state->name_base[other] = name_at;
            state->symbol_base[other] = symbol_at;
            state->atom_base[other] = atom_at;
            name_at += state->kept[other];
            symbol_at += state->kept[other];
            atom_at += state->commons[other];
        }
        const bool fits = name_at <= output->link.names.capacity && symbol_at <= output->link.symbols.capacity && atom_at <= output->link.atoms.capacity;
        build->result.error = first == UINT32_MAX && !fits ? FOREIGN_LINK_ERROR_LINK : build->result.error;
    }
    if (foreign_link_lanes_proceed(state))
    {
        Link view = foreign_link_view(&output->link);
        view.name_arena = 0;
        view.names.count = (uint32_t)state->name_base[lane];
        view.names.capacity = (uint32_t)(state->name_base[lane] + state->kept[lane]);
        view.symbols.count = (uint32_t)state->symbol_base[lane];
        view.symbols.capacity = (uint32_t)(state->symbol_base[lane] + state->kept[lane]);
        view.atoms.count = (uint32_t)state->atom_base[lane];
        view.atoms.capacity = (uint32_t)(state->atom_base[lane] + state->commons[lane]);
        ForeignUntypedUndefs lane_untyped = { .min_sym = UINT32_MAX };
        failed_at = UINT32_MAX;
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            if (at + 16 < range.end)
            {
                const uint32_t pf = (uint32_t)names->order[at + 16];
                __builtin_prefetch(&names->bytes[pf], 0, 3);
                __builtin_prefetch(&names->length[pf], 0, 3);
                __builtin_prefetch(&names->hash[pf], 0, 3);
                __builtin_prefetch(&output->names[pf], 1, 3);
                const AtomId pf_atom = state->decisions[at + 16].atom;
                if (pf_atom != 0)
                {
                    __builtin_prefetch(&output->link.atoms.size[pf_atom], 0, 3);
                    __builtin_prefetch(&output->link.atoms.class[pf_atom], 0, 3);
                }
            }
            const uint32_t name = (uint32_t)names->order[at];
            const ForeignLinkName* decision = &state->decisions[at];
            const bool added = !decision->kept || foreign_link_add_name(&view, output, foreign, (uint32_t)name, decision) == FOREIGN_LINK_ERROR_NONE;
            if (decision->kept && added && decision->source == BUSTER_LINK_SOURCE_NONE &&
                (decision->flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_NOTYPE)
            {
                foreign_link_record_untyped(&lane_untyped, output->names[name]);
            }
            failed_at = !added && failed_at == UINT32_MAX ? (uint32_t)at : failed_at;
        }
        state->lane_untyped[lane] = lane_untyped;
        const bool placed = view.names.count == view.names.capacity && view.symbols.count == view.symbols.capacity && view.atoms.count == view.atoms.capacity;
        state->failed_at[lane] = failed_at == UINT32_MAX && !placed ? (uint32_t)range.begin : failed_at;
    }
    lane_sync();
    if (lane == 0 && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        uint32_t first = UINT32_MAX;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            first = state->failed_at[other] < first ? state->failed_at[other] : first;
        }
        if (first != UINT32_MAX)
        {
            build->result.error = FOREIGN_LINK_ERROR_LINK;
            const uint32_t name = (uint32_t)names->order[first];
            build->result.name = name + 1;
            build->result.object = state->decisions[first].object;
        }
        else
        {
            output->link.names.count = (uint32_t)(state->name_base[lanes - 1] + state->kept[lanes - 1]);
            output->link.symbols.count = (uint32_t)(state->symbol_base[lanes - 1] + state->kept[lanes - 1]);
            output->link.atoms.count = (uint32_t)(state->atom_base[lanes - 1] + state->commons[lanes - 1]);
            ForeignUntypedUndefs total_untyped = { .min_sym = UINT32_MAX };
            for (uint32_t other = 0; other < lanes; other += 1)
            {
                const ForeignUntypedUndefs* lu = &state->lane_untyped[other];
                if (lu->count != 0)
                {
                    const uint32_t copy_n = lu->count < 8 ? lu->count : 8;
                    for (uint32_t k = 0; k < copy_n && total_untyped.count + k < 8; k += 1)
                    {
                        total_untyped.syms[total_untyped.count + k] = lu->syms[k];
                    }
                    total_untyped.count += lu->count;
                    if (lu->min_sym < total_untyped.min_sym)
                    {
                        total_untyped.min_sym = lu->min_sym;
                    }
                    if (lu->max_sym > total_untyped.max_sym)
                    {
                        total_untyped.max_sym = lu->max_sym;
                    }
                }
            }
            state->untyped = total_untyped;
            state->first_typed = 0;
            if (total_untyped.count != 0 && total_untyped.count <= 8)
            {
                for (uint32_t k = 0; k < total_untyped.count; k += 1)
                {
                    state->first_typed_small[k] = UINT32_MAX;
                }
            }
            else if (total_untyped.count > 8)
            {
                const uint64_t span = (uint64_t)(total_untyped.max_sym - total_untyped.min_sym) + 1;
                state->first_typed = BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint32_t, span);
                if (state->first_typed == 0)
                {
                    build->result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
            }
        }
    }
}

// Map each lane's objects, then apply the first typed references to each lane's output symbols.
static void foreign_link_maps_lanes(ForeignLinkLanes* state)
{
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const ForeignUntypedUndefs* untyped = &state->untyped;
    if (untyped->count == 0)
    {
        const Range64 range = lane_range(foreign->object_count > 1 ? foreign->object_count - 1 : 0);
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            foreign_link_map_object(output, foreign, (uint32_t)at + 1, 0, untyped);
        }
        lane_sync();
    }
    else if (untyped->count <= 8)
    {
        const Range64 range = lane_range(foreign->object_count > 1 ? foreign->object_count - 1 : 0);
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            foreign_link_map_object(output, foreign, (uint32_t)at + 1, state->first_typed_small, untyped);
        }
        lane_sync();
        if (lane_index() == 0)
        {
            for (uint32_t k = 0; k < untyped->count; k += 1)
            {
                const uint32_t reference = state->first_typed_small[k];
                if (reference != UINT32_MAX)
                {
                    const ForeignRound* round = foreign_symbol_round(foreign, reference);
                    output->link.symbols.flags[untyped->syms[k]] |= ELF64_ST_TYPE(round->symbols.info[reference - round->first_symbol]);
                }
            }
        }
        lane_sync();
    }
    else
    {
        uint32_t* first_typed = state->first_typed;
        const SymbolId min_sym = untyped->min_sym;
        const uint64_t span = (uint64_t)(untyped->max_sym - min_sym) + 1;
        const Range64 span_range = lane_range(span);
        for (uint64_t idx = span_range.begin; idx < span_range.end; idx += 1)
        {
            first_typed[idx] = UINT32_MAX;
        }
        lane_sync();
        const Range64 range = lane_range(foreign->object_count > 1 ? foreign->object_count - 1 : 0);
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            foreign_link_map_object(output, foreign, (uint32_t)at + 1, first_typed, untyped);
        }
        lane_sync();
        for (uint64_t idx = span_range.begin; idx < span_range.end; idx += 1)
        {
            const uint32_t reference = first_typed[idx];
            if (reference != UINT32_MAX)
            {
                const ForeignRound* round = foreign_symbol_round(foreign, reference);
                output->link.symbols.flags[min_sym + (SymbolId)idx] |= ELF64_ST_TYPE(round->symbols.info[reference - round->first_symbol]);
            }
        }
        lane_sync();
    }
}

static bool foreign_link_reloc_splittable(const ForeignLink* output, const ForeignObject* input, uint32_t id, uint32_t target, uint64_t size, const uint8_t* duplicate, uint32_t lanes,
                                          uint32_t* slices_out, uint64_t* entries_out)
{
    const uint64_t entries = size / sizeof(Elf64_Rela);
    const AtomId atom = entries >= BUSTER_FOREIGN_RELOC_SLICE_MIN && target < input->elf.section_count ? output->objects[id].section_atoms[target] : 0;
    const bool ok = lanes > 1 && atom != 0 && output->link.atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED &&
                    input->symbols.section != 0 && output->link.atoms.bytes[atom] != 0 && duplicate[target] <= 1 &&
                    (output->unwind == 0 || foreign_link_unwind(output, id, target) == 0);
    if (ok)
    {
        const uint64_t split = entries / BUSTER_FOREIGN_RELOC_SLICE_MIN;
        *slices_out = split > lanes ? lanes : (uint32_t)split;
        *entries_out = entries;
    }
    return ok;
}

static bool foreign_link_build_reloc_tasks(ForeignLinkLanes* state, uint32_t lanes)
{
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const uint32_t objects = foreign->object_count;
    uint64_t total_reloc_bytes = 0;
    uint64_t max_reloc_bytes = 0;
    uint32_t object_tasks = 0;
    for (uint32_t id = 1; id < objects; id += 1)
    {
        const ForeignObject* input = &foreign->objects[id];
        if (input->library == 0)
        {
            const uint64_t bytes = lanes > 1 ? state->reloc_obj_bytes[id] : input->relocation_bytes;
            total_reloc_bytes += bytes;
            if (bytes > max_reloc_bytes)
            {
                max_reloc_bytes = bytes;
            }
            object_tasks += 1;
        }
    }
    const uint64_t slice_bytes = (uint64_t)BUSTER_FOREIGN_RELOC_SLICE_MIN * sizeof(Elf64_Rela);
    const uint64_t total_entries = total_reloc_bytes / sizeof(Elf64_Rela);
    const uint64_t target_entries = total_entries / ((uint64_t)lanes * 8) > 4096 ? total_entries / ((uint64_t)lanes * 8) : 4096;
    const uint64_t target_bytes = target_entries * sizeof(Elf64_Rela);
    const uint64_t split_threshold = target_bytes < slice_bytes ? target_bytes : slice_bytes;
    bool memory_ok = true;
    uint32_t task_count = 0;
    if (lanes <= 1 || max_reloc_bytes <= split_threshold)
    {
        state->reloc_task_count = object_tasks;
        state->reloc_tasks = object_tasks != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, ForeignRelocTask, object_tasks) : 0;
        state->reloc_costs = object_tasks != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, object_tasks) : 0;
        memory_ok = object_tasks == 0 || (state->reloc_tasks != 0 && state->reloc_costs != 0);
        if (memory_ok && object_tasks != 0)
        {
            uint32_t at = 0;
            uint64_t cost_sum = 0;
            const bool has_unwind = output->unwind != 0;
            for (uint32_t id = 1; id < objects; id += 1)
            {
                const ForeignObject* input = &foreign->objects[id];
                if (input->library != 0)
                {
                    continue;
                }
                uint64_t entries = 0;
                if (lanes > 1)
                {
                    entries = state->reloc_obj_bytes[id] / sizeof(Elf64_Rela);
                }
                else
                {
                    const ImportObject* object = &output->objects[id];
                    for (uint32_t r = 0; r < input->relocation_count; r += 1)
                    {
                        const uint32_t target = input->reloc_targets[r];
                        const AtomId atom = target < input->elf.section_count ? object->section_atoms[target] : 0;
                        if (atom != 0 && output->link.atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED)
                        {
                            if (has_unwind && foreign_link_unwind(output, id, target) != 0)
                            {
                                const Elf64_Shdr header = import_section_header(&input->elf, input->relocations[r]);
                                entries += foreign_link_relocation_bytes(output, input, id, &header).length / sizeof(Elf64_Rela);
                            }
                            else
                            {
                                entries += input->reloc_sizes[r] / sizeof(Elf64_Rela);
                            }
                        }
                    }
                }
                state->reloc_tasks[at] = (ForeignRelocTask){
                    .object = id,
                    .reloc_begin = 0,
                    .reloc_end = input->relocation_count,
                    .fixup_count = entries,
                    .wide_count = entries,
                };
                cost_sum += entries + 1;
                state->reloc_costs[at] = cost_sum;
                at += 1;
            }
        }
    }
    else
    {
        const bool has_unwind = output->unwind != 0;
        for (uint32_t pass = 0; memory_ok && pass < 2; pass += 1)
        {
            uint32_t at = 0;
            uint64_t cost_sum = 0;
            for (uint32_t id = 1; memory_ok && id < objects; id += 1)
            {
                const ForeignObject* input = &foreign->objects[id];
                if (input->library != 0)
                {
                    continue;
                }
                const uint64_t obj_bytes = state->reloc_obj_bytes[id];
                if (obj_bytes <= split_threshold)
                {
                    const uint64_t entries = obj_bytes / sizeof(Elf64_Rela);
                    if (pass == 1)
                    {
                        state->reloc_tasks[at] = (ForeignRelocTask){
                            .object = id,
                            .reloc_begin = 0,
                            .reloc_end = input->relocation_count,
                            .fixup_count = entries,
                            .wide_count = entries,
                        };
                        cost_sum += entries + 1;
                        state->reloc_costs[at] = cost_sum;
                    }
                    at += 1;
                }
                else
                {
                    const ImportObject* object = &output->objects[id];
                    Scratch scratch = scratch_begin(build->scratch.arena);
                    uint8_t* duplicate = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)input->elf.section_count + 1);
                    uint32_t* last_reloc = duplicate != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)input->elf.section_count + 1) : 0;
                    if (last_reloc == 0)
                    {
                        memory_ok = false;
                    }
                    else
                    {
                        memset(duplicate, 0, input->elf.section_count);
                        memset(last_reloc, 0, input->elf.section_count * sizeof(*last_reloc));
                        for (uint32_t r = 0; r < input->relocation_count; r += 1)
                        {
                            const uint32_t target = input->reloc_targets[r];
                            const AtomId atom = target < input->elf.section_count ? object->section_atoms[target] : 0;
                            if (atom != 0 && output->link.atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED)
                            {
                                duplicate[target] += duplicate[target] < 2 ? 1 : 0;
                                last_reloc[target] = r;
                            }
                        }
                        uint32_t run_begin = 0;
                        uint64_t run_entries = 0;
                        uint32_t active_max_last = 0;
                        for (uint32_t r = 0; r < input->relocation_count; r += 1)
                        {
                            const uint32_t target = input->reloc_targets[r];
                            const AtomId atom = target < input->elf.section_count ? object->section_atoms[target] : 0;
                            if (atom == 0 || output->link.atoms.unit[atom] == BUSTER_LINK_UNIT_SHARED)
                            {
                                continue;
                            }
                            const uint64_t size = (has_unwind && foreign_link_unwind(output, id, target) != 0) ?
                                                      foreign_link_relocation_bytes(output, input, id, &(const Elf64_Shdr){ .sh_info = target, .sh_size = input->reloc_sizes[r], .sh_offset = import_section_header(&input->elf, input->relocations[r]).sh_offset }).length :
                                                      input->reloc_sizes[r];
                            uint32_t slices = 0;
                            uint64_t entries = 0;
                            if (r >= active_max_last && foreign_link_reloc_splittable(output, input, id, target, size, duplicate, lanes, &slices, &entries) && slices > 1)
                            {
                                if (r > run_begin)
                                {
                                    if (pass == 1)
                                    {
                                        state->reloc_tasks[at] = (ForeignRelocTask){
                                            .object = id,
                                            .reloc_begin = run_begin,
                                            .reloc_end = r,
                                            .fixup_count = run_entries,
                                            .wide_count = run_entries,
                                        };
                                        cost_sum += run_entries + 1;
                                        state->reloc_costs[at] = cost_sum;
                                    }
                                    at += 1;
                                }
                                for (uint32_t s = 0; s < slices; s += 1)
                                {
                                    const uint64_t entry_begin = (entries * s) / slices;
                                    const uint64_t entry_end = (entries * (s + 1)) / slices;
                                    const uint64_t slice_entries = entry_end - entry_begin;
                                    if (pass == 1)
                                    {
                                        state->reloc_tasks[at] = (ForeignRelocTask){
                                            .object = id,
                                            .reloc_begin = r,
                                            .reloc_end = r + 1,
                                            .slice_index = s,
                                            .slice_total = slices,
                                            .entry_begin = entry_begin,
                                            .entry_end = entry_end,
                                            .fixup_count = slice_entries,
                                            .wide_count = slice_entries,
                                        };
                                        cost_sum += slice_entries + 1;
                                        state->reloc_costs[at] = cost_sum;
                                    }
                                    at += 1;
                                }
                                run_begin = r + 1;
                                run_entries = 0;
                                active_max_last = r + 1;
                            }
                            else
                            {
                                run_entries += size / sizeof(Elf64_Rela);
                                if (last_reloc[target] > active_max_last)
                                {
                                    active_max_last = last_reloc[target];
                                }
                                if (run_entries >= target_entries && r + 1 < input->relocation_count && r >= active_max_last)
                                {
                                    if (pass == 1)
                                    {
                                        state->reloc_tasks[at] = (ForeignRelocTask){
                                            .object = id,
                                            .reloc_begin = run_begin,
                                            .reloc_end = r + 1,
                                            .fixup_count = run_entries,
                                            .wide_count = run_entries,
                                        };
                                        cost_sum += run_entries + 1;
                                        state->reloc_costs[at] = cost_sum;
                                    }
                                    at += 1;
                                    run_begin = r + 1;
                                    run_entries = 0;
                                    active_max_last = r + 1;
                                }
                            }
                        }
                        if (run_begin < input->relocation_count)
                        {
                            if (pass == 1)
                            {
                                state->reloc_tasks[at] = (ForeignRelocTask){
                                    .object = id,
                                    .reloc_begin = run_begin,
                                    .reloc_end = input->relocation_count,
                                    .fixup_count = run_entries,
                                    .wide_count = run_entries,
                                };
                                cost_sum += run_entries + 1;
                                state->reloc_costs[at] = cost_sum;
                            }
                            at += 1;
                        }
                    }
                    scratch_end(scratch);
                }
            }
            if (pass == 0 && memory_ok)
            {
                task_count = at;
                state->reloc_task_count = task_count;
                state->reloc_tasks = task_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, ForeignRelocTask, task_count) : 0;
                state->reloc_costs = task_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, task_count) : 0;
                memory_ok = task_count == 0 || (state->reloc_tasks != 0 && state->reloc_costs != 0);
            }
        }
    }
    return memory_ok;
}

// The relocations on lanes (see the file's comment). Every lane calls it; lane 0 sets build->result.
static void foreign_link_relocations_lanes(ForeignLinkLanes* state)
{
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    if (lanes > 1)
    {
        const bool has_unwind = output->unwind != 0;
        const Range64 obj_range = lane_range(foreign->object_count > 1 ? foreign->object_count - 1 : 0);
        for (uint64_t at = obj_range.begin; at < obj_range.end; at += 1)
        {
            const uint32_t id = (uint32_t)at + 1;
            const ForeignObject* input = &foreign->objects[id];
            uint64_t bytes = 0;
            if (input->library == 0 && input->relocation_count != 0)
            {
                const ImportObject* object = &output->objects[id];
                for (uint32_t r = 0; r < input->relocation_count; r += 1)
                {
                    const uint32_t target = input->reloc_targets[r];
                    const AtomId atom = target < input->elf.section_count ? object->section_atoms[target] : 0;
                    if (atom != 0 && output->link.atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED)
                    {
                        if (has_unwind && foreign_link_unwind(output, id, target) != 0)
                        {
                            const Elf64_Shdr header = import_section_header(&input->elf, input->relocations[r]);
                            bytes += foreign_link_relocation_bytes(output, input, id, &header).length;
                        }
                        else
                        {
                            bytes += input->reloc_sizes[r];
                        }
                    }
                }
            }
            state->reloc_obj_bytes[id] = bytes;
        }
    }
    bool sym_ok = state->prepare_ok;
    SymbolId lane_min_local = UINT32_MAX;
    SymbolId lane_max_local = 0;
    SymbolId lane_min_global = UINT32_MAX;
    SymbolId lane_max_global = 0;
    if (state->prepare_ok)
    {
        if (state->copied != 0)
        {
            const Range64 wr = lane_range(state->copied_words);
            if (wr.begin < wr.end)
            {
                memset(state->copied + wr.begin, 0, (wr.end - wr.begin) * sizeof(*state->copied));
            }
        }
        const uint64_t qwords = ((uint64_t)output->link.symbols.count + 63) / 64;
        const Range64 qr = lane_range(qwords);
        if (qr.begin < qr.end)
        {
            bool globals_nonlocal = true;
            const LinkError sym_err = link_check_symbols_and_mark_special(&output->link, state->special_bits, state->shared_func_bits, qr.begin, qr.end,
                                                                          state->global_sym_begin, &globals_nonlocal,
                                                                          &lane_min_local, &lane_max_local, &lane_min_global, &lane_max_global);
            sym_ok = sym_err == LINK_ERROR_NONE && globals_nonlocal;
        }
    }
    state->sym_check_failed[lane] = !sym_ok;
    state->lane_min_local_special[lane] = lane_min_local;
    state->lane_max_local_special[lane] = lane_max_local;
    state->lane_min_global_special[lane] = lane_min_global;
    state->lane_max_global_special[lane] = lane_max_global;
    lane_sync();
    if (lane == 0)
    {
        SymbolId min_local = UINT32_MAX;
        SymbolId max_local = 0;
        SymbolId min_global = UINT32_MAX;
        SymbolId max_global = 0;
        for (uint32_t l = 0; l < lanes; l += 1)
        {
            if (state->lane_min_local_special[l] < min_local)
            {
                min_local = state->lane_min_local_special[l];
            }
            if (state->lane_max_local_special[l] > max_local)
            {
                max_local = state->lane_max_local_special[l];
            }
            if (state->lane_min_global_special[l] < min_global)
            {
                min_global = state->lane_min_global_special[l];
            }
            if (state->lane_max_global_special[l] > max_global)
            {
                max_global = state->lane_max_global_special[l];
            }
        }
        state->min_local_special = min_local;
        state->max_local_special = max_local;
        state->min_global_special = min_global;
        state->max_global_special = max_global;
        state->min_special_sym = min_local < min_global ? min_local : min_global;
        state->max_special_sym = max_local > max_global ? max_local : max_global;
        if (!foreign_link_build_reloc_tasks(state, lanes))
        {
            build->result.error = FOREIGN_LINK_ERROR_MEMORY;
        }
        else
        {
            uint64_t fixup_at = 1;
            uint64_t wide_at = 1;
            for (uint32_t t = 0; t < state->reloc_task_count; t += 1)
            {
                state->reloc_tasks[t].fixup_begin = fixup_at;
                state->reloc_tasks[t].wide_begin = wide_at;
                fixup_at += state->reloc_tasks[t].fixup_count;
                wide_at += state->reloc_tasks[t].wide_count;
            }
            state->reloc_fixup_end = fixup_at;
            state->reloc_wide_end = wide_at;
            const uint64_t bound_entries = foreign_link_bound_relocation_entries(output, foreign, &build->bounds);
            const uint64_t total_fixups = (fixup_at - 1) + bound_entries;
            const uint64_t total_wide = (wide_at - 1) + bound_entries;
            if (total_fixups >= UINT32_MAX || total_wide >= UINT32_MAX)
            {
                build->result.error = FOREIGN_LINK_ERROR_CAPACITY;
            }
            else if (!link_reserve_fixups(&output->link, build->arena, (uint32_t)total_fixups, (uint32_t)total_wide, build->options.relink || build->options.emit_relocs))
            {
                build->result.error = FOREIGN_LINK_ERROR_MEMORY;
            }
        }
    }
    bool lane_checked = state->prepare_ok;
    if (foreign_link_lanes_proceed(state) && state->reloc_task_count != 0)
    {
        ForeignLink view_output = *output;
        Link* view = &view_output.link;
        uint32_t failed_at = UINT32_MAX;
        uint32_t failed_reloc = UINT32_MAX;
        ImportResult failure = { 0 };
        const __m512i kinds = import_kind_table();
        const ImportFixupCheck check = {
            .special_bits = state->special_bits,
            .shared_func_bits = state->shared_func_bits,
            .sym_flags = output->link.symbols.flags,
            .sym_source = output->link.symbols.source,
            .copied = state->copied,
            .min_special_sym = state->min_special_sym,
            .max_special_sym = state->max_special_sym,
            .min_local_special = state->min_local_special,
            .max_local_special = state->max_local_special,
            .min_global_special = state->min_global_special,
            .max_global_special = state->max_global_special,
            .obj_special_count = 9,
            .atomic_copied = true,
        };
        const ImportFixupCheck* active_check = state->prepare_ok ? &check : 0;
        uint32_t cached_obj = 0;
        ImportFixupCheck cached_check = check;
        Scratch scratch = scratch_begin(0);
        for (uint64_t t = lane_take(state->reloc_task_count); t < state->reloc_task_count; t = lane_take(state->reloc_task_count))
        {
            ForeignRelocTask* task = &state->reloc_tasks[t];
            if (task->object < failed_at || (task->object == failed_at && task->reloc_begin < failed_reloc))
            {
                if (active_check != 0 && cached_obj != task->object)
                {
                    const uint32_t obj = task->object;
                    if (state->reloc_obj_special_state != 0 && __atomic_load_n(&state->reloc_obj_special_state[obj], __ATOMIC_ACQUIRE) == 2)
                    {
                        const ImportFixupObjSpecial* sp = &state->reloc_obj_special[obj];
                        cached_check = check;
                        cached_check.obj_special_count = sp->count;
                        cached_check.obj_special_shared_func = sp->shared_func;
                        cached_check.obj_special_scanned = 1;
                        for (uint32_t k = 0; k < 8; k += 1)
                        {
                            cached_check.obj_special_sym[k] = sp->sym[k];
                        }
                    }
                    else
                    {
                        const ForeignObject* c_in = &foreign->objects[obj];
                        const ImportObject* c_obj = &output->objects[obj];
                        import_fixup_check_for_object(active_check, c_obj->symbols, c_in->first_global, c_in->symbols.count, &cached_check);
                        uint8_t expected = 0;
                        if (state->reloc_obj_special_state != 0 &&
                            __atomic_compare_exchange_n(&state->reloc_obj_special_state[obj], &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
                        {
                            ImportFixupObjSpecial* sp = &state->reloc_obj_special[obj];
                            sp->count = (uint8_t)cached_check.obj_special_count;
                            sp->shared_func = cached_check.obj_special_shared_func;
                            for (uint32_t k = 0; k < 8; k += 1)
                            {
                                sp->sym[k] = cached_check.obj_special_sym[k];
                            }
                            __atomic_store_n(&state->reloc_obj_special_state[obj], 2, __ATOMIC_RELEASE);
                        }
                    }
                    cached_obj = obj;
                }
                const ImportFixupCheck* task_check = active_check != 0 ? &cached_check : 0;
                if (task->slice_total > 1)
                {
                    const ForeignObject* input = &foreign->objects[task->object];
                    const ImportObject* object = &output->objects[task->object];
                    const uint32_t section = input->relocations[task->reloc_begin];
                    const Elf64_Shdr header = import_section_header(&input->elf, section);
                    const AtomId atom = object->section_atoms[header.sh_info];
                    const String8 all = import_section_bytes(&input->elf, &header);
                    const uint64_t slice_count = task->entry_end - task->entry_begin;
                    const String8 slice = {
                        .pointer = all.pointer + task->entry_begin * sizeof(Elf64_Rela),
                        .length = slice_count * sizeof(Elf64_Rela),
                    };
                    const ImportResult unwound = output->unwind != 0 ? foreign_link_unwind_references(output, foreign, task->object, section, slice) : (ImportResult){ 0 };
                    if (unwound.error == IMPORT_ERROR_NONE && atom != 0 && output->link.atoms.bytes[atom] != 0)
                    {
                        const ImportFixupColumns columns = {
                            .offset = output->link.fixups.offset + task->fixup_begin,
                            .target = output->link.fixups.target + task->fixup_begin,
                            .addend = output->link.fixups.addend + task->fixup_begin,
                            .kind = output->link.fixups.kind + task->fixup_begin,
                            .elf_type = output->link.fixups.elf_type != 0 ? output->link.fixups.elf_type + task->fixup_begin : 0,
                            .wide_addends = output->link.fixups.wide_addends + task->wide_begin,
                            .wide_base = (uint32_t)task->wide_begin,
                        };
                        const ImportFixupCheck* slice_check = task_check != 0 && output->link.atoms.unit[atom] == task->object ? task_check : 0;
                        const ImportVectorFixups stored = import_vector_fixups(&columns, slice.pointer, slice_count, output->link.atoms.size[atom],
                                                                               output->link.atoms.bytes[atom], object->symbols, input->symbols.count, 0, kinds, slice_check);
                        if (stored.failed == 0 && stored.unordered == 0 && stored.missing == 0 && stored.added <= task->fixup_count && stored.wide <= task->wide_count)
                        {
                            if (active_check != 0 && (slice_check == 0 || stored.binding_failed != 0))
                            {
                                lane_checked = false;
                            }
                            task->fixup_actual = stored.added;
                            task->wide_actual = stored.wide;
                            if (stored.added != 0)
                            {
                                task->first_offset = output->link.fixups.offset[task->fixup_begin];
                                const uint64_t last_idx = task->fixup_begin + stored.added - 1;
                                const uint8_t last_kind = output->link.fixups.kind[last_idx] & BUSTER_LINK_FIXUP_KIND;
                                task->last_end = (uint64_t)output->link.fixups.offset[last_idx] + link_fixup_kinds[last_kind].width;
                            }
                        }
                        else
                        {
                            task->slice_failed = true;
                        }
                    }
                    else
                    {
                        task->slice_failed = true;
                    }
                }
                else
                {
                    view->fixups.count = (uint32_t)task->fixup_begin;
                    view->fixups.capacity = (uint32_t)(task->fixup_begin + task->fixup_count);
                    view->fixups.wide_count = (uint32_t)task->wide_begin;
                    view->fixups.wide_capacity = (uint32_t)(task->wide_begin + task->wide_count);
                    view->error = LINK_ERROR_NONE;
                    bool task_checked = false;
                    const ImportResult imported = foreign_link_relocations_range_checked(&view_output, foreign, task->object, task->reloc_begin, task->reloc_end,
                                                                                         task_check, &task_checked, scratch.arena);
                    const bool placed = imported.error == IMPORT_ERROR_NONE && view->fixups.count <= view->fixups.capacity &&
                                        view->fixups.wide_count <= view->fixups.wide_capacity;
                    if (imported.error != IMPORT_ERROR_NONE || !placed)
                    {
                        failed_at = task->object;
                        failed_reloc = task->reloc_begin;
                        failure = imported.error != IMPORT_ERROR_NONE ? imported : import_fail(IMPORT_ERROR_LINK, 0);
                    }
                    else
                    {
                        lane_checked = lane_checked && task_checked;
                        task->fixup_actual = view->fixups.count - (uint32_t)task->fixup_begin;
                        task->wide_actual = view->fixups.wide_count - (uint32_t)task->wide_begin;
                    }
                }
            }
        }
        scratch_end(scratch);
        state->failed_at[lane] = failed_at;
        state->failed_reloc[lane] = failed_reloc;
        state->import_failure[lane] = failure;
    }
    state->reloc_checked[lane] = lane_checked;
    lane_sync();
    if (lane == 0 && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        bool all_checked = state->prepare_ok;
        uint32_t first = UINT32_MAX;
        uint32_t first_reloc = UINT32_MAX;
        ImportResult first_failure = { 0 };
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            all_checked = all_checked && !state->sym_check_failed[other] && state->reloc_checked[other];
            if (state->failed_at[other] < first || (state->failed_at[other] == first && state->failed_reloc[other] < first_reloc))
            {
                first = state->failed_at[other];
                first_reloc = state->failed_reloc[other];
                first_failure = state->import_failure[other];
            }
        }
        Scratch scratch = scratch_begin(0);
        for (uint32_t t = 0; t < state->reloc_task_count; t += 1)
        {
            const ForeignRelocTask* base_task = &state->reloc_tasks[t];
            if (base_task->slice_total > 1 && base_task->slice_index == 0)
            {
                const uint32_t slices = base_task->slice_total;
                const uint32_t obj_id = base_task->object;
                bool need_serial = false;
                uint64_t prev_end = 0;
                uint64_t section_actual = 0;
                uint64_t section_cap = 0;
                uint64_t section_wide_cap = 0;
                for (uint32_t s = 0; s < slices; s += 1)
                {
                    const ForeignRelocTask* slice = &state->reloc_tasks[t + s];
                    need_serial = need_serial || slice->slice_failed;
                    if (!need_serial && slice->fixup_actual != 0)
                    {
                        need_serial = slice->first_offset < prev_end;
                        prev_end = slice->last_end;
                    }
                    section_actual += slice->fixup_actual;
                    section_cap += slice->fixup_count;
                    section_wide_cap += slice->wide_count;
                }
                const ForeignObject* input = &foreign->objects[obj_id];
                const uint32_t target = input->reloc_targets[base_task->reloc_begin];
                const AtomId atom = output->objects[obj_id].section_atoms[target];
                if (!need_serial && output->link.atoms.fixup_count[atom] == 0)
                {
                    if (section_actual != 0)
                    {
                        output->link.atoms.fixup_begin[atom] = (FixupId)base_task->fixup_begin;
                        output->link.atoms.fixup_count[atom] = (uint32_t)section_actual;
                    }
                }
                else if (obj_id < first)
                {
                    ForeignLink view_output = *output;
                    Link* view = &view_output.link;
                    view->fixups.count = (uint32_t)base_task->fixup_begin;
                    view->fixups.capacity = (uint32_t)(base_task->fixup_begin + section_cap);
                    view->fixups.wide_count = (uint32_t)base_task->wide_begin;
                    view->fixups.wide_capacity = (uint32_t)(base_task->wide_begin + section_wide_cap);
                    view->error = LINK_ERROR_NONE;
                    bool slice_checked = false;
                    const ImportFixupCheck* active_serial_check = 0;
                    ImportFixupCheck serial_check = { 0 };
                    if (state->prepare_ok)
                    {
                        const ImportFixupCheck base_serial = {
                            .special_bits = state->special_bits,
                            .shared_func_bits = state->shared_func_bits,
                            .sym_flags = output->link.symbols.flags,
                            .sym_source = output->link.symbols.source,
                            .copied = state->copied,
                            .min_special_sym = state->min_special_sym,
                            .max_special_sym = state->max_special_sym,
                            .min_local_special = state->min_local_special,
                            .max_local_special = state->max_local_special,
                            .min_global_special = state->min_global_special,
                            .max_global_special = state->max_global_special,
                            .obj_special_count = 9,
                            .atomic_copied = false,
                        };
                        if (state->reloc_obj_special_state != 0 && state->reloc_obj_special_state[obj_id] == 2)
                        {
                            const ImportFixupObjSpecial* sp = &state->reloc_obj_special[obj_id];
                            serial_check = base_serial;
                            serial_check.obj_special_count = sp->count;
                            serial_check.obj_special_shared_func = sp->shared_func;
                            serial_check.obj_special_scanned = 1;
                            for (uint32_t k = 0; k < 8; k += 1)
                            {
                                serial_check.obj_special_sym[k] = sp->sym[k];
                            }
                        }
                        else
                        {
                            import_fixup_check_for_object(&base_serial, output->objects[obj_id].symbols, input->first_global, input->symbols.count, &serial_check);
                        }
                        active_serial_check = &serial_check;
                    }
                    const ImportResult imported = foreign_link_relocations_range_checked(&view_output, foreign, obj_id, base_task->reloc_begin, base_task->reloc_begin + 1,
                                                                                         active_serial_check, &slice_checked, scratch.arena);
                    all_checked = all_checked && slice_checked;
                    const bool placed = imported.error == IMPORT_ERROR_NONE && view->fixups.count <= view->fixups.capacity &&
                                        view->fixups.wide_count <= view->fixups.wide_capacity;
                    if (imported.error != IMPORT_ERROR_NONE || !placed)
                    {
                        first = obj_id;
                        first_failure = imported.error != IMPORT_ERROR_NONE ? imported : import_fail(IMPORT_ERROR_LINK, 0);
                    }
                    else
                    {
                        state->reloc_tasks[t].fixup_actual = view->fixups.count - (uint32_t)base_task->fixup_begin;
                        state->reloc_tasks[t].wide_actual = view->fixups.wide_count - (uint32_t)base_task->wide_begin;
                        for (uint32_t s = 1; s < slices; s += 1)
                        {
                            state->reloc_tasks[t + s].fixup_actual = 0;
                            state->reloc_tasks[t + s].wide_actual = 0;
                        }
                    }
                }
            }
        }
        state->reloc_all_checked = all_checked;
        if (first != UINT32_MAX)
        {
            build->result.error = FOREIGN_LINK_ERROR_IMPORT;
            build->result.import = first_failure;
            build->result.object = first;
            foreign_link_describe_relocation_failure(&build->result, output, foreign, first);
        }
        else
        {
            bool any_gap = false;
            bool any_wide = false;
            for (uint32_t t = 0; t < state->reloc_task_count; t += 1)
            {
                const ForeignRelocTask* task = &state->reloc_tasks[t];
                any_gap = any_gap || task->fixup_actual != task->fixup_count;
                any_wide = any_wide || task->wide_actual != 0;
            }
            output->has_none = any_gap;
            uint64_t* new_begins = 0;
            if (any_gap && foreign_link_find_orphans(build))
            {
                build->result.error = FOREIGN_LINK_ERROR_INPUT;
            }
            else if (!any_gap)
            {
                output->link.fixups.count = (uint32_t)state->reloc_fixup_end;
            }
            else
            {
                new_begins = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, state->reloc_task_count);
                uint64_t* moved = new_begins != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, state->reloc_task_count) : 0;
                if (moved == 0)
                {
                    build->result.error = FOREIGN_LINK_ERROR_MEMORY;
                }
                else
                {
                    uint64_t new_at = 1;
                    for (uint32_t t = 0; t < state->reloc_task_count; t += 1)
                    {
                        const ForeignRelocTask* task = &state->reloc_tasks[t];
                        new_begins[t] = new_at;
                        moved[t] = task->fixup_begin - new_at;
                        if (task->fixup_actual != 0 && new_at != task->fixup_begin)
                        {
                            memmove(output->link.fixups.offset + new_at, output->link.fixups.offset + task->fixup_begin, task->fixup_actual * sizeof(uint32_t));
                            memmove(output->link.fixups.target + new_at, output->link.fixups.target + task->fixup_begin, task->fixup_actual * sizeof(SymbolId));
                            memmove(output->link.fixups.addend + new_at, output->link.fixups.addend + task->fixup_begin, task->fixup_actual * sizeof(int32_t));
                            memmove(output->link.fixups.kind + new_at, output->link.fixups.kind + task->fixup_begin, task->fixup_actual * sizeof(uint8_t));
                            if (output->link.fixups.elf_type != 0)
                            {
                                memmove(output->link.fixups.elf_type + new_at, output->link.fixups.elf_type + task->fixup_begin, task->fixup_actual * sizeof(uint32_t));
                            }
                        }
                        new_at += task->fixup_actual;
                    }
                    const uint32_t task_count = state->reloc_task_count;
                    for (AtomId atom = 1; atom < output->link.atoms.count; atom += 1)
                    {
                        if (output->link.atoms.fixup_count[atom] != 0)
                        {
                            const FixupId begin = output->link.atoms.fixup_begin[atom];
                            uint32_t lo = 0;
                            uint32_t hi = task_count;
                            while (lo + 1 < hi)
                            {
                                const uint32_t mid = lo + (hi - lo) / 2;
                                if (state->reloc_tasks[mid].fixup_begin <= begin)
                                {
                                    lo = mid;
                                }
                                else
                                {
                                    hi = mid;
                                }
                            }
                            output->link.atoms.fixup_begin[atom] = (FixupId)(begin - moved[lo]);
                        }
                    }
                    output->link.fixups.count = (uint32_t)new_at;
                }
            }
            if (build->result.error == FOREIGN_LINK_ERROR_NONE)
            {
                if (!any_wide)
                {
                    output->link.fixups.wide_count = 1;
                }
                else
                {
                    uint64_t new_wide = 1;
                    for (uint32_t t = 0; t < state->reloc_task_count; t += 1)
                    {
                        const ForeignRelocTask* task = &state->reloc_tasks[t];
                        if (task->wide_actual != 0)
                        {
                            const uint64_t wide_delta = task->wide_begin - new_wide;
                            if (wide_delta != 0)
                            {
                                memmove(output->link.fixups.wide_addends + new_wide, output->link.fixups.wide_addends + task->wide_begin,
                                        task->wide_actual * sizeof(int64_t));
                                const uint64_t f_begin = any_gap ? new_begins[t] : task->fixup_begin;
                                const uint64_t f_end = f_begin + task->fixup_actual;
                                for (uint64_t f = f_begin; f < f_end; f += 1)
                                {
                                    if ((output->link.fixups.kind[f] & BUSTER_LINK_FIXUP_WIDE) != 0)
                                    {
                                        output->link.fixups.addend[f] = (int32_t)((uint32_t)output->link.fixups.addend[f] - (uint32_t)wide_delta);
                                    }
                                }
                            }
                            new_wide += task->wide_actual;
                        }
                    }
                    output->link.fixups.wide_count = (uint32_t)new_wide;
                }
            }
        }
        scratch_end(scratch);
    }
}

// A lane's room in the link's tables for objects [begin, end) of the order: kept alloc sections and array priorities
// (plus one sentinel slot per lane), and its local symbols for its symbols and their names.
static LinkCapacity foreign_link_objects_room(const Foreign* foreign, const uint32_t* order, uint64_t begin, uint64_t end)
{
    LinkCapacity room = { 0 };
    for (uint64_t at = begin; at < end; at += 1)
    {
        const ForeignObject* input = &foreign->objects[order[at]];
        if (order[at] != 0 && input->library == 0)
        {
            const uint32_t kept_alloc = input->alloc_section_count >= input->discarded_alloc_count ? input->alloc_section_count - input->discarded_alloc_count : 0;
            room.atoms += kept_alloc;
            room.priorities += input->priority_section_count;
            room.symbols += input->first_global;
            room.names += input->first_global;
        }
    }
    room.priorities += 1;
    return room;
}

// The objects' sections and locals on lanes (see the file's comment). Every lane calls it; lane 0 sets build->result.
static void foreign_link_objects_lanes(ForeignLinkLanes* state)
{
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const uint32_t* order = build->order;
    const Range64 range = lane_range_by_cost(state->object_costs, foreign->object_count);
    state->object_room[lane] = foreign_link_objects_room(foreign, order, range.begin, range.end);
    lane_sync();
    if (lane == 0)
    {
        // Each lane's room after the rooms of the lanes before it, which foreign_link_capacity counted in full, and
        // every object's maps in one push. A priority's check reads the entry before it (link_add_priority): the one
        // before a room is the last of the room before, which that lane never fills (each room keeps a trailing
        // sentinel entry), so it is cleared here and no lane writes it.
        Link* link = &output->link;
        LinkCapacity at = {
            .names = link->names.count,
            .atoms = link->atoms.count,
            .symbols = link->symbols.count,
            .priorities = link->priorities.count,
        };
        uint64_t map_entries = 0;
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            const ForeignObject* input = &foreign->objects[id];
            map_entries += input->library == 0 ? (uint64_t)input->elf.section_count + input->symbols.count : 0;
        }
        uint32_t* maps = BUSTER_ARENA_PUSH_ARRAY(build->arena, uint32_t, map_entries);
        bool fits = maps != 0 || map_entries == 0;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            const LinkCapacity room = state->object_room[other];
            state->object_base[other] = at;
            fits = fits && room.names <= link->names.capacity - at.names && room.atoms <= link->atoms.capacity - at.atoms &&
                   room.symbols <= link->symbols.capacity - at.symbols && room.priorities <= link->priorities.capacity - at.priorities;
            if (fits && other != 0 && at.priorities > 1)
            {
                link->priorities.atom[at.priorities - 1] = 0;
            }
            at.names += fits ? room.names : 0;
            at.atoms += fits ? room.atoms : 0;
            at.symbols += fits ? room.symbols : 0;
            at.priorities += fits ? room.priorities : 0;
        }
        for (uint32_t id = 1; fits && id < foreign->object_count; id += 1)
        {
            const ForeignObject* input = &foreign->objects[id];
            if (input->library == 0)
            {
                output->objects[id].section_atoms = maps;
                output->objects[id].symbols = maps + input->elf.section_count;
                maps += (uint64_t)input->elf.section_count + input->symbols.count;
            }
        }
        build->result.error = fits ? FOREIGN_LINK_ERROR_NONE : maps == 0 && map_entries != 0 ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_CAPACITY;
    }
    if (foreign_link_lanes_proceed(state))
    {
        // The lane's objects through a view of the link whose tables are its room.
        const LinkCapacity base = state->object_base[lane];
        const LinkCapacity room = state->object_room[lane];
        ForeignLink view_output = *output;
        Link* view = &view_output.link;
        view->names.count = base.names;
        view->names.capacity = base.names + room.names;
        view->atoms.count = base.atoms;
        view->atoms.capacity = base.atoms + room.atoms;
        view->symbols.count = base.symbols;
        view->symbols.capacity = base.symbols + room.symbols;
        view->priorities.count = base.priorities;
        view->priorities.capacity = base.priorities + room.priorities;
        view->has_section_names = false;
        bool refused = false;
        for (uint64_t at = range.begin; !refused && at < range.end; at += 1)
        {
            const uint32_t id = order[at];
            const ForeignObject* input = &foreign->objects[id];
            refused = id != 0 && input->library == 0 && !foreign_link_object_vector(&view_output, foreign, input, id, base.atoms, build->options.skip_local_hashes);
        }
        state->object_refused[lane] = refused;
        state->object_named[lane] = view->has_section_names;
        state->object_added[lane] = (LinkCapacity){
            .names = view->names.count - base.names,
            .atoms = view->atoms.count - base.atoms,
            .symbols = view->symbols.count - base.symbols,
            .priorities = view->priorities.count - base.priorities,
        };
    }
    lane_sync();
    if (lane == 0 && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        Link* link = &output->link;
        bool refused = false;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            refused = refused || state->object_refused[other];
        }
        state->objects_serial = refused;
        if (refused)
        {
            // A lane met an object the vector passes leave to the exact path, or refuse: the link's tables are as
            // they were, and the calling thread's pass takes every object in order and reports as it does.
            foreign_link_build_objects(build);
        }
        else
        {
            // Each lane's records after those of the lanes before it, in the order's order, as that pass adds them.
            LinkCapacity at = state->object_base[0];
            for (uint32_t other = 0; other < lanes; other += 1)
            {
                const LinkCapacity base = state->object_base[other];
                const LinkCapacity added = state->object_added[other];
                state->object_old_base[other] = base;
                state->object_moved[other] = (LinkCapacity){
                    .names = base.names - at.names,
                    .atoms = base.atoms - at.atoms,
                    .symbols = base.symbols - at.symbols,
                    .priorities = base.priorities - at.priorities,
                };
                state->object_base[other] = at;
                at.names += added.names;
                at.atoms += added.atoms;
                at.symbols += added.symbols;
                at.priorities += added.priorities;
                link->has_section_names = link->has_section_names || state->object_named[other];
            }
            link->names.count = at.names;
            link->atoms.count = at.atoms;
            link->symbols.count = at.symbols;
            link->priorities.count = at.priorities;
        }
    }
    if (foreign_link_lanes_proceed(state) && !state->objects_serial)
    {
        Link* link = &output->link;
        typedef struct ForeignLinkMoveColumn ForeignLinkMoveColumn;
        struct ForeignLinkMoveColumn
        {
            uint8_t* ptr;
            uint32_t stride;
            uint8_t table;
        };
        const ForeignLinkMoveColumn columns[20] = {
            { (uint8_t*)(uintptr_t)link->names.bytes, (uint32_t)sizeof(*link->names.bytes), 0 },
            { (uint8_t*)link->names.length, (uint32_t)sizeof(*link->names.length), 0 },
            { build->options.skip_local_hashes ? 0 : (uint8_t*)link->names.hash, (uint32_t)sizeof(*link->names.hash), 0 },
            { (uint8_t*)link->atoms.class, (uint32_t)sizeof(*link->atoms.class), 1 },
            { (uint8_t*)link->atoms.alignment_log2, (uint32_t)sizeof(*link->atoms.alignment_log2), 1 },
            { (uint8_t*)link->atoms.unit, (uint32_t)sizeof(*link->atoms.unit), 1 },
            { (uint8_t*)link->atoms.size, (uint32_t)sizeof(*link->atoms.size), 1 },
            { (uint8_t*)link->atoms.bytes, (uint32_t)sizeof(*link->atoms.bytes), 1 },
            { (uint8_t*)link->symbols.name, (uint32_t)sizeof(*link->symbols.name), 2 },
            { (uint8_t*)link->symbols.atom, (uint32_t)sizeof(*link->symbols.atom), 2 },
            { (uint8_t*)link->symbols.value, (uint32_t)sizeof(*link->symbols.value), 2 },
            { (uint8_t*)link->symbols.size, (uint32_t)sizeof(*link->symbols.size), 2 },
            { (uint8_t*)link->symbols.flags, (uint32_t)sizeof(*link->symbols.flags), 2 },
            { (uint8_t*)link->symbols.source, (uint32_t)sizeof(*link->symbols.source), 2 },
            { (uint8_t*)link->priorities.atom, (uint32_t)sizeof(*link->priorities.atom), 3 },
            { (uint8_t*)link->priorities.priority, (uint32_t)sizeof(*link->priorities.priority), 3 },
            { link->has_section_names ? (uint8_t*)link->atoms.section : 0, (uint32_t)sizeof(*link->atoms.section), 1 },
            { (uint8_t*)link->atoms.type, (uint32_t)sizeof(*link->atoms.type), 1 },
            { (uint8_t*)link->atoms.entsize, (uint32_t)sizeof(*link->atoms.entsize), 1 },
            { (uint8_t*)link->atoms.flags, (uint32_t)sizeof(*link->atoms.flags), 1 },
        };
        for (uint32_t col = lane; col < BUSTER_ARRAY_LENGTH(columns); col += lanes)
        {
            const ForeignLinkMoveColumn info = columns[col];
            if (info.ptr != 0)
            {
                const bool zero_unnamed = col == 16;
                for (uint32_t other = 1; other < lanes; other += 1)
                {
                    const LinkCapacity dst_base = state->object_base[other];
                    const LinkCapacity src_base = state->object_old_base[other];
                    const LinkCapacity added = state->object_added[other];
                    uint32_t dst_i = 0;
                    uint32_t src_i = 0;
                    uint32_t cnt = 0;
                    switch (info.table)
                    {
                        case 0:
                            dst_i = dst_base.names;
                            src_i = src_base.names;
                            cnt = added.names;
                            break;
                        case 1:
                            dst_i = dst_base.atoms;
                            src_i = src_base.atoms;
                            cnt = added.atoms;
                            break;
                        case 2:
                            dst_i = dst_base.symbols;
                            src_i = src_base.symbols;
                            cnt = added.symbols;
                            break;
                        case 3:
                            dst_i = dst_base.priorities;
                            src_i = src_base.priorities;
                            cnt = added.priorities;
                            break;
                    }
                    if (zero_unnamed && !state->object_named[other])
                    {
                        if (cnt != 0)
                        {
                            memset(info.ptr + (uint64_t)dst_i * info.stride, 0, (uint64_t)cnt * info.stride);
                        }
                    }
                    else if (cnt != 0 && dst_i != src_i)
                    {
                        memmove(info.ptr + (uint64_t)dst_i * info.stride, info.ptr + (uint64_t)src_i * info.stride, (uint64_t)cnt * info.stride);
                    }
                }
                if (zero_unnamed && !state->object_named[0] && state->object_added[0].atoms != 0)
                {
                    memset(info.ptr + (uint64_t)state->object_base[0].atoms * info.stride, 0, (uint64_t)state->object_added[0].atoms * info.stride);
                }
            }
        }
        const LinkCapacity base0 = state->object_base[0];
        if (link->atoms.count > base0.atoms)
        {
            const Range64 az = lane_range(link->atoms.count - base0.atoms);
            if (az.begin < az.end)
            {
                const uint64_t at = base0.atoms + az.begin;
                const uint64_t n = az.end - az.begin;
                memset(link->atoms.fixup_begin + at, 0, n * sizeof(*link->atoms.fixup_begin));
                memset(link->atoms.fixup_count + at, 0, n * sizeof(*link->atoms.fixup_count));
                memset(link->atoms.address + at, 0, n * sizeof(*link->atoms.address));
                if (!link->has_section_names)
                {
                    memset(link->atoms.section + at, 0, n * sizeof(*link->atoms.section));
                }
            }
        }
        if (link->symbols.count > base0.symbols)
        {
            const Range64 sz = lane_range(link->symbols.count - base0.symbols);
            if (sz.begin < sz.end)
            {
                const uint64_t at = base0.symbols + sz.begin;
                const uint64_t n = sz.end - sz.begin;
                memset(link->symbols.got_slot + at, 0, n * sizeof(*link->symbols.got_slot));
                memset(link->symbols.dynamic_index + at, 0, n * sizeof(*link->symbols.dynamic_index));
                memset(link->symbols.version + at, 0, n * sizeof(*link->symbols.version));
                memset(link->symbols.reference + at, 0, n * sizeof(*link->symbols.reference));
            }
        }
        lane_sync();
        // The ids the lane's records hold of one another, down by as much as the records went: its objects' maps of
        // their sections' atoms and of their locals' symbols, its symbols' atoms and names, its priorities' atoms.
        const LinkCapacity moved = state->object_moved[lane];
        const LinkCapacity base = state->object_base[lane];
        const LinkCapacity added = state->object_added[lane];
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            const uint32_t id = order[at];
            const ForeignObject* input = &foreign->objects[id];
            if (id != 0 && input->library == 0)
            {
                link_rebase_ids(output->objects[id].section_atoms, input->elf.section_count, moved.atoms);
                link_rebase_ids(output->objects[id].symbols, input->first_global, moved.symbols);
            }
        }
        link_rebase_ids(output->link.symbols.atom + base.symbols, added.symbols, moved.atoms);
        link_rebase_ids(output->link.symbols.name + base.symbols, added.symbols, moved.names);
        link_rebase_ids(output->link.priorities.atom + base.priorities, added.priorities, moved.atoms);
    }
    lane_sync();
}

// The objects' unwind plans on lanes: each lane prunes its objects' frames into its scratch (foreign_link_object_unwind)
// and counts their bytes; lane 0 pushes the lanes' bytes from the link's arena in one piece; and each lane copies its
// frames there and puts each first in its object's list, as the calling thread's pass does. The first failure by object
// is the one reported, as that pass reports its first. Every lane calls it; lane 0 sets build->result.
static void foreign_link_unwind_lanes(ForeignLinkLanes* state)
{
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const uint32_t objects = foreign->object_count;
    const Range64 range = objects > 1 ? lane_range_by_cost(state->unwind_costs, objects - 1) : (Range64){ 0 };
    Scratch scratch = scratch_begin(0);
    ForeignLinkUnwind** lists = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ForeignLinkUnwind*, range.end - range.begin + 1);
    ForeignLinkResult failure = { .error = lists != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    uint64_t bytes = 0;
    for (uint64_t at = range.begin; failure.error == FOREIGN_LINK_ERROR_NONE && at < range.end; at += 1)
    {
        const uint32_t id = (uint32_t)at + 1;
        lists[at - range.begin] = 0;
        failure = foreign_link_object_unwind(output, foreign, id, build->prune_orphans, scratch.arena, &lists[at - range.begin]);
        for (const ForeignLinkUnwind* frame = lists[at - range.begin]; failure.error == FOREIGN_LINK_ERROR_NONE && frame != 0; frame = frame->next)
        {
            bytes += foreign_link_unwind_bytes(frame);
        }
    }
    // A failure without an object, the lists' room, is reported for the lane's first.
    failure.object = failure.error != FOREIGN_LINK_ERROR_NONE && failure.object == 0 ? (uint32_t)range.begin + 1 : failure.object;
    state->unwind_bytes[lane] = bytes;
    state->unwind_failure[lane] = failure;
    lane_sync();
    if (lane == 0)
    {
        uint64_t total = 0;
        ForeignLinkResult first = { 0 };
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            const ForeignLinkResult* found = &state->unwind_failure[other];
            if (found->error != FOREIGN_LINK_ERROR_NONE && (first.error == FOREIGN_LINK_ERROR_NONE || found->object < first.object))
            {
                first = *found;
            }
            total += state->unwind_bytes[other];
        }
        uint8_t* block = first.error == FOREIGN_LINK_ERROR_NONE && total != 0 ? arena_push(build->arena, total, 8) : 0;
        const bool tabled = first.error != FOREIGN_LINK_ERROR_NONE || total == 0 || (block != 0 && foreign_link_unwind_table(output, foreign, build->arena));
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            state->unwind_base[other] = block;
            block = block != 0 ? block + state->unwind_bytes[other] : 0;
        }
        build->result = first.error != FOREIGN_LINK_ERROR_NONE ? first : build->result;
        build->result.error = first.error == FOREIGN_LINK_ERROR_NONE && !tabled ? FOREIGN_LINK_ERROR_MEMORY : build->result.error;
    }
    if (foreign_link_lanes_proceed(state) && bytes != 0)
    {
        Arena slice = {
            .base = state->unwind_base[lane],
            .length = 0,
            .capacity = bytes,
        };
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            // The frames' order in a list is the calling thread's pass's: the last one found first.
            ForeignLinkUnwind** kept = &output->unwind[at + 1];
            for (const ForeignLinkUnwind* frame = lists[at - range.begin]; frame != 0; frame = frame->next)
            {
                ForeignLinkUnwind* copy = foreign_link_unwind_copy(frame, &slice);
                *kept = copy;
                kept = &copy->next;
            }
        }
    }
    scratch_end(scratch);
    lane_sync();
}

// Every lane of the conversion's group: lane 0 takes the steps, and every lane the passes between them, each pass only
// once every step before it has gone right.
static void foreign_link_lane(void* argument)
{
    ForeignLinkLanes* state = argument;
    ForeignLinkBuild* build = state->build;
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    if (lane == 0)
    {
        foreign_link_build_start(build);
        // The objects' costs, by which the lanes share them: an object's sections and local symbols are what its
        // import reads. Also build unwind costs for COMDAT/excluded unwind pruning, and for the search for orphans.
        const Foreign* foreign = build->foreign;
        const uint32_t object_count = foreign->object_count;
        const uint32_t unwind_count = object_count > 1 ? object_count - 1 : 0;
        state->object_costs = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, (uint64_t)object_count + 1) : 0;
        state->unwind_costs = build->result.error == FOREIGN_LINK_ERROR_NONE && unwind_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, unwind_count) : 0;
        const bool costs_ok = state->object_costs != 0 && (unwind_count == 0 || state->unwind_costs != 0);
        build->result.error = build->result.error == FOREIGN_LINK_ERROR_NONE && !costs_ok ? FOREIGN_LINK_ERROR_MEMORY : build->result.error;
        uint64_t cost = 0;
        for (uint32_t at = 0; costs_ok && at < object_count; at += 1)
        {
            const ForeignObject* input = &foreign->objects[build->order[at]];
            cost += build->order[at] != 0 && input->library == 0 ? (uint64_t)input->elf.section_count + input->first_global : 0;
            state->object_costs[at] = cost;
        }
        uint64_t unwind_cost = 0;
        for (uint32_t at = 0; costs_ok && at < unwind_count; at += 1)
        {
            const ForeignObject* input = &foreign->objects[at + 1];
            const bool prune = input->library == 0 && (input->discarded != 0 || input->excluded_allocated || build->prune_orphans);
            unwind_cost += prune ? input->relocation_bytes + 64 : 0;
            state->unwind_costs[at] = unwind_cost;
        }
    }
    if (foreign_link_lanes_proceed(state))
    {
        foreign_link_objects_lanes(state);
    }
    if (foreign_link_lanes_proceed(state))
    {
        foreign_link_unwind_lanes(state);
    }
    if (lane == 0)
    {
        foreign_link_gnu_property_merge(build);
        foreign_link_build_required(build);
        // The passes' shared columns, in the scratch of the steps.
        const Foreign* foreign = build->foreign;
        state->global_sym_begin = build->output->link.symbols.count;
        state->decisions = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, ForeignLinkName, foreign->names.count + 1) : 0;
        state->first_typed = 0;
        state->reloc_obj_bytes = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, foreign->object_count + 1) : 0;
        const bool allocated = state->decisions != 0 && state->reloc_obj_bytes != 0;
        build->result.error = build->result.error == FOREIGN_LINK_ERROR_NONE && !allocated ? FOREIGN_LINK_ERROR_MEMORY : build->result.error;
        build->ends[FOREIGN_LINK_PHASE_SECTIONS] = foreign_now();
    }
    if (foreign_link_lanes_proceed(state))
    {
        foreign_link_names_lanes(state);
    }
    if (lane == 0)
    {
        build->ends[FOREIGN_LINK_PHASE_NAMES] = foreign_now();
    }
    if (foreign_link_lanes_proceed(state))
    {
        foreign_link_maps_lanes(state);
    }
    if (lane == 0)
    {
        build->ends[FOREIGN_LINK_PHASE_MAPS] = foreign_now();
        if (build->result.error == FOREIGN_LINK_ERROR_NONE)
        {
            build->result = foreign_link_finish_unwind(build->output, build->foreign, build->arena);
        }
        state->bounds_merged = 0;
        state->bounds_copies = 0;
        state->bounds_copy_count = 0;
        state->bounds_copy_bytes = 0;
        if (build->result.error == FOREIGN_LINK_ERROR_NONE && build->bounds.group_count != 0)
        {
            build->result = foreign_link_bounds_merge_prepare(build->output, build->foreign, &build->bounds, build->arena, build->scratch.arena,
                                                              &state->bounds_merged, &state->bounds_bases, &state->bounds_min_old, &state->bounds_max_old,
                                                              &state->bounds_copies, &state->bounds_copy_count, &state->bounds_copy_bytes);
        }
    }
    if (foreign_link_lanes_proceed(state) && state->bounds_merged != 0)
    {
        if (state->bounds_copy_bytes != 0)
        {
            const Range64 copy_range = lane_range(state->bounds_copy_bytes);
            if (copy_range.begin < copy_range.end)
            {
                foreign_link_bounds_copy_range(state->bounds_copies, state->bounds_copy_count, copy_range.begin, copy_range.end);
            }
        }
        const uint64_t sym_count = build->output->link.symbols.count > 1 ? build->output->link.symbols.count - 1 : 0;
        const Range64 sym_range = lane_range(sym_count);
        foreign_link_bounds_remap_symbols_range(&build->output->link, state->bounds_merged, state->bounds_bases,
                                                state->bounds_min_old, state->bounds_max_old, 1 + sym_range.begin, 1 + sym_range.end);
        lane_sync();
        if (lane == 0 && build->bounds.name_count != 0)
        {
            build->result = foreign_link_bounds_merge_names(build->output, &build->bounds);
        }
    }
    if (lane == 0)
    {
        const Foreign* foreign = build->foreign;
        if (build->result.error == FOREIGN_LINK_ERROR_NONE && build->output->defsym_count != 0)
        {
            build->result = foreign_link_defsyms(build->output, foreign);
        }
        state->special_bits = 0;
        state->shared_func_bits = 0;
        state->reloc_obj_special = 0;
        state->reloc_obj_special_state = 0;
        state->copied = 0;
        state->copied_words = 0;
        state->prepare_ok = false;
        state->reloc_all_checked = false;
        state->check_skipped = false;
        if (build->result.error == FOREIGN_LINK_ERROR_NONE)
        {
            const uint64_t words = 2 * (((uint64_t)build->output->link.symbols.count + 63) / 64);
            state->special_bits = BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint32_t, words);
            state->shared_func_bits = state->special_bits != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint32_t, words) : 0;
            const bool need_copied = runtime_kind_is_dynamic_executable(build->kind) && build->has_shared_names;
            state->copied = need_copied && state->shared_func_bits != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint32_t, words) : 0;
            state->reloc_obj_special = foreign->object_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, ImportFixupObjSpecial, foreign->object_count) : 0;
            state->reloc_obj_special_state = foreign->object_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint8_t, foreign->object_count) : 0;
            const bool sp_ok = foreign->object_count == 0 || (state->reloc_obj_special != 0 && state->reloc_obj_special_state != 0);
            if (state->special_bits == 0 || state->shared_func_bits == 0 || (need_copied && state->copied == 0) || !sp_ok)
            {
                build->result.error = FOREIGN_LINK_ERROR_MEMORY;
                state->special_bits = 0;
                state->shared_func_bits = 0;
                state->copied = 0;
                state->reloc_obj_special = 0;
                state->reloc_obj_special_state = 0;
            }
            else
            {
                if (state->reloc_obj_special_state != 0)
                {
                    memset(state->reloc_obj_special_state, 0, foreign->object_count * sizeof(*state->reloc_obj_special_state));
                }
                state->copied_words = state->copied != 0 ? words : 0;
                state->prepare_ok = true;
            }
        }
        build->ends[FOREIGN_LINK_PHASE_UNWIND] = foreign_now();
    }
    if (foreign_link_lanes_proceed(state))
    {
        foreign_link_relocations_lanes(state);
    }
    SymbolId pre_copy_symbols = 0;
    if (lane == 0)
    {
        build->ends[FOREIGN_LINK_PHASE_RELOCATIONS] = foreign_now();
        const FixupId pre_bounds_fixups = build->output->link.fixups.count;
        pre_copy_symbols = build->output->link.symbols.count;
        foreign_link_build_end_before_copies(build);
        const bool bound_added_fixups = build->output->link.fixups.count != pre_bounds_fixups;
        if (state->reloc_all_checked && bound_added_fixups)
        {
            state->reloc_all_checked = build->result.error == FOREIGN_LINK_ERROR_NONE &&
                                       foreign_link_check_bound_fixups(&build->output->link, &build->bounds, pre_bounds_fixups, state->copied);
        }
        if (!state->reloc_all_checked)
        {
            if (build->result.error == FOREIGN_LINK_ERROR_NONE && !build->defer_copies && runtime_kind_is_dynamic_executable(build->kind) &&
                build->has_shared_names && build->output->link.fixups.count > 1)
            {
                const uint64_t words = 2 * (((uint64_t)build->output->link.symbols.count + 63) / 64);
                if (state->copied == 0 || state->copied_words < words)
                {
                    state->copied = BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint32_t, words);
                    if (state->copied == 0)
                    {
                        build->result.error = FOREIGN_LINK_ERROR_MEMORY;
                        state->copied_words = 0;
                    }
                    else
                    {
                        state->copied_words = words;
                    }
                }
            }
            else
            {
                state->copied = 0;
                state->copied_words = 0;
            }
        }
    }
    if (foreign_link_lanes_proceed(state) && !state->reloc_all_checked && state->copied != 0)
    {
        const Range64 wr = lane_range(state->copied_words);
        if (wr.begin < wr.end)
        {
            memset(state->copied + wr.begin, 0, (wr.end - wr.begin) * sizeof(*state->copied));
        }
        lane_sync();
        const uint64_t fixup_total = build->output->link.fixups.count > 1 ? build->output->link.fixups.count - 1 : 0;
        const Range64 fr = lane_range(fixup_total);
        foreign_link_mark_copies_range(&build->output->link, state->copied, 1 + fr.begin, 1 + fr.end, true);
        lane_sync();
    }
    if (lane == 0)
    {
        if (build->result.error == FOREIGN_LINK_ERROR_NONE && !build->defer_copies && runtime_kind_is_dynamic_executable(build->kind))
        {
            const uint64_t marked = state->copied != 0 ? foreign_link_mark_copies_count(&build->output->link, state->copied) : 0;
            build->result = foreign_link_copies_marked(build->output, build->foreign, build->arena, build->scratch.arena, state->copied, marked, build->kind == RUNTIME_KIND_NO_PIE);
        }
        foreign_link_build_end_after_copies(build);
        bool check_skipped = false;
        if (build->result.error == FOREIGN_LINK_ERROR_NONE && state->reloc_all_checked)
        {
            const Link* link = &build->output->link;
            bool post_ok = link_groups_valid(link) && link_check_priorities(link) == LINK_ERROR_NONE;
            for (SymbolId s = pre_copy_symbols; post_ok && s < link->symbols.count; s += 1)
            {
                post_ok = link_check_symbol(link, s);
            }
            for (uint32_t c = 0; post_ok && c < build->output->copy_count; c += 1)
            {
                post_ok = link_check_symbol(link, build->output->copies[c]);
            }
            for (uint32_t c = 0; post_ok && c < build->output->copy_export_count; c += 1)
            {
                post_ok = link_check_symbol(link, build->output->copy_exports[c]);
            }
            check_skipped = post_ok;
        }
        state->check_skipped = check_skipped;
        build->ends[FOREIGN_LINK_PHASE_COPIES] = foreign_now();
    }
    if (foreign_link_lanes_proceed(state) && !state->check_skipped && !build->defer_copies)
    {
        const LinkError checked = link_check_lanes(&build->output->link);
        if (lane == 0 && checked != LINK_ERROR_NONE)
        {
            build->result.error = FOREIGN_LINK_ERROR_LINK;
        }
    }
    if (lane == 0)
    {
        build->ends[FOREIGN_LINK_PHASE_CHECK] = foreign_now();
        state->export_marked = 0;
        state->canonical_bits = 0;
        state->exports = 0;
        state->export_versions = 0;
        if (build->result.error == FOREIGN_LINK_ERROR_NONE && runtime_kind_is_dynamic_executable(build->kind) && build->foreign->names.count != 0)
        {
            foreign_link_version_aliases(build);
            ForeignLink* output = build->output;
            const Foreign* foreign = build->foreign;
            const uint64_t capacity = (uint64_t)foreign->names.count + output->copy_export_count + output->version_alias_count;
            state->export_marked = BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint8_t, foreign->names.count);
            state->exports = BUSTER_ARENA_PUSH_ARRAY(build->arena, SymbolId, capacity);
            const bool versioned = output->copy_export_count != 0 || output->dynamic.version_defs != 0 || build->kind == RUNTIME_KIND_NO_PIE;
            state->export_versions = versioned ? BUSTER_ARENA_PUSH_ARRAY(build->arena, uint16_t, capacity) : 0;
            const bool need_canonical = build->kind == RUNTIME_KIND_NO_PIE && !output->defer_copies;
            state->canonical_bits = need_canonical ?
                                    BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, (output->link.symbols.count + 63) / 64) :
                                    0;
            if (state->export_marked == 0 || state->exports == 0 || (versioned && state->export_versions == 0) ||
                (need_canonical && state->canonical_bits == 0))
            {
                build->result.error = FOREIGN_LINK_ERROR_MEMORY;
                state->export_marked = 0;
            }
            else
            {
                output->dynamic.position_dependent = build->kind == RUNTIME_KIND_NO_PIE;
            }
        }
        else
        {
            foreign_link_build_finish(build);
        }
    }
    if (foreign_link_lanes_proceed(state) && state->export_marked != 0)
    {
        const Foreign* foreign = build->foreign;
        ForeignLink* output = build->output;
        const Range64 mr = lane_range(foreign->names.count);
        if (mr.begin < mr.end)
        {
            memset(state->export_marked + mr.begin, 0, mr.end - mr.begin);
        }
        lane_sync();
        if (lane == 0 && state->canonical_bits != 0)
        {
            // Canonical PLT entries (#4950), as the exact finish marks them: one scan, read by every lane below.
            const uint64_t words = (output->link.symbols.count + 63) / 64;
            memset(state->canonical_bits, 0, words * sizeof(uint64_t));
            const Link* link = &output->link;
            for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
            {
                const bool written = link_class_is_written(link->atoms.class[atom]);
                const FixupId begin = link->atoms.fixup_begin[atom];
                for (FixupId f = begin; f < begin + link->atoms.fixup_count[atom]; f += 1)
                {
                    const uint8_t kind = link->fixups.kind[f] & BUSTER_LINK_FIXUP_KIND;
                    const SymbolId target = link->fixups.target[f];
                    if ((kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 || kind == BUSTER_LINK_FIXUP_ABS32 ||
                         kind == BUSTER_LINK_FIXUP_ABS32S || (kind == BUSTER_LINK_FIXUP_ABS64 && !written)) &&
                        (link->symbols.source[target] == BUSTER_LINK_SOURCE_RUNTIME_SHARED ||
                         link->symbols.source[target] == BUSTER_LINK_SOURCE_FOREIGN_SHARED) &&
                        (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION)
                    {
                        state->canonical_bits[target / 64] |= 1ull << (target % 64);
                    }
                }
            }
        }
        if (state->canonical_bits != 0)
        {
            lane_sync();
        }
        uint64_t marked_any = 0;
        for (uint32_t l = 0; l < foreign->library_count; l += 1)
        {
            const ForeignLibrary* library = &foreign->libraries[l];
            if (library->needed)
            {
                const Range64 dr = lane_range(library->library.exports.count);
                const Range64 rr = lane_range(library->library.references.count);
                foreign_link_dynamic_mark_library(foreign, library, state->export_marked, true, &marked_any, dr, rr, mr);
            }
        }
        // --dynamic-list's names, as the exact finish marks them.
        for (uint32_t n = 0; n < build->options.dynamic_list_count; n += 1)
        {
            const String8 text = build->options.dynamic_list[n];
            const uint32_t name = foreign_find_name(foreign, (const uint8_t*)text.pointer, (uint32_t)text.length,
                                                    link_hash((const uint8_t*)text.pointer, text.length));
            if (name != 0 && __atomic_load_n(&state->export_marked[name - 1], __ATOMIC_RELAXED) == 0)
            {
                __atomic_store_n(&state->export_marked[name - 1], 1, __ATOMIC_RELAXED);
                marked_any = 1;
            }
        }
        // The library and dynamic-list passes marked names on every lane; synchronize before each lane reads and
        // updates its own slice of the mark array.
        lane_sync();
        // --dynamic-list's wildcards, which name more than the table's lookup above finds.
        for (uint32_t p = 0; p < build->options.dynamic_list_count; p += 1)
        {
            const String8* pattern = &build->options.dynamic_list[p];
            const bool wild = memchr(pattern->pointer, '*', pattern->length) != 0 || memchr(pattern->pointer, '?', pattern->length) != 0 ||
                              memchr(pattern->pointer, '[', pattern->length) != 0;
            for (uint32_t n = (uint32_t)mr.begin; wild && n < mr.end; n += 1)
            {
                if (state->export_marked[n] == 0 && foreign_link_pattern_match(foreign->names.bytes[n], foreign->names.length[n], pattern))
                {
                    state->export_marked[n] = 1;
                    marked_any = 1;
                }
            }
        }
        if (build->options.export_dynamic)
        {
            // -E: this lane's names a regular object defines, as the exact finish marks them.
            for (uint32_t n = (uint32_t)mr.begin; n < mr.end; n += 1)
            {
                const uint8_t resolution = foreign->names.resolution[n];
                if ((resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_WEAK ||
                     resolution == FOREIGN_RESOLUTION_COMMON) &&
                    state->export_marked[n] == 0)
                {
                    state->export_marked[n] = 1;
                    marked_any = 1;
                }
            }
        }
        if (foreign_link_is_scripted(output))
        {
            // --version-script (#4989), as the exact finish applies it: unlisted names keep the marks above.
            for (uint32_t n = (uint32_t)mr.begin; n < mr.end; n += 1)
            {
                const uint8_t* const bytes = foreign->names.bytes[n];
                const uint32_t length = foreign->names.length[n];
                const ForeignScriptDecision decision = foreign_link_script_decide(output, bytes, length);
                state->export_marked[n] = decision.matched ? (uint8_t)decision.global : state->export_marked[n];
                marked_any = decision.matched && decision.global ? 1 : marked_any;
            }
        }
        if (state->canonical_bits != 0)
        {
            for (uint32_t n = (uint32_t)mr.begin; n < mr.end; n += 1)
            {
                const SymbolId symbol = output->names[n];
                if (foreign->names.resolution[n] == FOREIGN_RESOLUTION_SHARED &&
                    (state->canonical_bits[symbol / 64] >> (symbol % 64) & 1) != 0 && state->export_marked[n] == 0)
                {
                    state->export_marked[n] = 1;
                    marked_any = 1;
                }
            }
        }
        state->export_marked_any[lane] = marked_any;
        lane_sync();
        bool any_marked = false;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            any_marked = any_marked || state->export_marked_any[other] != 0;
        }
        if (lane == 0 && any_marked && output->copy_export_count != 0)
        {
            foreign_link_dynamic_unmark_copies(output, foreign, state->export_marked);
        }
        if (any_marked && output->copy_export_count != 0)
        {
            lane_sync();
        }
        Scratch local_scratch = scratch_begin(0);
        SymbolId* local_exports = 0;
        uint32_t local_count = 0;
        bool local_ok = true;
        if (any_marked)
        {
            const Range64 order_range = lane_range(foreign->names.count);
            if (order_range.begin < order_range.end)
            {
                local_exports = BUSTER_ARENA_PUSH_ARRAY(local_scratch.arena, SymbolId, order_range.end - order_range.begin + output->version_alias_count);
                local_ok = local_exports != 0;
                if (local_ok)
                {
                    local_count = foreign_link_dynamic_collect_range(output, foreign, state->export_marked, order_range.begin, order_range.end, local_exports,
                                                                     state->canonical_bits);
                }
            }
        }
        state->export_counts[lane] = local_count;
        state->failed_at[lane] = local_ok ? 0 : 1;
        lane_sync();
        bool collect_ok = true;
        uint32_t total_exports = 0;
        uint32_t offset = 0;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            collect_ok = collect_ok && state->failed_at[other] == 0;
            offset += other < lane ? state->export_counts[other] : 0;
            total_exports += state->export_counts[other];
        }
        if (collect_ok && local_count != 0)
        {
            memcpy(state->exports + offset, local_exports, (uint64_t)local_count * sizeof(SymbolId));
        }
        scratch_end(local_scratch);
        lane_sync();
        if (lane == 0)
        {
            if (!collect_ok)
            {
                build->result.error = FOREIGN_LINK_ERROR_MEMORY;
            }
            else
            {
                foreign_link_dynamic_apply(output, foreign, state->exports, state->export_versions, total_exports);
            }
        }
    }
    if (lane == 0)
    {
        build->ends[FOREIGN_LINK_PHASE_EXPORTS] = foreign_now();
        // The debug sections' plan, and their passes on every lane (linker/debug.c), unless the output leaves them out.
        state->debug = build->result.error == FOREIGN_LINK_ERROR_NONE && !build->options.strip_debug;
        if (state->debug)
        {
            build->output->debug = (ExecutableDebugSections){ 0 };
            build->result = foreign_debug_plan(&state->debug_plan, build->output, build->foreign, build->order, true, !build->options.concatenate_debug_strings, build->arena);
        }
    }
    const uint64_t debug_flags = lane_broadcast(
        lane == 0 && state->debug && build->result.error == FOREIGN_LINK_ERROR_NONE ? (1ull | (state->debug_plan.stream_count != 0 ? 2ull : 0ull)) : 0ull, 0);
    bool debug_ok = (debug_flags & 1ull) != 0;
    if ((debug_flags & 2ull) != 0)
    {
        foreign_debug_inflate_lanes(&state->debug_plan, build->foreign);
        lane_sync();
        if (lane == 0)
        {
            build->result = foreign_debug_first_failure(state->debug_plan.stream_results, state->debug_plan.stream_count);
        }
        debug_ok = lane_broadcast(lane == 0 && build->result.error == FOREIGN_LINK_ERROR_NONE ? 1ull : 0ull, 0) != 0;
    }
    if (debug_ok)
    {
        foreign_debug_resolve_lanes(&state->debug_plan, build->output, build->foreign, !build->options.concatenate_debug_strings);
        lane_sync();
        foreign_debug_check_lanes(&state->debug_plan, build->foreign);
        lane_sync();
        if (lane == 0)
        {
            build->result = foreign_debug_check_reduce(&state->debug_plan, build->foreign);
        }
        if (lane_broadcast(lane == 0 && build->result.error == FOREIGN_LINK_ERROR_NONE ? 1ull : 0ull, 0) != 0)
        {
            foreign_debug_strings_lanes(&state->debug_plan);
        }
    }
    if (lane == 0)
    {
        if (state->debug && build->result.error == FOREIGN_LINK_ERROR_NONE)
        {
            build->result = foreign_debug_strings_result(&state->debug_plan);
        }
        if (state->debug && build->result.error == FOREIGN_LINK_ERROR_NONE)
        {
            build->result.error = foreign_debug_finish(&state->debug_plan, build->foreign, build->output, build->arena);
        }
        if (build->result.error != FOREIGN_LINK_ERROR_NONE && build->result.object != 0)
        {
            // The debug failure's place, as the exact path's (#5037).
            foreign_link_describe_relocation_failure(&build->result, build->output, build->foreign, build->result.object);
            build->result.place_offset = 0;
        }
        scratch_end(build->scratch);
        build->ends[FOREIGN_LINK_PHASE_DEBUG] = foreign_now();
    }
}

// The conversion on `lanes` lanes (see the file's comment), into build->result: in link-foreign's flow (#905), a round
// of it, which every lane runs.
static void foreign_link_build_lanes(ForeignLinkBuild* build, uint32_t lanes)
{
    ForeignLinkLanes state;
    memset(&state, 0, sizeof(state));
    state.build = build;
    LaneFlow* flow = build->foreign->flow;
    if (flow != 0)
    {
        lane_flow_round_begin(flow, FOREIGN_FLOW_CONVERT, &state, lanes);
        foreign_link_lane(&state);
        lane_flow_round_end(flow);
    }
    else if (!lane_run(lanes, foreign_link_lane, &state, 0))
    {
        build->result = (ForeignLinkResult){ .error = FOREIGN_LINK_ERROR_MEMORY };
    }
}
