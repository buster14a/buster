// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The C driver's translation units (#152): `compiler [options] a.c b.c ...` compiles every source file of its command
// line in one process. -fsyntax-only checks each, -c writes each one's object (named as clang names it, in the current
// directory), and the default command links one executable of them all: the units' objects, kept in memory as each
// unit finishes (check_units_keep_object), and the C runtime's files, linked by the foreign objects' link
// (check_driver_mixed_link, #5001) as one unit's object is.
//
// The units are a lane group's items (lane.c), taken costliest first by the size of their source files. Each runs on
// one lane from preprocessing to its code (check_driver_unit, as a command of one file runs it), its functions on that
// lane alone (#151's function lanes inside a unit's lane would be a group in a group, which lane_run refuses). A lane's
// units share its intern table and its file cache, so that a header the lane's units include is prepared once on the
// lane; the lanes share no state the units write, and each unit's output is its own: the same at every lane count, and
// as it is with the unit alone on the command line. A unit's identifiers that its lane's earlier units gave ids to
// keep them, and its others get the next ones: ids are opaque (docs/determinism.md), and nothing a unit writes
// depends on them. Each unit's diagnostics go to a stream of its own, printed in the command line's order once every
// unit has run, as clang prints them.

// The base pages that the arenas a small unit reserves start with (arena_small_floor), and the size of a unit's source
// past which its arenas start as a command of one file's do: docs/translation-units.md's "Memory" has the 9700X's
// measurements.
#define BUSTER_CHECK_UNITS_SMALL_BYTES (16ull << 20)
#define BUSTER_CHECK_UNITS_LARGE_SOURCE (1ull << 20)
// What --poison-arenas writes over the bytes a unit left in its lane's arenas (arena_poison).
#define BUSTER_CHECK_UNITS_POISON 0xa5
// The units' sources' bytes that pay for a lane past one per unit, whose only work is the units' functions' parts
// (#777): about the bodies' tokens that pay for a function lane (BUSTER_CHECK_EMIT_LANE_TOKENS, at about 5 bytes of
// source a token) times two.
#define BUSTER_CHECK_UNITS_LANE_BYTES (32ull << 10)
// --shared-parts' pause after each part that a unit's emission takes itself on the board (#777), in microseconds: long
// enough that the lanes without units, woken from their futex in 10 to 14 µs, take some of its parts.
#define BUSTER_CHECK_UNITS_SHARED_PAUSE 1000
// A unit's estimated peak (#1109, check_units_estimate): bytes per preprocessed token, and bytes for any unit; and the
// part of what the process may take that the units' estimates may hold at once, in eighths, the rest left for what they
// don't count (the links the lanes keep, the lanes that take only functions' parts, the link).
#define BUSTER_CHECK_UNITS_TOKEN_BYTES 600
#define BUSTER_CHECK_UNITS_UNIT_BYTES (48ull << 20)
#define BUSTER_CHECK_UNITS_MEMORY_EIGHTHS 7

// A unit's object kept for the units' link (check_driver_mixed_link): exactly the ELF object -c would write, named
// sections and -g's DWARF (#779) included; and the names of its undefined global symbols that a system header declared,
// for the link's error about them (check_units_keep_system). A unit `alone` gave its output back before its code
// (pp_release_output), which tells where a declaration was: it keeps every undefined global symbol's name, with its
// declaration's place in the output (`system_places`), which check_units_kept_system reads once a link that failed has
// asked for the output again.
struct CheckUnitsKept
{
    String8 object;
    String8* system;
    uint32_t* system_places;
    uint32_t system_count;
    // Where the names go, and the object's bytes (its lane's arenas, which keep every unit's that the lane compiled
    // until the link).
    Arena* arena;
    Arena* bytes;
    // A unit of a link of C units alone, whose units' links were bound by the full pipeline's own linker before
    // #5001 made it the foreign objects' (as the tape path's objects had made it already, #3817): refused what that
    // linker refused (check_units_group_unkept) in a link of several (not `alone`), and with the names that linker
    // needed defined that its object doesn't name (check_units_keep_required), which the foreign objects' link takes
    // each as a -u's (check_driver_mixed_link).
    bool keyed;
    bool alone;
    String8* required;
    uint32_t required_count;
};

// A unit of the command: its source file, and its size, and what compiling it gave: its exit status, its diagnostics'
// text in the order it wrote them (from open_memstream, or null), whether it ended on a fatal diagnostic, whether it
// was compiled, whether by the tape path (#3817, check_units_tape), and its kept object. `object` is the object -c
// writes.
struct CheckUnitsUnit
{
    const char* path;
    CheckDriverInputKind kind;
    bool preprocessed;
    bool probed;
    uint64_t bytes;
    const char* object;
    int status;
    char* diagnostics;
    size_t diagnostic_bytes;
    bool unbuffered;
    bool fatal;
    bool compiled;
    bool tape;
    CheckUnitsKept kept;
    DependencyOutput dependency;
};

static bool check_units_kept_keyed(const CheckUnitsKept* kept)
{
    return kept->keyed;
}

static bool check_units_kept_grouped(const CheckUnitsKept* kept)
{
    return kept->keyed && !kept->alone;
}

static bool check_units_keep_object(CheckUnitsKept* kept, const Object* object)
{
    char* bytes = object->error == OBJECT_ERROR_NONE ? arena_push(kept->bytes, object->size, 16) : NULL;
    if (bytes != NULL)
    {
        memcpy(bytes, object->bytes, object->size);
        kept->object = (String8){ .pointer = bytes, .length = object->size };
    }
    return bytes != NULL;
}

// The place in the unit's output of the declaration of `link`'s symbol `s` + 1, the program's symbol `s` (the
// program's symbols are the link's first, check_program_emit), if it is an undefined global one; else UINT32_MAX.
static uint32_t check_units_undefined_place(const Link* link, const CheckProgram* program, const Parser* parser, uint32_t s)
{
    const SymbolId symbol = s + 1;
    const uint32_t object = program->symbol_objects[s];
    const uint32_t declaration = object < program->object_count ? program->object_declarations[object] : BUSTER_CHECK_NONE;
    const bool undefined = link->symbols.name[symbol] != 0 && link->symbols.atom[symbol] == 0 &&
                           (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL && declaration < parser->tokens.count;
    return undefined ? parse_source_index(&parser->tokens, declaration) : UINT32_MAX;
}

// The names of `link`'s undefined global symbols that a system header declared, copied into `kept`
// (CheckUnitsKept.system), for the link's error about one (ForeignDriver.system_names): a library's function the C
// library doesn't have (libm's sin, linked by -lm). A unit `alone` keeps every undefined global symbol's, with its
// place. False without room.
static bool check_units_keep_system(CheckUnitsKept* kept, const Link* link, const CheckProgram* program, const Parser* parser, Preprocessor* pp)
{
    const uint32_t symbols = program->symbol_count < link->symbols.count ? program->symbol_count : link->symbols.count - 1;
    uint32_t count = 0;
    for (uint32_t s = 0; s < symbols; s += 1)
    {
        const uint32_t place = check_units_undefined_place(link, program, parser, s);
        count += place != UINT32_MAX && (kept->alone || check_lazy_system(pp, place)) ? 1 : 0;
    }
    kept->system = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(kept->arena, String8, count) : NULL;
    kept->system_places = count != 0 && kept->alone ? BUSTER_ARENA_PUSH_ARRAY(kept->arena, uint32_t, count) : NULL;
    bool result = count == 0 || (kept->system != NULL && (!kept->alone || kept->system_places != NULL));
    uint32_t stored = 0;
    for (uint32_t s = 0; result && count != 0 && s < symbols; s += 1)
    {
        const uint32_t place = check_units_undefined_place(link, program, parser, s);
        if (place != UINT32_MAX && (kept->alone || check_lazy_system(pp, place)))
        {
            const NameId name = link->symbols.name[s + 1];
            const uint32_t length = link->names.length[name];
            char* const bytes = arena_push(kept->arena, length != 0 ? length : 1, 1);
            result = bytes != NULL;
            if (result)
            {
                memcpy(bytes, link->names.bytes[name], length);
                kept->system[stored] = (String8){ .pointer = bytes, .length = length };
                if (kept->alone)
                {
                    kept->system_places[stored] = place;
                }
                stored += 1;
            }
        }
    }
    kept->system_count = result ? stored : 0;
    return result;
}

// A unit `alone`'s undefined names (check_units_keep_system) cut to those a system header declared, once its output is
// back (pp_output_ensure), or to none where it can't be.
static void check_units_kept_system(CheckUnitsKept* kept, Preprocessor* pp)
{
    const bool output = pp_output_ensure(pp);
    uint32_t kept_count = 0;
    for (uint32_t i = 0; output && kept->system_places != NULL && i < kept->system_count; i += 1)
    {
        kept->system[kept_count] = kept->system[i];
        kept_count += check_lazy_system(pp, kept->system_places[i]) ? 1 : 0;
    }
    kept->system_count = kept_count;
}

// The names of `link`'s undefined global symbols that none of its fixups refers to, into `kept` (#3817). The emission
// gives a symbol to every function and object the unit's code names, and folds some of the code away (`if (&f)`,
// `!!f`): the full pipeline's own linker took such a symbol, undefined, and failed where nothing defined it, while the
// unit's object, which lists the symbols its relocations refer to, doesn't name it; the foreign objects' link takes each
// as a -u's, as that linker failed (CheckUnitsKept.keyed). A weak one binds to 0 in either link. False without room.
static bool check_units_keep_required(CheckUnitsKept* kept, const Link* link, Arena* scratch)
{
    const uint32_t symbols = link->symbols.count;
    const uint64_t mark = scratch->length;
    uint8_t* const referred = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, symbols);
    uint64_t* const unreferred = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)symbols / 64 + 1);
    bool result = referred != NULL && unreferred != NULL;
    uint32_t count = 0;
    if (result)
    {
        memset(referred, 0, symbols);
        // A scatter of bytes, which AVX-512 has no instruction for: a fixup's target is any symbol.
        for (FixupId f = 1; f < link->fixups.count; f += 1)
        {
            referred[link->fixups.target[f]] = 1;
        }
        const __m512i none = _mm512_set1_epi8(BUSTER_LINK_SOURCE_NONE);
        const __m512i binding = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_BINDING);
        const __m512i global = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_GLOBAL);
        for (uint32_t block = 0; block < symbols; block += 64)
        {
            // Symbol 0 is no symbol.
            const __mmask64 loaded = _bzhi_u64(UINT64_MAX, symbols - block < 64 ? symbols - block : 64) & (block == 0 ? ~UINT64_C(1) : UINT64_MAX);
            const __m512i sources = _mm512_maskz_loadu_epi8(loaded, link->symbols.source + block);
            const __m512i flags = _mm512_maskz_loadu_epi8(loaded, link->symbols.flags + block);
            const __m512i targets = _mm512_maskz_loadu_epi8(loaded, referred + block);
            const __mmask64 undefined = _mm512_mask_cmpeq_epi8_mask(loaded, sources, none);
            const __mmask64 globals = _mm512_mask_cmpeq_epi8_mask(undefined, _mm512_and_si512(flags, binding), global);
            const uint64_t found = _mm512_mask_testn_epi8_mask(globals, targets, targets);
            unreferred[block / 64] = found;
            count += (uint32_t)__builtin_popcountll(found);
        }
    }
    kept->required = result && count != 0 ? BUSTER_ARENA_PUSH_ARRAY(kept->arena, String8, count) : NULL;
    result = result && (count == 0 || kept->required != NULL);
    uint32_t kept_count = 0;
    for (uint32_t block = 0; result && count != 0 && block < symbols; block += 64)
    {
        for (uint64_t found = unreferred[block / 64]; result && found != 0; found &= found - 1)
        {
            const NameId name = link->symbols.name[block + (uint32_t)__builtin_ctzll(found)];
            const uint32_t length = link->names.length[name];
            char* const bytes = arena_push(kept->arena, (uint64_t)length + 1, 1);
            result = bytes != NULL;
            if (result)
            {
                memcpy(bytes, link->names.bytes[name], length);
                bytes[length] = 0;
                kept->required[kept_count] = (String8){ .pointer = bytes, .length = length };
                kept_count += 1;
            }
        }
    }
    kept->required_count = result ? kept_count : 0;
    arena_pop_to(scratch, mark);
    return result;
}

// The memory the units' lanes may hold at once (#1109), against which each unit, once preprocessed, takes an estimate of
// its peak (check_units_admit): `limit`, what the process may still take when the run starts
// (check_units_memory_available), or --units-memory's; `held`, what the lanes hold, each lane its largest unit's since it
// last gave memory back, whose pages its three arenas keep for its next units. A unit that doesn't fit beside what the
// other lanes hold waits on `released`, which every lane that gives memory back advances (lane_advance), until it fits
// or no other lane holds any: a unit alone always runs. `waiting` counts the lanes waiting now, which makes a lane that
// ends a unit give its memory back rather than keep it for its next; and for --units-memory's report, `waits` the units
// that waited, and `holders` the lanes that hold memory now, which a lane adds itself to after it takes the memory and
// takes itself out of before it gives it back, so that it never counts more than hold it, and `most` the most it counted.
// Which lane may keep its pages for the process's exit, and so returns its share alone, the run's count decides
// (CheckUnitsRun's `taking`).
typedef struct CheckUnitsMemory CheckUnitsMemory;
struct CheckUnitsMemory
{
    uint64_t limit;
    uint64_t held;
    uint32_t released;
    uint32_t waiting;
    uint32_t waits;
    uint32_t holders;
    uint32_t most;
};

// What --time-stages reports of the lanes' root images (#3070): how many were captured, how many units started from
// one, and how many times one was dropped (PPRoot).
#define CHECK_UNITS_ROOT_CAPTURES 0
#define CHECK_UNITS_ROOT_RESUMES 1
#define CHECK_UNITS_ROOT_DROPS 2
#define CHECK_UNITS_ROOT_COUNTS 3

// A lane's state, which its units take turns with: the intern table and the file cache they preprocess with, a unit's
// preprocessor, parser, memory and function lanes, the memory of the links it keeps, the pool of the arenas its units
// release (arena_pool), and the part of the run's memory it holds (CheckUnitsMemory).
typedef struct CheckUnitsLane CheckUnitsLane;
struct CheckUnitsLane
{
    InternTable identifiers;
    FileCache cache;
    bool ready;
    bool failed;
    Preprocessor pp;
    Parser parser;
    Arena arena;
    Arena scratch;
    Arena output;
    Arena kept;
    Arena kept_bytes;
    CheckProgramLanes functions;
    ArenaPool pool;
    CheckUnitsMemory* memory;
    uint64_t held;
    // Estimated bytes of the current unit within held (check_units_admit).
    uint64_t unit_need;
    // The run whose units the lane takes, which tells its unit's checker whether a unit is left to take
    // (check_units_discard_huge), and the lane's units whose checker gave its scratch's pages back in whole huge pages,
    // for one (--shared-parts' report).
    const struct CheckUnitsRun* run;
    uint32_t discarded_huge;
    // #2531's attested declarations (c_check_attested.c): the lane's memo and its names' states, which its units share as
    // they share its intern table, opened by its first unit of a command of several source files with --attested=on or
    // verify (null otherwise, or where it couldn't be reserved), and closed with the table.
    struct CheckAttested* attested;
    bool attested_tried;
    // Its counts, kept past the state's close for --time-stages' report (check_attested_summary).
    uint64_t attested_counts[CHECK_ATTESTED_SUMMARY];
    // The lane's root image (#3070, PPRoot): its preprocessor's state after the predefines and the command line's -D and
    // -U, captured by its first unit, which its later units start from, and the preprocessor's arenas, which they give
    // back at their release. Made with the lane's memory and released with it; null with --root-image=off, or where it
    // couldn't be reserved, and then every unit starts and releases its preprocessor as a command of one unit does.
    PPRoot* root;
    // Its counts, kept past its release for --time-stages' report (check_units_root_counts).
    uint64_t root_counts[CHECK_UNITS_ROOT_COUNTS];
    // Per-lane persistent tape-path cache (arena spans, predefines, headers, preamble snapshots).
    CTapeLaneCache* tape_cache;
};

#include "c_driver_mixed.c"

// What every lane of the units' run reads, and each unit's result, which the lane that takes it fills.
typedef struct CheckUnitsRun CheckUnitsRun;
struct CheckUnitsRun
{
    const CheckDriverCommand* command;
    const PPSearchDirectories* search;
    // The tape path's request for the command's units (#3817, check_driver_tape_request), which each C unit goes to
    // first; null in a command whose options the path doesn't take.
    const CTapeRequest* tape;
    CheckUnitsUnit* units;
    uint32_t count;
    // The units' indices, costliest first.
    const uint32_t* order;
    CheckUnitsLane* lanes;
    // The lanes' board (#777), on which a unit's emission shares its functions' parts with the lanes that have no unit
    // left to take; null on one lane.
    CheckEmitBoard* board;
    // The memory the lanes' units take turns with (#1109).
    CheckUnitsMemory* memory;
    // Whether every lane releases its memory, as in a command that releases its memory (check_driver_units' `release`) and
    // before a link, whose peak then stays the units'; otherwise the process's exit, which follows the lanes, frees the
    // memory of the lane that stops taking units last.
    bool release;
    // The lanes that still take units, which the run counts itself, with or without a board (whose own count gates the
    // help): the board's allocation may fail on several lanes, and only the lane that stops last may leave its memory to
    // the exit (check_units_lane), and so may still take the units' memory (#1109). `kept` counts the lanes that did,
    // for --shared-parts' and --units-memory's reports.
    uint32_t taking;
    uint32_t kept;
    // The units the lanes have taken so far (check_units_lane), which reaches `count` once none is left to take
    // (check_units_discard_huge). A lane counts its unit after taking it, so the count may lag the takes, never lead
    // them.
    uint32_t started;
    // The units the tape path compiled (#3817), which a link counts: with any, it is the foreign objects'.
    uint32_t taped;
    // The assembler's matcher for the command's target (#4229), which every assembly input's lane reads: made once before
    // the lanes start, as the asm statements' index is (#2532), rather than by each input; null without assembly inputs.
    const X86MatchIndex* assembly_index;
};

static CheckAttested* check_attested_lane_open(uint8_t mode, const char* memo, const uint64_t* key, bool alone);
static void check_attested_lane_close(CheckAttested* attested);
static void check_attested_lane_leave(CheckAttested* attested);
static void check_attested_begin(CheckAttested* attested, bool again);
static void check_attested_summary(const CheckAttested* attested, uint64_t* counts);
static bool check_attested_again(const CheckAttested* attested, bool failed);

// The last command's counts of attested declarations (check_attested_summary, by CheckAttestedSummary), which --time-stages
// reports and the tests read (c_check_attested_test.c).
static uint64_t check_units_attested_last[CHECK_ATTESTED_SUMMARY];

// The lane's attested declarations' state, for check_driver_unit (null where it has none).
static CheckAttested* check_units_attested(const CheckUnitsLane* lane)
{
    return lane->attested;
}

// Whether a unit of `lane`'s run is still to be taken, which a lane that finishes its unit takes next, likely this one,
// pushing as far into its scratch again. The count may lag a take, which only frees a unit's pages in whole huge pages
// where none was left to take.
static bool check_units_unit_left(const CheckUnitsLane* lane)
{
    return lane->run != NULL && __atomic_load_n(&lane->run->started, __ATOMIC_RELAXED) < lane->run->count;
}

// Whether `lane`'s unit gives its scratch's pages back in whole huge pages after check_program
// (CheckProgramOptions.discard_huge, #777), counted on the lane: when a unit is left (check_units_unit_left).
static bool check_units_discard_huge(CheckUnitsLane* lane)
{
    const bool result = check_units_unit_left(lane);
    lane->discarded_huge += result ? 1 : 0;
    return result;
}

// The first of `link`'s section groups that the units' selection can't key, or 0 for none: a group is selected by its
// signature, which must be a nonlocal symbol defined in one of its members, as selectany's definition is and as the
// file-scope assembly's symbol of a group's name (`.section .data.x,"awG",@progbits,x,comdat` with `.globl x` or
// `.weak x` and `x:` in it) is (#1848). A local signature, a section's or a name no symbol has (which -c's object makes
// a local symbol of, as clang's assembler does), has no global name for the units' exchange.
static uint32_t check_units_group_unkept(const Link* link)
{
    uint32_t result = 0;
    for (uint32_t g = 1; result == 0 && g < link->groups.count; g += 1)
    {
        // The C producer uses its selectany definition as the signature. Keep that stable symbol identity; the
        // object's ordinary and relocation sections are the writer's consumer of the same LinkGroups metadata.
        const LinkGroup group = link->groups.data[g];
        const SymbolId signature = group.signature;
        const AtomId defining = signature != 0 && signature < link->symbols.count ? link->symbols.atom[signature] : 0;
        const bool keyed = signature != 0 && signature < link->symbols.count && defining != 0 && defining < link->atoms.count &&
                           group.flags == BUSTER_LINK_GROUP_COMDAT && (link->symbols.flags[signature] & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL &&
                           link->groups.atom_groups[defining] == g;
        result = keyed ? 0 : g;
    }
    return result;
}

// Up to `size` - 1 bytes of the file at `path` into `buffer`, NUL-terminated: their count, 0 if it can't be read.
static uint64_t check_units_read_text(const char* path, char* buffer, uint64_t size)
{
    uint64_t length = 0;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t got = file >= 0 ? 1 : 0;
    while (got > 0 && length + 1 < size)
    {
        got = read(file, buffer + length, size - 1 - length);
        length += got > 0 ? (uint64_t)got : 0;
    }
    if (file >= 0)
    {
        close(file);
    }
    buffer[length] = 0;
    return length;
}

// The number after `key` at the start of one of `text`'s lines (blanks skipped), times `unit`; `missing` if no line
// starts with `key` and a number.
static uint64_t check_units_text_value(const char* text, const char* key, uint64_t unit, uint64_t missing)
{
    const uint64_t key_length = strlen(key);
    uint64_t result = missing;
    bool found = false;
    const char* line = text;
    while (!found && line != NULL && *line != 0)
    {
        if (strncmp(line, key, key_length) == 0)
        {
            char* end = NULL;
            const unsigned long long value = strtoull(line + key_length, &end, 10);
            found = end != line + key_length;
            result = found ? (value <= UINT64_MAX / unit ? (uint64_t)value * unit : UINT64_MAX) : result;
        }
        const char* next = strchr(line, '\n');
        line = next != NULL ? next + 1 : NULL;
    }
    return result;
}

// What the process may still take of the machine's memory (#1109), read from `meminfo`, `cgroup` and the cgroup v2
// hierarchy at `root` (/proc/meminfo, /proc/self/cgroup and /sys/fs/cgroup, which test-check-units replaces with files of
// its own): the least of MemAvailable (or, without it, the free pages, _SC_AVPHYS_PAGES, which leave out what the kernel
// could take back) and, for each cgroup from the process's own (`cgroup`'s "0::" line) up to the hierarchy's root, its
// memory.max less its memory.current, the files' pages on its lists (memory.stat's active_file and inactive_file)
// counted as free, since the kernel takes them back before it kills. A limit whose memory.current can't be read, or
// doesn't hold a number, leaves nothing: what the cgroup uses is unknown, and the lanes then take turns. A cgroup v1
// limit isn't read: under one, the machine's memory is the bound.
static uint64_t check_units_memory_read(const char* meminfo, const char* cgroup, const char* root)
{
    char text[8192];
    uint64_t result = check_units_read_text(meminfo, text, sizeof(text)) != 0 ? check_units_text_value(text, "MemAvailable:", 1024, UINT64_MAX) : UINT64_MAX;
    if (result == UINT64_MAX)
    {
        const long free_pages = sysconf(_SC_AVPHYS_PAGES);
        const long page_bytes = sysconf(_SC_PAGESIZE);
        result = free_pages > 0 && page_bytes > 0 ? (uint64_t)free_pages * (uint64_t)page_bytes : 0;
    }
    char directory[PATH_MAX];
    const uint64_t prefix = strlen(root);
    const uint64_t length = check_units_read_text(cgroup, text, sizeof(text));
    const char* line = length != 0 && strncmp(text, "0::/", 4) == 0 ? text : length != 0 ? strstr(text, "\n0::/") : NULL;
    const char* path = line != NULL ? line + (line == text ? 3 : 4) : NULL;
    const uint64_t path_length = path != NULL ? strcspn(path, "\n") : 0;
    uint64_t end = path != NULL && prefix + path_length < sizeof(directory) ? prefix + path_length : 0;
    if (end != 0)
    {
        memcpy(directory, root, prefix);
        memcpy(directory + prefix, path, path_length);
        // The hierarchy's root itself, "0::/", is root alone.
        end = directory[end - 1] == '/' ? end - 1 : end;
    }
    while (end >= prefix)
    {
        char file[PATH_MAX + 32];
        snprintf(file, sizeof(file), "%.*s/memory.max", (int)end, directory);
        const uint64_t limit = check_units_read_text(file, text, sizeof(text)) != 0 ? check_units_text_value(text, "", 1, UINT64_MAX) : UINT64_MAX;
        if (limit != UINT64_MAX)
        {
            snprintf(file, sizeof(file), "%.*s/memory.current", (int)end, directory);
            const uint64_t current = check_units_read_text(file, text, sizeof(text)) != 0 ? check_units_text_value(text, "", 1, UINT64_MAX) : UINT64_MAX;
            snprintf(file, sizeof(file), "%.*s/memory.stat", (int)end, directory);
            const bool stat = check_units_read_text(file, text, sizeof(text)) != 0;
            const uint64_t files = stat ? check_units_text_value(text, "active_file ", 1, 0) + check_units_text_value(text, "inactive_file ", 1, 0) : 0;
            const uint64_t used = current == UINT64_MAX ? limit : current > files ? current - files : 0;
            const uint64_t headroom = limit > used ? limit - used : 0;
            result = headroom < result ? headroom : result;
        }
        // Up a level: to the last '/' past root, or past root's own level, out of the loop.
        uint64_t parent = end;
        while (parent > prefix && directory[parent - 1] != '/')
        {
            parent -= 1;
        }
        end = end > prefix ? parent - 1 : 0;
    }
    return result;
}

// What the process may still take of the machine's memory when the units' run starts (check_units_memory_read).
static uint64_t check_units_memory_available(void)
{
    return check_units_memory_read("/proc/meminfo", "/proc/self/cgroup", "/sys/fs/cgroup");
}

// The peak a unit of `tokens` preprocessed tokens adds to the process's resident memory, by estimate (#1109): what its
// parse, checking and emission take per token, and what any unit takes, measured on units from a few tokens to
// main.c's (docs/translation-units.md, "Memory").
static uint64_t check_units_estimate(uint32_t tokens)
{
    return (uint64_t)tokens * BUSTER_CHECK_UNITS_TOKEN_BYTES + BUSTER_CHECK_UNITS_UNIT_BYTES;
}

// A lane admits its largest unit so far. While a smaller one runs, reuse up to four huge pages of
// scratch out of the difference already charged to this lane. Round down so that the discard's
// whole-page boundary fits that credit too. A waiting lane gets the usual release.
static uint64_t check_units_scratch_floor(const CheckUnitsLane* lane)
{
    uint64_t floor = 0;
    if (lane != NULL && lane->held > lane->unit_need && lane->held <= lane->memory->limit &&
        __atomic_load_n(&lane->memory->waiting, __ATOMIC_ACQUIRE) == 0)
    {
        const uint64_t spare = lane->held - lane->unit_need;
        const uint64_t limit = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        const uintptr_t base = (uintptr_t)lane->scratch.base;
        const uintptr_t end = (base + (spare < limit ? spare : limit)) & ~(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        floor = end > base ? end - base : 0;
    }
    return floor;
}

// Takes `need` bytes of the run's memory for a lane that holds `held` of it, in place of those: true if they fit beside
// what the other lanes hold, or no other lane holds any.
static bool check_units_memory_take(CheckUnitsMemory* memory, uint64_t held, uint64_t need)
{
    uint64_t total = __atomic_load_n(&memory->held, __ATOMIC_ACQUIRE);
    bool fits = total - held + need <= memory->limit || total == held;
    while (fits && !__atomic_compare_exchange_n(&memory->held, &total, total - held + need, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    {
        fits = total - held + need <= memory->limit || total == held;
    }
    if (fits && held == 0)
    {
        const uint32_t holders = __atomic_add_fetch(&memory->holders, 1, __ATOMIC_ACQ_REL);
        uint32_t most = __atomic_load_n(&memory->most, __ATOMIC_RELAXED);
        while (holders > most && !__atomic_compare_exchange_n(&memory->most, &most, holders, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        {
        }
    }
    return fits;
}

// `lane`'s part of the run's memory, returned (#1109), which wakes the lanes waiting for it; its pages stay.
static void check_units_memory_return(CheckUnitsLane* lane)
{
    if (lane->held != 0)
    {
        __atomic_sub_fetch(&lane->memory->holders, 1, __ATOMIC_ACQ_REL);
        __atomic_sub_fetch(&lane->memory->held, lane->held, __ATOMIC_RELEASE);
        lane->held = 0;
        lane_advance(&lane->memory->released);
    }
}

// What `lane` held of the run's memory, given back (#1109): its three arenas' pages from the first huge page boundary past
// their lengths (arena_discard; none after its release), and its part of the run's memory (check_units_memory_return).
static void check_units_memory_give(CheckUnitsLane* lane)
{
    if (lane->held != 0)
    {
        arena_discard(&lane->arena);
        arena_discard(&lane->scratch);
        arena_discard(&lane->output);
        check_units_memory_return(lane);
    }
}

// A unit of `tokens` preprocessed tokens on `lane`, before its parse (#1109, check_driver_unit): it takes its estimated
// peak from the run's memory, in place of what the lane holds, where that is less. If that doesn't fit beside what the
// other lanes hold, the lane gives back what it holds and waits until it fits or no other lane holds any.
static void check_units_admit(CheckUnitsLane* lane, uint32_t tokens)
{
    CheckUnitsMemory* memory = lane->memory;
    const uint64_t need = check_units_estimate(tokens);
    if (memory != NULL && need > lane->held && !check_units_memory_take(memory, lane->held, need))
    {
        check_units_memory_give(lane);
        __atomic_add_fetch(&memory->waiting, 1, __ATOMIC_ACQ_REL);
        __atomic_add_fetch(&memory->waits, 1, __ATOMIC_RELAXED);
        // The word is read before each try, so that a lane that gives memory back after a failed try wakes this one.
        uint32_t released = __atomic_load_n(&memory->released, __ATOMIC_ACQUIRE) & ~1u;
        while (!check_units_memory_take(memory, 0, need))
        {
            released = lane_sleep(&memory->released, released);
        }
        __atomic_sub_fetch(&memory->waiting, 1, __ATOMIC_ACQ_REL);
    }
    lane->held = memory != NULL && need > lane->held ? need : lane->held;
    lane->unit_need = need;
}

// The lane's memory of what outlives its units, reserved once (what it kept stays there): only a link's bytes and
// metadata, or a unit's deferred dependency output. False if it can't be reserved.
static bool check_units_lane_kept(CheckUnitsLane* lane, const CheckDriverCommand* command)
{
    const bool keep = command->link || command->options.dependencies.enabled;
    if (keep && lane->kept.base == NULL)
    {
        lane->kept = arena_reserve(1ull << 36);
    }
    if (command->link && lane->kept_bytes.base == NULL)
    {
        lane->kept_bytes = arena_reserve(1ull << 36);
    }
    return (!keep || lane->kept.base != NULL) && (!command->link || lane->kept_bytes.base != NULL);
}

// The lanes' setup: the intern table and the file cache a lane's units share, the arenas they take turns with, and the
// memory of the links it keeps (check_units_lane_kept), the first time the lane takes a unit that the full pipeline
// compiles. False, with the lane failed, if it can't be reserved: what was stays the lane's, for its release.
static bool check_units_lane_ready(CheckUnitsLane* lane, const CheckDriverCommand* command)
{
    if (!lane->ready && !lane->failed)
    {
        lane->arena = arena_reserve(1ull << 36);
        lane->scratch = arena_reserve(1ull << 36);
        lane->output = arena_reserve(1ull << 36);
        lane->ready = lane->arena.base != NULL && lane->scratch.base != NULL && lane->output.base != NULL && check_units_lane_kept(lane, command) &&
                      intern_initialize(&lane->identifiers) && file_cache_initialize(&lane->cache, &lane->identifiers, pp_prepare_options(&command->options));
        lane->failed = !lane->ready;
        // Its root image, which a lane does without (#3070); --poison-arenas checks what it keeps after each unit.
        lane->root = lane->ready && command->root_image ? pp_root_make() : NULL;
        if (lane->root != NULL)
        {
            lane->root->verify = command->poison_arenas;
            lane->root->poison = command->poison_arenas ? BUSTER_CHECK_UNITS_POISON : 0;
        }
    }
    return lane->ready;
}

// Adds the lane's root's counts to `counts` (CHECK_UNITS_ROOT_*), if it has one.
static void check_units_root_counts(const CheckUnitsLane* lane, uint64_t* counts)
{
    const PPRoot* root = lane->root;
    if (root != NULL)
    {
        counts[CHECK_UNITS_ROOT_CAPTURES] += root->captures;
        counts[CHECK_UNITS_ROOT_RESUMES] += root->resumes;
        counts[CHECK_UNITS_ROOT_DROPS] += root->drops;
    }
}

// A lane's memory that the link doesn't read, its file cache, intern table, three arenas and its functions' lane 0's
// writer's columns, released when it has compiled its units (#778): into its pool (arena_pool), when its caller set
// one, whose MADV_DONTNEED frees an arena's pages under the address space's lock for reading, so that the lanes free
// theirs at once, at the end of their run, where the calling thread would free every lane's after it, one after another.
// The links it kept stay in their arenas.
// A lane whose setup failed releases what it reserved before the failure, which its table and cache keep as their
// initializers left them (a lane that took no unit, or released them already, has them zero, which their releases take).
// Then it gives back what it held of the run's memory (check_units_memory_give).
static void check_units_lane_release(CheckUnitsLane* lane)
{
    // The root's image names the table's ids and the cache's records: before them.
    check_units_root_counts(lane, lane->root_counts);
    pp_root_release(lane->root);
    lane->root = NULL;
    file_cache_release(&lane->cache);
    intern_release(&lane->identifiers);
    check_attested_summary(lane->attested, lane->attested_counts);
    check_attested_lane_close(lane->attested);
    lane->attested = NULL;
    if (lane->tape_cache != NULL)
    {
        c_tape_lane_cache_destroy(lane->tape_cache);
        lane->tape_cache = NULL;
    }
    lane->attested_tried = false;
    lane->ready = false;
    arena_release(&lane->output);
    arena_release(&lane->scratch);
    arena_release(&lane->arena);
    check_program_lanes_release(&lane->functions);
    check_units_memory_give(lane);
}

// The lane's functions for its unit (`errors` its stream): on the board, the unit's functions as parts that the lanes
// without units may take (#777), and lane 0's writer's `columns`, which stay the lane's from one unit to the next, as its
// three arenas do (check_program_lanes_settle, #442).
static void check_units_lane_functions(const CheckUnitsRun* run, CheckUnitsLane* lane, FILE* errors, Arena columns)
{
    const CheckDriverCommand* command = run->command;
    lane->functions = (CheckProgramLanes){
        .lanes = run->board != NULL ? run->board->lanes : 1,
        .board = run->board,
        .board_lane = (uint32_t)(lane - run->lanes),
        .board_pause_microseconds = command->shared_parts ? BUSTER_CHECK_UNITS_SHARED_PAUSE : 0,
        .tier1 = command->tier1,
        .tier1_strict = command->tier1_strict,
        .tier1_no_rematerialize = command->tier1_no_rematerialize,
        .tier1_gvn = command->tier1_gvn,
        .tier1_no_lifetimes = command->tier1_no_lifetimes,
        .tier1_no_inline = command->tier1_no_inline,
        .tier1_no_hold = command->tier1_no_hold,
        .assembly = command->assembly,
        .tier0_no_inline = command->tier0_no_inline,
        .tier0_no_hold = command->tier0_no_hold,
        .tier0_inline_shapes = command->tier0_inline_shapes,
        .window_tokens = command->window_tokens,
        .poison_windows = command->poison_arenas,
        .tier1_sweeps = command->tier1_sweeps,
        .tier1_sweeps_debug = command->tier1_sweeps_debug,
        .tier1_passes = command->tier1_passes,
        .tier1_refusals = command->tier1_refusals != NULL ? errors : NULL,
        .tier1_function_sizes = command->tier1_function_sizes != NULL ? errors : NULL,
        .tier1_work = command->tier1_work,
        .tier1_function_work = command->tier1_function_work != NULL ? errors : NULL,
        .helper_reporting = command->helper_report != NULL,
        .units_lane = lane,
        .helper_forms = command->helper_forms,
    };
    lane->functions.arenas[0].scratch = columns;
}

// CTapeRequest.object_memory for a link's unit (#3817): the object's bytes with the lane's kept ones, where the link
// reads them.
typedef struct CheckUnitsTapeObject CheckUnitsTapeObject;
struct CheckUnitsTapeObject
{
    Arena* bytes;
    String8 object;
};

static uint8_t* check_units_tape_object(void* context, uint64_t bytes)
{
    CheckUnitsTapeObject* const state = (CheckUnitsTapeObject*)context;
    char* const memory = arena_push(state->bytes, bytes, 16);
    state->object = (String8){ .pointer = memory, .length = memory != NULL ? bytes : 0 };
    return (uint8_t*)memory;
}

// The unit by the tape path (#3817), where the command's options let its units go to it (CheckUnitsRun.tape) and the
// unit is a C source file's: its object written where -c names it, or kept in memory for a link, and its dependency
// rule made for the command to publish with the others, by the lane alone, with none of the lane's own setup. The path
// prints nothing: false, with nothing written and nothing kept, for a unit it leaves or whose object it couldn't
// write, which the full pipeline then compiles as it would have.
static bool check_units_tape_say(void* context, const char* text, uint64_t length)
{
    CheckUnitsUnit* const unit = (CheckUnitsUnit*)context;
    char* const copy = length != 0 ? (char*)malloc(length) : NULL;
    bool ok = length == 0 || copy != NULL;
    if (length != 0 && copy != NULL)
    {
        memcpy(copy, text, length);
        free(unit->diagnostics);
        unit->diagnostics = copy;
        unit->diagnostic_bytes = length;
    }
    return ok;
}

static bool check_units_tape(CheckUnitsRun* run, CheckUnitsLane* lane, CheckUnitsUnit* unit)
{
    const CheckDriverCommand* command = run->command;
    bool taken = false;
    if (run->tape != NULL && unit->kind == CHECK_DRIVER_INPUT_C && !unit->preprocessed && check_units_lane_kept(lane, command))
    {
        const uint64_t kept_mark = lane->kept.length;
        const uint64_t bytes_mark = lane->kept_bytes.length;
        const char* reason = "the driver's setup";
        CheckUnitsTapeObject object = { .bytes = &lane->kept_bytes };
        CheckDriverTapeDependencies dependencies = {
            .options = &command->options.dependencies,
            .source = unit->path,
            .primary = command->output,
            .arena = &lane->kept,
        };
        CTapeRequest request = *run->tape;
        request.input_path = unit->path;
        request.input_text = check_driver_tape_stdin(&command->options, unit->path, &request.input_length);
        request.output_path = command->output != NULL ? command->output : unit->object;
        if (!command->tape_debug && lane->tape_cache == NULL)
        {
            lane->tape_cache = c_tape_lane_cache_create();
        }
        request.lane_cache = command->tape_debug ? NULL : lane->tape_cache;
        // Release arenas immediately unless owned by the lane's persistent cache.
        request.release = request.lane_cache == NULL;
        request.out_bail_reason = &reason;
        request.dependencies = command->options.dependencies.enabled ? check_driver_tape_dependencies : NULL;
        request.dependency_context = &dependencies;
        request.object_memory = command->link ? check_units_tape_object : NULL;
        request.linked = command->link;
        request.object_context = &object;
        bool reportable = false;
        request.out_bail_reportable = &reportable;
        int status = command->tape_debug ? c_tape_try_compile_g(&request) : command->tape_wall ? c_tape_try_compile_w(&request) : c_tape_try_compile(&request);
        if (status == 1 && reportable &&
            (command->tape_wall ? check_driver_tape_wall_reports(&command->options) : check_driver_tape_reports(&command->options)))
        {
            request.out_bail_reportable = NULL;
            // (The -Wall variant that reports, c_tape_wr.c (#4647), and the reporting variant with debug
            // information, c_tape_rg.c (#4613), keep no lane's cache: their tables go back.)
            request.lane_cache = (command->tape_wall || command->tape_debug) ? NULL : lane->tape_cache;
            request.release = request.lane_cache == NULL;
            request.say = check_units_tape_say;
            request.say_context = unit;
            // (With -g, c_tape_rg.c (#4613); a -Wall command with -g keeps no tape units (tape_command).)
            status = command->tape_debug ? c_tape_try_compile_rg(&request) :
                     command->tape_wall ? c_tape_try_compile_wr(&request) : c_tape_try_compile_r(&request);
            if (status != 0 && unit->diagnostics != NULL)
            {
                free(unit->diagnostics);
                unit->diagnostics = NULL;
                unit->diagnostic_bytes = 0;
            }
        }
        taken = status == 0;
        if (taken)
        {
            unit->dependency = dependencies.output;
            unit->kept.object = object.object;
            unit->tape = true;
            __atomic_add_fetch(&run->taped, 1, __ATOMIC_RELAXED);
        }
        else
        {
            check_driver_tape_left(status, reason, unit->path);
            if (lane->kept.base != NULL)
            {
                arena_pop_to(&lane->kept, kept_mark);
            }
            if (lane->kept_bytes.base != NULL)
            {
                arena_pop_to(&lane->kept_bytes, bytes_mark);
            }
        }
    }
    return taken;
}

// A link of one C unit the full pipeline compiled (check_driver_unit, #5001): its object, as -c writes it, kept in
// `arena`, and the foreign objects' link of it on the calling thread. One that fails, which says nothing, runs again
// to report its failure, once the unit's undefined names are those a system header declared (check_units_kept_system).
static bool check_driver_unit_link(const CheckDriverCommand* command, const char* path, const CheckProgram* program, const CheckDataPrepared* data,
                                   const Parser* parser, Preprocessor* pp, TypeTable* types, bool verify, bool debug, bool unwind, CheckProgramLanes* lanes,
                                   Arena* arena, Arena* scratch, CheckClock* stage_clock, FILE* errors, bool* fatal)
{
    CheckUnitsUnit unit = {
        .path = path,
        .kind = CHECK_DRIVER_INPUT_C,
        .compiled = true,
        .kept = { .arena = arena, .bytes = arena, .keyed = true, .alone = true },
    };
    const bool compiled = check_driver_object(program, data, parser, pp, types, path, NULL, verify, false, debug, unwind, lanes, scratch, stage_clock, errors,
                                              &unit.kept, fatal);
    bool linked = compiled && check_driver_mixed_link(command, &unit, 1, NULL, true);
    if (compiled && !linked)
    {
        check_units_kept_system(&unit.kept, pp);
        linked = check_driver_mixed_link(command, &unit, 1, NULL, false);
    }
    check_clock_mark(stage_clock, CHECK_STAGE_EXECUTABLE);
    return linked;
}

// A link of one C unit whose object the tape path made (#3817, check_driver_command), before the command's session:
// the foreign objects' link of it on the calling thread, which says nothing where it fails.
static bool check_driver_tape_link(const CheckDriverCommand* command, const char* path, String8 object)
{
    const CheckUnitsUnit unit = {
        .path = path,
        .kind = CHECK_DRIVER_INPUT_C,
        .compiled = true,
        .tape = true,
        .kept = { .object = object },
    };
    return check_driver_mixed_link(command, &unit, 1, NULL, true);
}

// A lane of the tape path's round (#3817), which a link whose units' links would be kept runs before the units' own:
// each C unit to the path, costliest first, and those it takes are compiled. Whether any is decides how the others
// compile: for the foreign objects' link with the path's objects, or as the command did before the path, their links
// kept.
static void check_units_tape_lane(void* argument)
{
    CheckUnitsRun* run = argument;
    CheckUnitsLane* lane = run->lanes + lane_index();
    for (uint64_t taken = lane_take(run->count); taken < run->count; taken = lane_take(run->count))
    {
        CheckUnitsUnit* unit = run->units + run->order[taken];
        if (check_units_tape(run, lane, unit))
        {
            unit->status = 0;
            unit->compiled = true;
        }
    }
}

// A unit, on the lane that took it: compiled by check_driver_unit with the lane's intern table and file cache, its
// functions on the lane alone, its diagnostics into its own stream, and with a link to make, its link kept. The arenas
// it reserves start with BUSTER_CHECK_UNITS_SMALL_BYTES of base pages unless its source is large. The lane's three
// arenas, and its functions' lane 0's writer's columns (#442), are emptied after it, their pages kept for the next unit
// with the bytes the unit left there: the compile reads nothing in them it didn't write, which --poison-arenas checks
// (arena_poison: a pattern in place of those bytes; docs/translation-units.md, "Memory", has why and what reserving or
// clearing them again costs).
static void check_units_compile(CheckUnitsRun* run, CheckUnitsLane* lane, CheckUnitsUnit* unit)
{
    const CheckDriverCommand* command = run->command;
    FILE* errors = NULL;
    unit->unbuffered = false;
    unit->status = 1;
    unit->compiled = true;
    if (unit->kind == CHECK_DRIVER_INPUT_LINK)
    {
        unit->status = 0;
    }
    else if (check_units_tape(run, lane, unit))
    {
        unit->status = 0;
    }
    else
    {
        errors = open_memstream(&unit->diagnostics, &unit->diagnostic_bytes);
        unit->unbuffered = errors == NULL;
    }
    if (errors != NULL && !check_units_lane_ready(lane, command))
    {
        fprintf(errors, "fatal error: can't reserve the lane's memory\n");
        unit->fatal = true;
    }
    else if (errors != NULL)
    {
        PPOptions options = command->options;
        options.files = &lane->cache;
        options.search = run->search;
        options.probed_input = unit->probed ? unit->path : NULL;
        options.diagnostics = errors;
        options.preprocessed = unit->preprocessed;
        // The lane's root image (#3070): its units' options are the command's but for the three above, the only ones
        // PPOptions.root lets differ.
        options.root = lane->root;
        unit->kept = (CheckUnitsKept){ .arena = &lane->kept, .bytes = &lane->kept_bytes, .keyed = command->tape_keyed };
        check_units_lane_functions(run, lane, errors, lane->functions.arenas[0].scratch);
        lane->memory = run->memory;
        lane->run = run;
        uint64_t ticks[PP_PHASE_COUNT] = { 0 };
        arena_small_floor = unit->bytes < BUSTER_CHECK_UNITS_LARGE_SOURCE ? BUSTER_CHECK_UNITS_SMALL_BYTES : 0;
        if (unit->kind == CHECK_DRIVER_INPUT_ASSEMBLY || unit->kind == CHECK_DRIVER_INPUT_ASSEMBLY_CPP)
        {
            unit->status = check_driver_assembly(command, &options, unit, lane, run->assembly_index, errors);
        }
        else
        {
            // The lane's attested declarations (#2531), opened by its first unit of a command of several source files.
            if (!lane->attested_tried && command->attested != CHECK_ATTESTED_MODE_OFF && (command->source_count > 1 || command->attested_memo != NULL))
            {
                lane->attested = check_attested_lane_open(command->attested, command->attested_memo, command->attested_key, false);
                lane->attested_tried = true;
            }
            check_attested_begin(lane->attested, false);
            unit->status = check_driver_unit(command, &options, unit->path, &lane->identifiers, &lane->pp, &lane->parser, &lane->arena, &lane->scratch, &lane->output,
                                             &lane->functions, NULL, ticks, errors, command->link ? &unit->kept : NULL, true, &unit->dependency, &lane->kept, &unit->fatal);
            // A unit that skipped attested declarations where its reading may have depended on them (an error, a failure
            // of any stage, the typo corrector, an unlisted name: check_attested_after) is read again from its start with
            // nothing skipped, as it would be without them: its stream from its start, and its arenas as the next unit
            // would find them. Only the first reading can skip, so this is the last.
            if (check_attested_again(lane->attested, unit->status != 0 || unit->fatal))
            {
                fflush(errors);
                fseeko(errors, 0, SEEK_SET);
                check_program_lanes_settle(&lane->functions);
                arena_pop_to(&lane->output, 0);
                arena_pop_to(&lane->scratch, 0);
                arena_pop_to(&lane->arena, 0);
                arena_pop_to(&lane->functions.arenas[0].scratch, 0);
                check_units_lane_functions(run, lane, errors, lane->functions.arenas[0].scratch);
                unit->kept = (CheckUnitsKept){ .arena = &lane->kept, .bytes = &lane->kept_bytes, .keyed = command->tape_keyed };
                unit->fatal = false;
                memset(ticks, 0, sizeof(ticks));
                check_attested_begin(lane->attested, true);
                unit->status = check_driver_unit(command, &options, unit->path, &lane->identifiers, &lane->pp, &lane->parser, &lane->arena, &lane->scratch,
                                                 &lane->output, &lane->functions, NULL, ticks, errors, command->link ? &unit->kept : NULL, true, &unit->dependency,
                                                 &lane->kept, &unit->fatal);
                check_attested_begin(lane->attested, false);
            }
        }
        arena_small_floor = 0;
        // --poison-arenas' check of what the lane's root keeps (PPRoot.verify): a difference from its image fails the unit.
        if (lane->root != NULL && lane->root->mismatches != 0)
        {
            fprintf(errors, "fatal error: the preprocessor's kept state differs from its root image (%u places): %s\n", lane->root->mismatches, lane->root->mismatch);
            lane->root->mismatches = 0;
            unit->status = 1;
            unit->fatal = true;
        }
        // The unit's helper plan into the command's report (#1059), which the other lanes' units add to too.
        if (command->helper_report != NULL)
        {
            CheckHelperReport* report = command->helper_report;
            const CheckHelperReport* unit_report = &lane->functions.helper_report;
            __atomic_fetch_add(&report->units, unit_report->units, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->refused, unit_report->refused, __ATOMIC_RELAXED);
            for (uint32_t f = 0; f < CHECK_PROGRAM_HELPER_FAMILIES; f += 1)
            {
                __atomic_fetch_add(&report->direct[f], unit_report->direct[f], __ATOMIC_RELAXED);
                __atomic_fetch_add(&report->helper[f], unit_report->helper[f], __ATOMIC_RELAXED);
                __atomic_fetch_add(&report->planned[f], unit_report->planned[f], __ATOMIC_RELAXED);
            }
        }
        // The unit's --tier1 outcomes into the command's report, which the other lanes' units add to too.
        for (uint32_t k = 0; command->tier1 && command->tier1_report != NULL && k < CHECK_TIER1_STAGE_COUNT; k += 1)
        {
            __atomic_fetch_add(&command->tier1_report->stages[k], lane->functions.tier1_report.stages[k], __ATOMIC_RELAXED);
        }
        for (uint32_t k = 0; command->tier1 && command->tier1_report != NULL && k < BUSTER_CHECK_TIER1_OPERATIONS; k += 1)
        {
            __atomic_fetch_add(&command->tier1_report->operations[k], lane->functions.tier1_report.operations[k], __ATOMIC_RELAXED);
            __atomic_fetch_add(&command->tier1_report->emission[k], lane->functions.tier1_report.emission[k], __ATOMIC_RELAXED);
        }
        for (uint32_t k = 0; command->tier1 && command->tier1_report != NULL && k < CHECK_TIER1_CALL_KIND_COUNT; k += 1)
        {
            __atomic_fetch_add(&command->tier1_report->calls[k], lane->functions.tier1_report.calls[k], __ATOMIC_RELAXED);
        }
        if (command->tier1 && command->tier1_report != NULL)
        {
            CheckTier1Report* report = command->tier1_report;
            const CheckTier1Report* unit_report = &lane->functions.tier1_report;
            __atomic_fetch_add(&report->functions, unit_report->functions, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->requested, unit_report->requested, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->admitted, unit_report->admitted, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->fallbacks, unit_report->fallbacks, __ATOMIC_RELAXED);
            for (uint32_t k = 1; k < CHECK_TIER1_CATEGORY_COUNT; k += 1)
            {
                __atomic_fetch_add(&report->categories[k], unit_report->categories[k], __ATOMIC_RELAXED);
            }
            __atomic_fetch_add(&report->records, unit_report->records, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->spill_stores, unit_report->spill_stores, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->spill_loads, unit_report->spill_loads, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->call_stores, unit_report->call_stores, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->call_loads, unit_report->call_loads, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->rematerializations, unit_report->rematerializations, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->dropped_definitions, unit_report->dropped_definitions, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->edge_moves, unit_report->edge_moves, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->spill_slots, unit_report->spill_slots, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->frame_bytes, unit_report->frame_bytes, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->open_frames, unit_report->open_frames, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->return_tails, unit_report->return_tails, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->red_zones, unit_report->red_zones, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->code_certified, unit_report->code_certified, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->code_uncertified, unit_report->code_uncertified, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->machine_rows, unit_report->machine_rows, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->row_moves, unit_report->row_moves, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->inlined_calls, unit_report->inlined_calls, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->sunk, unit_report->sunk, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->folded, unit_report->folded, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->removed_instructions, unit_report->removed_instructions, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->removed_blocks, unit_report->removed_blocks, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->merged_blocks, unit_report->merged_blocks, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->licm_moved, unit_report->licm_moved, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->sroa_split, unit_report->sroa_split, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->gvn_removed, unit_report->gvn_removed, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->value_tables, unit_report->value_tables, __ATOMIC_RELAXED);
            for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_VECTORIZE_COUNTS; k += 1)
            {
                __atomic_fetch_add(&report->vectorize[k], unit_report->vectorize[k], __ATOMIC_RELAXED);
            }
            for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_UNROLL_OUTCOMES; k += 1)
            {
                __atomic_fetch_add(&report->unroll_outcomes[k], unit_report->unroll_outcomes[k], __ATOMIC_RELAXED);
            }
            __atomic_fetch_add(&report->unroll_copies, unit_report->unroll_copies, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->unroll_reductions, unit_report->unroll_reductions, __ATOMIC_RELAXED);
            __atomic_fetch_add(&report->unroll_added, unit_report->unroll_added, __ATOMIC_RELAXED);
            for (uint32_t k = 0; k < CHECK_TIER1_WORK_COUNT; k += 1)
            {
                __atomic_fetch_add(&report->work[k], unit_report->work[k], __ATOMIC_RELAXED);
            }
            __atomic_fetch_add(&report->work_functions, unit_report->work_functions, __ATOMIC_RELAXED);
            for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_SWEEP_OUTCOMES; k += 1)
            {
                __atomic_fetch_add(&report->sweeps[k], unit_report->sweeps[k], __ATOMIC_RELAXED);
            }
            __atomic_fetch_add(&report->work_failed, unit_report->work_failed, __ATOMIC_RELAXED);
        }
        check_program_lanes_settle(&lane->functions);
        Arena* arenas[] = { &lane->output, &lane->scratch, &lane->arena, &lane->functions.arenas[0].scratch };
        for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(arenas); a += 1)
        {
            if (command->poison_arenas)
            {
                arena_poison(arenas[a], BUSTER_CHECK_UNITS_POISON);
            }
            else
            {
                arena_pop_to(arenas[a], 0);
            }
        }
        // A lane that waits for memory (#1109) takes what this one gave back, rather than wait for its later units too.
        if (lane->memory != NULL && __atomic_load_n(&lane->memory->waiting, __ATOMIC_ACQUIRE) != 0)
        {
            check_units_memory_give(lane);
        }
    }
    if (errors != NULL && fclose(errors) != 0)
    {
        unit->status = 1;
        unit->unbuffered = true;
    }
}

// A lane of the units' run: takes the units in turn, costliest first, and compiles each as a lane of its own
// (lane_alone), so that nothing a unit runs takes the group's other lanes for its own. The arenas its units release go
// to its pool for the next units' reservations. Once it has no unit left to take, it releases its own memory into the
// pool too (check_units_lane_release) and unmaps the pool's arenas, their pages freed, before it helps the others
// (#777): a lane that compiled a small unit beside a large one frees its memory while the large one compiles, rather
// than after it, when the command waits for every lane. The lane that stops taking units last has no other unit's work
// to overlap its release with: in a command without a link that doesn't release its memory (main's, whose process exits
// after the lanes: run_check_command_mode), the process's exit frees that lane's with the rest of the address space.
// Before a link it releases it, as every lane does, so that the link's peak stays the units'.
// A lane holds the units' memory (#1109) only while it takes units, and waits for nothing but its own units' work
// while it does, so that a unit waiting for memory always has a lane to give it back: the release gives it back
// before the help, and the last lane, which keeps its memory for the exit, returns its share alone.
static void check_units_lane(void* argument)
{
    CheckUnitsRun* run = argument;
    const uint32_t index = lane_index();
    CheckUnitsLane* lane = run->lanes + index;
    // The thread's own pool, if any, back after the lane's (a test's in-process runs keep one, #2658).
    ArenaPool* const caller_pool = arena_pool;
    lane->pool.zero_small = true;
    arena_pool = &lane->pool;
    for (uint64_t taken = lane_take(run->count); taken < run->count; taken = lane_take(run->count))
    {
        __atomic_add_fetch(&run->started, 1, __ATOMIC_RELAXED);
        // (A unit the tape path's round compiled, #3817, is done.)
        if (!run->units[run->order[taken]].compiled)
        {
            const Lane group = lane_alone();
            check_units_compile(run, lane, run->units + run->order[taken]);
            lane_restore(group);
        }
    }
    // The lanes that still take units after this one: the board's, which help the units' emissions (#777) from now on,
    // and the run's, which counts them without a board too. Every lane counts itself out of the board's first, so the
    // one that leaves the run's at 0 finds no unit's emission left to help, and no lane takes the units' memory after it.
    if (run->board != NULL)
    {
        __atomic_sub_fetch(&run->board->taking, 1, __ATOMIC_RELEASE);
    }
    const uint32_t taking = __atomic_sub_fetch(&run->taking, 1, __ATOMIC_RELEASE);
    if (run->release || taking != 0)
    {
        // Its release gives back its part of the units' memory (#1109), its pages freed, before it helps: the help
        // waits for the lanes still taking units, one of which may wait for that memory.
        check_units_lane_release(lane);
        arena_pool_release(&lane->pool);
    }
    else
    {
        // The lane that stops taking units last keeps its memory for the exit, and no lane takes the units' memory
        // after it: it returns its share alone, without freeing pages.
        check_units_memory_return(lane);
        __atomic_add_fetch(&run->kept, 1, __ATOMIC_RELAXED);
    }
    arena_pool = caller_pool;
    // No unit left to take: the lane takes the parts of the units' emissions still running (#777), alone in its group as
    // a unit is, until no lane takes units. The parts it takes run on their sharing lane's arenas, not its own.
    if (run->board != NULL)
    {
        const Lane group = lane_alone();
        lane_advance(&run->board->generation);
        check_program_emit_help(run->board, index);
        lane_restore(group);
    }
}

// The units' objects' names, -c's (check_driver_object_name's, with `extension`: -S's are ".s"), into `units`; false,
// after saying why, if two units' are the same, which would write one file twice, or without room for them.
static bool check_units_objects(CheckUnitsUnit* units, uint32_t count, const char* extension, Arena* arena)
{
    uint64_t slots = 16;
    while (slots < 2 * (uint64_t)count)
    {
        slots *= 2;
    }
    uint32_t* table = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, slots);
    bool reserved = table != NULL;
    bool distinct = true;
    if (reserved)
    {
        memset(table, 0, slots * sizeof(*table));
    }
    for (uint32_t u = 0; reserved && distinct && u < count; u += 1)
    {
        if (units[u].kind == CHECK_DRIVER_INPUT_LINK)
        {
            continue;
        }
        units[u].object = check_driver_object_name(arena, units[u].path, extension);
        reserved = units[u].object != NULL;
        const uint64_t length = reserved ? strlen(units[u].object) : 0;
        uint64_t slot = reserved ? link_hash((const uint8_t*)units[u].object, length) & (slots - 1) : 0;
        while (reserved && table[slot] != 0 && strcmp(units[table[slot] - 1].object, units[u].object) != 0)
        {
            slot = (slot + 1) & (slots - 1);
        }
        distinct = !reserved || table[slot] == 0;
        if (!distinct)
        {
            fprintf(stderr, "error: %s and %s would both write %s\n", units[table[slot] - 1].path, units[u].path, units[u].object);
        }
        else if (reserved)
        {
            table[slot] = u + 1;
        }
    }
    if (!reserved)
    {
        fprintf(stderr, "fatal error: can't reserve the driver's memory\n");
    }
    return reserved && distinct;
}

// ---------------------------------------------------------------------------------------------------------------------
// The units' flow (#905, see CheckUnitsFlow)

static void check_units_flow_begin(CheckUnitsFlow* flow)
{
    lane_flow_begin(&flow->rounds);
    flow->slots_lost = false;
}

static void check_units_flow_end(CheckUnitsFlow* flow)
{
    lane_flow_end(&flow->rounds);
}

// The flow's other lanes: each round's operation on its lanes, by its kind, until lane 0 ends the flow.
static void check_units_follow(CheckUnitsFlow* flow)
{
    void* argument = NULL;
    for (uint32_t round = lane_flow_next(&flow->rounds, &argument); round != CHECK_UNITS_ROUND_END; round = lane_flow_next(&flow->rounds, &argument))
    {
        if (argument != NULL)
        {
            switch ((CheckUnitsRound)round)
            {
                case CHECK_UNITS_ROUND_UNITS: check_units_lane(argument); break;
                case CHECK_UNITS_ROUND_FOREIGN: foreign_driver_flow(argument); break;
                case CHECK_UNITS_ROUND_TAPE: check_units_tape_lane(argument); break;
                case CHECK_UNITS_ROUND_END: break;
            }
        }
        lane_widen();
    }
}

static uint32_t check_units_slots(WorkerBudget* budget, uint32_t wanted, WorkerBudgetLease* lease)
{
    *lease = (WorkerBudgetLease){ .control = -1, .reply = -1, .child = -1 };
    return budget != NULL ? worker_budget_acquire(budget, wanted, lease) : wanted;
}

static void check_units_slots_back(CheckUnitsFlow* flow, WorkerBudgetLease* lease)
{
    const bool returned = worker_budget_release(lease);
    if (!returned && flow != NULL)
    {
        flow->slots_lost = true;
    }
}

// The command's translation units (`count` source files, `inputs`, two or more): the lanes compile them (at most
// `lanes->lanes` of them, a unit at a time each and past the units as many as their sources pay for, which a GNU make
// jobserver's budget may reduce; the lanes without a unit left take the units' functions' parts), the units' diagnostics are
// printed in the command line's order, and then with a link to make, the units' objects are linked
// (check_driver_mixed_link), with -g their DWARF units, one each. -o with -c and a dump are refused: their
// outputs are one unit's.
// With `stage_clock`, the setup, the lanes' run, the link and the release are its stages. Without `release` (a command
// whose process exits after it) and without a link, the last lane to stop taking units leaves its memory to the exit.
// Returns the command's exit status: 0 when every unit compiled without errors and every output was written.
static int check_driver_units_once(const CheckDriverCommand* command, char** inputs, uint32_t count, CheckProgramLanes* lanes, CheckClock* stage_clock,
                                   bool release, bool* failed_tape_link)
{
    int result = 1;
    bool again = false;
    Arena arena = arena_reserve(1ull << 36);
    CheckUnitsUnit* units = arena.base != 0 ? BUSTER_ARENA_PUSH_ARRAY(&arena, CheckUnitsUnit, count) : NULL;
    uint64_t* keys = units != NULL ? BUSTER_ARENA_PUSH_ARRAY(&arena, uint64_t, count) : NULL;
    uint64_t* sorting = keys != NULL ? BUSTER_ARENA_PUSH_ARRAY(&arena, uint64_t, count) : NULL;
    uint32_t* order = sorting != NULL ? BUSTER_ARENA_PUSH_ARRAY(&arena, uint32_t, count) : NULL;
    const uint32_t sources = command->inputs != NULL ? command->source_count : count;
    if (command->emit_object && command->output != NULL && sources > 1)
    {
        fprintf(stderr, "error: cannot specify -o when generating multiple output files\n");
    }
    else if (command->dump || command->dump_static)
    {
        fprintf(stderr, "error: --dump-typed and --dump-static take one source file\n");
    }
    else if (order == NULL)
    {
        fprintf(stderr, "fatal error: can't reserve the driver's memory\n");
    }
    else
    {
        // The units in the command line's order, and their costs, their sizes: each a key whose high half is its cost
        // inverted, so that the stable sort puts the costliest first, the command line's order among equals. On a
        // single lane (--lanes 1), skip the per-file stat() and descending sort: there is no straggler tail across
        // lanes, and command-line order preserves directory locality for header snapshots (#4637).
        memset(units, 0, (uint64_t)count * sizeof(*units));
        uint32_t preprocessing_units = 0;
        uint32_t assembly_units = 0;
        uint32_t tape_units = 0;
        const bool single_lane = lanes->lanes == 1u;
        for (uint32_t u = 0; u < count; u += 1)
        {
            uint64_t size = 0;
            if (command->inputs != NULL && command->inputs[u].probed)
            {
                size = command->inputs[u].size;
                units[u].probed = true;
            }
            else if (!single_lane)
            {
                struct stat status;
                size = stat(inputs[u], &status) == 0 && status.st_size > 0 ? (uint64_t)status.st_size : 0;
            }
            const uint32_t cost = size < UINT32_MAX ? (uint32_t)size : UINT32_MAX - 1;
            units[u].path = inputs[u];
            units[u].kind = command->inputs != NULL ? command->inputs[u].kind : CHECK_DRIVER_INPUT_C;
            units[u].preprocessed = command->inputs != NULL && command->inputs[u].preprocessed;
            preprocessing_units += units[u].kind == CHECK_DRIVER_INPUT_C || units[u].kind == CHECK_DRIVER_INPUT_ASSEMBLY_CPP;
            assembly_units += units[u].kind == CHECK_DRIVER_INPUT_ASSEMBLY || units[u].kind == CHECK_DRIVER_INPUT_ASSEMBLY_CPP;
            tape_units += command->tape_units && units[u].kind == CHECK_DRIVER_INPUT_C && !units[u].preprocessed;
            units[u].bytes = units[u].kind != CHECK_DRIVER_INPUT_LINK ? size : 0;
            keys[u] = (uint64_t)(UINT32_MAX - cost) << 32 | u;
        }
        if (single_lane)
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                order[i] = i;
            }
        }
        else
        {
            const uint64_t* sorted = c_bindings_sort(keys, sorting, count, UINT32_MAX);
            for (uint32_t i = 0; i < count; i += 1)
            {
                order[i] = (uint32_t)sorted[i];
            }
        }
        const bool named = !command->emit_object || command->output != NULL || check_units_objects(units, count, command->assembly ? ".s" : ".o", &arena);
        // Initialize the front end's shared tables before any lane reads them.
        bool ready = named && parse_tables_initialize();
        const bool emitting = command->emit_object || command->link;
        if (ready && emitting && !tier0_initialized)
        {
            ready = x86_encoder_initialize() && x86_semantics_initialize() && tier0_initialize();
        }
        // And the lowering's runtime functions' names' lengths and hashes (#442), which every unit's lowering reads, before
        // the lanes start: a lowering that finds them unmade measures and hashes the names itself, as the emission's
        // backend setup leaves it to.
        if (ready && emitting && !check_lower_runtime_names_ready)
        {
            check_lower_runtime_names_initialize();
        }
        // And the asm matcher's index (#2532), which every unit's planning of its asm statements reads: baked, or made
        // here once rather than by each unit with asm statements.
        if (ready && emitting && !check_asm_index_ready)
        {
            ready = check_asm_index_initialize();
        }
        // -S retains the multiversion resolvers' records through the decoder. Its shared tables must be ready before
        // multiple units can reach their resolvers on different lanes.
        if (ready && command->assembly)
        {
            ready = x86_disassembler_initialize();
        }
        // And the intrinsic catalogue's exact table (#2654), which every unit's intrinsic set-up reads, whatever it emits.
        if (ready && !builtin_intrinsic_table_ready)
        {
            ready = builtin_intrinsic_table_initialize();
        }
        // A baked executable starts with the semantics tables built (baked.h, #590), and x86_semantics_initialize rebuilds
        // them unconditionally, writing the baked pages: only an executable that isn't baked runs it (#1571).
        if (ready && command->mixed_inputs)
        {
            ready = x86_encoder_initialize() && (x86_semantics_initialized || x86_semantics_initialize());
        }
        if (ready && emitting && command->unwind_tables && !unwind_ready)
        {
            ready = unwind_initialize();
        }
        // And the assembly inputs' matcher (#4229): about half a megabyte cleared and two walks of the form table, which
        // each input made for itself, for the same target. The target is the command's, so its diagnostics stay its own.
        X86MatchIndex* assembly_index = ready && assembly_units != 0 ? BUSTER_ARENA_PUSH_ARRAY(&arena, X86MatchIndex, 1) : NULL;
        if (assembly_index != NULL)
        {
            x86_match_initialize(assembly_index, &command->options.target);
        }
        // A lane per unit, and past the units, lanes whose only work is the units' functions' parts (#777): one per
        // BUSTER_CHECK_UNITS_LANE_BYTES of the units' sources, so that a few large units' functions get about the lanes
        // they would get alone; no more than `lanes->lanes`, and those past the calling thread's own as the budget gives
        // them (#673). The lease covers the units' run alone, and goes back after it (#905): the merge, the link's check
        // and the write take their own.
        uint64_t source_bytes = 0;
        for (uint32_t u = 0; u < count; u += 1)
        {
            source_bytes += units[u].bytes;
        }
        // The command's session's lanes (#905), which a lazy session's lane 1 started while the tables above were built:
        // lane 0 learns how they started, and the units' run, the merge, the link's check and the write are rounds of
        // them (CheckUnitsFlow).
        const uint32_t flow_lanes = lanes->units_flow != NULL ? lane_flow_lanes(&lanes->units_flow->rounds) : 1;
        lanes->lanes = lanes->lanes < flow_lanes ? lanes->lanes : flow_lanes;
        const uint32_t most = lanes->lanes != 0 ? lanes->lanes : 1;
        const uint64_t paid = (uint64_t)count + source_bytes / BUSTER_CHECK_UNITS_LANE_BYTES;
        const uint32_t wanted = most < paid ? most : (uint32_t)paid;
        WorkerBudgetLease lease = { .control = -1, .reply = -1, .child = -1 };
        const uint32_t active = ready ? check_units_slots(lanes->budget, wanted, &lease) : wanted;
        CheckUnitsLane* states = ready ? BUSTER_ARENA_PUSH_ARRAY(&arena, CheckUnitsLane, active) : NULL;
        // check_units_objects says why it fails.
        if (named && states == NULL)
        {
            fprintf(stderr, "fatal error: can't reserve checker memory\n");
        }
        if (states != NULL)
        {
            memset(states, 0, (uint64_t)active * sizeof(*states));
            // The lanes' board (#777): every lane takes units at first. Without its memory, each unit's functions compile
            // on its lane alone; BUSTER_TEST_NO_UNITS_BOARD, a test hook (test-check-units), stands for its allocation
            // failing.
            const bool boarded = active > 1 && getenv("BUSTER_TEST_NO_UNITS_BOARD") == NULL;
            CheckEmitBoard* board = boarded ? BUSTER_ARENA_PUSH_ARRAY(&arena, CheckEmitBoard, 1) : NULL;
            if (board != NULL)
            {
                memset(board, 0, sizeof(*board));
                board->lanes = active;
                board->taking = active;
            }
            // The memory the units take turns with (#1109): part of what the process may take, or --units-memory's.
            const uint64_t available = command->units_memory != 0 ? 0 : check_units_memory_available();
            CheckUnitsMemory memory = {
                .limit = command->units_memory != 0 ? command->units_memory : available / 8 * BUSTER_CHECK_UNITS_MEMORY_EIGHTHS,
            };
            PPSearchDirectories search = { 0 };
            const bool searched = (preprocessing_units > 1 || tape_units != 0) && pp_prepare_search(&search, &arena, &command->options);
            // The tape path's request for the units (#3817): the command's predefines' text, made once for them all.
            CTapeRequest tape = { 0 };
            char* predefines = NULL;
            uint32_t predefines_length = 0;
            uint32_t flt_eval_method = command->options.predefines_path != NULL ? pp_predefines_eval_method(&command->options) : 0;
            const bool taped = tape_units != 0 && searched &&
                               (command->options.predefines_path != NULL ||
                                pp_build_predefines(&command->options, &arena, &predefines, &predefines_length, &flt_eval_method));
            if (taped)
            {
                tape = check_driver_tape_request(&command->options, &search, predefines, predefines_length, flt_eval_method, command->unwind_tables, command->quiet);
            }
            // A link is the foreign objects' (check_driver_mixed_link, #5001), which every unit's object goes to as a
            // mixed command's does: `foreign` is the command for the units of a link, and of C units alone, its units
            // are keyed (CheckUnitsKept.keyed).
            CheckDriverCommand foreign = *command;
            foreign.mixed_inputs = true;
            foreign.tape_keyed = !command->mixed_inputs;
            CheckUnitsRun run = {
                .command = command->link ? &foreign : command,
                .search = preprocessing_units > 1 && searched ? &search : NULL,
                .tape = taped ? &tape : NULL,
                .units = units,
                .count = count,
                .order = order,
                .lanes = states,
                .board = board,
                .memory = &memory,
                .release = release || command->link,
                .taking = active,
                .assembly_index = assembly_index,
            };
            // The units' run is a round of the command's flow (#905), whose lanes keep their scratch arenas from one round
            // to the next (#778), on lane 0 alone in a flow of one; its slots go back after it.
            check_clock_mark(stage_clock, CHECK_STAGE_SETUP);
            // A link of C units alone (#3817): every unit to the tape path first, a round of its own; the full
            // pipeline compiles those it leaves to objects, for the foreign objects' link with the path's.
            if (taped && command->link && !command->mixed_inputs)
            {
                lane_flow_round_begin(&lanes->units_flow->rounds, CHECK_UNITS_ROUND_TAPE, &run, active);
                check_units_tape_lane(&run);
                lane_flow_round_end(&lanes->units_flow->rounds);
                run.tape = NULL;
            }
            lane_flow_round_begin(&lanes->units_flow->rounds, CHECK_UNITS_ROUND_UNITS, &run, active);
            check_units_lane(&run);
            lane_flow_round_end(&lanes->units_flow->rounds);
            check_units_slots_back(lanes->units_flow, &lease);
            // A unit no lane took compiles on lane 0 alone, whose memory goes as the last lane's does.
            const Lane caller = lane_alone();
            ArenaPool* const caller_pool = arena_pool;
            states->pool.zero_small = true;
            arena_pool = &states->pool;
            for (uint32_t i = 0; i < count; i += 1)
            {
                if (!units[order[i]].compiled)
                {
                    __atomic_add_fetch(&run.started, 1, __ATOMIC_RELAXED);
                    check_units_compile(&run, states, units + order[i]);
                }
            }
            if (run.release)
            {
                check_units_lane_release(states);
                arena_pool_release(&states->pool);
            }
            arena_pool = caller_pool;
            lane_restore(caller);
            lanes->active = active;
            check_clock_mark(stage_clock, CHECK_STAGE_LANES);
            // All jobs have finished: publish every unit's diagnostics in input order, each unit's exactly as it
            // alone prints them, fatal unit's notes and summary included. A fatal ends its own unit only, as in
            // clang's per-file invocation: it neither cancels an earlier unit nor suppresses a later one (#4744).
            // Release every buffer.
            result = 0;
            for (uint32_t u = 0; u < count; u += 1)
            {
                // (Not again where the command runs a second time, after the tape path's objects' link failed.)
                if (units[u].diagnostic_bytes != 0 && !command->units_quiet)
                {
                    result = fwrite(units[u].diagnostics, 1, units[u].diagnostic_bytes, stderr) == units[u].diagnostic_bytes ? result : 1;
                }
                if (units[u].unbuffered && !command->units_quiet)
                {
                    fprintf(stderr, "fatal error: %s: can't buffer its diagnostics\n", units[u].path);
                    result = 1;
                }
                free(units[u].diagnostics);
                units[u].diagnostics = NULL;
                result = units[u].status != 0 ? 1 : result;
            }
            if (command->shared_parts)
            {
                uint32_t discarded_huge = 0;
                for (uint32_t l = 0; l < active; l += 1)
                {
                    discarded_huge += states[l].discarded_huge;
                }
                fprintf(stderr, "shared parts: %llu taken by lanes without units\n", (unsigned long long)(board != NULL ? board->others : 0));
                fprintf(stderr, "units' lanes: %u left %s memory to the exit\n", run.kept, run.kept != 1 ? "their" : "its");
                fprintf(stderr, "units' scratch: %u gave %s pages back in whole huge pages, for a unit left to take\n", discarded_huge,
                        discarded_huge != 1 ? "their" : "its");
            }
            // The lanes that took units closed their states (check_units_lane_release), but the last one in a command
            // that doesn't release its memory, whose counts are its state's yet.
            uint64_t* const counts = check_units_attested_last;
            memset(counts, 0, sizeof(check_units_attested_last));
            for (uint32_t l = 0; l < active; l += 1)
            {
                for (uint32_t c = 0; c < CHECK_ATTESTED_SUMMARY; c += 1)
                {
                    counts[c] += states[l].attested_counts[c];
                }
                check_attested_summary(states[l].attested, counts);
            }
            if (stage_clock != NULL && command->attested != CHECK_ATTESTED_MODE_OFF && (command->source_count > 1 || command->attested_memo != NULL))
            {
                const uint64_t outside = counts[CHECK_ATTESTED_SUMMARY_OUTSIDE_TOKENS];
                fprintf(stderr, "attested declarations: %" PRIu64 " of %" PRIu64 " units skipped %" PRIu64 " of %" PRIu64 " file-scope declarations, %" PRIu64 " of %" PRIu64
                                " tokens outside definitions (%.2f%%); %" PRIu64 " units read as views; %" PRIu64 " units read again; %" PRIu64 " hashes in the memos; %" PRIu64
                                " contradictions; %" PRIu64 " unlisted events\n",
                        counts[CHECK_ATTESTED_SUMMARY_SKIPPING], counts[CHECK_ATTESTED_SUMMARY_UNITS], counts[CHECK_ATTESTED_SUMMARY_SKIPPED],
                        counts[CHECK_ATTESTED_SUMMARY_DECLARATIONS], counts[CHECK_ATTESTED_SUMMARY_SKIPPED_TOKENS], outside,
                        outside != 0 ? 100.0 * (double)counts[CHECK_ATTESTED_SUMMARY_SKIPPED_TOKENS] / (double)outside : 0.0, counts[CHECK_ATTESTED_SUMMARY_VIEWS],
                        counts[CHECK_ATTESTED_SUMMARY_AGAIN],
                        counts[CHECK_ATTESTED_SUMMARY_HASHES], counts[CHECK_ATTESTED_SUMMARY_CONTRADICTIONS], counts[CHECK_ATTESTED_SUMMARY_UNLISTED]);
            }
            // The lanes' root images (#3070): those of the lanes that released theirs, and of the last one's state.
            if (stage_clock != NULL && command->root_image)
            {
                uint64_t roots[CHECK_UNITS_ROOT_COUNTS] = { 0 };
                for (uint32_t l = 0; l < active; l += 1)
                {
                    for (uint32_t c = 0; c < CHECK_UNITS_ROOT_COUNTS; c += 1)
                    {
                        roots[c] += states[l].root_counts[c];
                    }
                    check_units_root_counts(states + l, roots);
                }
                fprintf(stderr, "root images: %" PRIu64 " captured, %" PRIu64 " dropped, %" PRIu64 " starts from one\n", roots[CHECK_UNITS_ROOT_CAPTURES],
                        roots[CHECK_UNITS_ROOT_DROPS], roots[CHECK_UNITS_ROOT_RESUMES]);
            }
            if (command->units_memory != 0)
            {
                fprintf(stderr, "units memory: %u units waited, at most %u lane%s held memory at once, %u lane%s kept pages for the exit\n", memory.waits,
                        memory.most, memory.most != 1 ? "s" : "", run.kept, run.kept != 1 ? "s" : "");
            }
            // The lanes released their caches and arenas as they ended (check_units_lane_release), but the last one's in a
            // command without a link that doesn't release its memory: the kept objects are all the link reads.
            for (uint32_t l = 0; run.release && l < active; l += 1)
            {
                check_units_lane_release(states + l);
            }
            // Where they don't, the last lanes' attested declarations' states leave their arenas to the exit too, as the
            // lanes' own memory does; each state itself is the heap's, which this frees (LeakSanitizer reads the heap).
            for (uint32_t l = 0; !run.release && l < active; l += 1)
            {
                check_attested_lane_leave(states[l].attested);
                states[l].attested = NULL;
            }
            check_clock_mark(stage_clock, CHECK_STAGE_RELEASE);
            if (result == 0 && command->link)
            {
                // With the tape path's objects (#3817), a link that fails prints nothing: the command runs again below
                // with the full pipeline's objects alone, whose link reports its own.
                const bool linked = check_driver_mixed_link(run.command, units, count, lanes, run.taped != 0);
                again = !linked && run.taped != 0;
                result = linked ? 0 : 1;
            }
            for (uint32_t u = 0; result == 0 && u < count; u += 1)
            {
                result = dependency_publish(&units[u].dependency, stderr) ? 0 : 1;
            }
            for (uint32_t l = 0; l < active; l += 1)
            {
                arena_release(&states[l].kept_bytes);
                arena_release(&states[l].kept);
            }
        }
        // The units' run's slots go back whatever happened since they were taken, and the command fails if any round's
        // didn't.
        check_units_slots_back(lanes->units_flow, &lease);
        if (lanes->units_flow != NULL && lanes->units_flow->slots_lost)
        {
            fprintf(stderr, "error: could not return GNU make worker slots\n");
            result = 1;
        }
    }
    arena_release(&arena);
    *failed_tape_link = again;
    return result;
}

// The command's units and its link (check_driver_units_once). Where the link of the tape path's objects failed (#3817:
// an uncalled static function's undefined reference, say, is the path's object's alone), which printed nothing, the
// command once more as it ran before the path, its units' diagnostics printed already: its link's result and errors
// are the command's.
static int check_driver_units(const CheckDriverCommand* command, char** inputs, uint32_t count, CheckProgramLanes* lanes, CheckClock* stage_clock, bool release)
{
    bool failed_tape_link = false;
    int result = check_driver_units_once(command, inputs, count, lanes, stage_clock, release, &failed_tape_link);
    if (failed_tape_link)
    {
        CheckDriverCommand before = *command;
        before.tape_units = false;
        before.units_quiet = true;
        check_driver_tape_left(1, "a link of the path's objects that failed", command->output != NULL ? command->output : "a.out");
        result = check_driver_units_once(&before, inputs, count, lanes, stage_clock, release, &failed_tape_link);
    }
    return result;
}
