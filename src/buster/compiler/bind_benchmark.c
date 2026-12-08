// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Binding's benchmark: what joining the C runtime to a program's link and binding its names costs
// (docs/object-writer-and-linker.md, "Step 5's phases, data-parallel" and "Static links, as built").
//
// Usage: build/compiler benchmark-bind [--functions LIST] [--discards LIST] [--blocked LIST] [--seed N]
//
// Run it under the 9700X's lock pinned to one CPU (taskset -c 2 ...). For each count of workers in --functions (1, 64,
// 2000 and 102400 by default), a generated program that calls libc, of 200 workers per unit as synth's translation
// units have (one unit below 200), with 8 globals and 2 thread-locals per unit, is bound against the
// dynamic PIE's runtime, a static executable's, a static PIE's and a shared library's, and against the dynamic PIE's
// with libm named as -lm names it (runtime_libraries_import, Bind.libraries): the cost of a library on the line that a
// program doesn't need, each of its names looked up in libm's and libmvec's exports too. libm's import itself is timed
// first (runtime_libraries_import, from its script to the libraries' indices). Each figure is the median of
// BUSTER_BIND_BENCHMARK_RUNS runs after a warm-up, each run on the same link put
// back as it was before (its counts, arenas and the symbol columns binding writes, and binding's own state):
//   - match: the program's global symbols looked up in the runtime's names (bind_match), per global symbol;
//   - begin: bind_begin, the match and the crt objects before the program joined;
//   - closure (the static runtimes', a static executable's and a static PIE's): the members the link needs found
//     (bind_closure), per member found;
//   - end: bind_end, after the program's atoms: the members joined (for a static runtime, the closure among it), every
//     name bound, the crt objects after the program joined, and the exports found.
// Then the joins of members made by hand that each discard a COMDAT group (bind_benchmark_discards), per member, for
// members of 1 to 1,024 atoms (--discards takes the list of sizes). Then, for each static runtime, the closure of a
// link of main and weak definitions of N names that members define too (bind_benchmark_blocked), per closure: none,
// then 1 to 1,024 (--blocked takes the list of counts) of the names that the members of a link of main alone refer to,
// whose references then load nothing, so that the closure shrinks, and of names of members that link doesn't load and
// its members don't refer to, which leave the closure its size.
// Cycles and instructions come from the hardware counters (zero when unavailable). The exit status is 1 if the arguments
// are invalid, or a program can't be made or bound.

#include "host_isa.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>

// OS-dependent includes
#include <time.h>
#include <unistd.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>

typedef struct String8 String8;
struct String8
{
    char* pointer;
    uint64_t length;
};

#ifndef BUSTER_ARRAY_LENGTH
#define BUSTER_ARRAY_LENGTH(x) (sizeof(x) / sizeof((x)[0]))
#endif

// The encoder's other entry points serve its own tests and benchmark: the generated programs use x86_encode alone.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "buster/compiler/x86_64_encoder.c"
#pragma clang diagnostic pop
#include "buster/compiler/lane.c"
#include "buster/compiler/link.c"
#include "buster/compiler/link_program.c"
// The import's relocation types are the object writer's (object_relocation_types).
#include "buster/compiler/object_writer.c"
#include "buster/compiler/import.c"
#include "buster/compiler/runtime.c"
#include "buster/compiler/bind.c"

#define BUSTER_BIND_BENCHMARK_RUNS 21
#define BUSTER_BIND_BENCHMARK_MAX_PROGRAMS 16
#define BUSTER_BIND_BENCHMARK_UNIT_FUNCTIONS 200
#define BUSTER_BIND_BENCHMARK_ARENA_BYTES (1ull << 34)

static const uint32_t bind_benchmark_default_functions[] = {
    1,
    64,
    2000,
    102400,
};

// Each kind's runtime, as the rows name it.
static const char* const bind_benchmark_kind_names[RUNTIME_KINDS] = {
    [RUNTIME_KIND_DYNAMIC] = "the dynamic PIE's",
    [RUNTIME_KIND_STATIC] = "the static",
    [RUNTIME_KIND_STATIC_PIE] = "the static PIE's",
    [RUNTIME_KIND_SHARED] = "the shared library's",
    [RUNTIME_KIND_NO_PIE] = "the position-dependent executable's",
};

// ---------------------------------------------------------------------------------------------------------------------
// The clock and the hardware counters

static uint64_t bind_benchmark_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

// A counter of `config` (PERF_COUNT_HW_*) for the calling thread in user space, or -1 where perf_event_open refuses.
static int bind_benchmark_counter(uint64_t config)
{
    struct perf_event_attr attributes;
    memset(&attributes, 0, sizeof(attributes));
    attributes.size = sizeof(attributes);
    attributes.type = PERF_TYPE_HARDWARE;
    attributes.config = config;
    attributes.exclude_kernel = 1;
    attributes.exclude_hv = 1;
    return (int)syscall(SYS_perf_event_open, &attributes, 0, -1, -1, PERF_FLAG_FD_CLOEXEC);
}

static uint64_t bind_benchmark_count(int counter)
{
    uint64_t result = 0;
    if (counter < 0 || read(counter, &result, sizeof(result)) != (ssize_t)sizeof(result))
    {
        result = 0;
    }
    return result;
}

static int bind_benchmark_compare(const void* a, const void* b)
{
    const uint64_t x = *(const uint64_t*)a;
    const uint64_t y = *(const uint64_t*)b;
    return (x > y) - (x < y);
}

static uint64_t bind_benchmark_median(uint64_t* values, uint64_t count)
{
    qsort(values, count, sizeof(uint64_t), bind_benchmark_compare);
    return values[count / 2];
}

// A figure's runs: time, cycles and instructions.
typedef struct BindBenchmarkFigure BindBenchmarkFigure;
struct BindBenchmarkFigure
{
    uint64_t nanoseconds[BUSTER_BIND_BENCHMARK_RUNS];
    uint64_t cycles[BUSTER_BIND_BENCHMARK_RUNS];
    uint64_t instructions[BUSTER_BIND_BENCHMARK_RUNS];
};

typedef struct BindBenchmarkClock BindBenchmarkClock;
struct BindBenchmarkClock
{
    int cycles_counter;
    int instructions_counter;
    uint64_t start;
    uint64_t cycles;
    uint64_t instructions;
};

static void bind_benchmark_start(BindBenchmarkClock* clock)
{
    clock->cycles = bind_benchmark_count(clock->cycles_counter);
    clock->instructions = bind_benchmark_count(clock->instructions_counter);
    clock->start = bind_benchmark_now();
}

// Records the time since bind_benchmark_start in run `run` of the figure, unless it is the warm-up (run 0).
static void bind_benchmark_stop(BindBenchmarkClock* clock, BindBenchmarkFigure* figure, uint32_t run)
{
    const uint64_t end = bind_benchmark_now();
    if (run != 0)
    {
        figure->cycles[run - 1] = bind_benchmark_count(clock->cycles_counter) - clock->cycles;
        figure->instructions[run - 1] = bind_benchmark_count(clock->instructions_counter) - clock->instructions;
        figure->nanoseconds[run - 1] = end - clock->start;
    }
}

// Prints a figure's medians, per item when `items` isn't 0, and else for the whole run.
static void bind_benchmark_print(const char* what, BindBenchmarkFigure* figure, uint64_t items, const char* item)
{
    const double time = (double)bind_benchmark_median(figure->nanoseconds, BUSTER_BIND_BENCHMARK_RUNS);
    const double cycle_count = (double)bind_benchmark_median(figure->cycles, BUSTER_BIND_BENCHMARK_RUNS);
    const double instruction_count = (double)bind_benchmark_median(figure->instructions, BUSTER_BIND_BENCHMARK_RUNS);
    const double ipc = cycle_count != 0 ? instruction_count / cycle_count : 0.0;
    if (items != 0)
    {
        printf("  %-18s %10.2f µs  %7.2f ns/%s  %8.2f cycles/%s  %8.2f instructions/%s  IPC %4.2f\n", what, time / 1000.0, time / (double)items, item, cycle_count / (double)items,
               item, instruction_count / (double)items, item, ipc);
    }
    else
    {
        printf("  %-18s %10.2f µs  %10.0f cycles  %10.0f instructions  IPC %4.2f\n", what, time / 1000.0, cycle_count, instruction_count, ipc);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Putting a link back as it was

// What binding writes in a link, as it was: the tables' counts, the arenas' lengths, and the symbol columns binding
// may write, copied.
typedef struct BindBenchmarkMark BindBenchmarkMark;
struct BindBenchmarkMark
{
    uint32_t names;
    uint32_t atoms;
    uint32_t symbols;
    uint32_t fixups;
    uint32_t wide_addends;
    uint32_t priorities;
    uint64_t name_bytes;
    uint64_t bytes;
    AtomId* atom;
    uint64_t* value;
    uint64_t* size;
    uint8_t* flags;
    uint8_t* source;
    uint16_t* version;
};

static bool bind_benchmark_mark(BindBenchmarkMark* mark, const Link* link, const Arena* bytes, Arena* arena)
{
    const LinkSymbols* symbols = &link->symbols;
    const uint32_t count = symbols->count;
    *mark = (BindBenchmarkMark){
        .names = link->names.count,
        .atoms = link->atoms.count,
        .symbols = count,
        .fixups = link->fixups.count,
        .wide_addends = link->fixups.wide_count,
        .priorities = link->priorities.count,
        .name_bytes = link->name_arena->length,
        .bytes = bytes->length,
    };
    mark->atom = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count);
    mark->value = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count);
    mark->size = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count);
    mark->flags = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, count);
    mark->source = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, count);
    mark->version = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, count);
    const bool result = mark->atom != 0 && mark->value != 0 && mark->size != 0 && mark->flags != 0 && mark->source != 0 && mark->version != 0;
    if (result)
    {
        memcpy(mark->atom, symbols->atom, count * sizeof(AtomId));
        memcpy(mark->value, symbols->value, count * sizeof(uint64_t));
        memcpy(mark->size, symbols->size, count * sizeof(uint64_t));
        memcpy(mark->flags, symbols->flags, count);
        memcpy(mark->source, symbols->source, count);
        memcpy(mark->version, symbols->version, count * sizeof(uint16_t));
    }
    return result;
}

static void bind_benchmark_restore(const BindBenchmarkMark* mark, Link* link, Arena* bytes)
{
    LinkSymbols* symbols = &link->symbols;
    const uint32_t count = mark->symbols;
    link->names.count = mark->names;
    link->atoms.count = mark->atoms;
    symbols->count = count;
    link->fixups.count = mark->fixups;
    link->fixups.wide_count = mark->wide_addends;
    link->priorities.count = mark->priorities;
    arena_pop_to(link->name_arena, mark->name_bytes);
    arena_pop_to(bytes, mark->bytes);
    memcpy(symbols->atom, mark->atom, count * sizeof(AtomId));
    memcpy(symbols->value, mark->value, count * sizeof(uint64_t));
    memcpy(symbols->size, mark->size, count * sizeof(uint64_t));
    memcpy(symbols->flags, mark->flags, count);
    memcpy(symbols->source, mark->source, count);
    memcpy(symbols->version, mark->version, count * sizeof(uint16_t));
}

// Binding's own state as it was, for bind_end's runs: the struct and the arrays it writes.
typedef struct BindBenchmarkState BindBenchmarkState;
struct BindBenchmarkState
{
    Bind bind;
    SymbolId* name_symbols;
    uint32_t* named;
    uint64_t* members;
    uint64_t* signatures;
};

static bool bind_benchmark_save(BindBenchmarkState* state, const Bind* bind, Arena* arena)
{
    const Runtime* runtime = bind->runtime;
    const uint32_t words = (runtime->member_count + 63) / 64;
    state->bind = *bind;
    state->name_symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, runtime->global_names.count);
    state->named = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, runtime->global_names.count);
    const uint32_t signature_words = (runtime->group_signatures + 63) / 64;
    state->members = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 2 * words + 1);
    state->signatures = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, signature_words + 1);
    const bool result = state->name_symbols != 0 && state->named != 0 && state->members != 0 && state->signatures != 0;
    if (result)
    {
        memcpy(state->name_symbols, bind->name_symbols, runtime->global_names.count * sizeof(SymbolId));
        memcpy(state->named, bind->named, runtime->global_names.count * sizeof(uint32_t));
        memcpy(state->members, bind->members_needed, words * sizeof(uint64_t));
        memcpy(state->members + words, bind->members_joined, words * sizeof(uint64_t));
        memcpy(state->signatures, bind->signatures, signature_words * sizeof(uint64_t));
    }
    return result;
}

static void bind_benchmark_load(const BindBenchmarkState* state, Bind* bind)
{
    const Runtime* runtime = state->bind.runtime;
    const uint32_t words = (runtime->member_count + 63) / 64;
    *bind = state->bind;
    memcpy(bind->name_symbols, state->name_symbols, runtime->global_names.count * sizeof(SymbolId));
    memcpy(bind->named, state->named, runtime->global_names.count * sizeof(uint32_t));
    memcpy(bind->members_needed, state->members, words * sizeof(uint64_t));
    memcpy(bind->members_joined, state->members + words, words * sizeof(uint64_t));
    memcpy(bind->signatures, state->signatures, (runtime->group_signatures + 63) / 64 * sizeof(uint64_t));
}

// ---------------------------------------------------------------------------------------------------------------------
// The programs

// The figures of a program's binding, in order.
typedef enum BindBenchmarkPhase
{
    BIND_BENCHMARK_MATCH,
    BIND_BENCHMARK_BEGIN,
    BIND_BENCHMARK_CLOSURE,
    BIND_BENCHMARK_END,
    BIND_BENCHMARK_PHASES,
} BindBenchmarkPhase;

static const char* const bind_benchmark_phase_names[BIND_BENCHMARK_PHASES] = {
    [BIND_BENCHMARK_MATCH] = "match",
    [BIND_BENCHMARK_BEGIN] = "bind_begin",
    [BIND_BENCHMARK_CLOSURE] = "closure",
    [BIND_BENCHMARK_END] = "bind_end",
};

// A program of `functions` workers bound with `libraries` named (or 0): the match, bind_begin, the closure (for a static
// runtime) and bind_end measured in the runs, which figure[phase] holds, and the members found in *members. Its link
// stays in `program`.
static bool bind_benchmark_program(LinkProgram* program, const Runtime* runtime, const RuntimeLibraries* libraries, uint32_t functions, uint64_t seed,
                                   BindBenchmarkClock* clock, BindBenchmarkFigure* figure, uint32_t* globals, uint32_t* members, Arena* arena)
{
    LinkProgramOptions options = link_program_default_options();
    const uint32_t units = functions / BUSTER_BIND_BENCHMARK_UNIT_FUNCTIONS > 0 ? functions / BUSTER_BIND_BENCHMARK_UNIT_FUNCTIONS : 1;
    options.seed = seed;
    options.units = units;
    options.functions = functions;
    options.globals = 8 * units;
    options.thread_locals = 2 * units;
    options.init_functions = units;
    options.fini_functions = units;
    options.absolute = false;
    options.libc = true;
    uint64_t name_bytes = 0;
    uint64_t atom_bytes = 0;
    const LinkCapacity extra = bind_capacity(runtime, &name_bytes, &atom_bytes);
    bool result = link_program_generate_begin(program, options, extra, name_bytes, atom_bytes);
    Link* link = &program->link;
    BindBenchmarkMark begun;
    result = result && bind_benchmark_mark(&begun, link, &program->bytes, arena);
    uint32_t global_count = 0;
    for (SymbolId symbol = 1; result && symbol < link->symbols.count; symbol += 1)
    {
        global_count += link->symbols.name[symbol] != 0 && (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL ? 1 : 0;
    }
    *globals = global_count;
    // The match and bind_begin, each run from the program's symbols as they were.
    const uint64_t bind_arena = arena->length;
    Bind bind;
    for (uint32_t run = 0; result && run < BUSTER_BIND_BENCHMARK_RUNS + 1; run += 1)
    {
        // A binding's arrays for the match alone, from a bind_begin taken back.
        bind_benchmark_restore(&begun, link, &program->bytes);
        result = bind_begin(&bind, link, runtime, &program->bytes, units, arena);
        bind_benchmark_restore(&begun, link, &program->bytes);
        if (result)
        {
            memset(bind.name_symbols, 0, runtime->global_names.count * sizeof(SymbolId));
            bind.named_count = 0;
            bind_benchmark_start(clock);
            bind_match(&bind, link, 1, link->symbols.count);
            bind_benchmark_stop(clock, &figure[BIND_BENCHMARK_MATCH], run);
        }
        bind_benchmark_restore(&begun, link, &program->bytes);
        arena_pop_to(arena, bind_arena);
        bind_benchmark_start(clock);
        result = result && bind_begin(&bind, link, runtime, &program->bytes, units, arena);
        bind_benchmark_stop(clock, &figure[BIND_BENCHMARK_BEGIN], run);
        arena_pop_to(arena, bind_arena);
    }
    // bind_end, each run from the program's atoms as they were after bind_begin.
    if (result)
    {
        bind_benchmark_restore(&begun, link, &program->bytes);
        result = bind_begin(&bind, link, runtime, &program->bytes, units, arena) && link_program_generate_atoms(program);
    }
    // The libraries named with -l, which binding takes between bind_begin and bind_end, as the driver sets them.
    bind.libraries = libraries;
    BindBenchmarkMark atoms_added;
    BindBenchmarkState state;
    result = result && bind_benchmark_mark(&atoms_added, link, &program->bytes, arena) && bind_benchmark_save(&state, &bind, arena);
    // The closure alone, from binding's state after bind_begin: the program defines its names before it, so the names it
    // has are all matched.
    const uint32_t words = (runtime->member_count + 63) / 64;
    for (uint32_t run = 0; result && runtime_kind_is_static(runtime->kind) && run < BUSTER_BIND_BENCHMARK_RUNS + 1; run += 1)
    {
        bind_benchmark_restore(&atoms_added, link, &program->bytes);
        bind_benchmark_load(&state, &bind);
        bind_benchmark_start(clock);
        bind_closure(&bind, link);
        bind_benchmark_stop(clock, &figure[BIND_BENCHMARK_CLOSURE], run);
    }
    for (uint32_t run = 0; result && run < BUSTER_BIND_BENCHMARK_RUNS + 1; run += 1)
    {
        bind_benchmark_restore(&atoms_added, link, &program->bytes);
        bind_benchmark_load(&state, &bind);
        bind_benchmark_start(clock);
        result = bind_end(&bind, link);
        bind_benchmark_stop(clock, &figure[BIND_BENCHMARK_END], run);
    }
    uint32_t joined = 0;
    for (uint32_t w = 0; result && w < words; w += 1)
    {
        joined += (uint32_t)__builtin_popcountll(bind.members_joined[w]);
    }
    *members = joined;
    result = result && link_program_generate_end(program);
    return result;
}

static bool bind_benchmark_parse(const char* text, uint64_t* value)
{
    char* end = 0;
    const unsigned long long parsed = strtoull(text, &end, 10);
    const bool result = end != text && *end == 0;
    *value = result ? (uint64_t)parsed : *value;
    return result;
}

// A list of counts separated by commas.
static bool bind_benchmark_parse_list(const char* text, uint32_t* values, uint32_t* count)
{
    bool result = true;
    uint32_t n = 0;
    const char* cursor = text;
    while (result && *cursor != 0)
    {
        char* end = 0;
        const unsigned long long parsed = strtoull(cursor, &end, 10);
        result = end != cursor && (*end == ',' || *end == 0) && parsed >= 1 && parsed <= BUSTER_LINK_PROGRAM_MAX_COUNT && n < BUSTER_BIND_BENCHMARK_MAX_PROGRAMS;
        if (result)
        {
            values[n] = (uint32_t)parsed;
            n += 1;
            cursor = *end == ',' ? end + 1 : end;
        }
    }
    *count = n;
    return result && n != 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// The joins that discard COMDAT groups

#define BUSTER_BIND_BENCHMARK_DISCARD_ATOMS 4096
#define BUSTER_BIND_BENCHMARK_DISCARD_LOCALS 3
#define BUSTER_BIND_BENCHMARK_DISCARD_FIXUPS 12

static const uint32_t bind_benchmark_discard_sizes[] = { 1, 2, 4, 8, 16, 64, 256, 1024 };

// The joins of BUSTER_BIND_BENCHMARK_DISCARD_ATOMS / `count` members made by hand, of `count` atoms each, to a link
// that has their COMDAT groups' signature already, so that each discards its group: its first atom and every eighth
// after it (a libc member that discards one has 6 to 10 atoms and discards one). An atom has three local symbols and a
// global definition of a name of its own, and twelve fixups, to its local symbols and to its member's global ones, one
// in eight with a wide addend. The figure is one run's joins, per member.
static bool bind_benchmark_discards(uint32_t count, BindBenchmarkClock* clock, Arena* arena)
{
    static BindBenchmarkFigure figure;
    static uint64_t data[BUSTER_BIND_BENCHMARK_DISCARD_FIXUPS];
    const uint64_t length = arena->length;
    const uint32_t members = BUSTER_BIND_BENCHMARK_DISCARD_ATOMS / count;
    const uint32_t atom_total = members * count;
    const uint32_t piece_count = RUNTIME_OBJECTS + members;
    const uint32_t symbols_each = BUSTER_BIND_BENCHMARK_DISCARD_LOCALS + 1;
    const LinkCapacity capacity = {
        .names = atom_total + 8,
        .atoms = atom_total + 8,
        .symbols = symbols_each * atom_total + 8,
        .fixups = BUSTER_BIND_BENCHMARK_DISCARD_FIXUPS * atom_total + 8,
        .wide_addends = BUSTER_BIND_BENCHMARK_DISCARD_FIXUPS * atom_total + 8,
        .priorities = 8,
    };
    RuntimePiece* pieces = BUSTER_ARENA_PUSH_ARRAY(arena, RuntimePiece, piece_count);
    RuntimeGroup* groups = BUSTER_ARENA_PUSH_ARRAY(arena, RuntimeGroup, members);
    uint32_t* group_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)piece_count + 1);
    AtomId* group_atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, atom_total);
    uint32_t* symbol_names = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)capacity.symbols + 1);
    SymbolId* globals = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, count);
    SymbolId* name_symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, atom_total);
    uint32_t* named = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atom_total);
    Runtime runtime = {
        .kind = RUNTIME_KIND_STATIC,
        .pieces = pieces,
        .member_count = members,
        .symbol_names = symbol_names,
        .group_begin = group_begin,
        .groups = groups,
        .group_atoms = group_atoms,
        .group_signatures = 1,
        .global_names = { .count = atom_total },
    };
    Link link = { 0 };
    // The link's tables and names start 2,112 and 1,344 bytes into their pages, the runtime's at their pages' starts: with
    // both at the same place in a page, as two reservations of one layout are, a record's load from the runtime and the
    // store of the record before it to the link share their addresses' low twelve bits, which a link's tables and a
    // runtime's or a snapshot's, laid out apart, don't, and the processor takes for a store to forward from.
    Arena tables = arena_reserve(link_capacity_bytes(capacity) + 4096);
    Arena names = arena_reserve(1ull << 22);
    Arena bytes = arena_reserve(1ull << 24);
    runtime.tables = arena_reserve(link_capacity_bytes(capacity));
    runtime.names = arena_reserve(1ull << 22);
    bool result = pieces != 0 && groups != 0 && group_begin != 0 && group_atoms != 0 && symbol_names != 0 && globals != 0 && name_symbols != 0 && named != 0 && names.base != 0 &&
                  bytes.base != 0 && runtime.names.base != 0 && arena_push(&tables, 2112, 64) != 0 && arena_push(&names, 1344, 64) != 0 &&
                  link_initialize(&runtime.link, &runtime.tables, &runtime.names, capacity) && link_initialize(&link, &tables, &names, capacity);
    if (result)
    {
        memset(symbol_names, 0, ((uint64_t)capacity.symbols + 1) * sizeof(uint32_t));
        memset(group_begin, 0, ((uint64_t)RUNTIME_OBJECTS + 1) * sizeof(uint32_t));
        for (uint32_t p = 0; p < RUNTIME_OBJECTS; p += 1)
        {
            pieces[p].begin = import_mark(&runtime.link, &runtime.files);
            pieces[p].end = pieces[p].begin;
        }
    }
    uint32_t grouped = 0;
    uint32_t entry = 0;
    for (uint32_t m = 0; result && m < members; m += 1)
    {
        RuntimePiece* piece = &pieces[RUNTIME_OBJECTS + m];
        const AtomId atom_first = runtime.link.atoms.count;
        const SymbolId symbol_first = runtime.link.symbols.count;
        piece->begin = import_mark(&runtime.link, &runtime.files);
        groups[m] = (RuntimeGroup){
            .signature = 0,
            .first = grouped,
        };
        for (uint32_t a = 0; result && a < count; a += 1)
        {
            char name[24];
            const int name_length = snprintf(name, sizeof(name), "d%u", entry);
            const AtomId atom = link_add_atom(&runtime.link, BUSTER_LINK_CLASS_DATA, 3, sizeof(data), (uint8_t*)data, RUNTIME_OBJECTS + m);
            for (uint32_t l = 0; atom != 0 && l < BUSTER_BIND_BENCHMARK_DISCARD_LOCALS; l += 1)
            {
                link_add_symbol(&runtime.link, 0, atom, 8 * l, 8, BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_OBJECT, BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE);
            }
            const NameId global_name = atom != 0 ? link_add_name(&runtime.link, (const uint8_t*)name, (uint32_t)name_length) : 0;
            globals[a] = global_name != 0 ? link_add_symbol(&runtime.link, global_name, atom, 24, 8, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_OBJECT, BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE) : 0;
            result = globals[a] != 0;
            if (result)
            {
                symbol_names[globals[a]] = entry + 1;
                entry += 1;
            }
            if (result && a % 8 == 0)
            {
                group_atoms[grouped] = atom;
                grouped += 1;
            }
        }
        for (uint32_t a = 0; result && a < count; a += 1)
        {
            for (uint32_t j = 0; result && j < BUSTER_BIND_BENCHMARK_DISCARD_FIXUPS; j += 1)
            {
                const SymbolId target = j % 4 == 3 ? globals[(a + j) % count] : symbol_first + symbols_each * a + j % 4;
                result = link_add_fixup(&runtime.link, atom_first + a, 8 * j, BUSTER_LINK_FIXUP_ABS64, target, j % 8 == 5 ? (INT64_C(1) << 40) + j : j) != 0;
            }
        }
        groups[m].count = grouped - groups[m].first;
        group_begin[RUNTIME_OBJECTS + m + 1] = m + 1;
        piece->end = import_mark(&runtime.link, &runtime.files);
    }
    uint64_t signatures[1] = { 0 };
    Bind bind = { 0 };
    const uint64_t name_bytes = names.length;
    for (uint32_t run = 0; result && run < BUSTER_BIND_BENCHMARK_RUNS + 1; run += 1)
    {
        // The link and binding's state as they were: the link has no symbol of its own.
        link.names.count = 1;
        link.atoms.count = 1;
        link.symbols.count = 1;
        link.fixups.count = 1;
        link.fixups.wide_count = 1;
        link.priorities.count = 1;
        arena_pop_to(&names, name_bytes);
        arena_pop_to(&bytes, 0);
        memset(name_symbols, 0, atom_total * sizeof(SymbolId));
        signatures[0] = 1;
        bind = (Bind){
            .runtime = &runtime,
            .bytes = &bytes,
            .unit_base = 1,
            .name_symbols = name_symbols,
            .named = named,
            .signatures = signatures,
            .resolving = true,
        };
        bind_benchmark_start(clock);
        for (uint32_t m = 0; m < members; m += 1)
        {
            bind_join(&bind, &link, RUNTIME_OBJECTS + m);
        }
        bind_benchmark_stop(clock, &figure, run);
        result = bind.error == BIND_ERROR_NONE && link.error == LINK_ERROR_NONE && link.atoms.count == 1 + atom_total - grouped;
    }
    if (result)
    {
        char what[32];
        snprintf(what, sizeof(what), "%u atoms", count);
        bind_benchmark_print(what, &figure, members, "member");
    }
    arena_release(&tables);
    arena_release(&names);
    arena_release(&bytes);
    arena_release(&runtime.tables);
    arena_release(&runtime.names);
    arena_pop_to(arena, length);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The closure with names that the program and a member both define

#define BUSTER_BIND_BENCHMARK_BLOCKED_REPEATS 64
#define BUSTER_BIND_BENCHMARK_BLOCKED_OWN 16

static const uint32_t bind_benchmark_blocked_counts[] = { 1, 2, 4, 8, 16, 17, 24, 32, 64, 256, 1024 };

// The names a row's program can define, the global names' entries: those that the members a link of main alone loads
// refer to, in the members' order (a reference to one no longer loads its member, so the closure shrinks), and those of
// members that link doesn't load and whose names its members don't refer to (the closure stays as it was, with more
// names to tell its references from). No thread-local ones, which a function can't define, nor the linker's.
typedef struct BindBenchmarkBlocked BindBenchmarkBlocked;
struct BindBenchmarkBlocked
{
    uint32_t* referred;
    uint32_t* elsewhere;
    uint32_t referred_count;
    uint32_t elsewhere_count;
};

// A link of main and weak definitions of the `count` names in `entries`, begun against the runtime: bind_begin's state.
typedef struct BindBenchmarkOwn BindBenchmarkOwn;
struct BindBenchmarkOwn
{
    Link link;
    Arena tables;
    Arena names;
    Arena bytes;
    Bind bind;
};

static bool bind_benchmark_own_define(BindBenchmarkOwn* own, const uint8_t* name, uint32_t length, uint8_t flags)
{
    uint8_t* bytes = arena_push(&own->bytes, 8, 8);
    const NameId id = bytes != 0 ? link_add_name(&own->link, name, length) : 0;
    const SymbolId symbol = id != 0 ? link_add_symbol(&own->link, id, 0, 0, 0, flags, BUSTER_LINK_SOURCE_PROGRAM) : 0;
    const AtomId atom = symbol != 0 ? link_add_atom(&own->link, BUSTER_LINK_CLASS_DATA, 3, 8, bytes, 0) : 0;
    if (bytes != 0)
    {
        memset(bytes, 0, 8);
    }
    return atom != 0 && link_define_symbol(&own->link, symbol, atom, 0, 8);
}

static bool bind_benchmark_own_begin(BindBenchmarkOwn* own, const Runtime* runtime, const uint32_t* entries, uint32_t count, Arena* arena)
{
    const RuntimeNames* names = &runtime->global_names;
    uint64_t name_bytes = 0;
    uint64_t atom_bytes = 0;
    const LinkCapacity extra = bind_capacity(runtime, &name_bytes, &atom_bytes);
    const uint32_t room = count + BUSTER_BIND_BENCHMARK_BLOCKED_OWN;
    const LinkCapacity capacity = {
        .names = extra.names + room,
        .atoms = extra.atoms + room,
        .symbols = extra.symbols + room,
        .fixups = extra.fixups + room,
        .wide_addends = extra.wide_addends + room,
        .priorities = extra.priorities + room,
    };
    uint64_t own_name_bytes = 4096;
    for (uint32_t i = 0; i < count; i += 1)
    {
        own_name_bytes += (uint64_t)names->length[entries[i]] + 1;
    }
    *own = (BindBenchmarkOwn){ 0 };
    own->tables = arena_reserve(link_capacity_bytes(capacity));
    own->names = arena_reserve(name_bytes + own_name_bytes);
    own->bytes = arena_reserve(atom_bytes + 8ull * room + 65536);
    bool result = own->names.base != 0 && own->bytes.base != 0 && link_initialize(&own->link, &own->tables, &own->names, capacity) &&
                  bind_benchmark_own_define(own, (const uint8_t*)"main", 4, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_FUNCTION);
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        result = bind_benchmark_own_define(own, runtime_global_name(names, entries[i]), names->length[entries[i]], BUSTER_LINK_SYMBOL_WEAK | BUSTER_LINK_SYMBOL_FUNCTION);
    }
    return result && bind_begin(&own->bind, &own->link, runtime, &own->bytes, 1, arena) && own->bind.error == BIND_ERROR_NONE;
}

static void bind_benchmark_own_end(BindBenchmarkOwn* own)
{
    arena_release(&own->tables);
    arena_release(&own->names);
    arena_release(&own->bytes);
}

static bool bind_benchmark_blocked_names(BindBenchmarkBlocked* blocked, const Runtime* runtime, Arena* arena)
{
    const RuntimeNames* names = &runtime->global_names;
    *blocked = (BindBenchmarkBlocked){
        .referred = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, names->count),
        .elsewhere = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, names->count),
    };
    uint8_t* seen = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, names->count);
    const uint64_t length = arena->length;
    BindBenchmarkOwn own = { 0 };
    bool result = blocked->referred != 0 && blocked->elsewhere != 0 && seen != 0 && bind_benchmark_own_begin(&own, runtime, 0, 0, arena);
    if (result)
    {
        bind_closure(&own.bind, &own.link);
        memset(seen, 0, names->count);
        for (uint32_t m = 0; m < runtime->member_count; m += 1)
        {
            const uint32_t piece = RUNTIME_OBJECTS + m;
            const bool loaded = (own.bind.members_needed[m / 64] >> (m % 64) & 1) != 0;
            for (uint32_t r = runtime->reference_begin[piece]; loaded && r < runtime->reference_begin[piece + 1]; r += 1)
            {
                const uint32_t entry = runtime->references[r];
                const SymbolId definition = names->definition[entry];
                const bool tls = definition != 0 && (runtime->link.symbols.flags[definition] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
                const bool taken = names->member[entry] != 0 && !names->linker[entry] && !tls && seen[entry] == 0;
                blocked->referred[blocked->referred_count] = entry;
                blocked->referred_count += taken ? 1 : 0;
                seen[entry] = 1;
            }
        }
        for (uint32_t entry = 0; entry < names->count; entry += 1)
        {
            const uint32_t m = names->member[entry] - 1;
            const SymbolId definition = names->definition[entry];
            const bool tls = definition != 0 && (runtime->link.symbols.flags[definition] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
            const bool taken = names->member[entry] != 0 && !names->linker[entry] && !tls && seen[entry] == 0 && own.bind.name_symbols[entry] == 0 &&
                               (own.bind.members_needed[m / 64] >> (m % 64) & 1) == 0;
            blocked->elsewhere[blocked->elsewhere_count] = entry;
            blocked->elsewhere_count += taken ? 1 : 0;
        }
    }
    bind_benchmark_own_end(&own);
    arena_pop_to(arena, length);
    return result;
}

// The closure of a link of main and weak definitions of `count` of `entries`, BUSTER_BIND_BENCHMARK_BLOCKED_REPEATS
// times a run, each from the members needed after bind_begin; the figure is per closure.
static bool bind_benchmark_blocked(const Runtime* runtime, const uint32_t* entries, uint32_t count, const char* which, BindBenchmarkClock* clock, Arena* arena)
{
    static BindBenchmarkFigure figure;
    const uint64_t length = arena->length;
    const uint32_t words = (runtime->member_count + 63) / 64;
    uint64_t* needed = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, words + 1);
    BindBenchmarkOwn own = { 0 };
    bool result = needed != 0 && bind_benchmark_own_begin(&own, runtime, entries, count, arena);
    if (result)
    {
        memcpy(needed, own.bind.members_needed, words * sizeof(uint64_t));
    }
    for (uint32_t run = 0; result && run < BUSTER_BIND_BENCHMARK_RUNS + 1; run += 1)
    {
        bind_benchmark_start(clock);
        for (uint32_t repeat = 0; repeat < BUSTER_BIND_BENCHMARK_BLOCKED_REPEATS; repeat += 1)
        {
            memcpy(own.bind.members_needed, needed, words * sizeof(uint64_t));
            bind_closure(&own.bind, &own.link);
        }
        bind_benchmark_stop(clock, &figure, run);
    }
    if (result)
    {
        uint32_t members = 0;
        uint32_t references = 0;
        for (uint32_t m = 0; m < runtime->member_count; m += 1)
        {
            const bool loaded = (own.bind.members_needed[m / 64] >> (m % 64) & 1) != 0;
            members += loaded ? 1 : 0;
            references += loaded ? runtime->reference_begin[RUNTIME_OBJECTS + m + 1] - runtime->reference_begin[RUNTIME_OBJECTS + m] : 0;
        }
        char what[64];
        snprintf(what, sizeof(what), "%u %s", count, which);
        bind_benchmark_print(what, &figure, BUSTER_BIND_BENCHMARK_BLOCKED_REPEATS, "closure");
        printf("    %u members, %u references\n", members, references);
    }
    bind_benchmark_own_end(&own);
    arena_pop_to(arena, length);
    return result;
}

int run_bind_benchmark(int argc, char** argv);

int run_bind_benchmark(int argc, char** argv)
{
    uint32_t functions[BUSTER_BIND_BENCHMARK_MAX_PROGRAMS];
    uint32_t program_count = BUSTER_ARRAY_LENGTH(bind_benchmark_default_functions);
    memcpy(functions, bind_benchmark_default_functions, sizeof(bind_benchmark_default_functions));
    uint32_t discards[BUSTER_BIND_BENCHMARK_MAX_PROGRAMS];
    uint32_t discard_count = BUSTER_ARRAY_LENGTH(bind_benchmark_discard_sizes);
    memcpy(discards, bind_benchmark_discard_sizes, sizeof(bind_benchmark_discard_sizes));
    uint32_t blocked[BUSTER_BIND_BENCHMARK_MAX_PROGRAMS];
    uint32_t blocked_count = BUSTER_ARRAY_LENGTH(bind_benchmark_blocked_counts);
    memcpy(blocked, bind_benchmark_blocked_counts, sizeof(bind_benchmark_blocked_counts));
    uint64_t seed = 1;
    bool valid = true;
    for (int i = 1; valid && i < argc; i += 1)
    {
        const bool has_value = i + 1 < argc;
        if (strcmp(argv[i], "--functions") == 0 && has_value)
        {
            valid = bind_benchmark_parse_list(argv[i + 1], functions, &program_count);
            i += 1;
        }
        else if (strcmp(argv[i], "--discards") == 0 && has_value)
        {
            valid = bind_benchmark_parse_list(argv[i + 1], discards, &discard_count);
            for (uint32_t d = 0; valid && d < discard_count; d += 1)
            {
                valid = discards[d] <= BUSTER_BIND_BENCHMARK_DISCARD_ATOMS;
            }
            i += 1;
        }
        else if (strcmp(argv[i], "--blocked") == 0 && has_value)
        {
            valid = bind_benchmark_parse_list(argv[i + 1], blocked, &blocked_count);
            i += 1;
        }
        else if (strcmp(argv[i], "--seed") == 0 && has_value)
        {
            valid = bind_benchmark_parse(argv[i + 1], &seed);
            i += 1;
        }
        else
        {
            valid = false;
        }
    }
    // Each kind's runtime, imported: runtime_import, runtime_import_static, runtime_import_static_pie and
    // runtime_import_shared.
    Runtime runtimes[RUNTIME_KINDS];
    uint32_t started = 0;
    bool result = valid;
    for (uint32_t kind = 0; result && kind < RUNTIME_KINDS; kind += 1)
    {
        result = runtime_import_kind(&runtimes[kind], (RuntimeKind)kind) == RUNTIME_ERROR_NONE;
        started += 1;
    }
    result = result && x86_encoder_initialize();
    if (!valid)
    {
        printf("usage: benchmark-bind [--functions LIST] [--discards LIST] [--blocked LIST] [--seed N]\n");
    }
    else if (!result)
    {
        printf("a runtime didn't import, or the encoder's templates can't be built\n");
    }
    BindBenchmarkClock clock = {
        .cycles_counter = bind_benchmark_counter(PERF_COUNT_HW_CPU_CYCLES),
        .instructions_counter = bind_benchmark_counter(PERF_COUNT_HW_INSTRUCTIONS),
    };
    Arena arena = arena_reserve(BUSTER_BIND_BENCHMARK_ARENA_BYTES);
    result = result && arena.base != 0;
    // libm as -lm names it, against the dynamic PIE's runtime: its import timed, each run from nothing, then kept for the
    // programs.
    static const String8 libm_name = { .pointer = "m", .length = 1 };
    static RuntimeLibraries libm;
    static BindBenchmarkFigure import_figure;
    bool libm_imported = false;
    for (uint32_t run = 0; result && run < BUSTER_BIND_BENCHMARK_RUNS + 1; run += 1)
    {
        if (libm_imported)
        {
            runtime_libraries_release(&libm);
        }
        bind_benchmark_start(&clock);
        libm_imported = runtime_libraries_import(&libm, &runtimes[RUNTIME_KIND_DYNAMIC], &libm_name, 1, 0, 0) == RUNTIME_ERROR_NONE;
        bind_benchmark_stop(&clock, &import_figure, run);
        result = libm_imported;
    }
    if (result)
    {
        uint32_t exports = 0;
        for (uint32_t l = 0; l < libm.count; l += 1)
        {
            exports += libm.libraries[l].exports.count;
        }
        printf("-lm: %u libraries, %u exports\n", libm.count, exports);
        bind_benchmark_print("import", &import_figure, 0, "");
    }
    else if (valid)
    {
        printf("-lm didn't import\n");
    }
    for (uint32_t p = 0; result && p < program_count; p += 1)
    {
        // Each kind's runtime, then the dynamic PIE's again with -lm.
        for (uint32_t variant = 0; result && variant < RUNTIME_KINDS + 1; variant += 1)
        {
            static BindBenchmarkFigure figures[BIND_BENCHMARK_PHASES];
            const uint32_t kind = variant < RUNTIME_KINDS ? variant : RUNTIME_KIND_DYNAMIC;
            const RuntimeLibraries* libraries = variant < RUNTIME_KINDS ? 0 : &libm;
            const Runtime* runtime = &runtimes[kind];
            LinkProgram program;
            uint32_t globals = 0;
            uint32_t members = 0;
            const uint64_t length = arena.length;
            result = bind_benchmark_program(&program, runtime, libraries, functions[p], seed, &clock, figures, &globals, &members, &arena);
            if (result)
            {
                const Link* link = &program.link;
                printf("%u workers, %s runtime%s (%u members joined): %u units, %u symbols (%u global), %u atoms, %u fixups\n", functions[p],
                       bind_benchmark_kind_names[kind], libraries != 0 ? " with -lm" : "", members, program.options.units, link->symbols.count - 1, globals,
                       link->atoms.count - 1, link->fixups.count - 1);
                for (uint32_t phase = 0; phase < BIND_BENCHMARK_PHASES; phase += 1)
                {
                    const uint64_t items = phase == BIND_BENCHMARK_MATCH ? globals : phase == BIND_BENCHMARK_CLOSURE ? members : 0;
                    if (phase != BIND_BENCHMARK_CLOSURE || runtime_kind_is_static((RuntimeKind)kind))
                    {
                        bind_benchmark_print(bind_benchmark_phase_names[phase], &figures[phase], items, phase == BIND_BENCHMARK_MATCH ? "global" : "member");
                    }
                }
            }
            link_program_release(&program);
            arena_pop_to(&arena, length);
        }
    }
    if (result)
    {
        printf("joins that discard a COMDAT group, %u atoms a row, one in eight discarded:\n", BUSTER_BIND_BENCHMARK_DISCARD_ATOMS);
    }
    for (uint32_t i = 0; result && i < discard_count; i += 1)
    {
        result = bind_benchmark_discards(discards[i], &clock, &arena);
        if (!result)
        {
            printf("the members of %u atoms didn't join\n", discards[i]);
        }
    }
    static const RuntimeKind static_kinds[] = { RUNTIME_KIND_STATIC, RUNTIME_KIND_STATIC_PIE };
    for (uint32_t k = 0; result && k < BUSTER_ARRAY_LENGTH(static_kinds); k += 1)
    {
        const Runtime* runtime = &runtimes[static_kinds[k]];
        const uint64_t length = arena.length;
        BindBenchmarkBlocked names;
        result = bind_benchmark_blocked_names(&names, runtime, &arena);
        if (result)
        {
            printf("the closure of main and weak definitions of members' names, %s runtime (%u names that its members refer to, %u of other members):\n",
                   bind_benchmark_kind_names[static_kinds[k]], names.referred_count, names.elsewhere_count);
            result = bind_benchmark_blocked(runtime, names.referred, 0, "names", &clock, &arena);
        }
        for (uint32_t i = 0; result && i < blocked_count; i += 1)
        {
            result = blocked[i] > names.referred_count || bind_benchmark_blocked(runtime, names.referred, blocked[i], "referred to", &clock, &arena);
        }
        for (uint32_t i = 0; result && i < blocked_count; i += 1)
        {
            result = blocked[i] > names.elsewhere_count || bind_benchmark_blocked(runtime, names.elsewhere, blocked[i], "of other members", &clock, &arena);
        }
        if (!result)
        {
            printf("a closure's link couldn't be made or bound\n");
        }
        arena_pop_to(&arena, length);
    }
    arena_release(&arena);
    if (libm_imported)
    {
        runtime_libraries_release(&libm);
    }
    // A failed import's arenas too.
    for (uint32_t kind = 0; kind < started; kind += 1)
    {
        runtime_release(&runtimes[kind]);
    }
    return result ? 0 : 1;
}

