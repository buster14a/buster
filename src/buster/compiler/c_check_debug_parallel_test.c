// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2540: partition the real debug producer after one emission, then compare the complete object and every native
// debug attachment with the one-lane result. Small fixtures force the lane path independently of the driver's cost
// threshold. The parser's retained statement ends and the driver's derived ends must give the same publication.
// Included by c_check_debug_test.c after its source and Tier 1 fixtures.

static bool check_debug_parallel_test_bytes(const void* a, const void* b, uint64_t bytes)
{
    return bytes == 0 || (a != NULL && b != NULL && memcmp(a, b, bytes) == 0);
}

// All six sections and every relocation descriptor matter: the original line tests compare only the five core
// sections, which would miss rebasing a location list or a file-scope/static-local address incorrectly.
static bool check_debug_parallel_test_equal(const CheckDebug* a, const CheckDebug* b)
{
    bool same = check_debug_test_same(a, b) && a->raw_rows == b->raw_rows && a->object.function_count == b->object.function_count &&
                a->object.extra.field_count == b->object.extra.field_count && a->object.extra.address_count == b->object.extra.address_count &&
                check_debug_parallel_test_bytes(a->object.functions, b->object.functions, (uint64_t)a->object.function_count * sizeof(SymbolId)) &&
                check_debug_parallel_test_bytes(a->object.line_addresses, b->object.line_addresses, (uint64_t)a->object.function_count * sizeof(uint32_t)) &&
                check_debug_parallel_test_bytes(a->object.fields, b->object.fields, BUSTER_OBJECT_DEBUG_FIELDS * sizeof(uint32_t)) &&
                check_debug_parallel_test_bytes(a->object.extra.fields, b->object.extra.fields, (uint64_t)a->object.extra.field_count * sizeof(NativeDebugField)) &&
                check_debug_parallel_test_bytes(a->object.extra.addresses, b->object.extra.addresses,
                                                (uint64_t)a->object.extra.address_count * sizeof(NativeDebugAddress));
    for (uint32_t s = 0; same && s < BUSTER_NATIVE_DEBUG_SECTIONS; s += 1)
    {
        const String8 first = a->object.sections[s];
        const String8 second = b->object.sections[s];
        same = first.length == second.length && check_debug_parallel_test_bytes(first.pointer, second.pointer, first.length) &&
               b->attach.sections[s].length == second.length &&
               check_debug_parallel_test_bytes(b->attach.sections[s].pointer, second.pointer, second.length);
    }
    for (uint32_t f = 0; same && f < a->unit.file_count; f += 1)
    {
        same = a->unit.files[f].length == b->unit.files[f].length &&
               check_debug_parallel_test_bytes(a->unit.files[f].pointer, b->unit.files[f].pointer, a->unit.files[f].length);
    }
    for (uint32_t f = 0; same && f < a->unit.function_count; f += 1)
    {
        const DebugFunction first = a->unit.functions[f];
        const DebugFunction second = b->unit.functions[f];
        same = first.name.length == second.name.length && check_debug_parallel_test_bytes(first.name.pointer, second.name.pointer, first.name.length) &&
               first.size == second.size && first.first_row == second.first_row && first.row_count == second.row_count && first.file == second.file &&
               first.line == second.line && first.prologue_end == second.prologue_end;
    }
    return same;
}

static Object check_debug_parallel_test_object(CheckDebugTestUnit* unit, const CheckDebug* debug, Arena* scratch)
{
    ObjectUnits units = { 0 };
    ObjectSymbols symbols = { 0 };
    Object object = { 0 };
    const bool ready = link_check(&unit->code.link) == LINK_ERROR_NONE && object_prepare(&units, &unit->code.link, 1, scratch) &&
                       object_map_symbols(&symbols, &unit->code.link, scratch);
    if (ready)
    {
        const ObjectOptions options = { .debug = &debug->object, .debug_count = 1 };
        object = object_build(&unit->code.link, &units, &symbols, 0, options, (String8){ .pointer = "parallel.c", .length = 10 }, scratch);
    }
    return object;
}

typedef struct CheckDebugParallelTestBoard CheckDebugParallelTestBoard;
struct CheckDebugParallelTestBoard
{
    CheckEmitBoard board;
    CheckProgramLanes owner;
    CheckDebugTestUnit* unit;
    Parser* parser;
    Preprocessor* pp;
    Arena output;
    Arena scratch;
    CheckDebug debug;
    bool built;
};

// Match the multi-unit driver's last active unit: its owner still has work, and two lanes whose units finished
// already help its debug partitions. The board's completion handoff must finish before the owner can release them.
static void check_debug_parallel_test_board_lane(void* argument)
{
    CheckDebugParallelTestBoard* run = argument;
    const uint32_t index = lane_index();
    const Lane group = lane_alone();
    if (index == 0)
    {
        const CheckDebugParallel parallel = { .owner = &run->owner, .lanes = 3 };
        run->built = check_debug_build_parallel(&run->debug, &run->unit->selected.program, &run->unit->rows, run->parser, run->pp,
                                                 &run->output, &run->scratch, &parallel);
        __atomic_store_n(&run->board.taking, 0, __ATOMIC_RELEASE);
        lane_advance(&run->board.generation);
    }
    else
    {
        check_program_emit_help(&run->board, index);
    }
    lane_restore(group);
}

static void check_debug_parallel_test_board(CheckDebugTestTally* tally, CheckDebugTestUnit* unit, Parser* parser, Preprocessor* pp,
                                            const CheckDebug* baseline, const Object* reference, const char* path)
{
    Arena arena = arena_reserve(UINT64_C(1) << 32);
    CheckDebugParallelTestBoard* run = BUSTER_ARENA_PUSH_ARRAY(&arena, CheckDebugParallelTestBoard, 1);
    bool ready = run != NULL;
    if (ready)
    {
        *run = (CheckDebugParallelTestBoard){
            .board = { .lanes = 3, .taking = 1 },
            .owner = { .lanes = 3, .board_lane = 0, .board_pause_microseconds = 1000 },
            .unit = unit,
            .parser = parser,
            .pp = pp,
            .output = arena_reserve(UINT64_C(1) << 32),
            .scratch = arena_reserve(UINT64_C(1) << 32),
        };
        run->owner.board = &run->board;
        ready = run->output.base != NULL && run->scratch.base != NULL;
    }
    const bool started = ready && lane_run(3, check_debug_parallel_test_board_lane, run, NULL);
    check_debug_test_expect(tally, started && run->built && run->board.others != 0 && run->debug.line_parts > 1 && run->debug.value_parts > 1 && run->scratch.length == 0 &&
                                    check_debug_parallel_test_equal(baseline, &run->debug),
                            "idle units' workers actually help debug publication and preserve its sections and relocations", path);
    const Object object = started && run->built ? check_debug_parallel_test_object(unit, &run->debug, &run->scratch) : (Object){ 0 };
    check_debug_test_expect(tally, object.bytes != NULL && object.error == OBJECT_ERROR_NONE && object.size == reference->size &&
                                    check_debug_parallel_test_bytes(object.bytes, reference->bytes, object.size),
                            "the units' shared debug board publishes the complete one-lane object", path);
    if (run != NULL)
    {
        arena_release(&run->scratch);
        arena_release(&run->output);
    }
    arena_release(&arena);
}

// Find scratch room the serial producer can use, then deny the parallel attempt every extra byte. Optional worker
// bookkeeping must not turn a unit that fits on one lane into a rejected compile or leave partial output attached.
static void check_debug_parallel_test_bounded(CheckDebugTestTally* tally, CheckDebugTestUnit* unit, Parser* parser, Preprocessor* pp,
                                              const CheckDebug* baseline, const Object* reference, uint64_t room, const char* path)
{
    Arena output = arena_reserve(UINT64_C(1) << 32);
    Arena scratch = arena_reserve(UINT64_C(1) << 32);
    const uint64_t capacity = scratch.capacity;
    const bool ready = output.base != NULL && scratch.base != NULL && room <= capacity;
    uint64_t low = 0;
    uint64_t high = room;
    while (ready && high - low > 1)
    {
        const uint64_t middle = low + (high - low) / 2;
        scratch.capacity = middle;
        CheckDebug probe = { 0 };
        const bool fit = check_debug_build(&probe, &unit->selected.program, &unit->rows, parser, pp, &output, &scratch);
        high = fit ? middle : high;
        low = fit ? low : middle;
        arena_pop_to(&output, 0);
    }
    scratch.capacity = high;
    const CheckDebugParallel parallel = { .lanes = 8 };
    CheckDebug debug = { 0 };
    const bool built = ready && check_debug_build_parallel(&debug, &unit->selected.program, &unit->rows, parser, pp, &output, &scratch, &parallel);
    check_debug_test_expect(tally, built && debug.value_parts == 0 && scratch.length == 0 && check_debug_parallel_test_equal(baseline, &debug),
                            "parallel scratch exhaustion retries the serial producer without changing its publication", path);
    scratch.capacity = capacity;
    const Object object = built ? check_debug_parallel_test_object(unit, &debug, &scratch) : (Object){ 0 };
    check_debug_test_expect(tally, object.bytes != NULL && object.error == OBJECT_ERROR_NONE && object.size == reference->size &&
                                    check_debug_parallel_test_bytes(object.bytes, reference->bytes, object.size),
                            "bounded scratch preserves the complete serial debug object", path);
    arena_release(&scratch);
    arena_release(&output);
}

static void check_debug_parallel_test_source(CheckDebugTestTally* tally, const char* directory, const char* path, bool tier1, bool missing_probe, bool cross_check)
{
    static InternTable identifiers;
    static Preprocessor pp;
    static Parser parser;
    CheckDebugTestUnit unit;
    check_debug_test_compile(&unit, &pp, &parser, &identifiers, path, directory, false);
    CheckProgramLanes emission = { .lanes = 1, .tier1 = tier1, .tier1_strict = tier1 };
    if (unit.ready && tier1)
    {
        unit.ready = check_program_emit_lanes(&unit.code, &unit.selected.program, &parser, &identifiers, unit.selected.data.capacity, false,
                                               &unit.output, &unit.bytes, &unit.scratch, NULL, &unit.rows, false, true, &emission);
    }
    CheckDataResult published = { 0 };
    const CheckProgram* program = &unit.selected.program;
    unit.ready = unit.ready && check_data_publish(&unit.selected.data, &unit.types, program->stream, program->object_symbols, program->object_count,
                                                 &unit.code.link, 0, &unit.bytes, &unit.scratch, &published);
    check_debug_test_expect(tally, unit.ready, "prepare the parallel debug fixture's emitted code and static data", path);
    if (unit.ready && missing_probe)
    {
        bool missing = false;
        for (uint32_t f = 0; f < pp.file_count; f += 1)
        {
            missing |= pp.files[f].data == BUSTER_PP_NONE;
        }
        check_debug_test_expect(tally, missing && program->body_count > 1,
                                "missing-header fixture retains a failed include probe and multiple emitted bodies", path);
    }
    if (unit.ready && tier1)
    {
        uint32_t instances = 0;
        uint32_t dead = 0;
        for (uint32_t b = 0; b < program->body_count; b += 1)
        {
            instances += unit.rows.values[b].inline_count;
            dead += unit.rows.dead != NULL && unit.rows.dead[b] != 0;
        }
        check_debug_test_expect(tally, instances != 0 && dead != 0,
                                "parallel origin fixtures contain actual inline instances and dead abstract callees", path);
    }
    uint32_t* ends = parser.ends;
    for (uint32_t derived = 0; unit.ready && derived < 2; derived += 1)
    {
        parser.ends = derived != 0 ? NULL : ends;
        Arena baseline_output = arena_reserve(UINT64_C(1) << 32);
        Arena baseline_scratch = arena_reserve(UINT64_C(1) << 32);
        CheckDebug baseline = { 0 };
        const bool built = baseline_output.base != NULL && baseline_scratch.base != NULL &&
                           check_debug_build(&baseline, program, &unit.rows, &parser, &pp, &baseline_output, &baseline_scratch);
        check_debug_test_expect(tally, built, "make the serial debug reference", path);
        const uint64_t serial_scratch = baseline_scratch.peak;
        const Object reference = built ? check_debug_parallel_test_object(&unit, &baseline, &baseline_scratch) : (Object){ 0 };
        check_debug_test_expect(tally, built && reference.bytes != NULL && reference.error == OBJECT_ERROR_NONE,
                                "build the complete serial debug object", path);
        static const uint32_t counts[] = { 2, 3, 8, 3 };
        for (uint32_t v = 0; built && reference.bytes != NULL && v < BUSTER_ARRAY_LENGTH(counts); v += 1)
        {
            Arena output = arena_reserve(UINT64_C(1) << 32);
            Arena scratch = arena_reserve(UINT64_C(1) << 32);
            // Failed pinning makes lane_run report a failure even after workers have taken parts. The serial drain
            // must finish only untaken parts; running the completed ones twice corrupts the joined streams.
            const uint32_t cpus[] = { UINT32_MAX, UINT32_MAX, UINT32_MAX };
            CheckProgramLanes unpinned = { .lanes = 3, .cpus = cpus };
            const bool refuse_pin = v + 1 == BUSTER_ARRAY_LENGTH(counts);
            const CheckDebugParallel parallel = { .owner = refuse_pin ? &unpinned : NULL, .lanes = counts[v] };
            CheckDebug debug = { 0 };
            const bool made = output.base != NULL && scratch.base != NULL &&
                              check_debug_build_parallel(&debug, program, &unit.rows, &parser, &pp, &output, &scratch, &parallel);
            char detail[PATH_MAX + 64];
            snprintf(detail, sizeof(detail), "%s, %u lanes%s, %s ends", path, counts[v], refuse_pin ? " unpinned" : "", derived != 0 ? "derived" : "retained");
            check_debug_test_expect(tally, made && (program->body_count <= 1 || (debug.line_parts > 1 && debug.value_parts > 1)),
                                    "multi-body fixtures actually join parallel line and value parts", detail);
            check_debug_test_expect(tally, made && scratch.length == 0 && check_debug_parallel_test_equal(&baseline, &debug),
                                    "parallel sections, file numbering, rows and relocation descriptors equal the serial publication", detail);
            check_debug_test_expect(tally, made && native_debug_extra_valid(debug.object.sections, &debug.object.extra),
                                    "joined range/location references and static addresses are valid native debug descriptors", detail);
            const Object object = made ? check_debug_parallel_test_object(&unit, &debug, &scratch) : (Object){ 0 };
            const bool identical = object.bytes != NULL && object.error == OBJECT_ERROR_NONE && object.size == reference.size &&
                                   check_debug_parallel_test_bytes(object.bytes, reference.bytes, object.size);
            check_debug_test_expect(tally, identical, "parallel debug emission produces the complete serial object's bytes", detail);
            if (cross_check && identical && derived != 0 && counts[v] == 8)
            {
                char filename[PATH_MAX + 24];
                char report[PATH_MAX + 48];
                char errors[PATH_MAX + 48];
                snprintf(filename, sizeof(filename), "%s.parallel.o", path);
                snprintf(report, sizeof(report), "%s.verify", filename);
                snprintf(errors, sizeof(errors), "%s.errors", filename);
                const bool written = foreign_test_write(filename, object.bytes, object.size);
                char* arguments[] = { (char*)"llvm-dwarfdump", (char*)"--verify", filename, NULL };
                const bool verified = written && object_test_run(arguments, report, errors) == 0;
                const String8 verification = verified ? foreign_test_read(&scratch, report) : (String8){ 0 };
                check_debug_test_expect(tally, verification.pointer != NULL && strstr(verification.pointer, "No errors.") != NULL,
                                        "llvm-dwarfdump verifies the forced parallel object's complete DWARF", errors);
            }
            arena_release(&scratch);
            arena_release(&output);
        }
        if (built && reference.bytes != NULL && derived != 0 && program->body_count >= 33)
        {
            check_debug_parallel_test_board(tally, &unit, &parser, &pp, &baseline, &reference, path);
            check_debug_parallel_test_bounded(tally, &unit, &parser, &pp, &baseline, &reference, serial_scratch, path);
        }
        arena_release(&baseline_scratch);
        arena_release(&baseline_output);
    }
    parser.ends = ends;
    check_program_lanes_release(&emission);
    check_debug_test_close(&unit);
    parse_release(&parser);
    pp_release(&pp);
    intern_release(&identifiers);
}

static void check_debug_parallel_test(CheckDebugTestTally* tally, const char* directory, bool cross_check)
{
    static const struct
    {
        const char* name;
        const char* text;
        bool tier1;
        bool missing_probe;
    } fixtures[] = {
        {
            .name = "dbg_parallel_empty.c",
            .text = "int parallel_global = 7;\n",
        },
        {
            .name = "dbg_parallel_tiny.c",
            .text = "int parallel_tiny(int input) { static int step = 3; int value = input + step; { int inner = value + 1; value += inner; } return value; }\n",
        },
        {
            .name = "dbg_parallel_clones.c",
            .text = "int parallel_before(int x) { int value = x + 1; return value; }\n"
                    "__attribute__((target_clones(\"default\", \"sse4.2\", \"avx2\")))\n"
                    "int parallel_clone(int input) { int value = input; for (int i = 0; i < 3; i++) { int inner = i + input; value += inner; } return value; }\n"
                    "int parallel_after(int x) { int value = x - 1; return value; }\n"
                    "int main(void) { return parallel_clone(parallel_before(parallel_after(2))) != 11; }\n",
        },
        {
            .name = "dbg_parallel_inline.c",
            .text = check_debug_tier1_inline_source,
            .tier1 = true,
        },
        {
            .name = "dbg_parallel_forward.c",
            .text = check_debug_tier1_forward_source,
            .tier1 = true,
        },
        {
            .name = "dbg_parallel_probe.c",
            .text = "#if __has_include(\"buster-debug-parallel-absent-2540.h\")\n"
                    "#error the parallel debug fixture requires a missing header\n"
                    "#endif\n"
                    "int parallel_probe_before(int x) { int value = x + 1; return value; }\n"
                    "int parallel_probe_after(int x) { int value = x - 1; return value; }\n"
                    "int main(void) { return parallel_probe_after(parallel_probe_before(3)) != 3; }\n",
            .missing_probe = true,
        },
    };
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(fixtures); f += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", directory, fixtures[f].name);
        const bool written = foreign_test_write(path, fixtures[f].text, strlen(fixtures[f].text));
        check_debug_test_expect(tally, written, "write a forced parallel debug fixture", path);
        if (written)
        {
            check_debug_parallel_test_source(tally, directory, path, fixtures[f].tier1, fixtures[f].missing_probe, cross_check);
        }
    }
    // The existing source fixture includes a header, an include inside a function, nested macros and named #lines.
    char source[PATH_MAX];
    snprintf(source, sizeof(source), "%s/dbg_rows.c", directory);
    check_debug_parallel_test_source(tally, directory, source, false, false, cross_check);
    char* generated = malloc(1u << 16);
    static const uint32_t functions[] = { 16, 33 };
    for (uint32_t f = 0; generated != NULL && f < BUSTER_ARRAY_LENGTH(functions); f += 1)
    {
        snprintf(source, sizeof(source), "%s/dbg_parallel_%u.c", directory, functions[f]);
        const uint64_t length = check_debug_test_generate(tally, generated, 1u << 16, functions[f], true);
        const bool written = length < (1u << 16) && foreign_test_write(source, generated, length);
        check_debug_test_expect(tally, written, "write a multi-part debug fixture with uneven bodies and named source files", source);
        if (written)
        {
            check_debug_parallel_test_source(tally, directory, source, false, false, cross_check);
        }
    }
    check_debug_test_expect(tally, generated != NULL, "reserve the generated parallel fixtures", NULL);
    free(generated);
}
