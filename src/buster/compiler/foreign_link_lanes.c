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
//   - The debug sections' streams and their relocations' check (foreign_debug.c), after lane 0's plan, each lane taking
//     items; then their strings merged (foreign_debug_strings.c).
// A view's counts must end where they were placed to end; one that doesn't fails the conversion (which no input the
// exact path takes can make) rather than leave a gap among the fixups. Each lane's first failure is the smallest name or
// object of its range, and the lanes' smallest is the one reported, as the exact path reports its first.
//
// foreign_link.c includes this file before foreign_link_build_mode.

// A view of `link`: its columns, with one table's count and capacity set by the caller.
static Link foreign_link_view(const Link* link)
{
    return *link;
}

// What the conversion's lanes share: the steps' state (lane 0's, between syncs), and the passes'.
typedef struct ForeignLinkLanes ForeignLinkLanes;
struct ForeignLinkLanes
{
    ForeignLinkBuild* build;
    ForeignLinkName* decisions;
    // Each lane's range's counts and first failure, then its bases.
    uint64_t kept[BUSTER_LANE_MAX_COUNT];
    uint64_t commons[BUSTER_LANE_MAX_COUNT];
    uint64_t name_bytes[BUSTER_LANE_MAX_COUNT];
    uint32_t failed_at[BUSTER_LANE_MAX_COUNT];
    ForeignLinkError failure[BUSTER_LANE_MAX_COUNT];
    ImportResult import_failure[BUSTER_LANE_MAX_COUNT];
    uint8_t* bytes;
    uint64_t name_base[BUSTER_LANE_MAX_COUNT];
    uint64_t symbol_base[BUSTER_LANE_MAX_COUNT];
    uint64_t atom_base[BUSTER_LANE_MAX_COUNT];
    uint64_t byte_base[BUSTER_LANE_MAX_COUNT];
    // Each object's fixups and relocation entries, then their bases (object_count + 1 each).
    uint64_t* fixups;
    uint64_t* entries;
    // The objects' pass (foreign_link_objects_lanes): each lane's room in the link's tables, where its records start
    // (in that room first, then after the lanes' before it), how many it added, how far lane 0 moved them down, and
    // whether it leaves the objects to the calling thread's pass.
    // What the objects cost that pass, as lane_range_by_cost splits them: for each place in the link's order, the
    // sections and local symbols of the objects up to it.
    uint64_t* object_costs;
    LinkCapacity object_room[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_base[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_added[BUSTER_LANE_MAX_COUNT];
    LinkCapacity object_moved[BUSTER_LANE_MAX_COUNT];
    bool object_refused[BUSTER_LANE_MAX_COUNT];
    bool object_named[BUSTER_LANE_MAX_COUNT];
    bool objects_serial;
    // The unwind plans' pass (foreign_link_unwind_lanes): the bytes each lane's frames take in the link's arena, where
    // they go, and each lane's first failure.
    uint64_t unwind_bytes[BUSTER_LANE_MAX_COUNT];
    uint8_t* unwind_base[BUSTER_LANE_MAX_COUNT];
    ForeignLinkResult unwind_failure[BUSTER_LANE_MAX_COUNT];
    // For each undefined symbol, the ordinal of its first typed reference.
    uint32_t* first_typed;
    // The debug sections' plan, when the output keeps them (foreign_debug.c).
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
    uint64_t bytes = 0;
    uint32_t failed_at = UINT32_MAX;
    ForeignLinkError failure = FOREIGN_LINK_ERROR_NONE;
    for (uint64_t at = range.begin; failed_at == UINT32_MAX && at < range.end; at += 1)
    {
        const uint32_t name = (uint32_t)names->order[at];
        const ForeignLinkName decision = foreign_link_decide_name(output, foreign, build->required, &build->bounds, build->kind, build->defer_undefined, (uint32_t)name);
        state->decisions[name] = decision;
        kept += decision.kept ? 1 : 0;
        commons += decision.kept && decision.common_class != 0 ? 1 : 0;
        bytes += decision.kept ? (uint64_t)names->length[name] + 1 : 0;
        failed_at = decision.error != FOREIGN_LINK_ERROR_NONE ? (uint32_t)at : failed_at;
        failure = decision.error;
    }
    state->kept[lane] = kept;
    state->commons[lane] = commons;
    state->name_bytes[lane] = bytes;
    state->failed_at[lane] = failed_at;
    state->failure[lane] = failure;
    lane_sync();
    if (lane == 0)
    {
        // The first failure in name order, else each lane's place: its names, symbols and common atoms after the lanes
        // before it, and its names' bytes in one push.
        uint32_t first = UINT32_MAX;
        uint64_t total_bytes = 0;
        uint64_t name_at = output->link.names.count;
        uint64_t symbol_at = output->link.symbols.count;
        uint64_t atom_at = output->link.atoms.count;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            if (state->failed_at[other] < first)
            {
                first = state->failed_at[other];
                build->result.error = state->failure[other];
                const uint32_t name = (uint32_t)names->order[first];
                build->result.name = name + 1;
                build->result.object = state->decisions[name].object;
            }
            state->name_base[other] = name_at;
            state->symbol_base[other] = symbol_at;
            state->atom_base[other] = atom_at;
            state->byte_base[other] = total_bytes;
            name_at += state->kept[other];
            symbol_at += state->kept[other];
            atom_at += state->commons[other];
            total_bytes += state->name_bytes[other];
        }
        const bool fits = name_at <= output->link.names.capacity && symbol_at <= output->link.symbols.capacity && atom_at <= output->link.atoms.capacity;
        state->bytes = first == UINT32_MAX && fits ? arena_push(output->link.name_arena, total_bytes + 1, 1) : 0;
        build->result.error = first == UINT32_MAX && state->bytes == 0 ? FOREIGN_LINK_ERROR_LINK : build->result.error;
    }
    if (foreign_link_lanes_proceed(state))
    {
        Arena slice = {
            .base = state->bytes + state->byte_base[lane],
            .length = 0,
            .capacity = state->name_bytes[lane],
        };
        Link view = foreign_link_view(&output->link);
        view.name_arena = &slice;
        view.names.count = (uint32_t)state->name_base[lane];
        view.names.capacity = (uint32_t)(state->name_base[lane] + state->kept[lane]);
        view.symbols.count = (uint32_t)state->symbol_base[lane];
        view.symbols.capacity = (uint32_t)(state->symbol_base[lane] + state->kept[lane]);
        view.atoms.count = (uint32_t)state->atom_base[lane];
        view.atoms.capacity = (uint32_t)(state->atom_base[lane] + state->commons[lane]);
        failed_at = UINT32_MAX;
        for (uint64_t at = range.begin; at < range.end; at += 1)
        {
            const uint32_t name = (uint32_t)names->order[at];
            const ForeignLinkName* decision = &state->decisions[name];
            const bool added = !decision->kept || foreign_link_add_name(&view, output, foreign, (uint32_t)name, decision) == FOREIGN_LINK_ERROR_NONE;
            failed_at = !added && failed_at == UINT32_MAX ? (uint32_t)at : failed_at;
        }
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
            build->result.object = state->decisions[name].object;
        }
        else
        {
            output->link.names.count = (uint32_t)(state->name_base[lanes - 1] + state->kept[lanes - 1]);
            output->link.symbols.count = (uint32_t)(state->symbol_base[lanes - 1] + state->kept[lanes - 1]);
            output->link.atoms.count = (uint32_t)(state->atom_base[lanes - 1] + state->commons[lanes - 1]);
        }
    }
}

// Map each lane's objects, then apply the first typed references to each lane's output symbols.
static void foreign_link_maps_lanes(ForeignLinkLanes* state)
{
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    uint32_t* first_typed = state->first_typed;
    const Range64 symbols = lane_range(output->link.symbols.count);
    for (uint64_t symbol = symbols.begin; symbol < symbols.end; symbol += 1)
    {
        first_typed[symbol] = UINT32_MAX;
    }
    lane_sync();
    const Range64 range = lane_range(foreign->object_count > 1 ? foreign->object_count - 1 : 0);
    for (uint64_t at = range.begin; at < range.end; at += 1)
    {
        foreign_link_map_object(output, foreign, (uint32_t)at + 1, first_typed);
    }
    lane_sync();
    for (uint64_t symbol = symbols.begin; symbol < symbols.end; symbol += 1)
    {
        const uint32_t reference = first_typed[symbol];
        if (reference != UINT32_MAX)
        {
            const ForeignRound* round = foreign_symbol_round(foreign, reference);
            output->link.symbols.flags[symbol] |= ELF64_ST_TYPE(round->symbols.info[reference - round->first_symbol]);
        }
    }
    lane_sync();
}

// An object's fixups and relocation entries, as foreign_link_relocations imports them: its relocation sections' with an
// atom (but the bound ones, which foreign_link_bounds_relocations imports), every entry but R_X86_64_NONE's a fixup.
static void foreign_link_count_relocations(const ForeignLink* output, const Foreign* foreign, uint32_t id, uint64_t* fixups, uint64_t* entries)
{
    const ForeignObject* input = &foreign->objects[id];
    const ImportObject* object = &output->objects[id];
    uint64_t counted = 0;
    uint64_t total = 0;
    for (uint32_t i = 0; input->library == 0 && i < input->relocation_count; i += 1)
    {
        const Elf64_Shdr header = import_section_header(&input->elf, input->relocations[i]);
        const AtomId atom = object->section_atoms[header.sh_info];
        const bool ordinary = atom != 0 && output->link.atoms.unit[atom] != BUSTER_LINK_UNIT_SHARED;
        const String8 bytes = ordinary ? foreign_link_relocation_bytes(output, input, id, &header) : (String8){ 0 };
        const uint64_t count = bytes.length / sizeof(Elf64_Rela);
        for (uint64_t r = 0; r < count; r += 1)
        {
            Elf64_Rela relocation;
            memcpy(&relocation, bytes.pointer + r * sizeof(Elf64_Rela), sizeof(relocation));
            counted += ELF64_R_TYPE(relocation.r_info) != R_X86_64_NONE ? 1 : 0;
        }
        total += count;
    }
    *fixups = counted;
    *entries = total;
}

// The relocations on lanes (see the file's comment). Every lane calls it; lane 0 sets build->result.
static void foreign_link_relocations_lanes(ForeignLinkLanes* state)
{
    const uint32_t lane = lane_index();
    ForeignLinkBuild* build = state->build;
    ForeignLink* output = build->output;
    const Foreign* foreign = build->foreign;
    const uint32_t objects = foreign->object_count;
    const Range64 range = lane_range(objects > 1 ? objects - 1 : 0);
    for (uint64_t at = range.begin; at < range.end; at += 1)
    {
        const uint32_t id = (uint32_t)at + 1;
        foreign_link_count_relocations(output, foreign, id, &state->fixups[id], &state->entries[id]);
    }
    lane_sync();
    if (lane == 0)
    {
        // Each object's fixups after the objects before it, from the link's count, and its wide addends' room likewise.
        uint64_t fixup_at = output->link.fixups.count;
        uint64_t wide_at = output->link.fixups.wide_count;
        for (uint32_t id = 1; id < objects; id += 1)
        {
            const uint64_t fixups = state->fixups[id];
            const uint64_t entries = state->entries[id];
            state->fixups[id] = fixup_at;
            state->entries[id] = wide_at;
            fixup_at += fixups;
            wide_at += entries;
        }
        state->fixups[objects] = fixup_at;
        state->entries[objects] = wide_at;
        build->result.error = fixup_at > output->link.fixups.capacity || wide_at > output->link.fixups.wide_capacity ? FOREIGN_LINK_ERROR_CAPACITY : FOREIGN_LINK_ERROR_NONE;
    }
    if (foreign_link_lanes_proceed(state))
    {
        ForeignLink view_output = *output;
        Link* view = &view_output.link;
        uint32_t failed_at = UINT32_MAX;
        ImportResult failure = { 0 };
        Scratch scratch = scratch_begin(0);
        for (uint64_t at = range.begin; failed_at == UINT32_MAX && at < range.end; at += 1)
        {
            const uint32_t id = (uint32_t)at + 1;
            view->fixups.count = (uint32_t)state->fixups[id];
            view->fixups.capacity = (uint32_t)state->fixups[id + 1];
            view->fixups.wide_count = (uint32_t)state->entries[id];
            view->fixups.wide_capacity = (uint32_t)state->entries[id + 1];
            view->error = LINK_ERROR_NONE;
            const ImportResult imported = foreign->objects[id].library == 0 ? foreign_link_relocations(&view_output, foreign, id, foreign->path, scratch.arena) : (ImportResult){ 0 };
            const bool placed = imported.error != IMPORT_ERROR_NONE || view->fixups.count == view->fixups.capacity;
            if (imported.error != IMPORT_ERROR_NONE || !placed)
            {
                failed_at = id;
                failure = imported.error != IMPORT_ERROR_NONE ? imported : import_fail(IMPORT_ERROR_LINK, 0);
            }
        }
        scratch_end(scratch);
        state->failed_at[lane] = failed_at;
        state->import_failure[lane] = failure;
    }
    lane_sync();
    if (lane == 0 && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        uint32_t first = UINT32_MAX;
        for (uint32_t other = 0; other < lane_count(); other += 1)
        {
            if (state->failed_at[other] < first)
            {
                first = state->failed_at[other];
                build->result.import = state->import_failure[other];
            }
        }
        if (first != UINT32_MAX)
        {
            build->result.error = FOREIGN_LINK_ERROR_IMPORT;
            build->result.object = first;
        }
        else
        {
            output->link.fixups.count = (uint32_t)state->fixups[objects];
            output->link.fixups.wide_count = (uint32_t)state->entries[objects];
        }
    }
}

// A lane's room in the link's tables for objects [begin, end) of the order: what foreign_link_capacity counts for
// them, an object's sections but its first for its atoms and all of them for its priorities, and its local symbols for
// its symbols and their names.
static LinkCapacity foreign_link_objects_room(const Foreign* foreign, const uint32_t* order, uint64_t begin, uint64_t end)
{
    LinkCapacity room = { 0 };
    for (uint64_t at = begin; at < end; at += 1)
    {
        const ForeignObject* input = &foreign->objects[order[at]];
        if (order[at] != 0 && input->library == 0)
        {
            room.atoms += input->elf.section_count != 0 ? input->elf.section_count - 1 : 0;
            room.priorities += input->elf.section_count;
            room.symbols += input->first_global;
            room.names += input->first_global;
        }
    }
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
        // before a room is the last of the room before, which that lane never fills (it has an entry for each
        // object's first section, which has no priority), so it is cleared here and no lane writes it.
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
            refused = id != 0 && input->library == 0 && !foreign_link_object_vector(&view_output, input, id);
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
                state->object_moved[other] = (LinkCapacity){
                    .names = base.names - at.names,
                    .atoms = base.atoms - at.atoms,
                    .symbols = base.symbols - at.symbols,
                    .priorities = base.priorities - at.priorities,
                };
                if (other != 0)
                {
                    link_move_names(link, at.names, base.names, added.names);
                    link_move_atoms(link, at.atoms, base.atoms, added.atoms);
                    link_move_symbols(link, at.symbols, base.symbols, added.symbols);
                    link_move_priorities(link, at.priorities, base.priorities, added.priorities);
                }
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
    const Range64 range = lane_range(objects > 1 ? objects - 1 : 0);
    Scratch scratch = scratch_begin(0);
    ForeignLinkUnwind** lists = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ForeignLinkUnwind*, range.end - range.begin + 1);
    ForeignLinkResult failure = { .error = lists != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY };
    uint64_t bytes = 0;
    for (uint64_t at = range.begin; failure.error == FOREIGN_LINK_ERROR_NONE && at < range.end; at += 1)
    {
        const uint32_t id = (uint32_t)at + 1;
        lists[at - range.begin] = 0;
        failure = foreign_link_object_unwind(output, foreign, id, scratch.arena, &lists[at - range.begin]);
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
    if (lane == 0)
    {
        foreign_link_build_start(build);
        // The objects' costs, by which the lanes share them: an object's sections and local symbols are what its
        // import reads.
        const Foreign* foreign = build->foreign;
        state->object_costs = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, (uint64_t)foreign->object_count + 1) : 0;
        build->result.error = build->result.error == FOREIGN_LINK_ERROR_NONE && state->object_costs == 0 ? FOREIGN_LINK_ERROR_MEMORY : build->result.error;
        uint64_t cost = 0;
        for (uint32_t at = 0; state->object_costs != 0 && at < foreign->object_count; at += 1)
        {
            const ForeignObject* input = &foreign->objects[build->order[at]];
            cost += build->order[at] != 0 && input->library == 0 ? (uint64_t)input->elf.section_count + input->first_global : 0;
            state->object_costs[at] = cost;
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
        foreign_link_build_required(build);
        // The passes' shared columns, in the scratch of the steps.
        const Foreign* foreign = build->foreign;
        state->decisions = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, ForeignLinkName, foreign->names.count + 1) : 0;
        state->fixups = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, (uint64_t)foreign->object_count + 1) : 0;
        state->entries = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint64_t, (uint64_t)foreign->object_count + 1) : 0;
        state->first_typed = build->result.error == FOREIGN_LINK_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(build->scratch.arena, uint32_t, (uint64_t)build->output->link.symbols.capacity + 1) : 0;
        const bool allocated = state->decisions != 0 && state->fixups != 0 && state->entries != 0 && state->first_typed != 0;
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
        foreign_link_build_middle(build);
        build->ends[FOREIGN_LINK_PHASE_UNWIND] = foreign_now();
    }
    if (foreign_link_lanes_proceed(state))
    {
        foreign_link_relocations_lanes(state);
    }
    if (lane == 0)
    {
        build->ends[FOREIGN_LINK_PHASE_RELOCATIONS] = foreign_now();
        foreign_link_build_end(build);
        build->ends[FOREIGN_LINK_PHASE_COPIES] = foreign_now();
    }
    if (foreign_link_lanes_proceed(state))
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
        foreign_link_build_finish(build);
        build->ends[FOREIGN_LINK_PHASE_EXPORTS] = foreign_now();
        // The debug sections' plan, and their passes on every lane (foreign_debug.c), unless the output leaves them out.
        state->debug = build->result.error == FOREIGN_LINK_ERROR_NONE && !build->options.strip_debug;
        if (state->debug)
        {
            build->output->debug = (ExecutableDebugSections){ 0 };
            build->result = foreign_debug_plan(&state->debug_plan, build->output, build->foreign, build->order, true, !build->options.concatenate_debug_strings, build->arena);
        }
    }
    if (foreign_link_lanes_proceed(state) && state->debug)
    {
        foreign_debug_inflate_lanes(&state->debug_plan, build->foreign);
    }
    // Every lane's items done before lane 0 reads their results.
    lane_sync();
    if (lane == 0 && state->debug && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        build->result = foreign_debug_first_failure(state->debug_plan.stream_results, state->debug_plan.stream_count);
    }
    if (foreign_link_lanes_proceed(state) && state->debug)
    {
        foreign_debug_check_lanes(&state->debug_plan, build->foreign);
    }
    lane_sync();
    if (lane == 0 && state->debug && build->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        build->result = foreign_debug_first_failure(state->debug_plan.relocation_results, state->debug_plan.relocation_count);
    }
    // The sections of strings merged, a kind after another, each ending with a sync.
    if (foreign_link_lanes_proceed(state) && state->debug)
    {
        foreign_debug_strings_lanes(&state->debug_plan);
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
