// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// test-check-units [--executable PATH] [--clang PATH] [--seed N] [--programs N] [--keep] [--corpus DIR [--option ARG]...]
// [--generate DIR [--units N] [--functions N]]:
// the driver's commands of several source files (#152, check_driver_units), through the executable (this one by
// default), each run in a directory of the test's own.
//
// - Programs: generated programs (--programs, 4 by default, from --seed) of 2 to 7 units. Unit 0's main calls every
//   unit's functions through their tables and prints what they return. A unit's functions call later units' and its own
//   earlier ones, read and write their globals (initialized, zero-filled and thread-local), take their functions'
//   addresses into tables and their globals' into pointers, pass and return structs by value, call printf, and have
//   static functions, statics and static locals of the same names as the other units'; each unit also has a function
//   and a zero-filled global in sections of their own names (#619's). And a program of synth's shape
//   (check_units_test_synth: 12 units of 30 functions, each calling three of any unit's while a depth lasts, and writing
//   another unit's global). Each program compiled:
//   - by clang -O0, whose program's output and exit status are the expected ones (the oracle of what the C means);
//   - each unit alone with -c, linked by clang: a program that must print and exit as clang's does;
//   - all units at once with -c, by --lanes 1, 2, 3 and 8, by default, by 8 with --poison-arenas (the lanes' arenas
//     overwritten with a pattern between units), and by 8 with --units-memory=1 (#1109: a byte of memory for the units'
//     estimates, so that no two lanes hold memory at once, which its report must say): each unit's object the same bytes
//     as alone;
//   - all units at once into an executable, by --lanes 1, 2, 3 and 8, by default and by 8 with --poison-arenas, by each
//     path: the same bytes, a program that prints and exits as clang's does, and that defines the same symbols as clang's
//     link of the units' objects (nm: each named symbol the objects define, but the compiler's .L labels, with its
//     binding and its kind: code or data);
//   - all units at once into an executable with -g (#779), by --lanes 1 and 8, by 8 with --poison-arenas and by the
//     scalar path: the same bytes, a program that prints and exits as clang's does;
//   - all units at once with -c -g, by --lanes 8: each unit's object the same bytes as with -c -g alone;
//   - all units at once with -fsyntax-only: exit status 0, and nothing on standard error.
// - Diagnostics: three units, one with a warning, one with an error and one clean, by --lanes 1, 2, 3 and 8, with -c,
//   -fsyntax-only and into an executable: standard error is each unit's own alone, in the command line's order, the
//   exit status 1; -c writes the objects of the units without errors, and the link no executable.
// - Fatal diagnostics (#153): a slow earlier warning, two fatal units and a trailing warning, with the later fatal
//   scheduled before the first by source size. By both paths and --lanes 1/2/3/8, with changed IDs and poisoned arenas,
//   -fsyntax-only, -c and linking publish the first two units' standalone diagnostics alone, including notes and the
//   summary. Cover a missing nested include, -Wfatal-errors and an injected driver type-table failure; a later fatal
//   never cancels an earlier unit. The injected case calls the reusable driver in a child, as the reservation probes do.
// - Multi-input -E, whose driver is sequential: the before/last units' stdout and diagnostics, with and without
//   markers, by both kernels, are each standalone invocation's concatenated bytes; macro state stays unit-local.
// - Root images (#3070, PPRoot): units that read the predefined macros, change them and leave macros of their own, by
//   --lanes 1 and 3, with --root-image=off, beside preprocessed inputs (whose prelude is another: they start without the
//   image), with a forced header and a command line's macro, with a command line whose macros warn (never captured:
//   each unit prints the warning), with units that spell the time (SOURCE_DATE_EPOCH), with a file of predefines (a
//   cache record in the image; one that declares gives output, and is never captured) and after a unit the checker
//   copies the preprocessor of (its lane's root dropped, and
//   captured again by the next unit): each unit's object and the command's diagnostics as alone, and by --time-stages'
//   report one lane captures once and starts every later unit of the image's kind from it. The check of what a root
//   keeps (--poison-arenas) reports each kind of byte a test's fault leaves there (BUSTER_TEST_ROOT_DIRT). --root-image takes on or off alone. tests/units/root-image has the units that disturb the
//   state every way a unit can (test-check-units --corpus, in CI's inventory).
// - Refusals: a name two units define (multiple definition), a name none defines (undefined reference), -c with -o,
//   --dump-typed and two units whose objects have one name: exit status 1, the message, and no output.
//   And the refusal of two units of one object's name in a child whose stack was filled with a mapping's address first
//   (check_units_test_poison): it must exit with status 1 and its message, as with a clean stack, where a local the
//   driver read before setting it would release an arena of that address and unmap the child's code.
// - The merge on lanes (#778) against one lane's merge (check_units_merge): four units that define three
//   names twice, by --lanes 1, 2 and 8 and by the scalar path, refused with the same standard error, which names the
//   first duplicate in the units' order (beta, which d3.c defines again, though alpha's first definition comes first)
//   and the first definition's unit; and units of a pointer whose addend doesn't fit 32 bits (a wide addend) and of no
//   symbols, by the same commands into the same bytes, a program in which the pointer holds its addend.
// - A few large units (#777): big.c, of BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS functions, a table of them and their
//   sum, beside small.c's main, which checks the sum against the test's own: with -c by --lanes 8 and --shared-parts
//   (its emission pauses after each part it takes itself), each object its own alone, the six lanes that take no unit
//   take parts of big.c's functions, one lane alone, the last to stop taking units, leaves its memory to the exit, and
//   one unit at most gives back its scratch's pages in whole huge pages, finding the other untaken, by the command's
//   report; again without the board (BUSTER_TEST_NO_UNITS_BOARD, as if its allocation failed), where no lane takes
//   parts and still one lane alone leaves its memory; with -c by --lanes 1, each object its own alone and big.c alone
//   giving its scratch's pages back in whole huge pages, for small.c (CheckProgramOptions.discard_huge); linked by
//   --lanes 1, by 8 and by the scalar path on 8, the same bytes, a program whose sum is the test's, and on 8 lanes the
//   parts taken so and no lane's memory left to the exit.
// - The units' memory (#1109, check_units_test_memory): the budget read from files of the test's own for each branch of
//   check_units_memory_read (without MemAvailable, the free pages: a page at least, bounded; a limit whose use can't
//   be read: nothing); two equal units by two lanes with a byte of memory, one of which must wait for the other's
//   (unless the process may run on one CPU, where the command runs one lane), each object its own alone; and a unit of
//   16 MiB of comments beside a tiny one, by two lanes with a byte, with one unit's memory and with a byte without the
//   board (BUSTER_TEST_NO_UNITS_BOARD), each object its own alone and the last lane alone keeping its pages, where a
//   lane that kept its memory while it helped on the board deadlocked with the slow unit's waiting for it (the
//   children's alarm fails the run).
// - Reservations: two units that include one header, with -c by --lanes 1, in children whose address space may grow a
//   page less than a run reached (check_units_test_limits, as test-parser fails its driver's): the run's last
//   reservation or mapping fails, then, a page below the peak that run reached, the one before it, down to the first.
//   Each run must exit with status 1 having said why in an error, or, where the reservation has a fallback (the
//   emission's columns, which take the caller's scratch then), write the same objects as without a limit; and either way
//   leave the address space and the descriptors as they were. Among them a lane's setup fails at its reservations
//   (which it says: can't reserve the lane's memory), its file cache's after its intern table and the cache's first
//   arrays were reserved. The chain runs in a child of its own from the test's start, beside the sections before it
//   (check_units_test_limits_start), and its output is printed in its place.
// - The jobserver: four units by --lanes 4 under a GNU make jobserver of three tokens (MAKEFLAGS' fifo form), linked into
//   an executable of more than a megabyte whose path is a FIFO, which the test reads: while the writer writes, the
//   jobserver holds none of the tokens, which the command's lanes took; once the command ends, it holds every one
//   again, and the executable the test read runs.
// - Lanes that don't start: in a child limited to the processes it has (RLIMIT_NPROC, which doesn't limit root), so that
//   lane_run starts no thread, the first program's objects and executable as by --lanes 1.
// - The benchmark (benchmark-check-units, #1128) of three units by --lanes 1 and 2, a run each, which must report both
//   counts; a lane count of 0, which it must refuse; and a command that fails each run, which it must fail.
// - With --corpus DIR, every .c file in DIR at once with -c (and each --option), by --lanes 8, and again with
//   --poison-arenas: each file's status and object as with the file alone, and its diagnostics in their place, in the
//   files' order. Resolve DIR before the children change directory, and require a successful standalone compilation.
//   The default suite tests this mode with relative and absolute paths, a mix of valid and invalid files, and empty,
//   all-invalid, missing and non-directory corpora (check_units_test_corpus_harness).
// - With --generate DIR, nothing is tested: a program of synth's shape (--units, 512 by default, of --functions, 200) is
//   written in DIR, for measurements.

#include "buster/compiler/test_paths.h"
#define BUSTER_CHECK_UNITS_TEST_SECONDS 120
#define BUSTER_CHECK_UNITS_TEST_MAX_UNITS 16
// The generated programs' units, from 2 to this many; and the synth-shaped program's units and functions.
#define BUSTER_CHECK_UNITS_TEST_PROGRAM_UNITS 7
#define BUSTER_CHECK_UNITS_TEST_SYNTH_UNITS 12
#define BUSTER_CHECK_UNITS_TEST_SYNTH_FUNCTIONS 30
#define BUSTER_CHECK_UNITS_TEST_FUNCTIONS 4
// The large unit's functions in the test of a few large units (#777): enough tokens for 8 function lanes.
#define BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS 800
// Enough for the serial duplicate-name merge, but not its four-lane counts (at least 8192 bytes alone).
#define BUSTER_CHECK_UNITS_TEST_MERGE_SCRATCH 4096
#define BUSTER_CHECK_UNITS_TEST_MERGE_PATTERN 0xa5
// The end of --units-memory's report (#1109) under a byte of memory with -c, after how many units waited: one lane at
// most held memory, and the lane that stopped taking units last alone kept its pages for the exit.
#define BUSTER_CHECK_UNITS_TEST_MEMORY_REPORT " units waited, at most 1 lane held memory at once, 1 lane kept pages for the exit\n"

typedef struct CheckUnitsTestTally CheckUnitsTestTally;
struct CheckUnitsTestTally
{
    uint64_t checks;
    uint64_t failures;
    uint64_t random;
};

static void check_units_test_expect(CheckUnitsTestTally* tally, bool condition, const char* what, const char* detail)
{
    tally->checks += 1;
    if (!condition)
    {
        tally->failures += 1;
        if (tally->failures <= 20)
        {
            printf("  failed: %s%s%s\n", what, detail != NULL ? ": " : "", detail != NULL ? detail : "");
        }
    }
}

static uint64_t check_units_test_random(CheckUnitsTestTally* tally)
{
    tally->random ^= tally->random << 13;
    tally->random ^= tally->random >> 7;
    tally->random ^= tally->random << 17;
    return tally->random;
}

// Runs `arguments` (arguments[0] the executable, found on PATH) in `directory`, its standard output into `output` and
// its errors into `errors` (paths, /dev/null for none); with `unstarted`, limited to the processes it has
// (RLIMIT_NPROC), so that it can start no thread. Its exit status, or -1 if it didn't exit; an alarm, which exec keeps,
// ends one that hangs. It writes no core file: a crashing driver's dump, of arenas that reserve tens of gigabytes, took
// half a minute through systemd-coredump.
static int check_units_test_run_mode(const char* directory, char* const* arguments, const char* output, const char* errors, bool unstarted, bool fail_types)
{
    fflush(stdout);
    fflush(stderr);
    const pid_t child = fork();
    if (child == 0)
    {
        const struct rlimit limit = {
            .rlim_cur = 0,
            .rlim_max = 0,
        };
        const int out = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const int err = open(errors, O_WRONLY | O_CREAT | O_TRUNC, 0644);
#if BUSTER_SANITIZER_RESOURCES
        // The detectors start threads of their own: their builds inject the lanes' start failure instead.
        const bool limited = !unstarted || setenv("BUSTER_TEST_NO_LANE_THREADS", "1", 1) == 0;
#else
        const bool limited = !unstarted || setrlimit(RLIMIT_NPROC, &limit) == 0;
#endif
        if (out >= 0 && err >= 0 && dup2(out, 1) == 1 && dup2(err, 2) == 2 && chdir(directory) == 0 && setrlimit(RLIMIT_CORE, &limit) == 0 && limited)
        {
            alarm(BUSTER_CHECK_UNITS_TEST_SECONDS);
            if (fail_types)
            {
                // Run this build's reusable driver, with one immutable failure target shared by all its workers. No
                // environment override or public driver option is needed, and the parent never changes its own state.
                check_driver_test_failed_types = "fatal.c";
                int count = 0;
                while (arguments[count] != NULL)
                {
                    count += 1;
                }
                const int status = run_check_command(count - 1, (char**)arguments + 1, true);
                fflush(NULL);
                _exit(status);
            }
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    return waited && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int check_units_test_run(const char* directory, char* const* arguments, const char* output, const char* errors, bool unstarted)
{
    return check_units_test_run_mode(directory, arguments, output, errors, unstarted, false);
}

// The bytes of the file at `path`, which the caller frees, and their length; null if it can't be read.
static char* check_units_test_read(const char* path, uint64_t* length)
{
    FILE* file = fopen(path, "rb");
    char* bytes = NULL;
    *length = 0;
    bool reading = file != NULL;
    uint64_t capacity = 0;
    while (reading)
    {
        if (*length == capacity)
        {
            capacity = capacity != 0 ? capacity * 2 : 4096;
            char* grown = realloc(bytes, capacity + 1);
            reading = grown != NULL;
            bytes = grown != NULL ? grown : bytes;
        }
        const size_t got = reading ? fread(bytes + *length, 1, capacity - *length, file) : 0;
        *length += got;
        reading = reading && got != 0;
    }
    const bool failed = file == NULL || ferror(file) || bytes == NULL;
    if (file != NULL)
    {
        fclose(file);
    }
    if (failed)
    {
        free(bytes);
        bytes = NULL;
        *length = 0;
    }
    else
    {
        bytes[*length] = 0;
    }
    return bytes;
}

// Whether the file at `path` exists.
static bool check_units_test_exists(const char* path)
{
    struct stat status;
    return stat(path, &status) == 0;
}

// A generated program of `count` units (see the file's comment): unit u's source into `sources[u]`, written as
// unit_u.c in `directory`. False if a file can't be written.
static bool check_units_test_program(CheckUnitsTestTally* tally, const char* directory, uint32_t count)
{
    bool written = true;
    // Each unit's constants, so that every unit's code differs.
    uint32_t multiplier[BUSTER_CHECK_UNITS_TEST_MAX_UNITS];
    uint32_t addend[BUSTER_CHECK_UNITS_TEST_MAX_UNITS];
    uint32_t initial[BUSTER_CHECK_UNITS_TEST_MAX_UNITS];
    for (uint32_t u = 0; u < count; u += 1)
    {
        multiplier[u] = 3 + (uint32_t)(check_units_test_random(tally) % 29);
        addend[u] = (uint32_t)(check_units_test_random(tally) % 1000);
        initial[u] = 1 + (uint32_t)(check_units_test_random(tally) % 100);
    }
    for (uint32_t u = 0; written && u < count; u += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/unit_%u.c", directory, u);
        FILE* file = fopen(path, "w");
        written = file != NULL;
        if (file != NULL)
        {
            fprintf(file, "#include <stdio.h>\n#include <string.h>\n\nstruct pair { long first; long second; };\n\n");
            // Every unit's names, as a header would declare them.
            for (uint32_t v = 0; v < count; v += 1)
            {
                fprintf(file, "extern unsigned value_%u;\nextern unsigned zero_%u;\nextern _Thread_local unsigned local_%u;\nextern const char* name_%u;\n"
                              "extern unsigned* pointer_%u;\nextern unsigned (*table_%u[%u])(unsigned);\nstruct pair swap_%u(struct pair p);\n"
                              "extern unsigned placed_%u;\nunsigned placed_function_%u(unsigned x);\n",
                        v, v, v, v, v, v, BUSTER_CHECK_UNITS_TEST_FUNCTIONS, v, v, v);
                for (uint32_t f = 0; f < BUSTER_CHECK_UNITS_TEST_FUNCTIONS; f += 1)
                {
                    fprintf(file, "unsigned function_%u_%u(unsigned x);\n", v, f);
                }
            }
            // The unit's own: statics of the same names in every unit, and its globals.
            fprintf(file, "\nstatic unsigned counter;\nstatic unsigned helper(unsigned x)\n{\n    counter += 1;\n    return x * %uu + %uu;\n}\n\n", multiplier[u], addend[u]);
            fprintf(file, "unsigned value_%u = %uu;\nunsigned zero_%u;\n_Thread_local unsigned local_%u = %uu;\nconst char* name_%u = \"unit %u\";\n", u,
                    initial[u], u, u, initial[u] + 1, u, u);
            fprintf(file, "unsigned* pointer_%u = &value_%u;\n\n", u, (u + 1) % count);
            // A zero-filled global in a data section of its own name, which an executable's data holds as zeros, and a
            // function in a text section of its own.
            fprintf(file, "__attribute__((section(\".data.units_%u\"))) unsigned placed_%u;\n\n", u, u);
            fprintf(file, "__attribute__((section(\".text.units_%u\"))) unsigned placed_function_%u(unsigned x)\n{\n    placed_%u += x;\n    return placed_%u * %uu;\n}\n\n",
                    u, u, u, u, multiplier[u]);
            for (uint32_t f = 0; f < BUSTER_CHECK_UNITS_TEST_FUNCTIONS; f += 1)
            {
                fprintf(file, "unsigned function_%u_%u(unsigned x)\n{\n    static unsigned calls;\n    calls += 1;\n    zero_%u += x;\n    local_%u += calls;\n", u, f, u, u);
                fprintf(file, "    unsigned result = helper(x) ^ value_%u ^ *pointer_%u;\n", (uint32_t)(check_units_test_random(tally) % count),
                        (uint32_t)(check_units_test_random(tally) % count));
                // A call of a later unit's function, and of one of its own earlier ones: a call graph without cycles.
                if (u + 1 < count)
                {
                    const uint32_t later = u + 1 + (uint32_t)(check_units_test_random(tally) % (count - u - 1));
                    fprintf(file, "    result += function_%u_%u(x + %uu);\n", later, (uint32_t)(check_units_test_random(tally) % BUSTER_CHECK_UNITS_TEST_FUNCTIONS),
                            f + 1);
                }
                if (f != 0)
                {
                    fprintf(file, "    result = result * 31u + function_%u_%u(x ^ %uu);\n", u, (uint32_t)(check_units_test_random(tally) % f), u + 7);
                }
                fprintf(file, "    return result + (unsigned)strlen(name_%u) + calls;\n}\n\n", (uint32_t)(check_units_test_random(tally) % count));
            }
            fprintf(file, "unsigned (*table_%u[%u])(unsigned) = {", u, BUSTER_CHECK_UNITS_TEST_FUNCTIONS);
            for (uint32_t f = 0; f < BUSTER_CHECK_UNITS_TEST_FUNCTIONS; f += 1)
            {
                fprintf(file, "%s function_%u_%u", f != 0 ? "," : "", (uint32_t)(check_units_test_random(tally) % count),
                        (uint32_t)(check_units_test_random(tally) % BUSTER_CHECK_UNITS_TEST_FUNCTIONS));
            }
            fprintf(file, " };\n\nstruct pair swap_%u(struct pair p)\n{\n    struct pair result = { p.second + (long)value_%u, p.first - %ld };\n    return result;\n}\n",
                    u, u, (long)addend[u]);
            if (u == 0)
            {
                fprintf(file, "\nint main(void)\n{\n    unsigned checksum = 0;\n    struct pair p = { 1, 2 };\n");
                for (uint32_t v = 0; v < count; v += 1)
                {
                    fprintf(file, "    for (unsigned f = 0; f < %u; f += 1)\n    {\n        checksum = checksum * 33u + table_%u[f](f + %uu);\n    }\n",
                            BUSTER_CHECK_UNITS_TEST_FUNCTIONS, v, v);
                    fprintf(file, "    checksum = checksum * 7u + placed_function_%u(%uu);\n", v, v + 3);
                    fprintf(file, "    p = swap_%u(p);\n    printf(\"%%s %%u %%u %%u %%u\\n\", name_%u, value_%u, zero_%u, local_%u, placed_%u);\n", v, v, v, v, v, v);
                }
                fprintf(file, "    printf(\"%%u %%ld %%ld %%u\\n\", checksum, p.first, p.second, counter);\n    return (int)(checksum & 63u);\n}\n");
            }
            written = fclose(file) == 0;
        }
    }
    return written;
}

// The arguments of a driver command in `arguments` (room for 64): the executable, then each of `options` (a null
// terminated list), then the units' sources, unit_0.c to unit_{count - 1}.c; returns their count. `names` holds the
// sources' names.
static uint32_t check_units_test_command(char** arguments, char names[][32], const char* executable, const char* const* options, uint32_t count)
{
    uint32_t used = 0;
    arguments[used++] = (char*)executable;
    for (uint32_t o = 0; options[o] != NULL; o += 1)
    {
        arguments[used++] = (char*)options[o];
    }
    for (uint32_t u = 0; u < count; u += 1)
    {
        snprintf(names[u], 32, "unit_%u.c", u);
        arguments[used++] = names[u];
    }
    arguments[used] = NULL;
    return used;
}

// The named symbols `nm --defined-only` lists of the files at `paths` (relative to `directory`), each a line of its
// name, its binding (G or L) and its kind (C for code, D for anything else), sorted, into `listing`, which the caller
// frees; but the compiler's .L labels, and with `only` (a sorted listing), only the names `only` has. False if nm fails.
static bool check_units_test_symbols(const char* directory, char* const* paths, uint32_t count, const char* only, char** listing)
{
    char output[PATH_MAX];
    snprintf(output, sizeof(output), "%s/symbols.txt", directory);
    char* arguments[BUSTER_CHECK_UNITS_TEST_MAX_UNITS + 8] = { "nm", "--defined-only", "--format=posix" };
    uint32_t used = 3;
    for (uint32_t i = 0; i < count; i += 1)
    {
        arguments[used++] = paths[i];
    }
    arguments[used] = NULL;
    const bool listed = check_units_test_run(directory, arguments, output, "/dev/null", false) == 0;
    uint64_t length = 0;
    char* text = listed ? check_units_test_read(output, &length) : NULL;
    unlink(output);
    // At most a line of each line nm printed, each at most as long.
    char** lines = text != NULL ? calloc(length + 1, sizeof(char*)) : NULL;
    char* result = text != NULL ? malloc(2 * length + 2) : NULL;
    uint64_t line_count = 0;
    for (char* line = lines != NULL && result != NULL ? text : NULL; line != NULL && *line != 0;)
    {
        char* end = strchr(line, '\n');
        if (end != NULL)
        {
            *end = 0;
        }
        char name[512];
        char type = 0;
        // A file's heading ("unit_0.o:") has no type.
        if (sscanf(line, "%511s %c", name, &type) == 2 && !(name[0] == '.' && name[1] == 'L'))
        {
            const bool global = type >= 'A' && type <= 'Z';
            const char lower = global ? (char)(type - 'A' + 'a') : type;
            char entry[600];
            snprintf(entry, sizeof(entry), "%s %c %c", name, global ? 'G' : 'L', lower == 't' ? 'C' : 'D');
            char needle[520];
            snprintf(needle, sizeof(needle), "\n%s ", name);
            if (only == NULL || strstr(only, needle) != NULL || strncmp(only, needle + 1, strlen(needle + 1)) == 0)
            {
                lines[line_count] = strdup(entry);
                line_count += lines[line_count] != NULL;
            }
        }
        line = end != NULL ? end + 1 : NULL;
    }
    // Sorted by insertion: a few hundred lines.
    for (uint64_t i = 1; lines != NULL && i < line_count; i += 1)
    {
        char* moving = lines[i];
        uint64_t j = i;
        while (j != 0 && strcmp(lines[j - 1], moving) > 0)
        {
            lines[j] = lines[j - 1];
            j -= 1;
        }
        lines[j] = moving;
    }
    uint64_t used_bytes = 0;
    for (uint64_t i = 0; result != NULL && i < line_count; i += 1)
    {
        const uint64_t bytes = strlen(lines[i]);
        if (used_bytes + bytes + 2 <= 2 * length + 2)
        {
            memcpy(result + used_bytes, lines[i], bytes);
            used_bytes += bytes;
            result[used_bytes++] = '\n';
        }
        free(lines[i]);
    }
    if (result != NULL)
    {
        result[used_bytes] = 0;
    }
    free(lines);
    free(text);
    *listing = result;
    return result != NULL;
}

// A generated program (see the file's comment), its units unit_0.c to unit_{count - 1}.c in `directory`.
static void check_units_test_one_program(CheckUnitsTestTally* tally, const char* executable, const char* clang, const char* directory, uint32_t count,
                                         uint32_t program)
{
    static const char* const lane_counts[] = { "1", "2", "3", "8", NULL };
    char names[BUSTER_CHECK_UNITS_TEST_MAX_UNITS][32];
    char* arguments[64];
    char detail[PATH_MAX + 128];
    char expected_path[PATH_MAX];
    char actual_path[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(expected_path, sizeof(expected_path), "%s/expected.txt", directory);
    snprintf(actual_path, sizeof(actual_path), "%s/actual.txt", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", directory);
    // clang's program: the expected output and exit status.
    const char* clang_options[] = { "-O0", "-w", "-o", "reference_clang", NULL };
    check_units_test_command(arguments, names, clang, clang_options, count);
    const bool clang_built = check_units_test_run(directory, arguments, "/dev/null", errors_path, false) == 0;
    char* reference_arguments[] = { "./reference_clang", NULL };
    const int expected_status = clang_built ? check_units_test_run(directory, reference_arguments, expected_path, "/dev/null", false) : -1;
    uint64_t expected_length = 0;
    char* expected = check_units_test_read(expected_path, &expected_length);
    snprintf(detail, sizeof(detail), "program %u, %u units, in %s", program, count, directory);
    check_units_test_expect(tally, clang_built && expected_status >= 0 && expected != NULL && expected_length != 0, "clang -O0 builds and runs the program", detail);
    // Each unit alone with -c, and clang's link of their objects.
    bool alone = true;
    for (uint32_t u = 0; alone && u < count; u += 1)
    {
        char source[32];
        char object[32];
        snprintf(source, sizeof(source), "unit_%u.c", u);
        snprintf(object, sizeof(object), "alone_%u.o", u);
        char* unit_arguments[] = { (char*)executable, "-c", "-o", object, source, NULL };
        alone = check_units_test_run(directory, unit_arguments, "/dev/null", errors_path, false) == 0;
    }
    char objects[BUSTER_CHECK_UNITS_TEST_MAX_UNITS][32];
    char* link_arguments[BUSTER_CHECK_UNITS_TEST_MAX_UNITS + 4] = { BUSTER_TEST_CC, "-o", "reference_objects" };
    for (uint32_t u = 0; u < count; u += 1)
    {
        snprintf(objects[u], sizeof(objects[u]), "alone_%u.o", u);
        link_arguments[3 + u] = objects[u];
    }
    link_arguments[3 + count] = NULL;
    const bool cc_linked = alone && check_units_test_run(directory, link_arguments, "/dev/null", errors_path, false) == 0;
    char* objects_arguments[] = { "./reference_objects", NULL };
    const int objects_status = cc_linked ? check_units_test_run(directory, objects_arguments, actual_path, "/dev/null", false) : -1;
    uint64_t actual_length = 0;
    char* actual = cc_linked ? check_units_test_read(actual_path, &actual_length) : NULL;
    check_units_test_expect(tally, cc_linked && objects_status == expected_status && actual != NULL && actual_length == expected_length &&
                                       memcmp(actual, expected, expected_length) == 0,
                            "the units compiled alone, linked by clang, run as clang's program", detail);
    free(actual);
    // The program's symbols: those its units' objects define, by name, binding and kind.
    char* object_paths[BUSTER_CHECK_UNITS_TEST_MAX_UNITS];
    for (uint32_t u = 0; u < count; u += 1)
    {
        object_paths[u] = objects[u];
    }
    char* defined = NULL;
    const bool listed = alone && check_units_test_symbols(directory, object_paths, count, NULL, &defined);
    char* reference_path[] = { "reference_objects" };
    char* reference_symbols = NULL;
    const bool reference_listed = listed && cc_linked && check_units_test_symbols(directory, reference_path, 1, defined, &reference_symbols);
    check_units_test_expect(tally, reference_listed && strcmp(reference_symbols, defined) == 0, "clang's link defines its objects' symbols", detail);
    // All units at once with -c: each unit's object as alone, with the lanes' arenas poisoned between units, and with a
    // byte of memory for the units' estimates (#1109), which no two lanes' units then hold at once.
    for (uint32_t c = 0; c <= BUSTER_ARRAY_LENGTH(lane_counts) + 1; c += 1)
    {
        const bool poisoned = c == BUSTER_ARRAY_LENGTH(lane_counts);
        const bool limited = c == BUSTER_ARRAY_LENGTH(lane_counts) + 1;
        const char* options[] = { "--lanes", poisoned || limited ? "8" : lane_counts[c], "-c", NULL };
        const char* poisoned_options[] = { "--poison-arenas", "--id-order", "153", "--lanes", "8", "-c", NULL };
        const char* limited_options[] = { "--units-memory=1", "--lanes", "8", "-c", NULL };
        check_units_test_command(arguments, names, executable,
                                 poisoned ? poisoned_options : limited ? limited_options : lane_counts[c] != NULL ? options : options + 2, count);
        const int status = check_units_test_run(directory, arguments, "/dev/null", errors_path, false);
        uint64_t error_bytes = 0;
        char* error_text = check_units_test_read(errors_path, &error_bytes);
        snprintf(detail, sizeof(detail), "program %u, %u units, -c by --lanes %s%s", program, count,
                 poisoned || limited ? "8" : lane_counts[c] != NULL ? lane_counts[c] : "by default",
                 poisoned ? ", the lanes' arenas poisoned" : limited ? ", --units-memory=1" : "");
        // The limited run's report, its only line: how many units waited, that one lane at most held memory, and that
        // the last lane alone kept its pages.
        const char* report = limited && error_text != NULL ? strstr(error_text, "units memory: ") : NULL;
        const char* most = report != NULL ? strstr(report, BUSTER_CHECK_UNITS_TEST_MEMORY_REPORT) : NULL;
        const bool reported = report == error_text && most != NULL && most[strlen(BUSTER_CHECK_UNITS_TEST_MEMORY_REPORT)] == 0;
        check_units_test_expect(tally, status == 0 && (limited ? reported : error_bytes == 0), "the units at once write their objects, without a diagnostic", detail);
        free(error_text);
        for (uint32_t u = 0; u < count; u += 1)
        {
            char together[PATH_MAX];
            char apart[PATH_MAX];
            snprintf(together, sizeof(together), "%s/unit_%u.o", directory, u);
            snprintf(apart, sizeof(apart), "%s/alone_%u.o", directory, u);
            check_units_test_expect(tally, check_test_driver_same_files(together, apart), "each unit's object at once is its object alone", detail);
            unlink(together);
        }
    }
    // All units at once into an executable, by each path.
    for (uint32_t scalar = 0; scalar < 2; scalar += 1)
    {
        for (uint32_t c = 0; c <= BUSTER_ARRAY_LENGTH(lane_counts); c += 1)
        {
            const bool poisoned = c == BUSTER_ARRAY_LENGTH(lane_counts);
            char output[64];
            snprintf(output, sizeof(output), "program_%u_%u", scalar, c);
            const char* options[10];
            uint32_t used = 0;
            if (scalar != 0)
            {
                options[used++] = "--scalar";
            }
            if (poisoned)
            {
                options[used++] = "--poison-arenas";
                options[used++] = "--id-order";
                options[used++] = "153";
                options[used++] = "--lanes";
                options[used++] = "8";
            }
            else if (lane_counts[c] != NULL)
            {
                options[used++] = "--lanes";
                options[used++] = lane_counts[c];
            }
            options[used++] = "-o";
            options[used++] = output;
            options[used] = NULL;
            check_units_test_command(arguments, names, executable, options, count);
            const int status = check_units_test_run(directory, arguments, "/dev/null", errors_path, false);
            snprintf(detail, sizeof(detail), "program %u, %u units, %s path, --lanes %s%s", program, count, scalar != 0 ? "scalar" : "vector",
                     poisoned ? "8" : lane_counts[c] != NULL ? lane_counts[c] : "by default", poisoned ? ", the lanes' arenas poisoned" : "");
            char run[80];
            snprintf(run, sizeof(run), "./%s", output);
            char* run_arguments[] = { run, NULL };
            const int run_status = status == 0 ? check_units_test_run(directory, run_arguments, actual_path, "/dev/null", false) : -1;
            actual = status == 0 ? check_units_test_read(actual_path, &actual_length) : NULL;
            check_units_test_expect(tally, status == 0 && run_status == expected_status && actual != NULL && expected != NULL && actual_length == expected_length &&
                                               memcmp(actual, expected, expected_length) == 0,
                                    "the units' executable runs as clang's program", detail);
            free(actual);
            char path[PATH_MAX];
            char first[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", directory, output);
            snprintf(first, sizeof(first), "%s/program_%u_0", directory, scalar);
            check_units_test_expect(tally, c == 0 || check_test_driver_same_files(path, first), "the units' executable is the same bytes at every lane count", detail);
            if (c == 0)
            {
                char* program_path[] = { output };
                char* symbols = NULL;
                const bool program_listed = listed && check_units_test_symbols(directory, program_path, 1, defined, &symbols);
                check_units_test_expect(tally, program_listed && strcmp(symbols, defined) == 0, "the units' executable defines its units' symbols", detail);
                free(symbols);
            }
        }
        char vector[PATH_MAX];
        char scalar_path[PATH_MAX];
        snprintf(vector, sizeof(vector), "%s/program_0_0", directory);
        snprintf(scalar_path, sizeof(scalar_path), "%s/program_1_0", directory);
        check_units_test_expect(tally, scalar == 0 || check_test_driver_same_files(vector, scalar_path), "both paths link the units into the same bytes", detail);
    }
    // -g (#779): all units at once into an executable with their DWARF, by --lanes 1 and 8, by 8 with the lanes' arenas
    // poisoned and by the scalar path: the same bytes, which run as clang's program does.
    static const char* const debug_options[][10] = {
        { "-g", "--lanes", "1", "-o", "debug_1", NULL },
        { "-g", "--lanes", "8", "-o", "debug_8", NULL },
        { "-g", "--poison-arenas", "--id-order", "153", "--lanes", "8", "-o", "debug_poisoned", NULL },
        { "-g", "--scalar", "--lanes", "3", "-o", "debug_scalar", NULL },
    };
    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(debug_options); d += 1)
    {
        check_units_test_command(arguments, names, executable, debug_options[d], count);
        const int status = check_units_test_run(directory, arguments, "/dev/null", errors_path, false);
        const char* output = NULL;
        for (uint32_t o = 0; debug_options[d][o] != NULL; o += 1)
        {
            output = strcmp(debug_options[d][o], "-o") == 0 ? debug_options[d][o + 1] : output;
        }
        snprintf(detail, sizeof(detail), "program %u, %u units, -g into %s", program, count, output);
        char run[80];
        snprintf(run, sizeof(run), "./%s", output);
        char* run_arguments[] = { run, NULL };
        const int run_status = status == 0 ? check_units_test_run(directory, run_arguments, actual_path, "/dev/null", false) : -1;
        actual = status == 0 ? check_units_test_read(actual_path, &actual_length) : NULL;
        check_units_test_expect(tally, status == 0 && run_status == expected_status && actual != NULL && expected != NULL && actual_length == expected_length &&
                                           memcmp(actual, expected, expected_length) == 0,
                                "the units' executable with -g runs as clang's program", detail);
        free(actual);
        char path[PATH_MAX];
        char first[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", directory, output);
        snprintf(first, sizeof(first), "%s/debug_1", directory);
        check_units_test_expect(tally, d == 0 || check_test_driver_same_files(path, first), "the units' executable with -g is the same bytes by every lane count and path",
                                detail);
    }
    // -c -g of all units at once by 8 lanes: each unit's object, with its DWARF, the same bytes as with -c -g alone.
    bool debug_alone = true;
    for (uint32_t u = 0; debug_alone && u < count; u += 1)
    {
        char source[32];
        char object[32];
        snprintf(source, sizeof(source), "unit_%u.c", u);
        snprintf(object, sizeof(object), "alone_g_%u.o", u);
        char* unit_arguments[] = { (char*)executable, "-c", "-g", "-o", object, source, NULL };
        debug_alone = check_units_test_run(directory, unit_arguments, "/dev/null", errors_path, false) == 0;
    }
    snprintf(detail, sizeof(detail), "program %u, %u units, -c -g by --lanes 8", program, count);
    check_units_test_expect(tally, debug_alone, "each unit alone writes its object with -c -g", detail);
    const char* debug_objects[] = { "-c", "-g", "--id-order", "153", "--lanes", "8", NULL };
    check_units_test_command(arguments, names, executable, debug_objects, count);
    const bool debug_written = debug_alone && check_units_test_run(directory, arguments, "/dev/null", errors_path, false) == 0;
    check_units_test_expect(tally, debug_written, "the units at once write their objects with -c -g", detail);
    for (uint32_t u = 0; debug_written && u < count; u += 1)
    {
        char together[PATH_MAX];
        char apart[PATH_MAX];
        snprintf(together, sizeof(together), "%s/unit_%u.o", directory, u);
        snprintf(apart, sizeof(apart), "%s/alone_g_%u.o", directory, u);
        check_units_test_expect(tally, check_test_driver_same_files(together, apart), "each unit's object with -c -g at once is its object alone", detail);
        unlink(together);
    }
    // -fsyntax-only.
    const char* syntax[] = { "-fsyntax-only", NULL };
    check_units_test_command(arguments, names, executable, syntax, count);
    const int checked = check_units_test_run(directory, arguments, "/dev/null", errors_path, false);
    uint64_t syntax_bytes = 0;
    char* syntax_errors = check_units_test_read(errors_path, &syntax_bytes);
    check_units_test_expect(tally, checked == 0 && syntax_errors != NULL && syntax_bytes == 0, "-fsyntax-only checks every unit, without a diagnostic", detail);
    free(syntax_errors);
    free(reference_symbols);
    free(defined);
    free(expected);
}

// A program of synth's shape (docs/object-writer-and-linker.md's "synth": 512 units of 200 functions) of `count` units
// of `functions` functions each, written as unit_0.c to unit_{count - 1}.c in `directory`: every function reads its
// unit's table of values and its string literals, writes a global of another unit's, and while its depth lasts, calls
// three functions of any units; every unit has a table of its functions' addresses, which unit 0's main calls each of
// with a depth of 2, printing the sum of what they return. False if a file can't be written.
static bool check_units_test_synth(CheckUnitsTestTally* tally, const char* directory, uint32_t count, uint32_t functions)
{
    bool written = true;
    for (uint32_t u = 0; written && u < count; u += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/unit_%u.c", directory, u);
        FILE* file = fopen(path, "w");
        written = file != NULL;
        // The units and functions each function calls, and the unit whose global it writes: declared first.
        uint32_t* callees = written ? malloc((uint64_t)functions * 4 * sizeof(uint32_t)) : NULL;
        written = written && callees != NULL;
        for (uint32_t f = 0; written && f < functions; f += 1)
        {
            for (uint32_t c = 0; c < 3; c += 1)
            {
                callees[4 * f + c] = (uint32_t)(check_units_test_random(tally) % ((uint64_t)count * functions));
            }
            callees[4 * f + 3] = (uint32_t)(check_units_test_random(tally) % count);
        }
        if (written)
        {
            fprintf(file, "#include <stdio.h>\n\n");
            for (uint32_t f = 0; f < functions; f += 1)
            {
                for (uint32_t c = 0; c < 3; c += 1)
                {
                    fprintf(file, "unsigned function_%u_%u(unsigned depth, unsigned x);\n", callees[4 * f + c] / functions, callees[4 * f + c] % functions);
                }
                fprintf(file, "extern unsigned counter_%u;\n", callees[4 * f + 3]);
            }
            fprintf(file, "\nunsigned counter_%u;\nunsigned values_%u[8] = { %uu, %uu, %uu, %uu, %uu, %uu, %uu, %uu };\n", u, u, u, u + 1, u + 2, u + 3, u * 7,
                    u * 11, u * 13, u * 17);
            fprintf(file, "static const char* const strings_%u[4] = { \"synth %u\", \"unit %u of %u\", \"functions %u\", \"table %u\" };\n\n", u, u, u, count,
                    functions, u);
            for (uint32_t f = 0; f < functions; f += 1)
            {
                const uint32_t* calls = callees + 4 * f;
                fprintf(file, "unsigned function_%u_%u(unsigned depth, unsigned x)\n{\n", u, f);
                fprintf(file, "    unsigned result = x + values_%u[%u] + (unsigned char)strings_%u[%u][%u];\n", u, f & 7, u, f & 3, f % 6);
                fprintf(file, "    counter_%u += 1;\n    if (depth != 0)\n    {\n", calls[3]);
                fprintf(file, "        result += function_%u_%u(depth - 1, result ^ %uu);\n", calls[0] / functions, calls[0] % functions, f);
                fprintf(file, "        result += function_%u_%u(depth - 1, result + %uu);\n", calls[1] / functions, calls[1] % functions, u);
                fprintf(file, "        result -= function_%u_%u(depth - 1, result);\n    }\n    return result * 33u + %uu;\n}\n\n", calls[2] / functions,
                        calls[2] % functions, f * 3 + 1);
            }
            fprintf(file, "unsigned (*const table_%u[%u])(unsigned, unsigned) = {", u, functions);
            for (uint32_t f = 0; f < functions; f += 1)
            {
                fprintf(file, "%s function_%u_%u", f != 0 ? "," : "", u, f);
            }
            fprintf(file, " };\n");
            if (u == 0)
            {
                fprintf(file, "\n");
                for (uint32_t v = 0; v < count; v += 1)
                {
                    fprintf(file, "extern unsigned (*const table_%u[%u])(unsigned, unsigned);\n", v, functions);
                }
                fprintf(file, "\nint main(void)\n{\n    unsigned sum = 0;\n");
                for (uint32_t v = 0; v < count; v += 1)
                {
                    fprintf(file, "    sum = sum * 31u + table_%u[%u](2, %uu);\n", v, v % functions, v);
                }
                fprintf(file, "    printf(\"%%u\\n\", sum);\n    return 0;\n}\n");
            }
        }
        free(callees);
        if (file != NULL)
        {
            written = fclose(file) == 0 && written;
        }
    }
    return written;
}

// The programs (see the file's comment), each in a directory of its own under `directory`.
static void check_units_test_programs(CheckUnitsTestTally* tally, const char* executable, const char* clang, const char* directory, uint32_t programs)
{
    for (uint32_t p = 0; p < programs; p += 1)
    {
        char program_directory[PATH_MAX];
        snprintf(program_directory, sizeof(program_directory), "%s/program_%u", directory, p);
        const uint32_t count = 2 + (uint32_t)(check_units_test_random(tally) % (BUSTER_CHECK_UNITS_TEST_PROGRAM_UNITS - 1));
        const bool made = mkdir(program_directory, 0755) == 0 && check_units_test_program(tally, program_directory, count);
        check_units_test_expect(tally, made, "write a generated program", program_directory);
        if (made)
        {
            check_units_test_one_program(tally, executable, clang, program_directory, count, p);
        }
    }
    char synth_directory[PATH_MAX];
    snprintf(synth_directory, sizeof(synth_directory), "%s/synth", directory);
    const bool synth = mkdir(synth_directory, 0755) == 0 &&
                       check_units_test_synth(tally, synth_directory, BUSTER_CHECK_UNITS_TEST_SYNTH_UNITS, BUSTER_CHECK_UNITS_TEST_SYNTH_FUNCTIONS);
    check_units_test_expect(tally, synth, "write a program of synth's shape", synth_directory);
    if (synth)
    {
        check_units_test_one_program(tally, executable, clang, synth_directory, BUSTER_CHECK_UNITS_TEST_SYNTH_UNITS, programs);
    }
    printf("  programs: %u generated programs of several units, and one of synth's shape of %u units of %u functions\n", programs,
           BUSTER_CHECK_UNITS_TEST_SYNTH_UNITS, BUSTER_CHECK_UNITS_TEST_SYNTH_FUNCTIONS);
}

// The diagnostics of three units (see the file's comment), in `directory`.
static void check_units_test_diagnostics(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char* const lane_counts[] = { "1", "2", "3", "8" };
    static const char warned[] = "int warned(void)\n{\n    return 2147483647 + 1;\n}\n";
    static const char failed[] = "int failed(void)\n{\n    return missing;\n}\n";
    static const char clean[] = "int clean(void)\n{\n    return 3;\n}\n";
    static const char* const names[] = { "warned.c", "failed.c", "clean.c" };
    static const char* const objects[] = { "warned.o", "failed.o", "clean.o" };
    char path[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", directory);
    bool written = true;
    const char* const texts[] = { warned, failed, clean };
    for (uint32_t u = 0; u < 3; u += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, names[u]);
        written = written && parse_test_write(path, texts[u], strlen(texts[u]));
    }
    check_units_test_expect(tally, written, "write the diagnostics' units", directory);
    // Each unit's diagnostics alone, -fsyntax-only's and -c's alike.
    char* alone = NULL;
    uint64_t alone_length = 0;
    bool alone_ready = written;
    for (uint32_t u = 0; alone_ready && u < 3; u += 1)
    {
        char* arguments[] = { (char*)executable, "-fsyntax-only", (char*)names[u], NULL };
        const int status = check_units_test_run(directory, arguments, "/dev/null", errors_path, false);
        uint64_t length = 0;
        char* text = check_units_test_read(errors_path, &length);
        alone_ready = text != NULL && status == (u == 1 ? 1 : 0) && (u == 2 ? length == 0 : length != 0);
        char* grown = alone_ready ? realloc(alone, alone_length + length + 1) : NULL;
        alone_ready = grown != NULL;
        if (grown != NULL)
        {
            alone = grown;
            memcpy(alone + alone_length, text, length);
            alone_length += length;
            alone[alone_length] = 0;
        }
        free(text);
    }
    check_units_test_expect(tally, alone_ready, "each unit alone: the warning, the error, and nothing", directory);
    for (uint32_t c = 0; alone_ready && c < BUSTER_ARRAY_LENGTH(lane_counts); c += 1)
    {
        for (uint32_t mode = 0; mode < 3; mode += 1)
        {
            for (uint32_t u = 0; u < 3; u += 1)
            {
                snprintf(path, sizeof(path), "%s/%s", directory, objects[u]);
                unlink(path);
            }
            snprintf(path, sizeof(path), "%s/linked", directory);
            unlink(path);
            const char* option = mode == 0 ? "-fsyntax-only" : mode == 1 ? "-c" : "-o";
            char* arguments[] = { (char*)executable, "--lanes", (char*)lane_counts[c], (char*)option, mode == 2 ? "linked" : (char*)names[0],
                                  mode == 2 ? (char*)names[0] : (char*)names[1], mode == 2 ? (char*)names[1] : (char*)names[2], mode == 2 ? (char*)names[2] : NULL, NULL };
            const int status = check_units_test_run(directory, arguments, "/dev/null", errors_path, false);
            uint64_t length = 0;
            char* text = check_units_test_read(errors_path, &length);
            char detail[256];
            snprintf(detail, sizeof(detail), "%s by --lanes %s", option, lane_counts[c]);
            check_units_test_expect(tally, status == 1 && text != NULL && length == alone_length && memcmp(text, alone, alone_length) == 0,
                                    "the units' diagnostics are each one's alone, in the command line's order", detail);
            free(text);
            char object_path[PATH_MAX];
            snprintf(object_path, sizeof(object_path), "%s/warned.o", directory);
            const bool warned_object = check_units_test_exists(object_path);
            snprintf(object_path, sizeof(object_path), "%s/failed.o", directory);
            const bool failed_object = check_units_test_exists(object_path);
            snprintf(object_path, sizeof(object_path), "%s/clean.o", directory);
            const bool clean_object = check_units_test_exists(object_path);
            check_units_test_expect(tally, warned_object == (mode == 1) && !failed_object && clean_object == (mode == 1),
                                    "-c writes the objects of the units without errors alone", detail);
            check_units_test_expect(tally, !check_units_test_exists(path), "a unit's error leaves no executable", detail);
        }
    }
    free(alone);
    printf("  diagnostics: each unit's alone, in the command line's order, by %u lane counts\n", (uint32_t)BUSTER_ARRAY_LENGTH(lane_counts));
}

// The tape path for a command of several inputs (#3817): `-c` of C units the path takes, ones it leaves (for a
// warning, for an error, and for a construct it doesn't compile) and an assembly file, by default and by --lanes 1, 2,
// 3 and 8, with and without the unit whose error fails the command, and with -MD every other time. Each run is compared
// with the same command under --no-tape, today's: the same errors' bytes and exit status, the same objects and
// dependency files written, the dependency files' bytes; the object of a unit the path takes is the one its plain -c
// writes (the path's own, which test-tape checks) and of a unit it leaves the full pipeline's of that command; and the
// units the path leaves (BUSTER_TEST_TAPE_BAILS) are those it leaves alone. clang's link of the last run's objects runs
// with the status the sources give. The suite's BUSTER_NO_TAPE is unset for the path's runs alone (env -u).
// A link's units by the tape path (#3817): commands that link, each by today's path (--no-tape) and by the tape path,
// which must print, exit and leave their outputs alike, their programs run alike, and the units the path leaves and the
// links of its objects that fail (after which the command runs as it did before the path) be those expected.
#define BUSTER_CHECK_UNITS_TEST_TAPE_LINK_INPUTS 5
#define BUSTER_CHECK_UNITS_TEST_TAPE_LINK_MARKER "a file that was at the output's path\n"

typedef struct CheckUnitsTestTapeLink CheckUnitsTestTapeLink;
struct CheckUnitsTestTapeLink
{
    const char* what;
    const char* inputs[BUSTER_CHECK_UNITS_TEST_TAPE_LINK_INPUTS];
    // The command's exit status and its program's, or -1 where it makes none.
    int status;
    int program;
    // Whether the link of the path's objects fails.
    bool again;
};

// What a link left at `path`, where the marker's file was before it: nothing (0), that file (1) or another (2).
static uint32_t check_units_test_tape_output(const char* path)
{
    static const char marker[] = BUSTER_CHECK_UNITS_TEST_TAPE_LINK_MARKER;
    uint64_t length = 0;
    char* bytes = check_units_test_read(path, &length);
    const uint32_t state = bytes == NULL ? 0 : length == sizeof(marker) - 1 && memcmp(bytes, marker, length) == 0 ? 1 : 2;
    free(bytes);
    return state;
}

// The program interpreter an executable at `path` names (PT_INTERP's string), empty where it names none.
static void check_units_test_tape_interpreter(const char* path, char* interpreter, uint64_t capacity)
{
    uint64_t length = 0;
    char* bytes = check_units_test_read(path, &length);
    Elf64_Ehdr header = { 0 };
    interpreter[0] = 0;
    if (bytes != NULL && length >= sizeof(header))
    {
        memcpy(&header, bytes, sizeof(header));
    }
    const bool valid = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_phentsize == sizeof(Elf64_Phdr) && header.e_phoff <= length &&
                       header.e_phnum <= (length - header.e_phoff) / sizeof(Elf64_Phdr);
    for (uint32_t p = 0; valid && p < header.e_phnum; p += 1)
    {
        Elf64_Phdr segment;
        memcpy(&segment, bytes + header.e_phoff + (uint64_t)p * sizeof(segment), sizeof(segment));
        if (segment.p_type == PT_INTERP && segment.p_filesz != 0 && segment.p_filesz <= capacity && segment.p_offset <= length && segment.p_filesz <= length - segment.p_offset)
        {
            memcpy(interpreter, bytes + segment.p_offset, segment.p_filesz);
            interpreter[segment.p_filesz - 1] = 0;
        }
    }
    free(bytes);
}

static void check_units_test_tape_links(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char* const lane_counts[] = { NULL, "1", "2", "3", "8" };
    static const char header[] = "#define TAPE_SCALE 3\nint first(int value);\nint second(int value);\nint warned(int value);\nint ranged(int value);\n"
                                 "int assembled(void);\nint absent(int value);\nint spare(int value);\n"
                                 "#define TAPE_FIRST(X) X(01) X(02) X(03) X(04) X(05) X(06) X(07) X(08) X(09) X(10)\n"
                                 "#define TAPE_SECOND(X) X(11) X(12) X(13) X(14) X(15) X(16) X(17) X(18) X(19) X(20)\n"
                                 "#define TAPE_EACH(X) TAPE_FIRST(X) TAPE_SECOND(X)\n#define TAPE_DECLARE(n) int t##n(int value);\nTAPE_EACH(TAPE_DECLARE)\n";
    static const char* const files[][2] = {
        { "first.c", "#include \"tape.h\"\nint first(int value)\n{\n    return value * TAPE_SCALE + 1;\n}\n" },
        { "second.c", "#include \"tape.h\"\nstatic int twice(int value)\n{\n    return value + value;\n}\nint second(int value)\n{\n"
                      "    return twice(value) + first(2);\n}\n" },
        // The two the path leaves: for a warning, and for a case range of more than 64 values.
        { "warned.c", "#include \"tape.h\"\nint warned(int value)\n{\n    return value > 100 ? value << 40 : value;\n}\n" },
        { "ranged.c", "#include \"tape.h\"\nint ranged(int value)\n{\n    switch (value)\n    {\n        case 1 ... 99:\n            value += 10;\n"
                      "            break;\n        default:\n            break;\n    }\n    return value;\n}\n" },
        { "assembled.s", "    .text\n    .globl assembled\nassembled:\n    movl $5, %eax\n    ret\n" },
        // first(4) is 13 and second(5) 17: 30.
        { "entry.c", "#include <stdio.h>\n#include \"tape.h\"\nint main(void)\n{\n    const int sum = first(4) + second(5);\n    printf(\"sum %d\\n\", sum);\n"
                     "    return sum;\n}\n" },
        // With ranged(2), 12, and warned(0): 42.
        { "whole.c", "#include <stdio.h>\n#include \"tape.h\"\nint main(void)\n{\n    const int sum = first(4) + second(5) + ranged(2) + warned(0);\n"
                     "    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        { "mixed.c", "#include <stdio.h>\n#include \"tape.h\"\nint main(void)\n{\n    const int sum = first(4) + second(5) + ranged(2) + assembled() - 5;\n"
                     "    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        // Its own warning leaves it too: 12.
        { "left.c", "#include <stdio.h>\n#include \"tape.h\"\nint main(int count, char** arguments)\n{\n    (void)arguments;\n"
                    "    const int sum = ranged(2) + warned(0) + (count > 100 ? count << 40 : 0);\n    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        { "undefined.c", "#include \"tape.h\"\nint main(void)\n{\n    return absent(1) + first(1);\n}\n" },
        // A static function nothing calls: the path drops its reference as clang -O0 does (#4590), so its objects link.
        // first(4) and spare(5), 6: 19.
        { "spare.c", "#include \"tape.h\"\nstatic int uncalled(int value)\n{\n    return absent(value);\n}\nint spare(int value)\n{\n    return value + 1;\n}\n" },
        { "sparing.c", "#include <stdio.h>\n#include \"tape.h\"\nint main(void)\n{\n    const int sum = first(4) + spare(5);\n    printf(\"sum %d\\n\", sum);\n"
                       "    return sum;\n}\n" },
        { "twin.c", "#include \"tape.h\"\nint first(int value)\n{\n    return value;\n}\n" },
        { "failed.c", "#include \"tape.h\"\nint failed(void)\n{\n    return missing;\n}\n" },
        { "single.c", "#include <stdio.h>\nint main(void)\n{\n    puts(\"single\");\n    return 7;\n}\n" },
        { "lone_warned.c", "#include <stdio.h>\nint main(int count, char** arguments)\n{\n    (void)arguments;\n    puts(\"lone\");\n"
                           "    return count > 100 ? count << 40 : 9;\n}\n" },
        { "lone_spare.c", "#include <stdio.h>\nint absent(int value);\nstatic int uncalled(int value)\n{\n    return absent(value);\n}\nint main(void)\n{\n"
                          "    puts(\"spare\");\n    return 11;\n}\n" },
        { "lone_undefined.c", "int absent(int value);\nint main(void)\n{\n    return absent(3);\n}\n" },
        // A section group of file-scope assembly's whose signature is no symbol it defines: the path leaves the unit,
        // and a link of several units refuses it (check_units_group_unkept), by its objects too.
        { "grouped.c", "__asm__(\".section .data.grouped,\\\"awG\\\",@progbits,grouped_signature,comdat\\n.globl grouped_value\\ngrouped_value:\\n.long 7\\n"
                       ".text\\n\");\nextern int grouped_value;\nint grouped(void)\n{\n    return grouped_value;\n}\n" },
        { "grouping.c", "#include \"tape.h\"\nint grouped(void);\nint main(void)\n{\n    return first(1) + grouped();\n}\n" },
        // A function named and not used: the full pipeline's object refers to it, and the path writes nothing for it,
        // so a link's unit that neither defines nor refers to it leaves (a plain -c's doesn't). absent is defined
        // nowhere; with first, discarding(5) is 7 and naming(5) 8: 21.
        { "discarding.c", "#include \"tape.h\"\nint discarding(int value)\n{\n    (void)absent;\n    return value + 2;\n}\n" },
        { "discarded.c", "#include \"tape.h\"\nint discarding(int value);\nint main(void)\n{\n    return first(4) + discarding(5);\n}\n" },
        { "naming.c", "#include \"tape.h\"\nint naming(int value)\n{\n    (void)first;\n    return value + 3;\n}\n" },
        { "named.c", "#include <stdio.h>\n#include \"tape.h\"\nint naming(int value);\nint main(void)\n{\n    const int sum = first(4) + naming(5);\n"
                     "    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        { "lone_discarding.c", "int absent(int value);\nint main(void)\n{\n    (void)absent;\n    return 3;\n}\n" },
        // A function's address taken and not used is the same to both paths, and another kind of value to the path's
        // rule: addressing(5) is 7, and with first, taking(5) is 8: 21.
        { "addressing.c", "#include \"tape.h\"\nint addressing(int value)\n{\n    (void)&absent;\n    return value + 2;\n}\n" },
        { "addressed.c", "#include \"tape.h\"\nint addressing(int value);\nint main(void)\n{\n    return first(4) + addressing(5);\n}\n" },
        { "taking.c", "#include \"tape.h\"\nint taking(int value)\n{\n    (void)&first;\n    return value + 3;\n}\n" },
        { "taken.c", "#include <stdio.h>\n#include \"tape.h\"\nint taking(int value);\nint main(void)\n{\n    const int sum = first(4) + taking(5);\n"
                     "    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        // A hint's operand (#4207), whose code the path doesn't keep and which the full pipeline evaluates: a function's
        // address in __builtin_expect's second argument, an object read there and a pure function called there, each
        // defined nowhere, and the address of one another unit defines: expecting(5) is 8, and with first, 21.
        { "hinting.c", "#include \"tape.h\"\nint hinting(int value)\n{\n    return (int)__builtin_expect((long)value, (long)&absent) + 2;\n}\n" },
        { "hinted.c", "#include \"tape.h\"\nint hinting(int value);\nint main(void)\n{\n    return first(4) + hinting(5);\n}\n" },
        { "counting.c", "#include \"tape.h\"\nextern int absent_count;\nint counting(int value)\n{\n"
                        "    return (int)__builtin_expect((long)value, (long)absent_count + 1) + 2;\n}\n" },
        { "counted.c", "#include \"tape.h\"\nint counting(int value);\nint main(void)\n{\n    return first(4) + counting(5);\n}\n" },
        { "purely.c", "#include \"tape.h\"\nint pure_absent(int value) __attribute__((pure));\nint purely(int value)\n{\n"
                      "    return (int)__builtin_expect((long)value, (long)pure_absent(1)) + 2;\n}\n" },
        { "pured.c", "#include \"tape.h\"\nint purely(int value);\nint main(void)\n{\n    return first(4) + purely(5);\n}\n" },
        { "expecting.c", "#include \"tape.h\"\nint expecting(int value)\n{\n    return (int)__builtin_expect((long)value + 3, (long)&first);\n}\n" },
        { "expected.c", "#include <stdio.h>\n#include \"tape.h\"\nint expecting(int value);\nint main(void)\n{\n    const int sum = first(4) + expecting(5);\n"
                        "    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        // A function as a truth, which the path leaves for its warning and the emission folds: the unit's kept link
        // needs the function all the same, and its object doesn't name it. folds(5) is 15: 28.
        { "folding.c", "#include \"tape.h\"\nint folding(int value)\n{\n    return value + !!absent;\n}\n" },
        { "folded.c", "#include \"tape.h\"\nint folding(int value);\nint main(void)\n{\n    return first(4) + folding(5);\n}\n" },
        { "folds.c", "#include \"tape.h\"\nint folds(int value)\n{\n    return value + 10 * !!first;\n}\n" },
        { "folder.c", "#include <stdio.h>\n#include \"tape.h\"\nint folds(int value);\nint main(void)\n{\n    const int sum = first(4) + folds(5);\n"
                      "    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
        // What a link's unit keeps on the path. A table of more functions' addresses than the discarded symbols' table
        // holds, which a constant initializer's reader keeps: tabled(3) is t04(3), 7. Twenty functions named and not
        // used, ten at a time and the first ten twice, each ten then called: many(1) is 21. And an object and a
        // function named where no code is kept, sizeof's operand and a constant condition's other arm, which neither
        // path's object refers to: sized(2) is 6. 34.
        { "table.c", "#include \"tape.h\"\n#define TAPE_ENTRY(n) t##n,\nstatic int (*const table[])(int) = { TAPE_EACH(TAPE_ENTRY) };\n"
                     "int tabled(int value)\n{\n    return table[value](value);\n}\n" },
        { "many.c", "#include \"tape.h\"\n#define TAPE_DISCARD(n) (void)t##n;\n#define TAPE_CALL(n) + (t##n(0) > 0)\nint many(int value)\n{\n"
                    "    TAPE_FIRST(TAPE_DISCARD)\n    TAPE_FIRST(TAPE_DISCARD)\n    value += 0 TAPE_FIRST(TAPE_CALL);\n    TAPE_SECOND(TAPE_DISCARD)\n"
                    "    value += 0 TAPE_SECOND(TAPE_CALL);\n"
                    "    return value;\n}\n" },
        { "sized.c", "#include \"tape.h\"\nextern int absent_values[4];\nint sized(int value)\n{\n"
                     "    return value + (int)(sizeof(absent_values) / sizeof(absent_values[0])) + (1 ? 0 : ((void)absent, 3));\n}\n" },
        { "tabling.c", "#include <stdio.h>\n#include \"tape.h\"\n#define TAPE_DEFINE(n) int t##n(int value) { return value + 1##n - 100; }\nTAPE_EACH(TAPE_DEFINE)\n"
                       "int tabled(int value);\nint many(int value);\nint sized(int value);\nint main(void)\n{\n"
                       "    const int sum = tabled(3) + many(1) + sized(2);\n    printf(\"sum %d\\n\", sum);\n    return sum;\n}\n" },
    };
    // The units a link leaves that a plain -c takes.
    static const char* const discarding[] = { "discarding.c", "naming.c", "lone_discarding.c", "addressing.c", "taking.c", "hinting.c", "counting.c", "purely.c", "expecting.c" };
    static const CheckUnitsTestTapeLink links[] = {
        { "units the path takes", { "first.c", "second.c", "entry.c" }, 0, 30, false },
        { "units the path takes and units it leaves", { "first.c", "warned.c", "ranged.c", "second.c", "whole.c" }, 0, 42, false },
        { "units and an assembly file", { "first.c", "ranged.c", "assembled.s", "second.c", "mixed.c" }, 0, 42, false },
        { "units the path leaves", { "warned.c", "ranged.c", "left.c" }, 0, 12, false },
        { "an undefined reference", { "first.c", "second.c", "undefined.c" }, 1, -1, true },
        { "an uncalled function's undefined reference", { "first.c", "spare.c", "sparing.c" }, 0, 19, false },
        { "a duplicate definition", { "first.c", "twin.c", "second.c", "entry.c" }, 1, -1, true },
        { "a unit with an error", { "first.c", "failed.c", "second.c", "entry.c" }, 1, -1, false },
        { "a unit a link of kept units refuses", { "first.c", "grouped.c", "grouping.c" }, 1, -1, false },
        { "an unused function's undefined reference", { "first.c", "discarding.c", "discarded.c" }, 1, -1, true },
        { "an unused function another unit defines", { "first.c", "naming.c", "named.c" }, 0, 21, false },
        { "an unused address's undefined reference", { "first.c", "addressing.c", "addressed.c" }, 1, -1, true },
        { "an unused address of a function another unit defines", { "first.c", "taking.c", "taken.c" }, 0, 21, false },
        { "a hint's address's undefined reference", { "first.c", "hinting.c", "hinted.c" }, 1, -1, true },
        { "a hint's read's undefined reference", { "first.c", "counting.c", "counted.c" }, 1, -1, true },
        { "a hint's pure call's undefined reference", { "first.c", "purely.c", "pured.c" }, 1, -1, true },
        { "a hint's address of a function another unit defines", { "first.c", "expecting.c", "expected.c" }, 0, 21, false },
        { "a folded function's undefined reference", { "first.c", "folding.c", "folded.c" }, 1, -1, true },
        { "a folded function another unit defines", { "first.c", "folds.c", "folder.c" }, 0, 28, false },
        { "tables and unused functions the path keeps", { "table.c", "many.c", "sized.c", "tabling.c" }, 0, 34, false },
        { "one unit", { "single.c" }, 0, 7, false },
        { "one unit the path leaves", { "lone_warned.c" }, 0, 9, false },
        { "one unit with an uncalled function's undefined reference", { "lone_spare.c" }, 0, 11, false },
        { "one unit with an undefined reference", { "lone_undefined.c" }, 1, -1, true },
        { "one unit with an unused function's undefined reference", { "lone_discarding.c" }, 1, -1, false },
    };
    char link_directory[PATH_MAX];
    char path[PATH_MAX];
    char other[PATH_MAX];
    char errors_path[PATH_MAX];
    char today_errors_path[PATH_MAX];
    char bails_path[PATH_MAX];
    char detail[256];
    snprintf(link_directory, sizeof(link_directory), "%s/tape-links", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", link_directory);
    snprintf(today_errors_path, sizeof(today_errors_path), "%s/today.txt", link_directory);
    snprintf(bails_path, sizeof(bails_path), "%s/bails.txt", link_directory);
    bool written = mkdir(link_directory, 0755) == 0;
    snprintf(path, sizeof(path), "%s/tape.h", link_directory);
    written = written && parse_test_write(path, header, strlen(header));
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(files); f += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", link_directory, files[f][0]);
        written = written && parse_test_write(path, files[f][1], strlen(files[f][1]));
    }
    check_units_test_expect(tally, written, "write the tape path's links' units", link_directory);
    // Each unit alone, by a plain -c: whether the path takes it.
    bool taken[BUSTER_ARRAY_LENGTH(files)] = { 0 };
    bool alone = written;
    for (uint32_t f = 0; alone && f < BUSTER_ARRAY_LENGTH(files); f += 1)
    {
        const bool source = files[f][0][strlen(files[f][0]) - 1] == 'c';
        unlink(bails_path);
        char* arguments[] = { "env", "-u", "BUSTER_NO_TAPE", "BUSTER_TEST_TAPE_BAILS=bails.txt", (char*)executable, "-c", "-o", "alone.o", (char*)files[f][0], NULL };
        const int status = check_units_test_run(link_directory, arguments, "/dev/null", errors_path, false);
        alone = status == (strcmp(files[f][0], "failed.c") == 0 ? 1 : 0);
        taken[f] = alone && source && status == 0 && !check_units_test_exists(bails_path);
    }
    check_units_test_expect(tally, alone, "each of the tape path's links' units compiles alone, but the one with an error", link_directory);
    bool discarded = alone;
    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(discarding); d += 1)
    {
        for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(files); f += 1)
        {
            if (strcmp(files[f][0], discarding[d]) == 0)
            {
                discarded = discarded && taken[f];
                taken[f] = false;
            }
        }
    }
    check_units_test_expect(tally, discarded, "a plain -c takes the units that name a function, or take its address, and don't use it, or name a symbol in a hint's operand, which a link leaves", link_directory);
    uint32_t runs = 0;
    uint32_t agains = 0;
    for (uint32_t c = 0; alone && c < BUSTER_ARRAY_LENGTH(lane_counts); c += 1)
    {
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(links); l += 1)
        {
            const CheckUnitsTestTapeLink* link = links + l;
            const bool rules = (c + l) % 2 != 0;
            const char* output = (c + l) % 3 == 0 ? "linked" : "a.out";
            uint32_t count = 0;
            while (count < BUSTER_CHECK_UNITS_TEST_TAPE_LINK_INPUTS && link->inputs[count] != NULL)
            {
                count += 1;
            }
            // --lanes N of one unit is the full pipeline's own: the path isn't tried.
            const bool tried = count > 1 || lane_counts[c] == NULL || strcmp(lane_counts[c], "1") == 0;
            int statuses[2] = { 0 };
            int programs[2] = { 0 };
            uint32_t outputs[2] = { 0 };
            char interpreters[2][128];
            snprintf(detail, sizeof(detail), "%s, --lanes %s%s, to %s", link->what, lane_counts[c] != NULL ? lane_counts[c] : "by default", rules ? ", -MD" : "",
                     output);
            snprintf(path, sizeof(path), "%s/%s", link_directory, output);
            // Today's command (way 0), whose rules and program's output are kept under names of their own; then the path's.
            for (uint32_t way = 0; way < 2; way += 1)
            {
                char* arguments[BUSTER_CHECK_UNITS_TEST_TAPE_LINK_INPUTS + 12];
                uint32_t n = 0;
                if (way == 1)
                {
                    arguments[n++] = "env";
                    arguments[n++] = "-u";
                    arguments[n++] = "BUSTER_NO_TAPE";
                    arguments[n++] = "BUSTER_TEST_TAPE_BAILS=bails.txt";
                }
                arguments[n++] = (char*)executable;
                if (way == 0)
                {
                    arguments[n++] = "--no-tape";
                }
                if (lane_counts[c] != NULL)
                {
                    arguments[n++] = "--lanes";
                    arguments[n++] = (char*)lane_counts[c];
                }
                if (rules)
                {
                    arguments[n++] = "-MD";
                }
                if (strcmp(output, "a.out") != 0)
                {
                    arguments[n++] = "-o";
                    arguments[n++] = (char*)output;
                }
                for (uint32_t u = 0; u < count; u += 1)
                {
                    arguments[n++] = (char*)link->inputs[u];
                }
                arguments[n] = NULL;
                unlink(bails_path);
                snprintf(other, sizeof(other), "%s/rules.%s", link_directory, way == 0 ? "today" : "tape");
                char* gather[] = { "sh", "-c", "for rule in *.d; do test -f \"$rule\" && { echo \"$rule\"; cat \"$rule\"; rm -f \"$rule\"; }; done; ls *.o 2>/dev/null; true", NULL };
                // A file at the output's path before the link, which a link that fails must treat as today's does.
                unlink(path);
                (void)parse_test_write(path, BUSTER_CHECK_UNITS_TEST_TAPE_LINK_MARKER, sizeof(BUSTER_CHECK_UNITS_TEST_TAPE_LINK_MARKER) - 1);
                statuses[way] = check_units_test_run(link_directory, arguments, "/dev/null", way == 0 ? today_errors_path : errors_path, false);
                outputs[way] = check_units_test_tape_output(path);
                check_units_test_tape_interpreter(path, interpreters[way], sizeof(interpreters[way]));
                (void)check_units_test_run(link_directory, gather, other, "/dev/null", false);
                snprintf(other, sizeof(other), "%s/said.%s", link_directory, way == 0 ? "today" : "tape");
                char program[PATH_MAX];
                snprintf(program, sizeof(program), "./%s", output);
                char* run[] = { program, NULL };
                programs[way] = outputs[way] == 2 ? check_units_test_run(link_directory, run, other, "/dev/null", false) : -1;
                if (outputs[way] != 2)
                {
                    (void)parse_test_write(other, "", 0);
                }
            }
            runs += 1;
            check_units_test_expect(tally, statuses[0] == link->status && statuses[1] == statuses[0] && check_test_driver_same_files(errors_path, today_errors_path),
                                    "a link by the tape path prints and exits as today's command", detail);
            snprintf(path, sizeof(path), "%s/said.tape", link_directory);
            snprintf(other, sizeof(other), "%s/said.today", link_directory);
            check_units_test_expect(tally, outputs[0] == (link->status == 0 ? 2u : outputs[0]) && outputs[1] == outputs[0] && programs[0] == link->program &&
                                               programs[1] == programs[0] && check_test_driver_same_files(path, other) && strcmp(interpreters[0], interpreters[1]) == 0,
                                    "a link by the tape path leaves its output as today's command, and its program runs as today's", detail);
            snprintf(path, sizeof(path), "%s/rules.tape", link_directory);
            snprintf(other, sizeof(other), "%s/rules.today", link_directory);
            check_units_test_expect(tally, check_test_driver_same_files(path, other), "a link by the tape path leaves today's command's dependency files, and no object",
                                    detail);
            // The units the path left, each with its line, and the link of its objects that failed with its own.
            uint64_t bails_length = 0;
            char* bails = check_units_test_read(bails_path, &bails_length);
            uint32_t left = 0;
            uint32_t taken_units = 0;
            bool listed = true;
            for (uint32_t u = 0; tried && u < count; u += 1)
            {
                uint32_t f = 0;
                while (f + 1 < BUSTER_ARRAY_LENGTH(files) && strcmp(files[f][0], link->inputs[u]) != 0)
                {
                    f += 1;
                }
                const bool source = link->inputs[u][strlen(link->inputs[u]) - 1] == 'c';
                taken_units += taken[f];
                if (source && !taken[f])
                {
                    char line[48];
                    snprintf(line, sizeof(line), "\t%s\n", link->inputs[u]);
                    left += 1;
                    listed = listed && bails != NULL && strstr(bails, line) != NULL;
                }
            }
            // (A command none of whose units the path takes has no link of its objects, and one a unit of which fails none.)
            const bool again = tried && link->again && taken_units != 0;
            listed = listed && (!again || (bails != NULL && strstr(bails, "a link of the path's object") != NULL));
            agains += again;
            uint32_t lines = 0;
            for (uint64_t b = 0; b < bails_length; b += 1)
            {
                lines += bails[b] == '\n';
            }
            free(bails);
            check_units_test_expect(tally, listed && lines == left + (again ? 1u : 0u),
                                    "a link by the tape path leaves the units the path leaves alone, and links again only where its objects' link fails", detail);
        }
    }
    printf("  tape links: %u commands of %u kinds as today's, %u of them linked again after the path's objects' link failed\n", runs,
           (uint32_t)BUSTER_ARRAY_LENGTH(links), agains);
}

#define BUSTER_CHECK_UNITS_TEST_TAPE_UNITS 7
#define BUSTER_CHECK_UNITS_TEST_TAPE_STATUS 42

static void check_units_test_tape(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char* const lane_counts[] = { NULL, "1", "2", "3", "8" };
    static const char header[] = "#define TAPE_SCALE 3\nint first(int value);\nint second(int value);\nint warned(int value);\nint ranged(int value);\n"
                                 "int assembled(void);\n";
    static const char first[] = "#include \"tape.h\"\nint first(int value)\n{\n    return value * TAPE_SCALE + 1;\n}\n";
    static const char warned[] = "#include \"tape.h\"\nint warned(int value)\n{\n    return value << 40;\n}\n";
    static const char ranged[] = "#include \"tape.h\"\nint ranged(int value)\n{\n    switch (value)\n    {\n        case 1 ... 99:\n            value += 10;\n"
                                 "            break;\n        default:\n            break;\n    }\n    return value;\n}\n";
    static const char assembled[] = "    .text\n    .globl assembled\nassembled:\n    movl $5, %eax\n    ret\n";
    static const char second[] = "#include \"tape.h\"\nstatic int twice(int value)\n{\n    return value + value;\n}\nint second(int value)\n{\n"
                                 "    return twice(value) + first(2);\n}\n";
    // first(4) is 13, second(5) 17, ranged(2) 12 and assembled() 5: 47.
    static const char entry[] = "#include \"tape.h\"\nint main(void)\n{\n    return first(4) + second(5) + ranged(2) + assembled() - 5;\n}\n";
    static const char failed[] = "#include \"tape.h\"\nint failed(void)\n{\n    return missing;\n}\n";
    static const char* const stems[BUSTER_CHECK_UNITS_TEST_TAPE_UNITS] = { "first", "warned", "ranged", "assembled", "second", "entry", "failed" };
    static const char* const texts[BUSTER_CHECK_UNITS_TEST_TAPE_UNITS] = { first, warned, ranged, assembled, second, entry, failed };
    _Static_assert(13 + 17 + 12 + 5 - 5 == BUSTER_CHECK_UNITS_TEST_TAPE_STATUS, "the program's status is its units' sum");
    char names[BUSTER_CHECK_UNITS_TEST_TAPE_UNITS][32];
    char tape_directory[PATH_MAX];
    char path[PATH_MAX];
    char other[PATH_MAX];
    char errors_path[PATH_MAX];
    char today_errors_path[PATH_MAX];
    char bails_path[PATH_MAX];
    char detail[256];
    snprintf(tape_directory, sizeof(tape_directory), "%s/tape", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", tape_directory);
    snprintf(today_errors_path, sizeof(today_errors_path), "%s/today.txt", tape_directory);
    snprintf(bails_path, sizeof(bails_path), "%s/bails.txt", tape_directory);
    bool written = mkdir(tape_directory, 0755) == 0;
    snprintf(path, sizeof(path), "%s/tape.h", tape_directory);
    written = written && parse_test_write(path, header, strlen(header));
    for (uint32_t u = 0; u < BUSTER_CHECK_UNITS_TEST_TAPE_UNITS; u += 1)
    {
        snprintf(names[u], sizeof(names[u]), "%s.%s", stems[u], texts[u] == assembled ? "s" : "c");
        snprintf(path, sizeof(path), "%s/%s", tape_directory, names[u]);
        written = written && parse_test_write(path, texts[u], strlen(texts[u]));
    }
    check_units_test_expect(tally, written, "write the tape path's units", tape_directory);
    // Each unit alone, by a plain -c: its object, and whether the path took it.
    bool taken[BUSTER_CHECK_UNITS_TEST_TAPE_UNITS] = { 0 };
    uint32_t taken_count = 0;
    bool alone = written;
    for (uint32_t u = 0; alone && u < BUSTER_CHECK_UNITS_TEST_TAPE_UNITS; u += 1)
    {
        char object[48];
        snprintf(object, sizeof(object), "%s.alone.o", stems[u]);
        unlink(bails_path);
        char* arguments[] = { "env", "-u", "BUSTER_NO_TAPE", "BUSTER_TEST_TAPE_BAILS=bails.txt", (char*)executable, "-c", "-o", object, names[u], NULL };
        const int status = check_units_test_run(tape_directory, arguments, "/dev/null", errors_path, false);
        alone = status == (texts[u] == failed ? 1 : 0);
        taken[u] = alone && status == 0 && texts[u] != assembled && !check_units_test_exists(bails_path);
        taken_count += taken[u];
    }
    check_units_test_expect(tally, alone, "each of the tape path's units compiles alone, but the one with an error", tape_directory);
    check_units_test_expect(tally, taken[0] && !taken[1] && taken[4] && taken[5] && !taken[6],
                            "alone, the path takes the units it compiles, and leaves the one with a warning and the one with an error", tape_directory);
    uint32_t runs = 0;
    for (uint32_t c = 0; alone && c < BUSTER_ARRAY_LENGTH(lane_counts); c += 1)
    {
        // With the failing unit first, so that the last run leaves every object for the link below.
        for (uint32_t f = 0; f < 2; f += 1)
        {
            const uint32_t count = BUSTER_CHECK_UNITS_TEST_TAPE_UNITS - f;
            const bool rules = (c + f) % 2 != 0;
            int statuses[2] = { 0 };
            snprintf(detail, sizeof(detail), "%u units, --lanes %s%s", count, lane_counts[c] != NULL ? lane_counts[c] : "by default", rules ? ", -MD" : "");
            // Today's command (way 0), whose objects and rules are kept under names of their own; then the path's.
            for (uint32_t way = 0; way < 2; way += 1)
            {
                char* arguments[BUSTER_CHECK_UNITS_TEST_TAPE_UNITS + 12];
                uint32_t n = 0;
                if (way == 1)
                {
                    arguments[n++] = "env";
                    arguments[n++] = "-u";
                    arguments[n++] = "BUSTER_NO_TAPE";
                    arguments[n++] = "BUSTER_TEST_TAPE_BAILS=bails.txt";
                }
                arguments[n++] = (char*)executable;
                if (way == 0)
                {
                    arguments[n++] = "--no-tape";
                }
                if (lane_counts[c] != NULL)
                {
                    arguments[n++] = "--lanes";
                    arguments[n++] = (char*)lane_counts[c];
                }
                if (rules)
                {
                    arguments[n++] = "-MD";
                }
                arguments[n++] = "-c";
                for (uint32_t u = 0; u < count; u += 1)
                {
                    arguments[n++] = names[u];
                }
                arguments[n] = NULL;
                unlink(bails_path);
                for (uint32_t u = 0; u < BUSTER_CHECK_UNITS_TEST_TAPE_UNITS * 2; u += 1)
                {
                    snprintf(path, sizeof(path), "%s/%s.%s", tape_directory, stems[u / 2], u % 2 == 0 ? "o" : "d");
                    unlink(path);
                }
                statuses[way] = check_units_test_run(tape_directory, arguments, "/dev/null", way == 0 ? today_errors_path : errors_path, false);
                for (uint32_t u = 0; way == 0 && u < BUSTER_CHECK_UNITS_TEST_TAPE_UNITS * 2; u += 1)
                {
                    snprintf(path, sizeof(path), "%s/%s.%s", tape_directory, stems[u / 2], u % 2 == 0 ? "o" : "d");
                    snprintf(other, sizeof(other), "%s/%s.today.%s", tape_directory, stems[u / 2], u % 2 == 0 ? "o" : "d");
                    unlink(other);
                    (void)rename(path, other);
                }
            }
            runs += 1;
            check_units_test_expect(tally, statuses[0] == (f == 0 ? 1 : 0) && statuses[1] == statuses[0] && check_test_driver_same_files(errors_path, today_errors_path),
                                    "the units by the tape path print and exit as today's command", detail);
            bool objects = true;
            bool dependencies = true;
            uint32_t left = 0;
            uint64_t bails_length = 0;
            char* bails = check_units_test_read(bails_path, &bails_length);
            bool listed = true;
            for (uint32_t u = 0; u < count; u += 1)
            {
                snprintf(path, sizeof(path), "%s/%s.o", tape_directory, stems[u]);
                snprintf(other, sizeof(other), "%s/%s.%s.o", tape_directory, stems[u], taken[u] ? "alone" : "today");
                objects = objects && (texts[u] == failed ? !check_units_test_exists(path) : check_test_driver_same_files(path, other));
                snprintf(path, sizeof(path), "%s/%s.d", tape_directory, stems[u]);
                snprintf(other, sizeof(other), "%s/%s.today.d", tape_directory, stems[u]);
                dependencies = dependencies && check_units_test_exists(path) == check_units_test_exists(other) &&
                               (!check_units_test_exists(path) || check_test_driver_same_files(path, other));
                // A unit the path leaves has its line, which ends in a tab and its name.
                if (!taken[u] && texts[u] != assembled)
                {
                    char line[48];
                    snprintf(line, sizeof(line), "\t%s\n", names[u]);
                    left += 1;
                    listed = listed && bails != NULL && strstr(bails, line) != NULL;
                }
            }
            uint32_t lines = 0;
            for (uint64_t b = 0; b < bails_length; b += 1)
            {
                lines += bails[b] == '\n';
            }
            free(bails);
            check_units_test_expect(tally, objects, "a unit the tape path takes has its plain -c's object, and one it leaves today's command's", detail);
            check_units_test_expect(tally, dependencies, "the units by the tape path have today's command's dependency files", detail);
            check_units_test_expect(tally, listed && lines == left, "the tape path leaves the units of a command that it leaves alone", detail);
        }
    }
    // The last run's objects, linked by clang.
    char* link_arguments[] = { BUSTER_TEST_CC, "-o", "linked", "first.o", "warned.o", "ranged.o", "assembled.o", "second.o", "entry.o", NULL };
    const bool linked = alone && check_units_test_run(tape_directory, link_arguments, "/dev/null", errors_path, false) == 0;
    char* program[] = { "./linked", NULL };
    const int status = linked ? check_units_test_run(tape_directory, program, "/dev/null", "/dev/null", false) : -1;
    check_units_test_expect(tally, status == BUSTER_CHECK_UNITS_TEST_TAPE_STATUS, "the tape path's units' objects, linked by clang, run as their sources say", tape_directory);
    // -o with -c is refused before any unit compiles, as today.
    char* refused[] = { "env", "-u", "BUSTER_NO_TAPE", (char*)executable, "-c", "-o", "refused.o", names[0], names[4], NULL };
    const int refused_status = alone ? check_units_test_run(tape_directory, refused, "/dev/null", errors_path, false) : -1;
    uint64_t refused_length = 0;
    char* refused_text = check_units_test_read(errors_path, &refused_length);
    snprintf(path, sizeof(path), "%s/refused.o", tape_directory);
    check_units_test_expect(tally, refused_status == 1 && refused_text != NULL &&
                                       strcmp(refused_text, "error: cannot specify -o when generating multiple output files\n") == 0 && !check_units_test_exists(path),
                            "-c with -o of several units is refused as today, with the tape path", tape_directory);
    free(refused_text);
    printf("  tape: %u units the path takes and %u it leaves, with an assembly file, as today's command and each alone, by %u commands\n", taken_count,
           BUSTER_CHECK_UNITS_TEST_TAPE_UNITS - 1 - taken_count, runs);
}

// #153: every job finishes, but publication stops at input order's first fatal. Source sizes make the one-lane work
// order before/later/last/fatal, unlike input order; several lanes may report a fatal before the earlier warning.
static void check_units_test_fatals(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char* const names[] = { "before.c", "fatal.c", "later.c", "last.c" };
    static const char* const lane_counts[] = { "1", "2", "3", "8" };
    static const char* const modes[] = { "-fsyntax-only", "-c", "-o" };
    static const char header[] = "#line 900 \"presumed153.h\"\n#include \"missing-header153.h\"\n";
    static const char* const fatal_sources[] = {
        "#include \"nested153.h\"\n",
        "int fatal153(void) { return missing_name153; }\n",
        "int fatal153(void) { return 3; }\n",
    };
    static const char padding[] = "// source-size scheduling must not decide which fatal is published\n";
    char root[PATH_MAX];
    char path[PATH_MAX];
    char errors[PATH_MAX];
    char output[PATH_MAX];
    snprintf(root, sizeof(root), "%s/fatal153", directory);
    snprintf(errors, sizeof(errors), "%s/errors.txt", root);
    snprintf(output, sizeof(output), "%s/program", root);
    bool written = mkdir(root, 0755) == 0;
    snprintf(path, sizeof(path), "%s/nested153.h", root);
    written = written && parse_test_write(path, header, sizeof(header) - 1);
    check_units_test_expect(tally, written, "create the fatal-prefix directory and nested header", root);
    for (uint32_t scenario = 0; written && scenario < BUSTER_ARRAY_LENGTH(fatal_sources); scenario += 1)
    {
        const char* const sources[] = {
            "#define SHARED153 9\n#warning earlier_warning153\nint before153 = SHARED153;\n",
            fatal_sources[scenario],
            "#include \"later-missing153.h\"\n",
            "#ifdef SHARED153\n#error macro_leaked153\n#endif\n#warning later_warning153\nint last153;\n",
        };
        static const uint32_t blocks[] = { 3, 0, 2, 1 };
        for (uint32_t u = 0; written && u < BUSTER_ARRAY_LENGTH(names); u += 1)
        {
            snprintf(path, sizeof(path), "%s/%s", root, names[u]);
            FILE* file = fopen(path, "w");
            written = file != NULL && fputs(sources[u], file) >= 0;
            for (uint32_t p = 0; written && p < blocks[u] * 1024; p += 1)
            {
                written = fputs(padding, file) >= 0;
            }
            if (file != NULL)
            {
                written = fclose(file) == 0 && written;
            }
        }
        check_units_test_expect(tally, written, "write the fatal-prefix units", root);
        char* expected = NULL;
        uint64_t expected_length = 0;
        bool reference = written;
        for (uint32_t u = 0; reference && u < 2; u += 1)
        {
            char* arguments[] = { (char*)executable, "-fsyntax-only", (char*)names[u], scenario == 1 ? "-Wfatal-errors" : NULL, NULL };
            const int status = check_units_test_run_mode(root, arguments, "/dev/null", errors, false, scenario == 2);
            uint64_t length = 0;
            char* text = check_units_test_read(errors, &length);
            const char* required = u == 0 ? "earlier_warning153" : scenario == 2 ? "fatal error: can't reserve type table" : "fatal error:";
            reference = text != NULL && length != 0 && status == (u == 0 ? 0 : 1) &&
                        strstr(text, required) != NULL;
            char* grown = reference ? realloc(expected, expected_length + length + 1) : NULL;
            reference = grown != NULL;
            if (grown != NULL)
            {
                expected = grown;
                memcpy(expected + expected_length, text, length);
                expected_length += length;
                expected[expected_length] = 0;
            }
            free(text);
        }
        check_units_test_expect(tally, reference, "standalone warning and fatal groups form the expected prefix", root);
        for (uint32_t scalar = 0; reference && scalar < 2; scalar += 1)
        {
            for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(lane_counts); c += 1)
            {
                for (uint32_t m = 0; m < BUSTER_ARRAY_LENGTH(modes); m += 1)
                {
                    char* arguments[20];
                    uint32_t used = 0;
                    arguments[used++] = (char*)executable;
                    arguments[used++] = "--id-order";
                    arguments[used++] = "153";
                    arguments[used++] = "--poison-arenas";
                    arguments[used++] = "--lanes";
                    arguments[used++] = (char*)lane_counts[c];
                    if (scalar != 0)
                    {
                        arguments[used++] = "--scalar";
                    }
                    if (scenario == 1)
                    {
                        arguments[used++] = "-Wfatal-errors";
                    }
                    arguments[used++] = (char*)modes[m];
                    if (m == 2)
                    {
                        arguments[used++] = "program";
                    }
                    for (uint32_t u = 0; u < BUSTER_ARRAY_LENGTH(names); u += 1)
                    {
                        arguments[used++] = (char*)names[u];
                    }
                    arguments[used] = NULL;
                    unlink(output);
                    const int status = check_units_test_run_mode(root, arguments, "/dev/null", errors, false, scenario == 2);
                    uint64_t length = 0;
                    char* text = check_units_test_read(errors, &length);
                    char detail[128];
                    snprintf(detail, sizeof(detail), "fatal scenario %u, scalar %u, --lanes %s, %s", scenario, scalar, lane_counts[c], modes[m]);
                    check_units_test_expect(tally, status == 1 && text != NULL && length == expected_length && memcmp(text, expected, length) == 0,
                                            "only input order's warning and first fatal, with all notes and the summary", detail);
                    check_units_test_expect(tally, !check_units_test_exists(output), "a fatal leaves no executable", detail);
                    free(text);
                }
            }
        }
        free(expected);
    }
    printf("  fatal diagnostics: nested include, -Wfatal-errors and driver type-table failure, both paths, 1/2/3/8 lanes, changed IDs and poisoned arenas\n");
}

// Multi-input -E currently runs inputs sequentially; its actual output must still be the input-order concatenation.
// Use the two valid units above: a warning in each, and the first unit's macro forbidden in the second.
static void check_units_test_preprocessed(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    char root[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    snprintf(root, sizeof(root), "%s/fatal153", directory);
    snprintf(output, sizeof(output), "%s/preprocessed.txt", root);
    snprintf(errors, sizeof(errors), "%s/preprocessed-errors.txt", root);
    const char* const paths[] = { output, errors };
    static const char* const names[] = { "before.c", "last.c" };
    for (uint32_t plain = 0; plain < 2; plain += 1)
    {
        char* expected[2] = { 0 };
        uint64_t expected_length[2] = { 0 };
        bool reference = true;
        for (uint32_t u = 0; reference && u < BUSTER_ARRAY_LENGTH(names); u += 1)
        {
            char* arguments[] = { (char*)executable, "-E", (char*)names[u], plain != 0 ? "-P" : NULL, NULL };
            reference = check_units_test_run(root, arguments, output, errors, false) == 0;
            for (uint32_t stream = 0; reference && stream < 2; stream += 1)
            {
                uint64_t length = 0;
                char* text = check_units_test_read(paths[stream], &length);
                char* grown = text != NULL ? realloc(expected[stream], expected_length[stream] + length + 1) : NULL;
                reference = grown != NULL;
                if (grown != NULL)
                {
                    expected[stream] = grown;
                    memcpy(grown + expected_length[stream], text, length);
                    expected_length[stream] += length;
                    grown[expected_length[stream]] = 0;
                }
                free(text);
            }
        }
        reference = reference && strstr(expected[0], "before153") != NULL && strstr(expected[0], "last153") != NULL &&
                    strstr(expected[1], "earlier_warning153") != NULL && strstr(expected[1], "later_warning153") != NULL;
        check_units_test_expect(tally, reference, "standalone -E contains both units and their warnings", root);
        if (reference)
        {
            char* arguments[9];
            uint32_t used = 0;
            arguments[used++] = (char*)executable;
            arguments[used++] = "-E";
            if (plain != 0)
            {
                arguments[used++] = "-P";
            }
            arguments[used++] = (char*)names[0];
            arguments[used++] = (char*)names[1];
            arguments[used] = NULL;
            const int status = check_units_test_run(root, arguments, output, errors, false);
            for (uint32_t stream = 0; stream < 2; stream += 1)
            {
                uint64_t length = 0;
                char* text = check_units_test_read(paths[stream], &length);
                char detail[128];
                snprintf(detail, sizeof(detail), "-E%s, %s", plain != 0 ? " -P" : "", stream == 0 ? "stdout" : "diagnostics");
                check_units_test_expect(tally, status == 0 && text != NULL && length == expected_length[stream] && memcmp(text, expected[stream], length) == 0,
                                        "multi-input -E concatenates each unit's standalone bytes", detail);
                free(text);
            }
        }
        free(expected[0]);
        free(expected[1]);
    }
    printf("  preprocessing: multi-input -E text and diagnostics, both marker modes, each unit's alone\n");
}

// The words of stack check_units_test_poison fills: a quarter of a megabyte below its caller's frame.
#define BUSTER_CHECK_UNITS_TEST_POISON_WORDS 32768

// Fills the stack below its caller's frame with `pattern`, where the frames of what the caller calls next start: their
// locals that nothing sets read it.
static __attribute__((noinline)) void check_units_test_poison(uint64_t pattern)
{
    volatile uint64_t words[BUSTER_CHECK_UNITS_TEST_POISON_WORDS];
    for (uint32_t w = 0; w < BUSTER_CHECK_UNITS_TEST_POISON_WORDS; w += 1)
    {
        words[w] = pattern;
    }
}

// The driver's command `arguments` (run_check_command's), in this process, over a stack check_units_test_poison filled
// with `pattern`.
static __attribute__((noinline)) int check_units_test_poisoned_command(uint64_t pattern, int count, char** arguments)
{
    check_units_test_poison(pattern);
    return run_check_command(count, arguments, true);
}

// The refusal of two units of one object's name over a poisoned stack (see the file's comment), in `directory`, the
// refusals'. The pattern is a mapping's address: an arena read uninitialized would have it as its base, its capacity and
// its mapping's offset, and its release would unmap everything below it, the child's code among it.
static void check_units_test_poisoned_refusal(CheckUnitsTestTally* tally, const char* directory)
{
    char errors_path[PATH_MAX];
    char object[PATH_MAX];
    snprintf(errors_path, sizeof(errors_path), "%s/poisoned.txt", directory);
    snprintf(object, sizeof(object), "%s/other.o", directory);
    unlink(object);
    fflush(stdout);
    fflush(stderr);
    const pid_t child = fork();
    if (child == 0)
    {
        void* mapping = mmap(NULL, 1u << 16, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        const struct rlimit limit = { 0 };
        const int err = open(errors_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (mapping != MAP_FAILED && err >= 0 && dup2(err, 2) == 2 && chdir(directory) == 0 && setrlimit(RLIMIT_CORE, &limit) == 0)
        {
            alarm(BUSTER_CHECK_UNITS_TEST_SECONDS);
            char* arguments[] = { "-c", "other.c", "nested/other.c", NULL };
            _exit(check_units_test_poisoned_command((uint64_t)(uintptr_t)mapping, 3, arguments));
        }
        _exit(127);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    uint64_t length = 0;
    char* text = check_units_test_read(errors_path, &length);
    check_units_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 1 && text != NULL && strstr(text, "would both write other.o") != NULL,
                            "the refusal over a stack poisoned with a mapping's address exits with its message", errors_path);
    check_units_test_expect(tally, !check_units_test_exists(object), "the refusal over a poisoned stack writes no object", object);
    free(text);
}

// The refusals (see the file's comment), in `directory`.
static void check_units_test_refusals(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char first[] = "int shared = 1;\nint missing_function(void);\nint main(void)\n{\n    return shared;\n}\n";
    static const char second[] = "int shared = 2;\n";
    static const char other[] = "int other(void)\n{\n    return 4;\n}\n";
    static const char caller[] = "int missing_function(void);\nint main(void)\n{\n    return missing_function();\n}\n";
    char path[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", directory);
    char nested[PATH_MAX];
    snprintf(nested, sizeof(nested), "%s/nested", directory);
    bool written = mkdir(nested, 0755) == 0 || errno == EEXIST;
    const struct
    {
        const char* name;
        const char* text;
    } files[] = { { "first.c", first }, { "second.c", second }, { "other.c", other }, { "caller.c", caller }, { "nested/other.c", other } };
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(files); f += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, files[f].name);
        written = written && parse_test_write(path, files[f].text, strlen(files[f].text));
    }
    check_units_test_expect(tally, written, "write the refusals' units", directory);
    const struct
    {
        const char* name;
        const char* message;
        const char* output;
        char* arguments[8];
    } refusals[] = {
        { "a name two units define", "multiple definition of 'shared'", "refused", { (char*)executable, "-o", "refused", "first.c", "second.c", NULL } },
        { "a name no unit defines", "undefined reference to 'missing_function'", "refused", { (char*)executable, "-o", "refused", "caller.c", "other.c", NULL } },
        { "-c with -o", "cannot specify -o when generating multiple output files", "refused.o", { (char*)executable, "-c", "-o", "refused.o", "other.c", "second.c", NULL } },
        { "a dump", "take one source file", NULL, { (char*)executable, "--dump-typed", "other.c", "second.c", NULL } },
        { "two units of one object's name", "would both write other.o", "other.o", { (char*)executable, "-c", "other.c", "nested/other.c", NULL } },
    };
    for (uint32_t r = 0; written && r < BUSTER_ARRAY_LENGTH(refusals); r += 1)
    {
        if (refusals[r].output != NULL)
        {
            snprintf(path, sizeof(path), "%s/%s", directory, refusals[r].output);
            unlink(path);
        }
        const int status = check_units_test_run(directory, refusals[r].arguments, "/dev/null", errors_path, false);
        uint64_t length = 0;
        char* text = check_units_test_read(errors_path, &length);
        check_units_test_expect(tally, status == 1 && text != NULL && strstr(text, refusals[r].message) != NULL, "refused, with its message", refusals[r].name);
        check_units_test_expect(tally, refusals[r].output == NULL || !check_units_test_exists(path), "refused, without an output", refusals[r].name);
        free(text);
    }
    check_units_test_poisoned_refusal(tally, directory);
    printf("  refusals: %u commands refused, and one over a poisoned stack\n", (uint32_t)BUSTER_ARRAY_LENGTH(refusals));
}

// The merge on lanes against its twin (see the file's comment), in a directory of its own under `directory`.
static void check_units_test_merge(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char d1[] = "int alpha = 1;\nint beta = 1;\nint gamma_function(void);\nint main(void)\n{\n    return alpha + beta + gamma_function();\n}\n";
    static const char d2[] = "int delta = 2;\nint gamma_function(void)\n{\n    return 3;\n}\n";
    static const char d3[] = "int beta = 3;\nint delta = 3;\n";
    static const char d4[] = "int alpha = 4;\nint gamma_function(void)\n{\n    return 4;\n}\n";
    static const char w1[] = "extern char far_array[];\n"
                             "extern char* const far_pointer;\n"
                             "int main(void)\n"
                             "{\n"
                             "    return (unsigned long long)far_pointer - (unsigned long long)far_array == 0x123456789ull ? 0 : 1;\n"
                             "}\n";
    static const char w2[] = "char far_array[16];\n";
    static const char w3[] = "extern char far_array[];\nchar* const far_pointer = far_array + 0x123456789ll;\n";
    static const char w4[] = "typedef int unused_type;\n";
    static const char* const names[] = { "d1.c", "d2.c", "d3.c", "d4.c", "w1.c", "w2.c", "w3.c", "w4.c" };
    const char* const texts[] = { d1, d2, d3, d4, w1, w2, w3, w4 };
    char merge_directory[PATH_MAX];
    char path[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(merge_directory, sizeof(merge_directory), "%s/merge", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", merge_directory);
    bool written = mkdir(merge_directory, 0755) == 0;
    for (uint32_t f = 0; written && f < BUSTER_ARRAY_LENGTH(names); f += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", merge_directory, names[f]);
        written = parse_test_write(path, texts[f], strlen(texts[f]));
    }
    check_units_test_expect(tally, written, "write the merge's units", merge_directory);
    // Each command's options before its units: one lane runs check_units_merge, the others (the scalar path's too) the merge on lanes.
    static const char* const options[][5] = {
        { "--lanes", "1", NULL },
        { "--lanes", "2", NULL },
        { "--lanes", "8", NULL },
        { "--scalar", "--lanes", "8", NULL },
    };
    static const char duplicate[] = "error: multiple definition of 'beta': d3.c defines it, and d1.c first\n";
    char* first_errors = NULL;
    uint64_t first_length = 0;
    for (uint32_t o = 0; written && o < BUSTER_ARRAY_LENGTH(options); o += 1)
    {
        char* arguments[16];
        uint32_t used = 0;
        arguments[used++] = (char*)executable;
        for (uint32_t i = 0; options[o][i] != NULL; i += 1)
        {
            arguments[used++] = (char*)options[o][i];
        }
        char detail[160];
        snprintf(detail, sizeof(detail), "%s %s%s", options[o][0], options[o][1], options[o][2] != NULL ? " 8" : "");
        // The duplicates: refused with the same standard error, the first duplicate in the units' order.
        const uint32_t base = used;
        arguments[used++] = "-o";
        arguments[used++] = "duplicates";
        for (uint32_t f = 0; f < 4; f += 1)
        {
            arguments[used++] = (char*)names[f];
        }
        arguments[used] = NULL;
        snprintf(path, sizeof(path), "%s/duplicates", merge_directory);
        const int status = check_units_test_run(merge_directory, arguments, "/dev/null", errors_path, false);
        uint64_t length = 0;
        char* text = check_units_test_read(errors_path, &length);
        check_units_test_expect(tally, status == 1 && text != NULL && strstr(text, duplicate) != NULL && !check_units_test_exists(path),
                                "names several units define: refused, naming the first duplicate in the units' order, without an output", detail);
        check_units_test_expect(tally, o == 0 || (text != NULL && first_errors != NULL && length == first_length && memcmp(text, first_errors, length) == 0),
                                "names several units define: the same standard error by every lane count and path", detail);
        if (o == 0)
        {
            first_errors = text;
            first_length = length;
        }
        else
        {
            free(text);
        }
        // The wide addend and the unit without symbols: the same bytes, which run.
        used = base;
        char output[32];
        snprintf(output, sizeof(output), "wide_%u", o);
        arguments[used++] = "-o";
        arguments[used++] = output;
        for (uint32_t f = 4; f < BUSTER_ARRAY_LENGTH(names); f += 1)
        {
            arguments[used++] = (char*)names[f];
        }
        arguments[used] = NULL;
        const int linked = check_units_test_run(merge_directory, arguments, "/dev/null", errors_path, false);
        char run[48];
        snprintf(run, sizeof(run), "./%s", output);
        char* run_arguments[] = { run, NULL };
        const int ran = linked == 0 ? check_units_test_run(merge_directory, run_arguments, "/dev/null", "/dev/null", false) : -1;
        check_units_test_expect(tally, linked == 0 && ran == 0, "a wide addend and a unit without symbols: linked, and the pointer holds its addend", detail);
        char first[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", merge_directory, output);
        snprintf(first, sizeof(first), "%s/wide_0", merge_directory);
        check_units_test_expect(tally, o == 0 || check_test_driver_same_files(path, first),
                                "a wide addend and a unit without symbols: the same bytes by every lane count and path", detail);
    }
    free(first_errors);
    printf("  merge: duplicates and a wide addend by %u commands, the twin's\n", (uint32_t)BUSTER_ARRAY_LENGTH(options));
}

// #1122's bound section across units: the bound's references are in the unit with main, and a second unit's section
// members, a static among them that nothing references, which the kept link must hold all the same, as a -c object
// does: the merge's section is every unit's. GNU ld's output (gcc's) is the oracle's; clang drops the static.
static void check_units_test_bounds(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char b1[] = "#include <stdio.h>\n"
                             "struct entry { long value; };\n"
                             "__attribute__((section(\"mreg\"), aligned(16))) struct entry from_main = { 1 };\n"
                             "extern struct entry __start_mreg[], __stop_mreg[];\n"
                             "int main(void)\n"
                             "{\n"
                             "    long total = 0;\n"
                             "    for (struct entry* e = __start_mreg; e < __stop_mreg; e += 1) total += e->value;\n"
                             "    printf(\"%ld %ld\\n\", total, (long)(__stop_mreg - __start_mreg));\n"
                             "    return 0;\n"
                             "}\n";
    static const char b2[] = "struct entry { long value; };\n"
                             "static __attribute__((section(\"mreg\"), aligned(16))) struct entry hidden = { 20 };\n"
                             "__attribute__((section(\"mreg\"), aligned(16))) struct entry shared = { 300 };\n";
    char bounds_directory[PATH_MAX];
    char path[PATH_MAX];
    char errors_path[PATH_MAX];
    char output_path[PATH_MAX];
    snprintf(bounds_directory, sizeof(bounds_directory), "%s/bounds", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", bounds_directory);
    snprintf(output_path, sizeof(output_path), "%s/output.txt", bounds_directory);
    bool written = mkdir(bounds_directory, 0755) == 0;
    for (uint32_t f = 0; written && f < 2; f += 1)
    {
        snprintf(path, sizeof(path), "%s/b%u.c", bounds_directory, f + 1);
        written = parse_test_write(path, f == 0 ? b1 : b2, strlen(f == 0 ? b1 : b2));
    }
    check_units_test_expect(tally, written, "write the bounds' units", bounds_directory);
    static const char* const options[][4] = {
        { "--lanes", "1", NULL },
        { "--lanes", "8", NULL },
        { "--scalar", "--lanes", "8", NULL },
    };
    for (uint32_t o = 0; written && o < BUSTER_ARRAY_LENGTH(options); o += 1)
    {
        char* arguments[16];
        uint32_t used = 0;
        arguments[used++] = (char*)executable;
        for (uint32_t i = 0; options[o][i] != NULL; i += 1)
        {
            arguments[used++] = (char*)options[o][i];
        }
        arguments[used++] = "-o";
        char output[32];
        snprintf(output, sizeof(output), "bounds_%u", o);
        arguments[used++] = output;
        arguments[used++] = (char*)"b1.c";
        arguments[used++] = (char*)"b2.c";
        arguments[used] = NULL;
        const int linked = check_units_test_run(bounds_directory, arguments, "/dev/null", errors_path, false);
        char run[48];
        snprintf(run, sizeof(run), "./%s", output);
        char* run_arguments[] = { run, NULL };
        const int ran = linked == 0 ? check_units_test_run(bounds_directory, run_arguments, output_path, "/dev/null", false) : -1;
        uint64_t length = 0;
        char* text = ran == 0 ? check_units_test_read(output_path, &length) : NULL;
        char detail[80];
        snprintf(detail, sizeof(detail), "%s %s", options[o][0], options[o][1]);
        // Three members of 8 bytes at 16-byte strides: the bound covers their ends, and gcc's output is "321 5".
        check_units_test_expect(tally, ran == 0 && text != NULL && strcmp(text, "321 5\n") == 0,
                                "a bound across units covers every member, the unreferenced static's too", detail);
        free(text);
    }
    printf("  bounds: a section's members kept across units by %u commands\n", (uint32_t)BUSTER_ARRAY_LENGTH(options));
}

// The lanes' root images (see the file's comment), in a directory of its own under `directory`.
#define BUSTER_CHECK_UNITS_TEST_ROOT_UNITS 6

// Whether --time-stages' report in `errors` says its lanes captured `captures` root images, dropped `drops` and started
// `starts` units from one.
static bool check_units_test_root_report(const char* errors, unsigned captures, unsigned drops, unsigned starts)
{
    char expected[96];
    snprintf(expected, sizeof(expected), "root images: %u captured, %u dropped, %u starts from one\n", captures, drops, starts);
    return errors != NULL && strstr(errors, expected) != NULL;
}

static void check_units_test_root_image(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    // Units that read the predefined macros, the command line's and a forced header's, and leave macros of their own;
    // root_0.c, the largest, is the first a lane takes. Two preprocessed inputs, whose prelude is another, and two units
    // that spell the time.
    static const char unit[] = "#ifndef ROOT_FORCED\n"
                               "#define ROOT_FORCED 0\n"
                               "#endif\n"
                               "#ifndef ROOT_COMMAND\n"
                               "#define ROOT_COMMAND 0\n"
                               "#endif\n"
                               "#define ROOT_LEFT_%u(x) ((x) + __STDC_HOSTED__ + ROOT_FORCED + ROOT_COMMAND + %u)\n"
                               "#ifdef ROOT_LEFT_%u\n"
                               "int root_left_%u;\n"
                               "#endif\n"
                               "int root_counter_%u = __COUNTER__;\n"
                               "long root_value_%u(long x)\n"
                               "{\n"
                               "    return ROOT_LEFT_%u(x) * __CHAR_BIT__ + sizeof(__SIZE_TYPE__);\n"
                               "}\n"
                               "#undef __CHAR_BIT__\n"
                               "#undef __linux__\n"
                               "%s";
    static const char padding[] = "// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n";
    static const char preprocessed[] = "# 1 \"root_p%u.c\"\n"
                                       "#ifdef linux\n"
                                       "int root_preprocessed_linux_%u;\n"
                                       "#endif\n"
                                       "int root_preprocessed_%u = 1;\n";
    static const char timed[] = "const char* root_time_%u = __DATE__ \" \" __TIME__ \" \" __TIMESTAMP__;\n";
    static const char forced[] = "#define ROOT_FORCED 5\nint root_forced_declaration(void);\n";
    // A file of predefines in place of the built-in ones: a file of the cache's, whose record's data the image has.
    static const char predefines[] = "#define __STDC_HOSTED__ 1\n#define __CHAR_BIT__ 8\n#define __SIZE_TYPE__ unsigned long\n#define __linux__ 1\n";
    // A unit whose first malformed statement is in a do's body: the checker reads what came before it through a copy of
    // the preprocessor (check_repair_preprocessor), which a root can't take back, so its lane's root is dropped. The
    // largest of its command's units, so the first its lane takes.
    static const char repaired[] = "// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n"
                                   "// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n"
                                   "// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n// The lane's first unit, by its size.\n"
                                   "int root_repaired_called(int);\n"
                                   "void root_repaired(void)\n"
                                   "{\n"
                                   "    do\n"
                                   "    {\n"
                                   "        root_repaired_called(1 << 40);\n"
                                   "        root_repaired_called(2) +;\n"
                                   "    }\n"
                                   "    while (0);\n"
                                   "}\n";
    char root[PATH_MAX];
    char alone[PATH_MAX];
    char together[PATH_MAX];
    char errors_path[PATH_MAX];
    char path[PATH_MAX];
    char text[2048];
    snprintf(root, sizeof(root), "%s/root", directory);
    snprintf(alone, sizeof(alone), "%s/root/alone", directory);
    snprintf(together, sizeof(together), "%s/root/together", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/root/errors.txt", directory);
    bool written = mkdir(root, 0755) == 0 && mkdir(alone, 0755) == 0 && mkdir(together, 0755) == 0;
    for (uint32_t u = 0; written && u < BUSTER_CHECK_UNITS_TEST_ROOT_UNITS; u += 1)
    {
        const uint32_t other = (u + 1) % BUSTER_CHECK_UNITS_TEST_ROOT_UNITS;
        snprintf(text, sizeof(text), unit, u, u, other, u, u, u, u, u == 0 ? padding : "");
        snprintf(path, sizeof(path), "%s/root_%u.c", root, u);
        written = parse_test_write(path, text, strlen(text));
    }
    for (uint32_t u = 0; written && u < 2; u += 1)
    {
        snprintf(text, sizeof(text), preprocessed, u, u, u);
        snprintf(path, sizeof(path), "%s/root_p%u.i", root, u);
        written = parse_test_write(path, text, strlen(text));
        snprintf(text, sizeof(text), timed, u);
        snprintf(path, sizeof(path), "%s/root_t%u.c", root, u);
        written = written && parse_test_write(path, text, strlen(text));
    }
    snprintf(path, sizeof(path), "%s/root_forced.h", root);
    written = written && parse_test_write(path, forced, strlen(forced));
    snprintf(path, sizeof(path), "%s/root_predefines.h", root);
    written = written && parse_test_write(path, predefines, strlen(predefines));
    snprintf(path, sizeof(path), "%s/root_repaired.c", root);
    written = written && parse_test_write(path, repaired, strlen(repaired));
    // And one whose prelude gives output, a declaration every unit then has: never captured.
    snprintf(text, sizeof(text), "%sint root_predeclared;\n", predefines);
    snprintf(path, sizeof(path), "%s/root_declares.h", root);
    written = written && parse_test_write(path, text, strlen(text));
    check_units_test_expect(tally, written, "write the root images' units", root);
    // Each command's units (relative to its directory, the test's root's own), its options, the units of them that
    // compile, the images its one lane captures and drops and the units it starts from one (UINT32_MAX captures for no
    // report at all).
    static const struct
    {
        const char* name;
        const char* options[6];
        const char* units[8];
        uint32_t failing;
        uint32_t captures;
        uint32_t drops;
        uint32_t starts;
    } commands[] = {
        { "the units", { "--lanes", "1", NULL }, { "../root_0.c", "../root_1.c", "../root_2.c", "../root_3.c", "../root_4.c", "../root_5.c", NULL }, 0, 1, 0, 5 },
        { "the units without root images", { "--lanes", "1", "--root-image=off", NULL }, { "../root_0.c", "../root_1.c", "../root_2.c", "../root_3.c", NULL }, 0, UINT32_MAX, 0, 0 },
        { "the units by several lanes", { "--lanes", "3", NULL }, { "../root_0.c", "../root_1.c", "../root_2.c", "../root_3.c", "../root_4.c", "../root_5.c", NULL }, 0, 0, 0, 0 },
        { "source and preprocessed units", { "--lanes", "1", NULL }, { "../root_0.c", "../root_p0.i", "../root_1.c", "../root_p1.i", "../root_2.c", NULL }, 0, 1, 0, 2 },
        { "a forced header and a command line's macro", { "--lanes", "1", "-include", "../root_forced.h", "-DROOT_COMMAND=7", NULL },
          { "../root_0.c", "../root_1.c", "../root_2.c", NULL }, 0, 1, 0, 2 },
        { "a command line that warns", { "--lanes", "1", "-DROOT_COMMAND=1", "-DROOT_COMMAND=2", NULL }, { "../root_0.c", "../root_1.c", "../root_2.c", NULL }, 0, 0, 0, 0 },
        { "the time", { "--lanes", "1", NULL }, { "../root_t0.c", "../root_t1.c", "../root_0.c", NULL }, 0, 1, 0, 2 },
        { "a file of predefines", { "--lanes", "1", "--predefines", "../root_predefines.h", NULL }, { "../root_0.c", "../root_1.c", "../root_2.c", "../root_3.c", NULL }, 0, 1, 0, 3 },
        // (Checked: the image's file's cache record's data is its own again after each unit, PPRoot.verify.)
        { "a file of predefines, each release checked", { "--lanes", "1", "--poison-arenas", "--predefines", "../root_predefines.h", NULL },
          { "../root_0.c", "../root_1.c", "../root_2.c", "../root_3.c", NULL }, 0, 1, 0, 3 },
        { "a file of predefines that declares", { "--lanes", "1", "--predefines", "../root_declares.h", NULL }, { "../root_0.c", "../root_1.c", "../root_2.c", NULL }, 0, 0, 0, 0 },
        {
            .name = "a unit its lane's root is dropped for",
            .options =
            {
                "--lanes",
                "1",
                NULL,
            },
            .units =
            {
                "../root_repaired.c",
                "../root_0.c",
                "../root_1.c",
                "../root_2.c",
                NULL,
            },
            .failing = 1,
            .captures = 2,
            .drops = 1,
            .starts = 2,
        },
    };
    // The time's units spell one time in every run.
    const char* epoch = getenv("SOURCE_DATE_EPOCH");
    char saved[64] = "";
    snprintf(saved, sizeof(saved), "%s", epoch != NULL ? epoch : "");
    const bool timed_ready = setenv("SOURCE_DATE_EPOCH", "1700000000", 1) == 0;
    check_units_test_expect(tally, timed_ready, "set the root images' time", NULL);
    for (uint32_t c = 0; written && c < BUSTER_ARRAY_LENGTH(commands); c += 1)
    {
        char* arguments[24];
        char* expected = NULL;
        uint64_t expected_length = 0;
        uint32_t unit_count = 0;
        uint32_t failed = 0;
        bool compiled = true;
        bool statuses[8] = { false };
        // Each unit alone, its object and its diagnostics, which the command's are in its units' order.
        for (uint32_t u = 0; commands[c].units[u] != NULL; u += 1)
        {
            uint32_t used = 0;
            arguments[used++] = (char*)executable;
            arguments[used++] = "-c";
            for (uint32_t o = 2; commands[c].options[o] != NULL; o += 1)
            {
                arguments[used++] = (char*)commands[c].options[o];
            }
            arguments[used++] = (char*)commands[c].units[u];
            arguments[used] = NULL;
            statuses[u] = check_units_test_run(alone, arguments, "/dev/null", errors_path, false) == 0;
            failed += !statuses[u];
            uint64_t length = 0;
            char* diagnostics = check_units_test_read(errors_path, &length);
            char* grown = diagnostics != NULL ? realloc(expected, expected_length + length + 1) : NULL;
            if (grown != NULL)
            {
                expected = grown;
                memcpy(expected + expected_length, diagnostics, length);
                expected_length += length;
                expected[expected_length] = 0;
            }
            compiled = compiled && grown != NULL;
            free(diagnostics);
            unit_count += 1;
        }
        check_units_test_expect(tally, compiled && failed == commands[c].failing, "the root images' units compile alone, but those that shouldn't", commands[c].name);
        // The command, without and with --time-stages, whose report says what its lanes' roots did.
        for (uint32_t reported = 0; compiled && reported < 2; reported += 1)
        {
            uint32_t used = 0;
            arguments[used++] = (char*)executable;
            arguments[used++] = "-c";
            if (reported != 0)
            {
                arguments[used++] = "--time-stages";
            }
            for (uint32_t o = 0; commands[c].options[o] != NULL; o += 1)
            {
                arguments[used++] = (char*)commands[c].options[o];
            }
            for (uint32_t u = 0; u < unit_count; u += 1)
            {
                arguments[used++] = (char*)commands[c].units[u];
            }
            arguments[used] = NULL;
            const int status = check_units_test_run(together, arguments, "/dev/null", errors_path, false);
            uint64_t length = 0;
            char* diagnostics = check_units_test_read(errors_path, &length);
            check_units_test_expect(tally, status == (failed != 0 ? 1 : 0), "a command of the root images' units exits as its units alone do", commands[c].name);
            if (reported == 0)
            {
                check_units_test_expect(tally, diagnostics != NULL && length == expected_length && memcmp(diagnostics, expected, length) == 0,
                                        "its diagnostics are its units' alone, in order", commands[c].name);
            }
            else if (commands[c].captures == UINT32_MAX)
            {
                check_units_test_expect(tally, diagnostics != NULL && strstr(diagnostics, "root images:") == NULL, "a command without root images reports none",
                                        commands[c].name);
            }
            else if (strcmp(commands[c].options[1], "1") == 0)
            {
                check_units_test_expect(tally, check_units_test_root_report(diagnostics, commands[c].captures, commands[c].drops, commands[c].starts),
                                        "its lane captures, drops and starts from its root image as often as its units say", commands[c].name);
            }
            else
            {
                // Several lanes: each captures at most once, and a unit starts from an image or captures one.
                check_units_test_expect(tally, diagnostics != NULL && strstr(diagnostics, "root images: ") != NULL && strstr(diagnostics, " captured, 0 dropped, ") != NULL,
                                        "several lanes report their root images", commands[c].name);
            }
            free(diagnostics);
            for (uint32_t u = 0; u < unit_count; u += 1)
            {
                const char* slash = strrchr(commands[c].units[u], '/');
                char object[64];
                snprintf(object, sizeof(object), "%s", slash != NULL ? slash + 1 : commands[c].units[u]);
                object[strlen(object) - 1] = 'o';
                char first[PATH_MAX];
                char second[PATH_MAX];
                snprintf(first, sizeof(first), "%s/%s", together, object);
                snprintf(second, sizeof(second), "%s/%s", alone, object);
                check_units_test_expect(tally, statuses[u] ? check_test_driver_same_files(first, second) : !check_units_test_exists(first),
                                        "a unit's object in the command is its object alone", commands[c].units[u]);
                unlink(first);
            }
        }
        free(expected);
    }
    if (epoch != NULL)
    {
        setenv("SOURCE_DATE_EPOCH", saved, 1);
    }
    else
    {
        unsetenv("SOURCE_DATE_EPOCH");
    }
    // The check itself (PPRoot.verify, --poison-arenas): each kind of byte a release could leave (BUSTER_TEST_ROOT_DIRT,
    // pp_root_test_dirt) fails the unit that left it, with the check's message, and without the fault the same command
    // succeeds; without --poison-arenas nothing reads the fault's variable.
    static const char dirt[] = "aitenpr";
    for (uint32_t d = 0; written && d <= strlen(dirt); d += 1)
    {
        char value[2] = { dirt[d], 0 };
        const bool set = d == strlen(dirt) ? unsetenv("BUSTER_TEST_ROOT_DIRT") == 0 : setenv("BUSTER_TEST_ROOT_DIRT", value, 1) == 0;
        char* checked[] = { (char*)executable, "-c", "--lanes", "1", "--poison-arenas", "../root_0.c", "../root_1.c", "../root_2.c", NULL };
        const int status = set ? check_units_test_run(together, checked, "/dev/null", errors_path, false) : -1;
        uint64_t length = 0;
        char* diagnostics = check_units_test_read(errors_path, &length);
        const bool reported = diagnostics != NULL && strstr(diagnostics, "fatal error: the preprocessor's kept state differs from its root image") != NULL;
        check_units_test_expect(tally, d == strlen(dirt) ? status == 0 && !reported : status == 1 && reported,
                                "a checked release reports a byte that isn't its root image's, and nothing without one", d == strlen(dirt) ? "no fault" : value);
        free(diagnostics);
    }
    const bool unset = setenv("BUSTER_TEST_ROOT_DIRT", "a", 1) == 0;
    char* unchecked[] = { (char*)executable, "-c", "--lanes", "1", "../root_0.c", "../root_1.c", "../root_2.c", NULL };
    check_units_test_expect(tally, unset && check_units_test_run(together, unchecked, "/dev/null", errors_path, false) == 0,
                            "a release that isn't checked reads no fault", NULL);
    unsetenv("BUSTER_TEST_ROOT_DIRT");
    // An option's value that is neither on nor off is refused.
    char* refused[] = { (char*)executable, "-c", "--root-image=sometimes", "../root_0.c", "../root_1.c", NULL };
    const int refusal = written ? check_units_test_run(together, refused, "/dev/null", errors_path, false) : 0;
    check_units_test_expect(tally, refusal != 0, "--root-image takes on or off alone", NULL);
    printf("  root images: %u commands' units, objects and diagnostics as alone, and what their lanes captured and started from\n",
           (uint32_t)BUSTER_ARRAY_LENGTH(commands));
}

// A few large units (see the file's comment), in a directory of its own under `directory`: the count that the command's
// --shared-parts report gives after `prefix` (the shared parts', or the lanes' that left their memory to the exit), or
// `missing` without one.
static uint64_t check_units_test_shared_count(const char* errors, const char* prefix, uint64_t missing)
{
    const char* line = errors != NULL ? strstr(errors, prefix) : NULL;
    return line != NULL ? strtoull(line + strlen(prefix), NULL, 10) : missing;
}

static void check_units_test_shared(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    char shared_directory[PATH_MAX];
    char path[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(shared_directory, sizeof(shared_directory), "%s/shared", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", shared_directory);
    bool written = mkdir(shared_directory, 0755) == 0;
    // big.c: BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS functions, a table of them and their sum; small.c: main, which
    // checks the sum against the test's own.
    FILE* big = NULL;
    if (written)
    {
        snprintf(path, sizeof(path), "%s/big.c", shared_directory);
        big = fopen(path, "w");
        written = big != NULL;
    }
    int64_t expected = 0;
    for (uint32_t f = 0; written && f < BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS; f += 1)
    {
        // The board may otherwise assign copies of this function to different lowering writers.
        if (f == BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS / 2)
        {
            fprintf(big, "__attribute__((target_clones(\"default\", \"sse4.2\", \"avx2\")))\n");
        }
        fprintf(big, "int big_%u(int x)\n{\n    int s = x + %u;\n    for (int i = 0; i < 4; i += 1)\n    {\n        s = (s * 3 + i) & 0xffff;\n    }\n    return s;\n}\n", f, f);
        int64_t s = 3 + (int64_t)f;
        for (int64_t i = 0; i < 4; i += 1)
        {
            s = (s * 3 + i) & 0xffff;
        }
        expected += s;
    }
    if (written)
    {
        fprintf(big, "static int (*const big_table[%u])(int) = {\n", BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS);
        for (uint32_t f = 0; f < BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS; f += 1)
        {
            fprintf(big, "    big_%u,\n", f);
        }
        fprintf(big, "};\nint big_sum(int x)\n{\n    int total = 0;\n    for (int i = 0; i < %u; i += 1)\n    {\n        total += big_table[i](x);\n    }\n    return total;\n}\n",
                BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS);
    }
    written = big != NULL && fclose(big) == 0 && written;
    char small[256];
    snprintf(small, sizeof(small), "int big_sum(int x);\nint main(void)\n{\n    return big_sum(3) == %lld ? 0 : 1;\n}\n", (long long)expected);
    snprintf(path, sizeof(path), "%s/small.c", shared_directory);
    written = written && parse_test_write(path, small, strlen(small));
    check_units_test_expect(tally, written, "write the few large units", shared_directory);
    // Each unit's object alone, by its default lanes.
    char* alone_big[] = { (char*)executable, "-c", "-o", "alone_big.o", "big.c", NULL };
    char* alone_small[] = { (char*)executable, "-c", "-o", "alone_small.o", "small.c", NULL };
    const bool alone = written && check_units_test_run(shared_directory, alone_big, "/dev/null", errors_path, false) == 0 &&
                       check_units_test_run(shared_directory, alone_small, "/dev/null", errors_path, false) == 0;
    check_units_test_expect(tally, alone, "each of the few large units writes its object alone", shared_directory);
    // Both at once with -c by 8 lanes, six of which take no unit: their objects their own alone, the large one's
    // functions' parts taken by those lanes too, and the lane that stops taking units last alone leaving its memory to
    // the exit. Then without the board (BUSTER_TEST_NO_UNITS_BOARD, as if its allocation failed): no part shared, and
    // still the last lane alone leaving its memory, the others releasing theirs.
    static const char* const runs[] = { "with the board", "without the board" };
    const char* const objects[][2] = { { "big.o", "alone_big.o" }, { "small.o", "alone_small.o" } };
    uint64_t length = 0;
    char* text = NULL;
    uint64_t taken = 0;
    for (uint32_t b = 0; alone && b < BUSTER_ARRAY_LENGTH(runs); b += 1)
    {
        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(objects); o += 1)
        {
            snprintf(path, sizeof(path), "%s/%s", shared_directory, objects[o][0]);
            unlink(path);
        }
        const bool boardless = b == 1;
        char* together[] = { (char*)executable, "-c", "--lanes", "8", "--shared-parts", "big.c", "small.c", NULL };
        const bool hooked = !boardless || setenv("BUSTER_TEST_NO_UNITS_BOARD", "1", 1) == 0;
        const int status = hooked ? check_units_test_run(shared_directory, together, "/dev/null", errors_path, false) : -1;
        unsetenv("BUSTER_TEST_NO_UNITS_BOARD");
        text = check_units_test_read(errors_path, &length);
        const uint64_t shared = check_units_test_shared_count(text, "shared parts: ", 0);
        const uint64_t kept = check_units_test_shared_count(text, "units' lanes: ", UINT64_MAX);
        const uint64_t scratch = check_units_test_shared_count(text, "units' scratch: ", UINT64_MAX);
        free(text);
        taken = boardless ? taken : shared;
        check_units_test_expect(tally, status == 0 && (boardless ? shared == 0 : shared != 0),
                                "-c of the few large units by 8 lanes: the lanes without units take the large one's parts with the board, none without it", runs[b]);
        check_units_test_expect(tally, status != 0 || kept == 1, "-c of the few large units by 8 lanes: the last lane alone leaves its memory to the exit", runs[b]);
        // Each lane counts its unit after taking it, and a lane may wake after the other unit reaches the checker: the
        // unit that reaches it first may still find the other untaken (check_units_discard_huge), and the second can't,
        // since the first was counted before it was compiled. So one unit at most gives its pages back in whole huge
        // pages.
        check_units_test_expect(tally, status != 0 || scratch <= 1,
                                "-c of the few large units by 8 lanes: one unit at most finds a unit left to take, the other none", runs[b]);
        for (uint32_t o = 0; status == 0 && o < BUSTER_ARRAY_LENGTH(objects); o += 1)
        {
            char first[PATH_MAX];
            char detail[64];
            snprintf(path, sizeof(path), "%s/%s", shared_directory, objects[o][0]);
            snprintf(first, sizeof(first), "%s/%s", shared_directory, objects[o][1]);
            snprintf(detail, sizeof(detail), "%s, %s", objects[o][0], runs[b]);
            check_units_test_expect(tally, check_test_driver_same_files(path, first), "-c of the few large units by 8 lanes: each object its own alone", detail);
        }
    }
    // Both at once with -c by one lane (#777): the large unit, taken first, gives its scratch's pages back in whole
    // huge pages, for the small one, which has no unit left after it and gives its pages back as alone; each object its
    // own.
    uint64_t one_scratch = UINT64_MAX;
    if (alone)
    {
        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(objects); o += 1)
        {
            snprintf(path, sizeof(path), "%s/%s", shared_directory, objects[o][0]);
            unlink(path);
        }
        char* one_lane[] = { (char*)executable, "-c", "--lanes", "1", "--shared-parts", "big.c", "small.c", NULL };
        const int status = check_units_test_run(shared_directory, one_lane, "/dev/null", errors_path, false);
        text = check_units_test_read(errors_path, &length);
        one_scratch = check_units_test_shared_count(text, "units' scratch: ", UINT64_MAX);
        free(text);
        check_units_test_expect(tally, status == 0 && one_scratch == 1,
                                "-c of the few large units by one lane: the large unit alone gives its scratch's pages back in whole huge pages",
                                shared_directory);
        for (uint32_t o = 0; status == 0 && o < BUSTER_ARRAY_LENGTH(objects); o += 1)
        {
            char first[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", shared_directory, objects[o][0]);
            snprintf(first, sizeof(first), "%s/%s", shared_directory, objects[o][1]);
            check_units_test_expect(tally, check_test_driver_same_files(path, first), "-c of the few large units by one lane: each object its own alone",
                                    objects[o][0]);
        }
    }
    // Linked by one lane (no board), by 8 and by the scalar path on 8: the same bytes, which run.
    static const char* const options[][5] = {
        { "--lanes", "1", NULL },
        { "--lanes", "8", "--shared-parts", NULL },
        { "--scalar", "--lanes", "8", "--shared-parts", NULL },
    };
    for (uint32_t o = 0; alone && o < BUSTER_ARRAY_LENGTH(options); o += 1)
    {
        char output[32];
        snprintf(output, sizeof(output), "shared_%u", o);
        char* arguments[16];
        uint32_t used = 0;
        arguments[used++] = (char*)executable;
        for (uint32_t i = 0; options[o][i] != NULL; i += 1)
        {
            arguments[used++] = (char*)options[o][i];
        }
        arguments[used++] = "-o";
        arguments[used++] = output;
        arguments[used++] = "big.c";
        arguments[used++] = "small.c";
        arguments[used] = NULL;
        const int linked = check_units_test_run(shared_directory, arguments, "/dev/null", errors_path, false);
        text = check_units_test_read(errors_path, &length);
        const uint64_t link_taken = check_units_test_shared_count(text, "shared parts: ", 0);
        const uint64_t link_kept = check_units_test_shared_count(text, "units' lanes: ", UINT64_MAX);
        free(text);
        char run[48];
        snprintf(run, sizeof(run), "./%s", output);
        char* run_arguments[] = { run, NULL };
        const int ran = linked == 0 ? check_units_test_run(shared_directory, run_arguments, "/dev/null", "/dev/null", false) : -1;
        char detail[64];
        snprintf(detail, sizeof(detail), "linked into %s", output);
        check_units_test_expect(tally, linked == 0 && ran == 0 && (o == 0 || link_taken != 0),
                                "the few large units linked: the program's sum, and on 8 lanes the lanes without units take parts", detail);
        check_units_test_expect(tally, linked != 0 || o == 0 || link_kept == 0, "the few large units linked: every lane releases its memory before the link", detail);
        char first[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", shared_directory, output);
        snprintf(first, sizeof(first), "%s/shared_0", shared_directory);
        check_units_test_expect(tally, o == 0 || check_test_driver_same_files(path, first), "the few large units linked: the same bytes by every lane count and path",
                                detail);
    }
    printf("  shared parts: %llu of the large unit's taken by lanes without units, its objects and executables one lane's; with -c the last lane alone "
           "leaves its memory to the exit, with the board and without it, and none before a link; by one lane %llu unit gives its scratch's "
           "pages back in whole huge pages, for the next\n",
           (unsigned long long)taken, (unsigned long long)one_scratch);
}

// The units of BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS functions that wait for each other's memory (#1109), and the
// lines of comment of the unit whose preprocessing outlasts a tiny unit's whole compile: 16 MiB of them.
#define BUSTER_CHECK_UNITS_TEST_MEMORY_UNITS 2
#define BUSTER_CHECK_UNITS_TEST_SLOW_LINES ((16u << 20) / 80)

// A case of check_units_memory_read's: its /proc/meminfo and /proc/self/cgroup (null for none), files under its cgroup
// hierarchy's root (a path and its text, up to a null path), and what it must read: `expected` exactly, or with
// `bounded`, a value no larger (the free pages' fallback, which depends on the machine).
typedef struct CheckUnitsTestMemoryCase CheckUnitsTestMemoryCase;
struct CheckUnitsTestMemoryCase
{
    const char* name;
    const char* meminfo;
    const char* cgroup;
    const char* files[8][2];
    uint64_t expected;
    bool bounded;
};

// Writes `text` at `root`/`relative`, making its directories; false if it can't.
static bool check_units_test_memory_file(const char* root, const char* relative, const char* text)
{
    char path[PATH_MAX];
    const int length = snprintf(path, sizeof(path), "%s/%s", root, relative);
    bool written = length > 0 && (uint64_t)length < sizeof(path);
    for (int i = (int)strlen(root) + 1; written && i < length; i += 1)
    {
        if (path[i] == '/')
        {
            path[i] = 0;
            written = mkdir(path, 0755) == 0 || errno == EEXIST;
            path[i] = '/';
        }
    }
    return written && parse_test_write(path, text, strlen(text));
}

// --units-memory's report in `errors`, its only line: true if it ends as BUSTER_CHECK_UNITS_TEST_MEMORY_REPORT does, with
// how many units waited into `waits`.
static bool check_units_test_memory_report(const char* errors, unsigned long long* waits)
{
    static const char prefix[] = "units memory: ";
    uint64_t length = 0;
    char* text = check_units_test_read(errors, &length);
    char* end = NULL;
    *waits = text != NULL && strncmp(text, prefix, strlen(prefix)) == 0 ? strtoull(text + strlen(prefix), &end, 10) : 0;
    const bool reported = end != NULL && strcmp(end, BUSTER_CHECK_UNITS_TEST_MEMORY_REPORT) == 0;
    free(text);
    return reported;
}

// The units' memory (#1109): the budget read from files of the test's own, every branch of check_units_memory_read;
// two equal units by two lanes with a byte of memory, one of which waits for the other's, each object its own alone; and
// a unit whose preprocessing outlasts a tiny unit's whole compile, beside it, by two lanes with a byte of memory, with
// one unit's estimate and with a byte without the board: the tiny unit's lane, with no unit left to take, gives its
// memory back, its pages freed, before it helps on the board, where it would wait for the slow unit's lane while that
// lane waits for its memory (a deadlock, which the children's alarm turns into a failure); without the board too, only
// the slow unit's lane, the last to stop taking units, keeps its pages for the exit.
static void check_units_test_memory(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    // A lane's base is a base-page prefix short of a huge-page boundary. The extra scratch must
    // fit its unused credit after rounding, even when that credit ends one byte short of a boundary.
    CheckUnitsLane* lane = calloc(1, sizeof(*lane));
    check_units_test_expect(tally, lane != NULL, "allocate the scratch credit fixture", NULL);
    if (lane != NULL)
    {
        CheckUnitsMemory budget = { .limit = UINT64_MAX };
        const uint64_t huge = BUSTER_ARENA_HUGE_PAGE_BYTES;
        const uint64_t prefix = BUSTER_ARENA_SMALL_BYTES;
        lane->scratch.base = (uint8_t*)(uintptr_t)(2 * huge - prefix);
        lane->memory = &budget;
        lane->unit_need = check_units_estimate(100);
        lane->held = lane->unit_need + 2 * huge + prefix - 1;
        check_units_test_expect(tally, check_units_scratch_floor(lane) == huge + prefix, "round kept scratch down within the lane's credit", NULL);
        lane->held = lane->unit_need + 10 * huge;
        check_units_test_expect(tally, check_units_scratch_floor(lane) == 3 * huge + prefix, "bound kept scratch after a larger unit", NULL);
        budget.waiting = 1;
        check_units_test_expect(tally, check_units_scratch_floor(lane) == 0, "yield scratch when another lane waits", NULL);
        budget.waiting = 0;
        budget.limit = lane->held - 1;
        check_units_test_expect(tally, check_units_scratch_floor(lane) == 0, "yield scratch when a unit exceeds the budget", NULL);
        free(lane);
    }
    char memory_directory[PATH_MAX];
    char path[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(memory_directory, sizeof(memory_directory), "%s/memory", directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", memory_directory);
    bool written = mkdir(memory_directory, 0755) == 0;
    check_units_test_expect(tally, written, "make the units' memory test's directory", memory_directory);
    static const char meminfo[] = "MemTotal:       16000000 kB\nMemFree:         1000000 kB\nMemAvailable:    8000000 kB\n";
    static const CheckUnitsTestMemoryCase cases[] = {
        {
            .name = "a limit up the hierarchy, the files' pages counted as free",
            .meminfo = meminfo,
            .cgroup = "12:memory:/x\n0::/a/b\n",
            .files = {
                { "a/b/memory.max", "max\n" },
                { "a/memory.max", "4000000000\n" },
                { "a/memory.current", "1000000000\n" },
                { "a/memory.stat", "anon 500000000\nactive_file 200000000\ninactive_file 300000000\n" },
            },
            .expected = 3500000000u,
        },
        {
            .name = "a cgroup past its limit",
            .meminfo = meminfo,
            .cgroup = "0::/a/b\n",
            .files = {
                { "a/b/memory.max", "2000000000\n" },
                { "a/b/memory.current", "2500000000\n" },
            },
            .expected = 0,
        },
        {
            .name = "the hierarchy's root",
            .meminfo = meminfo,
            .cgroup = "0::/\n",
            .files = {
                { "memory.max", "6000000000\n" },
                { "memory.current", "1000000000\n" },
            },
            .expected = 5000000000u,
        },
        {
            .name = "the limit three levels up",
            .meminfo = meminfo,
            .cgroup = "0::/a/b/c\n",
            .files = {
                { "a/b/c/memory.max", "max\n" },
                { "a/b/memory.max", "max\n" },
                { "a/memory.max", "max\n" },
                { "memory.max", "3000000000\n" },
                { "memory.current", "1000000000\n" },
                { "memory.stat", "active_file 500000000\ninactive_file 0\n" },
            },
            .expected = 2500000000u,
        },
        {
            .name = "a limit without memory.current: nothing",
            .meminfo = meminfo,
            .cgroup = "0::/a\n",
            .files = {
                { "a/memory.max", "4000000000\n" },
            },
            .expected = 0,
        },
        {
            .name = "a limit whose memory.current isn't a number: nothing",
            .meminfo = meminfo,
            .cgroup = "0::/a\n",
            .files = {
                { "a/memory.max", "4000000000\n" },
                { "a/memory.current", "unknown\n" },
            },
            .expected = 0,
        },
        {
            .name = "cgroup v1 alone: MemAvailable",
            .meminfo = meminfo,
            .cgroup = "3:memory:/x\n1:name=systemd:/y\n",
            .expected = 8192000000u,
        },
        {
            .name = "no MemAvailable: the free pages, under the cgroup's limit",
            .meminfo = NULL,
            .cgroup = "0::/\n",
            .files = {
                { "memory.max", "1000000000\n" },
                { "memory.current", "0\n" },
            },
            .expected = 1000000000u,
            .bounded = true,
        },
        {
            .name = "no MemAvailable and no limit: the free pages, not unbounded",
            .meminfo = NULL,
            .cgroup = "0::/\n",
            .files = {
                { "memory.max", "max\n" },
            },
            .expected = UINT64_MAX,
            .bounded = true,
        },
    };
    // Without MemAvailable the read is the free pages, which change as the test runs: a page at least (a running machine
    // always has free pages), and no more than the machine's memory or the case's bound.
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    const uint64_t machine = (uint64_t)sysconf(_SC_PHYS_PAGES) * page;
    for (uint32_t c = 0; written && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        char case_directory[PATH_MAX];
        char meminfo_path[PATH_MAX];
        char cgroup_path[PATH_MAX];
        char root[PATH_MAX];
        snprintf(case_directory, sizeof(case_directory), "%s/case_%u", memory_directory, c);
        snprintf(meminfo_path, sizeof(meminfo_path), "%s/meminfo", case_directory);
        snprintf(cgroup_path, sizeof(cgroup_path), "%s/cgroup", case_directory);
        snprintf(root, sizeof(root), "%s/root", case_directory);
        bool made = mkdir(case_directory, 0755) == 0 && mkdir(root, 0755) == 0 &&
                    (cases[c].meminfo == NULL || parse_test_write(meminfo_path, cases[c].meminfo, strlen(cases[c].meminfo))) &&
                    parse_test_write(cgroup_path, cases[c].cgroup, strlen(cases[c].cgroup));
        for (uint32_t f = 0; made && f < BUSTER_ARRAY_LENGTH(cases[c].files) && cases[c].files[f][0] != NULL; f += 1)
        {
            made = check_units_test_memory_file(root, cases[c].files[f][0], cases[c].files[f][1]);
        }
        const uint64_t read = made ? check_units_memory_read(meminfo_path, cgroup_path, root) : UINT64_MAX;
        const bool right = cases[c].bounded ? read >= page && read <= cases[c].expected && read <= machine : read == cases[c].expected;
        check_units_test_expect(tally, made && right, "the units' memory read from the machine's files", cases[c].name);
    }
    // Two equal units, each with its object alone.
    for (uint32_t u = 0; written && u < BUSTER_CHECK_UNITS_TEST_MEMORY_UNITS; u += 1)
    {
        snprintf(path, sizeof(path), "%s/equal_%u.c", memory_directory, u);
        FILE* file = fopen(path, "w");
        written = file != NULL;
        for (uint32_t f = 0; written && f < BUSTER_CHECK_UNITS_TEST_SHARED_FUNCTIONS; f += 1)
        {
            fprintf(file, "int equal_%u_%u(int x)\n{\n    int s = x + %u;\n    for (int i = 0; i < 4; i += 1)\n    {\n        s = (s * 3 + i) & 0xffff;\n    }\n    return s;\n}\n", u, f, f);
        }
        written = file != NULL && fclose(file) == 0 && written;
        char source[32];
        char object[32];
        snprintf(source, sizeof(source), "equal_%u.c", u);
        snprintf(object, sizeof(object), "alone_%u.o", u);
        char* alone[] = { (char*)executable, "-c", "-o", object, source, NULL };
        written = written && check_units_test_run(memory_directory, alone, "/dev/null", errors_path, false) == 0;
    }
    check_units_test_expect(tally, written, "write the equal units and their objects alone", memory_directory);
    char* equal[] = { (char*)executable, "--units-memory=1", "--lanes", "2", "-c", "equal_0.c", "equal_1.c", NULL };
    const int equal_status = written ? check_units_test_run(memory_directory, equal, "/dev/null", errors_path, false) : -1;
    unsigned long long waits = 0;
    const bool reported = check_units_test_memory_report(errors_path, &waits);
    // One waits only when both lanes run: on one CPU the command runs one lane (check_driver_cpus), and none waits.
    const bool one_cpu = check_driver_cpus() < 2;
    check_units_test_expect(tally, equal_status == 0 && reported && (waits != 0 || one_cpu),
                            "two equal units by two lanes with a byte of memory: one waits for the other's", memory_directory);
    for (uint32_t u = 0; equal_status == 0 && u < BUSTER_CHECK_UNITS_TEST_MEMORY_UNITS; u += 1)
    {
        char together[PATH_MAX];
        char apart[PATH_MAX];
        snprintf(together, sizeof(together), "%s/equal_%u.o", memory_directory, u);
        snprintf(apart, sizeof(apart), "%s/alone_%u.o", memory_directory, u);
        check_units_test_expect(tally, check_test_driver_same_files(together, apart), "two equal units with a byte of memory: each object its own alone",
                                together);
    }
    // A slow unit beside a tiny one, each with its object alone.
    snprintf(path, sizeof(path), "%s/slow.c", memory_directory);
    FILE* slow = written ? fopen(path, "w") : NULL;
    written = slow != NULL;
    for (uint32_t l = 0; written && l < BUSTER_CHECK_UNITS_TEST_SLOW_LINES; l += 1)
    {
        written = fputs("// a line of comment, which only the preprocessing reads, to make the unit slow\n", slow) >= 0;
    }
    written = slow != NULL && fprintf(slow, "int slow(void)\n{\n    return 1;\n}\n") > 0 && fclose(slow) == 0 && written;
    snprintf(path, sizeof(path), "%s/fast.c", memory_directory);
    static const char fast[] = "int fast(void)\n{\n    return 2;\n}\n";
    written = written && parse_test_write(path, fast, strlen(fast));
    char* alone_slow[] = { (char*)executable, "-c", "-o", "alone_slow.o", "slow.c", NULL };
    char* alone_fast[] = { (char*)executable, "-c", "-o", "alone_fast.o", "fast.c", NULL };
    written = written && check_units_test_run(memory_directory, alone_slow, "/dev/null", errors_path, false) == 0 &&
              check_units_test_run(memory_directory, alone_fast, "/dev/null", errors_path, false) == 0;
    check_units_test_expect(tally, written, "write the slow and the tiny unit and their objects alone", memory_directory);
    // A byte of memory, and about one unit's estimate (BUSTER_CHECK_UNITS_UNIT_BYTES and a few tokens), which no two
    // units fit; and a byte of memory without the board (BUSTER_TEST_NO_UNITS_BOARD, as if its allocation failed), where
    // the lanes still count which of them stops taking units last: the tiny unit's lane releases its memory, and the
    // report says that one lane alone kept its pages.
    static const char* const budgets[] = { "--units-memory=1", "--units-memory=60000000", "--units-memory=1" };
    static const char* const runs[] = { "--units-memory=1", "--units-memory=60000000", "--units-memory=1 without the board" };
    static const char* const names[] = { "slow", "fast" };
    for (uint32_t b = 0; written && b < BUSTER_ARRAY_LENGTH(budgets); b += 1)
    {
        for (uint32_t n = 0; n < BUSTER_ARRAY_LENGTH(names); n += 1)
        {
            snprintf(path, sizeof(path), "%s/%s.o", memory_directory, names[n]);
            unlink(path);
        }
        const bool boardless = b == 2;
        char* together[] = { (char*)executable, (char*)budgets[b], "--lanes", "2", "-c", "slow.c", "fast.c", NULL };
        const bool hooked = !boardless || setenv("BUSTER_TEST_NO_UNITS_BOARD", "1", 1) == 0;
        const int status = hooked ? check_units_test_run(memory_directory, together, "/dev/null", errors_path, false) : -1;
        unsetenv("BUSTER_TEST_NO_UNITS_BOARD");
        unsigned long long slow_waits = 0;
        const bool slow_reported = check_units_test_memory_report(errors_path, &slow_waits);
        check_units_test_expect(tally, status == 0, "a slow unit beside a tiny one by two lanes: neither lane waits for the other's memory forever", runs[b]);
        check_units_test_expect(tally, status != 0 || slow_reported, "a slow unit beside a tiny one by two lanes: the last lane alone keeps its pages", runs[b]);
        for (uint32_t n = 0; status == 0 && n < BUSTER_ARRAY_LENGTH(names); n += 1)
        {
            char together_path[PATH_MAX];
            char apart_path[PATH_MAX];
            snprintf(together_path, sizeof(together_path), "%s/%s.o", memory_directory, names[n]);
            snprintf(apart_path, sizeof(apart_path), "%s/alone_%s.o", memory_directory, names[n]);
            check_units_test_expect(tally, check_test_driver_same_files(together_path, apart_path),
                                    "a slow unit beside a tiny one with little memory: each object its own alone", together_path);
        }
    }
    printf("  memory: %u budgets read from the machine's files; %llu of two equal units waited for a byte of memory%s; a slow unit "
           "beside a tiny one by %u runs, one without the board, each object its own alone and the last lane alone keeping its pages\n",
           (uint32_t)BUSTER_ARRAY_LENGTH(cases), waits, one_cpu ? " (skipped: the process may run on one CPU, one lane)" : "",
           (uint32_t)BUSTER_ARRAY_LENGTH(budgets));
}

// The most runs check_units_test_limits makes, past which its sweep has gone wrong.
#define BUSTER_CHECK_UNITS_TEST_LIMIT_RUNS 10000

// A run of the driver's `arguments` (run_check_command's) in a child whose address space may grow `limit` bytes past
// `base` (this process's), in `directory` and with its standard error into `capture`: its exit status (-1 if it didn't
// report), how far past `base` its address space grew, and whether it left the address space and the descriptors as
// they were. The child writes them to `shared`, a page both see. With `warm`, run in the parent before its baseline is
// frozen, through this same command/observation frame; the caller restores the parent's limits, directory and stderr.
// Keep the frame out of line so a direct warmup cannot use a shallower call path than the measured child.
typedef struct CheckUnitsTestProbe CheckUnitsTestProbe;
struct CheckUnitsTestProbe
{
    int status;
    uint64_t peak;
    uint64_t before_size;
    uint64_t after_command_size;
    uint64_t after_size;
    uint64_t before_stack;
    uint64_t after_stack;
    uint64_t before_data;
    uint64_t after_data;
    int before_descriptor;
    int after_descriptor;
    bool clean;
};

static __attribute__((noinline)) CheckUnitsTestProbe check_units_test_probe(char** arguments, int count, const char* directory, int capture, uint64_t base, uint64_t limit,
                                                                         bool warm, CheckUnitsTestProbe* shared)
{
    *shared = (CheckUnitsTestProbe){ .status = -1 };
    fflush(stdout);
    fflush(stderr);
    const pid_t child = warm ? 0 : fork();
    if (child == 0)
    {
        struct rlimit core = { 0 };
        struct rlimit space;
        bool limited = getrlimit(RLIMIT_AS, &space) == 0 && base + limit <= space.rlim_max;
        // A child can drop its hard core limit; the parent must keep it so the saved limit can be restored.
        if (warm)
        {
            limited = limited && getrlimit(RLIMIT_CORE, &core) == 0;
            core.rlim_cur = 0;
        }
        space.rlim_cur = base + limit;
        limited = limited && chdir(directory) == 0 && dup2(capture, 2) == 2 && setrlimit(RLIMIT_CORE, &core) == 0 && setrlimit(RLIMIT_AS, &space) == 0;
        if (!warm)
        {
            alarm(BUSTER_CHECK_UNITS_TEST_SECONDS);
        }
        const int before = parse_test_lowest_descriptor();
        // These observations can themselves change stack use; keep the whole-process cleanup equality unchanged.
        shared->before_stack = parse_test_status_bytes("VmStk:");
        shared->before_data = parse_test_status_bytes("VmData:");
        shared->before_size = parse_test_status_bytes("VmSize:");
        const int status = limited ? run_check_command(count, arguments, true) : -1;
        shared->after_command_size = parse_test_status_bytes("VmSize:");
        const int after = parse_test_lowest_descriptor();
        shared->peak = parse_test_status_bytes("VmPeak:") - base;
        shared->after_size = parse_test_status_bytes("VmSize:");
        shared->after_stack = parse_test_status_bytes("VmStk:");
        shared->after_data = parse_test_status_bytes("VmData:");
        shared->before_descriptor = before;
        shared->after_descriptor = after;
        shared->clean = shared->after_size == base && after == before;
        shared->status = status;
        if (!warm)
        {
            _exit(0);
        }
    }
    int child_status = 0;
    pid_t waited = child;
    while (child > 0 && (waited = waitpid(child, &child_status, 0)) < 0 && errno == EINTR)
    {
    }
    CheckUnitsTestProbe result = *shared;
    result.status = warm || (child > 0 && waited == child && WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0) ? result.status : -1;
    return result;
}

// Every reservation and mapping of two units' -c by one lane failed in turn (see the file's comment), in a directory of
// its own under `directory`. The command and observations run once through the probe in this process first, so that
// what only a process's first run makes (the encoder's tables, the stack's and the heap's growth) is the children's
// already. The parent baseline is frozen only after that same-frame warmup and restoration of the parent's state.
static __attribute__((unused)) void check_units_test_limits(CheckUnitsTestTally* tally, const char* directory)
{
    static const char header[] = "int limits_square(int value);\n";
    static const char caller[] = "#include \"square.h\"\nint main(void)\n{\n    return limits_square(3) == 9 ? 0 : 1;\n}\n";
    static const char callee[] = "#include \"square.h\"\nint limits_square(int value)\n{\n    return value * value;\n}\n";
    char limits[PATH_MAX];
    char path[PATH_MAX];
    snprintf(limits, sizeof(limits), "%s/limits", directory);
    bool written = mkdir(limits, 0755) == 0 || errno == EEXIST;
    const struct
    {
        const char* name;
        const char* text;
    } files[] = { { "square.h", header }, { "caller.c", caller }, { "callee.c", callee } };
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(files); f += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", limits, files[f].name);
        written = written && parse_test_write(path, files[f].text, strlen(files[f].text));
    }
    snprintf(path, sizeof(path), "%s/errors.txt", limits);
    const int capture = written ? open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
    CheckUnitsTestProbe* shared = mmap(NULL, sizeof(CheckUnitsTestProbe), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    check_units_test_expect(tally, capture >= 0 && shared != MAP_FAILED, "write the reservations' units", limits);
    // The jobserver's tokens, which MAKEFLAGS would give the run, aren't what this checks.
    const char* makeflags = getenv("MAKEFLAGS");
    char* saved_makeflags = makeflags != NULL ? strdup(makeflags) : NULL;
    // Leave the environment untouched if its value could not be saved; do not run an unisolated warmup.
    const bool isolated_makeflags = (makeflags == NULL || saved_makeflags != NULL) && unsetenv("MAKEFLAGS") == 0;
    char* arguments[] = { "--lanes", "1", "-c", "caller.c", "callee.c", NULL };
    const int count = (int)BUSTER_ARRAY_LENGTH(arguments) - 1;
    char text[1024];
    text[0] = 0;
    int status = -1;
    const int saved_directory = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    const int saved_errors = dup(2);
    struct rlimit saved_space = { 0 };
    struct rlimit saved_core = { 0 };
    const bool saved_limits = getrlimit(RLIMIT_AS, &saved_space) == 0 && getrlimit(RLIMIT_CORE, &saved_core) == 0;
    if (capture >= 0 && shared != MAP_FAILED && saved_directory >= 0 && saved_errors >= 0 && saved_limits && isolated_makeflags)
    {
        const uint64_t warm_base = parse_test_status_bytes("VmSize:");
        const CheckUnitsTestProbe warmed = warm_base != 0 ? check_units_test_probe(arguments, count, limits, capture, warm_base, 1ull << 46, true, shared) :
                                                         (CheckUnitsTestProbe){ .status = -1 };
        // Attempt every restoration even if an earlier one failed. The warmup must not calibrate over a leaked descriptor.
        const bool restored_space = setrlimit(RLIMIT_AS, &saved_space) == 0;
        const bool restored_core = setrlimit(RLIMIT_CORE, &saved_core) == 0;
        const bool restored_errors = dup2(saved_errors, 2) == 2;
        const bool restored_directory = fchdir(saved_directory) == 0;
        status = restored_space && restored_core && restored_errors && restored_directory && warmed.before_descriptor == warmed.after_descriptor ? warmed.status : -1;
        parse_test_read_capture(capture, text, sizeof(text));
    }
    if (saved_errors >= 0)
    {
        close(saved_errors);
    }
    if (saved_directory >= 0)
    {
        close(saved_directory);
    }
    check_units_test_expect(tally, status == 0 && text[0] == 0, "the reservations' units compile in this process", text);
    // The objects of a run without a limit, which a run whose failed reservation had a fallback must write again.
    char objects[2][PATH_MAX];
    char wholes[2][PATH_MAX];
    for (uint32_t o = 0; o < 2; o += 1)
    {
        snprintf(objects[o], sizeof(objects[o]), "%s/%s", limits, o == 0 ? "caller.o" : "callee.o");
        snprintf(wholes[o], sizeof(wholes[o]), "%s/%s", limits, o == 0 ? "whole_caller.o" : "whole_callee.o");
        unlink(objects[o]);
    }
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    const uint64_t base = parse_test_status_bytes("VmSize:");
    const CheckUnitsTestProbe whole = status == 0 ? check_units_test_probe(arguments, count, limits, capture, base, 1ull << 46, false, shared) : (CheckUnitsTestProbe){ 0 };
    parse_test_read_capture(capture, text, sizeof(text));
    char detail[1400];
    snprintf(detail, sizeof(detail), "status %d, peak %llu, VmSize %llu -> %llu (parent %llu), descriptors %d -> %d, %s, printed \"%s\"",
             whole.status, (unsigned long long)whole.peak, (unsigned long long)whole.before_size, (unsigned long long)whole.after_size,
             (unsigned long long)base, whole.before_descriptor, whole.after_descriptor,
             whole.clean ? "clean" : "left memory or a descriptor behind", text);
    fprintf(stderr, "  reservations' baseline: %s\n", detail);
    fprintf(stderr, "  reservations' baseline observations: VmSize after command %llu, VmStk %llu -> %llu, VmData %llu -> %llu\n",
            (unsigned long long)whole.after_command_size, (unsigned long long)whole.before_stack, (unsigned long long)whole.after_stack,
            (unsigned long long)whole.before_data, (unsigned long long)whole.after_data);
    bool released = whole.status == 0 && whole.clean && whole.peak != 0 && base != 0 && text[0] == 0 && rename(objects[0], wholes[0]) == 0 &&
                    rename(objects[1], wholes[1]) == 0;
    check_units_test_expect(tally, released, "the reservations' units compile in a child, leaving its address space as it was", detail);
    // From the last reservation to the first: a run with a page less than the last one reached fails where it grew to
    // that, and reaches its own peak before it. A reservation that has a fallback (the emission's columns,
    // CheckEmitRun.columns, in the caller's scratch) doesn't fail the run, which must then write the same objects.
    uint64_t peak = whole.peak;
    uint32_t runs = 0;
    uint32_t setups = 0;
    uint32_t fallbacks = 0;
    while (released && peak != 0 && runs < BUSTER_CHECK_UNITS_TEST_LIMIT_RUNS)
    {
        const uint64_t limit = peak - page;
        unlink(objects[0]);
        unlink(objects[1]);
        const CheckUnitsTestProbe probe = check_units_test_probe(arguments, count, limits, capture, base, limit, false, shared);
        parse_test_read_capture(capture, text, sizeof(text));
        const bool failed = probe.status == 1 && strstr(text, "error: ") != NULL;
        const bool fallen_back = probe.status == 0 && text[0] == 0 && check_test_driver_same_files(objects[0], wholes[0]) &&
                                 check_test_driver_same_files(objects[1], wholes[1]);
        released = (failed || fallen_back) && probe.peak <= limit && probe.clean;
        snprintf(detail, sizeof(detail), "with %llu bytes of address space: status %d, peak %llu, VmSize %llu -> %llu (parent %llu), descriptors %d -> %d, %s, printed \"%s\"",
                 (unsigned long long)limit, probe.status, (unsigned long long)probe.peak, (unsigned long long)probe.before_size,
                 (unsigned long long)probe.after_size, (unsigned long long)base, probe.before_descriptor, probe.after_descriptor,
                 probe.clean ? "clean" : "left memory or a descriptor behind", text);
        check_units_test_expect(tally, released, "a run whose reservation failed says why or writes the same objects, and releases what it reserved", detail);
        if (!released)
        {
            fprintf(stderr, "  reservations' observations with %llu bytes: VmSize after command %llu, VmStk %llu -> %llu, VmData %llu -> %llu\n",
                    (unsigned long long)limit, (unsigned long long)probe.after_command_size, (unsigned long long)probe.before_stack,
                    (unsigned long long)probe.after_stack, (unsigned long long)probe.before_data, (unsigned long long)probe.after_data);
        }
        // A lane's setup that failed fails both units, with its message.
        setups += strstr(text, "can't reserve the lane's memory") != NULL;
        fallbacks += fallen_back;
        peak = probe.peak;
        runs += 1;
    }
    check_units_test_expect(tally, !released || (peak == 0 && setups != 0), "every reservation failed in turn, a lane's setup's among them", limits);
    if (saved_makeflags != NULL)
    {
        const bool restored_makeflags = setenv("MAKEFLAGS", saved_makeflags, 1) == 0;
        check_units_test_expect(tally, restored_makeflags, "restore the reservations' caller's MAKEFLAGS", limits);
        free(saved_makeflags);
    }
    if (shared != MAP_FAILED)
    {
        munmap(shared, sizeof(CheckUnitsTestProbe));
    }
    if (capture >= 0)
    {
        close(capture);
    }
    printf("  reservations: %u failed in turn (%u of them a lane's setup's, %u with a fallback), each reported or with the same objects, "
           "and released\n",
           runs, setups, fallbacks);
}

// The reservations' chain run beside the sections before it (check_units_test_limits_start): its child, the counts it
// shares and the file its output goes to.
typedef struct CheckUnitsTestBeside CheckUnitsTestBeside;
struct CheckUnitsTestBeside
{
    pid_t child;
    FILE* output;
    // The child's checks and failures, and whether it ran to the end, in a MAP_SHARED mapping.
    uint64_t* shared;
};

// Starts check_units_test_limits in a child of its own: its chain of runs is sequential by construction, each run's
// limit the last one's peak less a page, and took 9.6 of test-check-units' 14 s on 4 CPUs, while the sections before it
// in run_check_units_tests, about 4.6 s, don't depend on it. The child measures and limits its own address space, as
// the test's process did, and keeps its rlimits, directory, standard error and MAKEFLAGS to itself; its output goes to
// a file that check_units_test_limits_finish prints where the section's was. If it can't start, the finish runs the
// section in this process instead.
static __attribute__((unused)) CheckUnitsTestBeside check_units_test_limits_start(const CheckUnitsTestTally* tally, const char* directory)
{
    CheckUnitsTestBeside beside = { .child = -1 };
    beside.output = tmpfile();
    uint64_t* shared = mmap(NULL, 3 * sizeof(uint64_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    beside.shared = shared != MAP_FAILED ? shared : NULL;
    if (beside.output != NULL && beside.shared != NULL)
    {
        fflush(stdout);
        fflush(stderr);
        beside.child = fork();
        if (beside.child == 0)
        {
            const int output = fileno(beside.output);
            bool ready = dup2(output, STDOUT_FILENO) == STDOUT_FILENO && dup2(output, STDERR_FILENO) == STDERR_FILENO;
            CheckUnitsTestTally own = { .random = tally->random };
            if (ready)
            {
                check_units_test_limits(&own, directory);
            }
            fflush(stdout);
            fflush(stderr);
            beside.shared[0] = own.checks;
            beside.shared[1] = own.failures;
            beside.shared[2] = ready;
            _exit(0);
        }
    }
    return beside;
}

// Waits for the reservations' child, adds its checks and failures to the tally and prints its output; or runs the
// section here if the child didn't start.
static __attribute__((unused)) void check_units_test_limits_finish(CheckUnitsTestTally* tally, CheckUnitsTestBeside* beside, const char* directory)
{
    if (beside->child > 0)
    {
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(beside->child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        const bool ended = waited == beside->child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && beside->shared[2] != 0;
        fflush(stdout);
        fflush(stderr);
        char buffer[4096];
        size_t length = 0;
        rewind(beside->output);
        while ((length = fread(buffer, 1, sizeof(buffer), beside->output)) != 0)
        {
            fwrite(buffer, 1, length, stdout);
        }
        if (ended)
        {
            tally->checks += beside->shared[0];
            tally->failures += beside->shared[1];
        }
        check_units_test_expect(tally, ended, "the reservations' child runs to the end", directory);
    }
    else
    {
        check_units_test_limits(tally, directory);
    }
    if (beside->output != NULL)
    {
        fclose(beside->output);
    }
    if (beside->shared != NULL)
    {
        munmap(beside->shared, 3 * sizeof(uint64_t));
    }
    *beside = (CheckUnitsTestBeside){ .child = -1 };
}

// A broker on the actual release control/reply protocol observes the allocation-failure fallback's ordering. While
// lane 0 is blocked awaiting worker_budget_release's acknowledgement, scratch must still contain only its pattern:
// failed parallel reservation writes no workspace, but the serial duplicate-name merge does. Thus returning after
// serial work, or leaving return to the caller, fails this independent observation. No production callback is added.
static void check_units_test_merge_lease(CheckUnitsTestTally* tally)
{
    typedef struct CheckUnitsLeaseProbe CheckUnitsLeaseProbe;
    struct CheckUnitsLeaseProbe
    {
        uint8_t scratch[BUSTER_CHECK_UNITS_TEST_MERGE_SCRATCH];
        uint8_t before_serial;
    };
    Arena fixture = arena_reserve(1u << 20);
    CheckUnitsUnit units[2] = { { .path = "first.c" }, { .path = "second.c" } };
    const LinkCapacity capacity = { .names = 1, .symbols = 1 };
    bool prepared = fixture.base != NULL;
    for (uint32_t u = 0; prepared && u < 2; u += 1)
    {
        Link* link = &units[u].kept.link;
        prepared = link_initialize(link, &fixture, &fixture, capacity);
        const NameId name = prepared ? link_add_name(link, (const uint8_t*)"fallback_duplicate", 18) : 0;
        prepared = prepared && name != 0 && link_add_symbol(link, name, 0, u + 1, 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_OBJECT,
                                                          BUSTER_LINK_SOURCE_ABSOLUTE) != 0;
    }
    check_units_test_expect(tally, prepared, "prepare the merge fallback's duplicate-name links", NULL);
    for (uint32_t failure = 0; prepared && failure < 2; failure += 1)
    {
        CheckUnitsLeaseProbe* probe = mmap(NULL, sizeof(*probe), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        int control[2] = { -1, -1 };
        int reply[2] = { -1, -1 };
        FILE* capture = tmpfile();
        const int saved_errors = dup(2);
        bool ready = probe != MAP_FAILED && capture != NULL && saved_errors >= 0 && pipe(control) == 0 && pipe(reply) == 0;
        if (ready)
        {
            memset(probe, 0, sizeof(*probe));
            memset(probe->scratch, BUSTER_CHECK_UNITS_TEST_MERGE_PATTERN, sizeof(probe->scratch));
        }
        fflush(stdout);
        fflush(stderr);
        const pid_t child = ready ? fork() : -1;
        if (child == 0)
        {
            close(control[1]);
            close(reply[0]);
            alarm(BUSTER_CHECK_UNITS_TEST_SECONDS);
            uint8_t byte = 0;
            ssize_t got;
            do
            {
                got = read(control[0], &byte, 1);
            }
            while (got < 0 && errno == EINTR);
            bool before = got == 0;
            // The parent cannot enter the serial merge while waiting for this acknowledgement. On the late-return
            // mutant, serial work has already ended instead, so these reads never race writes to the shared bytes.
            for (uint32_t i = 0; before && i < sizeof(probe->scratch); i += 1)
            {
                before = probe->scratch[i] == BUSTER_CHECK_UNITS_TEST_MERGE_PATTERN;
            }
            probe->before_serial = before;
            const uint8_t acknowledged = before && failure == 0 ? 1 : 0;
            ssize_t sent;
            do
            {
                sent = write(reply[1], &acknowledged, 1);
            }
            while (sent < 0 && errno == EINTR);
            close(control[0]);
            close(reply[1]);
            _exit(sent == 1 ? 0 : 1);
        }
        ready = ready && child > 0;
        WorkerBudget budget = { .read_fd = -1, .write_fd = -1 };
        CheckUnitsFlow flow = { 0 };
        WorkerBudgetLease lease = { .control = -1, .reply = -1, .child = -1 };
        if (child > 0)
        {
            close(control[0]);
            close(reply[1]);
            control[0] = -1;
            reply[1] = -1;
            lease = (WorkerBudgetLease){ .control = control[1], .reply = reply[0], .child = child, .owner = &budget };
            control[1] = -1;
            reply[0] = -1;
        }
        ready = ready && dup2(fileno(capture), 2) == 2;
        Arena scratch = { .base = ready ? probe->scratch : NULL, .capacity = BUSTER_CHECK_UNITS_TEST_MERGE_SCRATCH };
        Arena output = { 0 };
        Arena bytes = { 0 };
        CheckProgramBinding binding = { 0 };
        Link merged = { 0 };
        const bool result = ready && check_units_merge_lanes(&merged, units, 2, &binding, NULL, &output, &bytes, &scratch, 4, &flow, &lease);
        const bool returned = lease.child == -1 && lease.control == -1 && lease.reply == -1;
        const bool lost_before_cleanup = flow.slots_lost;
        // This is the caller's unconditional final cleanup too. A missing early return still gets its broker reaped,
        // but its ordering observation and `returned` assertion fail instead of leaving a waiting child behind.
        check_units_slots_back(&flow, &lease);
        bool changed = false;
        for (uint32_t i = 0; ready && !changed && i < sizeof(probe->scratch); i += 1)
        {
            changed = probe->scratch[i] != BUSTER_CHECK_UNITS_TEST_MERGE_PATTERN;
        }
        fflush(stderr);
        char text[256] = { 0 };
        if (capture != NULL)
        {
            rewind(capture);
            const size_t got = fread(text, 1, sizeof(text) - 1, capture);
            text[got] = 0;
        }
        const bool restored = saved_errors >= 0 && dup2(saved_errors, 2) == 2;
        check_units_test_expect(tally, ready && restored && !result && changed && strstr(text, "multiple definition of 'fallback_duplicate'") != NULL,
                                "the forced parallel-reservation fallback executes its serial twin's duplicate check", text);
        check_units_test_expect(tally, ready && returned && probe->before_serial == 1,
                                "the merge lease returns before serial fallback touches scratch", NULL);
        check_units_test_expect(tally, ready && lost_before_cleanup == (failure != 0) && flow.slots_lost == (failure != 0) &&
                                         budget.return_failed == (failure != 0) && lease.child == -1,
                                "failed early slot return remains sticky through idempotent final cleanup", NULL);
        if (saved_errors >= 0)
        {
            close(saved_errors);
        }
        if (capture != NULL)
        {
            fclose(capture);
        }
        for (uint32_t i = 0; i < 2; i += 1)
        {
            if (control[i] >= 0)
            {
                close(control[i]);
            }
            if (reply[i] >= 0)
            {
                close(reply[i]);
            }
        }
        if (probe != MAP_FAILED)
        {
            munmap(probe, sizeof(*probe));
        }
    }
    arena_release(&fixture);
}

// The jobserver's tokens while the link writes (see the file's comment), in a directory of its own under `directory`.
static void check_units_test_jobserver(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    static const char main_text[] = "#include <stdio.h>\n"
                                    "int job_a(int v);\n"
                                    "int job_b(int v);\n"
                                    "int job_c(int v);\n"
                                    "extern const unsigned char job_table[1 << 20];\n"
                                    "int main(void)\n"
                                    "{\n"
                                    "    const int total = job_a(1) + job_b(2) + job_c(3) + job_table[12345];\n"
                                    "    printf(\"%d\\n\", total);\n"
                                    "    return total == 19 ? 0 : 1;\n"
                                    "}\n";
    static const char a_text[] = "int job_a(int v)\n{\n    return v + 1;\n}\n";
    static const char b_text[] = "int job_b(int v)\n{\n    return v * 2;\n}\n";
    static const char c_text[] = "const unsigned char job_table[1 << 20] = { [12345] = 7 };\nint job_c(int v)\n{\n    return v + 3;\n}\n";
    static const char* const names[] = { "job_main.c", "job_a.c", "job_b.c", "job_c.c" };
    const char* const texts[] = { main_text, a_text, b_text, c_text };
    char jobs_directory[PATH_MAX];
    char path[PATH_MAX];
    snprintf(jobs_directory, sizeof(jobs_directory), "%s/jobserver", directory);
    bool written = mkdir(jobs_directory, 0755) == 0;
    for (uint32_t f = 0; written && f < BUSTER_ARRAY_LENGTH(names); f += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", jobs_directory, names[f]);
        written = parse_test_write(path, texts[f], strlen(texts[f]));
    }
    // The jobserver, a FIFO of three tokens the test holds open both ways, and the executable's path, a FIFO.
    char jobs[PATH_MAX];
    char program[PATH_MAX];
    char errors_path[PATH_MAX];
    snprintf(jobs, sizeof(jobs), "%s/jobs", jobs_directory);
    snprintf(program, sizeof(program), "%s/program", jobs_directory);
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", jobs_directory);
    written = written && mkfifo(jobs, 0600) == 0 && mkfifo(program, 0600) == 0;
    const int read_end = written ? open(jobs, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    const int write_end = read_end >= 0 ? open(jobs, O_WRONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    const uint8_t tokens[] = { 'j', 0, 'x' };
    const bool ready = write_end >= 0 && write(write_end, tokens, sizeof(tokens)) == sizeof(tokens);
    check_units_test_expect(tally, ready, "write the jobserver's units, its FIFO of three tokens and the executable's FIFO", jobs_directory);
    char flags[PATH_MAX + 64];
    snprintf(flags, sizeof(flags), " -j4 --jobserver-auth=fifo:%s", jobs);
    fflush(stdout);
    fflush(stderr);
    const pid_t child = ready ? fork() : -1;
    if (child == 0)
    {
        const struct rlimit limit = { 0 };
        const int err = open(errors_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (err >= 0 && dup2(err, 1) == 1 && dup2(err, 2) == 2 && chdir(jobs_directory) == 0 && setrlimit(RLIMIT_CORE, &limit) == 0 &&
            setenv("MAKEFLAGS", flags, 1) == 0)
        {
            alarm(BUSTER_CHECK_UNITS_TEST_SECONDS);
            char* arguments[] = { (char*)executable, "--lanes", "4", "-o", "program", (char*)names[0], (char*)names[1], (char*)names[2], (char*)names[3], NULL };
            execv(executable, arguments);
        }
        _exit(127);
    }
    // The executable's FIFO, read as its writer writes it: its first bytes come while the writer holds the rest.
    const int output = child > 0 ? open(program, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    bool writing = false;
    int status = 0;
    bool ended = false;
    for (uint32_t tick = 0; output >= 0 && !writing && !ended && tick < BUSTER_CHECK_UNITS_TEST_SECONDS * 10; tick += 1)
    {
        struct pollfd ready_output = { .fd = output, .events = POLLIN };
        writing = poll(&ready_output, 1, 100) == 1 && (ready_output.revents & POLLIN) != 0;
        ended = !writing && waitpid(child, &status, WNOHANG) == child;
    }
    const int held = writing ? worker_budget_test_available(read_end) : -1;
    check_units_test_expect(tally, writing && held == 0, "while the link writes, the jobserver holds none of the tokens its lanes took", errors_path);
    // The rest of the executable, then the command's end.
    uint64_t length = 0;
    uint64_t capacity = 4u << 20;
    uint8_t* bytes = writing ? malloc(capacity) : NULL;
    bool drained = bytes != NULL && fcntl(output, F_SETFL, 0) == 0;
    for (ssize_t got = 1; drained && got > 0;)
    {
        got = length < capacity ? read(output, bytes + length, capacity - length) : -1;
        drained = got >= 0 || errno == EINTR;
        length += got > 0 ? (uint64_t)got : 0;
    }
    if (output >= 0)
    {
        close(output);
    }
    const bool waited = ended || (child > 0 && waitpid(child, &status, 0) == child);
    check_units_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0 && drained && length > (1u << 20),
                            "the link under the jobserver succeeds, its executable of more than a megabyte read whole", errors_path);
    check_units_test_expect(tally, read_end >= 0 && worker_budget_test_tokens(read_end, tokens, sizeof(tokens)),
                            "once the command ends, the jobserver holds every token again, each once", jobs);
    // The executable the test read runs.
    char copy[PATH_MAX];
    snprintf(copy, sizeof(copy), "%s/program.copy", jobs_directory);
    const int copied = drained ? open(copy, O_WRONLY | O_CREAT | O_TRUNC, 0755) : -1;
    const bool saved = copied >= 0 && write(copied, bytes, length) == (ssize_t)length;
    if (copied >= 0)
    {
        close(copied);
    }
    char* run[] = { "./program.copy", NULL };
    snprintf(path, sizeof(path), "%s/run.txt", jobs_directory);
    const int ran = saved ? check_units_test_run(jobs_directory, run, path, "/dev/null", false) : -1;
    uint64_t output_length = 0;
    char* printed = ran == 0 ? check_units_test_read(path, &output_length) : NULL;
    check_units_test_expect(tally, ran == 0 && printed != NULL && strcmp(printed, "19\n") == 0, "the executable the jobserver's link wrote runs", copy);
    free(printed);
    free(bytes);
    if (write_end >= 0)
    {
        close(write_end);
    }
    if (read_end >= 0)
    {
        close(read_end);
    }
    printf("  jobserver: its tokens held while the link writes, every one back after\n");
}

// The first program's objects and executable in a child whose lanes can't start (see the file's comment).
static void check_units_test_unstarted(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    char program_directory[PATH_MAX];
    snprintf(program_directory, sizeof(program_directory), "%s/program_0", directory);
    char source[PATH_MAX];
    uint32_t count = 0;
    for (uint32_t u = 0; u < BUSTER_CHECK_UNITS_TEST_MAX_UNITS; u += 1)
    {
        snprintf(source, sizeof(source), "%s/unit_%u.c", program_directory, u);
        count = check_units_test_exists(source) ? u + 1 : count;
    }
    char names[BUSTER_CHECK_UNITS_TEST_MAX_UNITS][32];
    char* arguments[64];
    char errors_path[PATH_MAX];
    snprintf(errors_path, sizeof(errors_path), "%s/errors.txt", program_directory);
    const char* options[] = { "--lanes", "8", "-o", "unstarted", NULL };
    check_units_test_command(arguments, names, executable, options, count);
    const int status = count != 0 ? check_units_test_run(program_directory, arguments, "/dev/null", errors_path, true) : -1;
    char unstarted[PATH_MAX];
    char one[PATH_MAX];
    snprintf(unstarted, sizeof(unstarted), "%s/unstarted", program_directory);
    snprintf(one, sizeof(one), "%s/program_0_0", program_directory);
    check_units_test_expect(tally, status == 0 && check_test_driver_same_files(unstarted, one), "lanes that don't start link one lane's executable",
                            program_directory);
    const char* object_options[] = { "--lanes", "8", "-c", NULL };
    check_units_test_command(arguments, names, executable, object_options, count);
    const int objected = count != 0 ? check_units_test_run(program_directory, arguments, "/dev/null", errors_path, true) : -1;
    bool same = objected == 0;
    for (uint32_t u = 0; u < count; u += 1)
    {
        char together[PATH_MAX];
        char apart[PATH_MAX];
        snprintf(together, sizeof(together), "%s/unit_%u.o", program_directory, u);
        snprintf(apart, sizeof(apart), "%s/alone_%u.o", program_directory, u);
        same = same && check_test_driver_same_files(together, apart);
    }
    check_units_test_expect(tally, same, "lanes that don't start write each unit's object as alone", program_directory);
    printf("  unstarted: lanes that don't start, one lane's outputs\n");
}

// --corpus: every .c file of `corpus` at once with -c, and each alone (see the file's comment), in `directory`.
static void check_units_test_corpus(CheckUnitsTestTally* tally, const char* executable, const char* corpus, char* const* options, uint32_t option_count,
                                    const char* directory)
{
    // The compiler children change directory, so every source path must start from an absolute DIR.
    char absolute[PATH_MAX];
    DIR* listing = realpath(corpus, absolute) != NULL ? opendir(absolute) : NULL;
    check_units_test_expect(tally, listing != NULL, "open the corpus", corpus);
    uint32_t count = 0;
    uint32_t capacity = 0;
    char** files = NULL;
    for (struct dirent* entry = listing != NULL ? readdir(listing) : NULL; entry != NULL; entry = readdir(listing))
    {
        const uint64_t length = strlen(entry->d_name);
        if (length > 2 && strcmp(entry->d_name + length - 2, ".c") == 0)
        {
            if (count == capacity)
            {
                capacity = capacity != 0 ? capacity * 2 : 64;
                char** grown = realloc(files, capacity * sizeof(char*));
                files = grown != NULL ? grown : files;
                capacity = grown != NULL ? capacity : count;
            }
            if (count < capacity)
            {
                char* file = malloc(strlen(absolute) + length + 2);
                if (file != NULL)
                {
                    sprintf(file, "%s/%s", absolute, entry->d_name);
                    files[count++] = file;
                }
            }
        }
    }
    if (listing != NULL)
    {
        closedir(listing);
    }
    // In the files' order by name, as a sorted listing gives them.
    for (uint32_t i = 1; i < count; i += 1)
    {
        char* moving = files[i];
        uint32_t j = i;
        while (j != 0 && strcmp(files[j - 1], moving) > 0)
        {
            files[j] = files[j - 1];
            j -= 1;
        }
        files[j] = moving;
    }
    char together[PATH_MAX];
    char apart[PATH_MAX];
    snprintf(together, sizeof(together), "%s/corpus_together", directory);
    snprintf(apart, sizeof(apart), "%s/corpus_apart", directory);
    const bool made = mkdir(together, 0755) == 0;
    check_units_test_expect(tally, made, "make the corpus's working directory", directory);
    char errors_path[PATH_MAX];
    snprintf(errors_path, sizeof(errors_path), "%s/corpus_errors.txt", directory);
    // Each file alone: its status and diagnostic groups, through the first fatal file's groups in input order.
    uint32_t compiled = 0;
    char* diagnostics = NULL;
    uint64_t diagnostic_length = 0;
    bool any_failed = false;
    bool diagnostic_stopped = false;
    int* statuses = count != 0 ? calloc(count, sizeof(int)) : NULL;
    char** arguments = calloc((uint64_t)count + option_count + 8, sizeof(char*));
    for (uint32_t f = 0; made && arguments != NULL && statuses != NULL && f < count; f += 1)
    {
        uint32_t used = 0;
        arguments[used++] = (char*)executable;
        arguments[used++] = "-c";
        for (uint32_t o = 0; o < option_count; o += 1)
        {
            arguments[used++] = options[o];
        }
        arguments[used++] = files[f];
        arguments[used] = NULL;
        statuses[f] = check_units_test_run(together, arguments, "/dev/null", errors_path, false);
        any_failed |= statuses[f] != 0;
        compiled += statuses[f] == 0;
        uint64_t length = 0;
        char* text = check_units_test_read(errors_path, &length);
        char* grown = text != NULL && !diagnostic_stopped ? realloc(diagnostics, diagnostic_length + length + 1) : NULL;
        if (grown != NULL)
        {
            diagnostics = grown;
            memcpy(diagnostics + diagnostic_length, text, length);
            diagnostic_length += length;
            diagnostics[diagnostic_length] = 0;
        }
        // These are the external compiler's rendered records, not the production driver's fatal-state interface.
        diagnostic_stopped |= text != NULL && statuses[f] != 0 && (strncmp(text, "fatal error:", 12) == 0 ||
                              strstr(text, "\nfatal error:") != NULL || strstr(text, ": fatal error:") != NULL);
        free(text);
    }
    // Matching failures alone do not check object equivalence: a broken setup must never pass the corpus run.
    check_units_test_expect(tally, compiled != 0, "the corpus has a successful standalone compilation", corpus);
    // DW_AT_comp_dir records the working directory. Save the standalone outputs and reuse the same path for the batch.
    const bool saved = made && rename(together, apart) == 0 && mkdir(together, 0755) == 0;
    check_units_test_expect(tally, saved, "save the standalone outputs and recreate the corpus's working directory", directory);
    for (uint32_t poisoned = 0; saved && arguments != NULL && statuses != NULL && poisoned < 2; poisoned += 1)
    {
        uint32_t used = 0;
        arguments[used++] = (char*)executable;
        if (poisoned != 0)
        {
            arguments[used++] = "--poison-arenas";
        }
        arguments[used++] = "--lanes";
        arguments[used++] = "8";
        arguments[used++] = "-c";
        for (uint32_t o = 0; o < option_count; o += 1)
        {
            arguments[used++] = options[o];
        }
        for (uint32_t f = 0; f < count; f += 1)
        {
            arguments[used++] = files[f];
        }
        arguments[used] = NULL;
        const int status = check_units_test_run(together, arguments, "/dev/null", errors_path, false);
        uint64_t length = 0;
        char* text = check_units_test_read(errors_path, &length);
        const char* what = poisoned != 0 ? "the corpus at once, the lanes' arenas poisoned" : "the corpus at once";
        check_units_test_expect(tally, status == (any_failed ? 1 : 0), "the corpus at once exits as its files alone do", what);
        check_units_test_expect(tally, text != NULL && length == diagnostic_length && (length == 0 || memcmp(text, diagnostics, length) == 0),
                                "the corpus's diagnostics at once are its files' alone, in order", what);
        free(text);
        uint32_t same = 0;
        for (uint32_t f = 0; f < count; f += 1)
        {
            const char* slash = strrchr(files[f], '/');
            char object[PATH_MAX];
            snprintf(object, sizeof(object), "%s", slash != NULL ? slash + 1 : files[f]);
            object[strlen(object) - 1] = 'o';
            char first[PATH_MAX];
            char second[PATH_MAX];
            snprintf(first, sizeof(first), "%s/%s", together, object);
            snprintf(second, sizeof(second), "%s/%s", apart, object);
            const bool matched = statuses[f] == 0 ? check_test_driver_same_files(first, second) : !check_units_test_exists(first);
            same += matched;
            check_units_test_expect(tally, matched, "a corpus file's object at once is its object alone", files[f]);
            unlink(first);
        }
        printf("  corpus: %u files, %u compiled, %u objects as alone%s\n", count, compiled, same, poisoned != 0 ? ", the lanes' arenas poisoned" : "");
    }
    for (uint32_t f = 0; f < count; f += 1)
    {
        free(files[f]);
    }
    free(files);
    free(arguments);
    free(statuses);
    free(diagnostics);
}

// Exercise --corpus through the command, including its exit status. Expected failures keep their temporary trees
// under this suite's directory, so the suite's usual cleanup also removes them.
static void check_units_test_corpus_harness(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    char inputs[PATH_MAX];
    char invalid[PATH_MAX];
    char empty[PATH_MAX];
    char output[PATH_MAX];
    char temporary[PATH_MAX + 8];
    snprintf(inputs, sizeof(inputs), "%s/corpus inputs", directory);
    snprintf(invalid, sizeof(invalid), "%s/corpus invalid", directory);
    snprintf(empty, sizeof(empty), "%s/corpus empty", directory);
    snprintf(output, sizeof(output), "%s/corpus_harness.txt", directory);
    snprintf(temporary, sizeof(temporary), "TMPDIR=%s", directory);
    bool made = mkdir(inputs, 0755) == 0 && mkdir(invalid, 0755) == 0 && mkdir(empty, 0755) == 0;
    const char* const names[] = { "a.c", "b.c", "bad.c" };
    const char* const sources[] = {
        "int corpus_a(void) { return 1; }\n",
        "int corpus_b(void) { return 2; }\n",
        "int broken = ;\n",
    };
    for (uint32_t f = 0; made && f < BUSTER_ARRAY_LENGTH(names); f += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", inputs, names[f]);
        made = parse_test_write(path, sources[f], strlen(sources[f]));
    }
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/bad.c", invalid);
    made = made && parse_test_write(path, sources[2], strlen(sources[2]));
    check_units_test_expect(tally, made, "write the corpus harness's fixtures", directory);
    const char* const paths[] = {
        "corpus inputs/../corpus inputs",
        inputs,
        "corpus invalid",
        "corpus empty",
        "corpus missing",
        "corpus inputs/a.c",
    };
    for (uint32_t c = 0; made && c < BUSTER_ARRAY_LENGTH(paths); c += 1)
    {
        char* arguments[] = { "env", temporary, (char*)executable, "test-check-units", "--corpus", (char*)paths[c], "--option", "-g", NULL };
        const int status = check_units_test_run(directory, arguments, output, "/dev/null", false);
        uint64_t length = 0;
        char* text = check_units_test_read(output, &length);
        const bool success = c < 2;
        check_units_test_expect(tally, status == (success ? 0 : 1), "the corpus command compiles usable paths and refuses unusable corpora", paths[c]);
        const bool reported = text != NULL && (success ?
            strstr(text, "  corpus: 3 files, 2 compiled, 3 objects as alone\n") != NULL &&
            strstr(text, "  corpus: 3 files, 2 compiled, 3 objects as alone, the lanes' arenas poisoned\n") != NULL :
            strstr(text, "  failed: the corpus has a successful standalone compilation: ") != NULL);
        check_units_test_expect(tally, reported, "the corpus command reports real compilations or missing coverage", paths[c]);
        free(text);
    }
    printf("  corpus harness: relative and absolute paths, mixed valid and invalid files; empty, all-invalid, missing and non-directory corpora refused\n");
}

// benchmark-check-units (#1128), at its smallest: three units by one lane and two, a run each, which must succeed and
// report both counts against one lane's; and counts it can't take, which it must refuse before writing the program: no
// lanes, a ninth lane count (which overran the counts' array, #1203's review), runs past time-runs' 1,000 and past 64
// bits (whose sizes wrapped to nothing), a count with more than its digits, and forwarded options that would set each
// command's lanes over the count it is reported as (--lanes and --worker-budget, in either spelling).
static void check_units_test_benchmark(CheckUnitsTestTally* tally, const char* executable, const char* directory)
{
    char output[PATH_MAX];
    snprintf(output, sizeof(output), "%s/benchmark.txt", directory);
    char* arguments[] = { (char*)executable, "benchmark-check-units", "--units", "3", "--functions", "4", "--lanes", "1,2", "--runs", "1", NULL };
    const int status = check_units_test_run(directory, arguments, output, "/dev/null", false);
    uint64_t length = 0;
    char* text = check_units_test_read(output, &length);
    const bool reported = (text != NULL && strstr(text, "check units, --lanes 1: ") != NULL && strstr(text, "check units, --lanes 2: ") != NULL &&
                                                  strstr(text, "time-runs: done, 0 failed processes") != NULL);
    check_units_test_expect(tally, status == 0 && reported, "the units' benchmark times each lane count", output);
    free(text);
    const char* const refusals[][3] = {
        { "--lanes", "1,0" },
        { "--lanes", "1,2,3,4,5,6,7,8,9" },
        { "--lanes", "1," },
        { "--runs", "1001" },
        { "--runs", "18446744073709551615" },
        { "--units", "4097" },
        { "--functions", "4294967297" },
        { "--units", "2x" },
        { "--", "--lanes", "1" },
        { "--", "--lanes=1" },
        { "--", "--lane-cpus", "0" },
        { "--", "--lane-cpus=0" },
        { "--", "--worker-budget", "1" },
        { "--", "--worker-budget=1" },
    };
    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(refusals); r += 1)
    {
        // After a command it would take, so that each refusal is the entry's own.
        char* refused[] = { (char*)executable, "benchmark-check-units", "--units", "1", "--functions", "1", "--lanes", "1,2", "--runs", "1", NULL, NULL, NULL, NULL };
        char detail[128] = "";
        for (uint32_t a = 0; a < 3 && refusals[r][a] != NULL; a += 1)
        {
            refused[10 + a] = (char*)refusals[r][a];
            snprintf(detail + strlen(detail), sizeof(detail) - strlen(detail), "%s%s", a == 0 ? "" : " ", refusals[r][a]);
        }
        const int refusal = check_units_test_run(directory, refused, "/dev/null", "/dev/null", false);
        check_units_test_expect(tally, refusal == 1, "the units' benchmark took a count or an option it can't", detail);
    }
    // A command that fails every time, as one with an option the driver doesn't take: the same status each run, which
    // time-runs alone would pass.
    char* failing[] = { (char*)executable, "benchmark-check-units", "--units", "2", "--functions", "2", "--lanes", "1", "--runs", "1", "--", "--no-such-option", NULL };
    const int failed = check_units_test_run(directory, failing, "/dev/null", "/dev/null", false);
    check_units_test_expect(tally, failed == 1, "the units' benchmark passed a command that fails", directory);
    printf("  benchmark: benchmark-check-units by 1 and 2 lanes; %u counts or options it can't take, and a command that fails, refused\n", (uint32_t)BUSTER_ARRAY_LENGTH(refusals));
}

#include "c_check_selectany_driver_test.c"

static int run_check_units_tests(int argc, char** argv)
{
    CheckUnitsTestTally tally = { .random = 0x9e3779b97f4a7c15ull };
    const char* executable = "/proc/self/exe";
    const char* clang = "clang";
    const char* corpus = NULL;
    char* options[32];
    uint32_t option_count = 0;
    const char* generate = NULL;
    uint32_t synth_units = 512;
    uint32_t synth_functions = 200;
    bool keep = false;
    uint32_t programs = 4;
    bool parsed = true;
    for (int i = 0; parsed && i < argc; i += 1)
    {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
        {
            tally.random ^= strtoull(argv[++i], 0, 0) * 0x2545f4914f6cdd1dull;
            tally.random |= 1;
        }
        else if (strcmp(argv[i], "--programs") == 0 && i + 1 < argc)
        {
            programs = (uint32_t)strtoul(argv[++i], 0, 0);
        }
        else if (strcmp(argv[i], "--executable") == 0 && i + 1 < argc)
        {
            executable = argv[++i];
        }
        else if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            clang = argv[++i];
        }
        else if (strcmp(argv[i], "--corpus") == 0 && i + 1 < argc)
        {
            corpus = argv[++i];
        }
        else if (strcmp(argv[i], "--option") == 0 && i + 1 < argc && option_count < BUSTER_ARRAY_LENGTH(options))
        {
            options[option_count++] = argv[++i];
        }
        else if (strcmp(argv[i], "--generate") == 0 && i + 1 < argc)
        {
            generate = argv[++i];
        }
        else if (strcmp(argv[i], "--units") == 0 && i + 1 < argc)
        {
            synth_units = (uint32_t)strtoul(argv[++i], 0, 0);
        }
        else if (strcmp(argv[i], "--functions") == 0 && i + 1 < argc)
        {
            synth_functions = (uint32_t)strtoul(argv[++i], 0, 0);
        }
        else if (strcmp(argv[i], "--keep") == 0)
        {
            keep = true;
        }
        else
        {
            parsed = false;
        }
    }
    check_units_test_expect(&tally, parsed && synth_units != 0 && synth_functions != 0,
                            "options: [--executable PATH] [--clang PATH] [--seed N] [--programs N] [--keep] [--corpus DIR [--option ARG]...] "
                            "[--generate DIR [--units N] [--functions N]]",
                            NULL);
    char resolved[PATH_MAX];
    const ssize_t resolved_length = strcmp(executable, "/proc/self/exe") == 0 ? readlink(executable, resolved, sizeof(resolved) - 1) : -1;
    if (resolved_length > 0)
    {
        resolved[resolved_length] = 0;
        executable = resolved;
    }
    char absolute[PATH_MAX];
    if (executable[0] != '/' && realpath(executable, absolute) != NULL)
    {
        executable = absolute;
    }
    if (parsed && generate != NULL)
    {
        // A program of synth's shape for measurements (docs/translation-units.md), written where asked, and nothing else.
        const bool written = (mkdir(generate, 0755) == 0 || errno == EEXIST) && check_units_test_synth(&tally, generate, synth_units, synth_functions);
        check_units_test_expect(&tally, written, "write a program of synth's shape", generate);
        printf("check units: %llu checks, %llu failures\n", (unsigned long long)tally.checks, (unsigned long long)tally.failures);
        return tally.failures == 0 ? 0 : 1;
    }
    char directory[PATH_MAX];
    const char* temporary = oracle_temporary_directory();
    snprintf(directory, sizeof(directory), "%s/buster-check-units-XXXXXX", temporary);
    const bool made = parsed && mkdtemp(directory) != NULL;
    check_units_test_expect(&tally, made, "make the test's directory", directory);
    // Multi-unit invariance checks compare Tier 0 single-unit objects against Tier 0 multi-unit/lane objects
    // byte-for-byte; disable the tape path, a plain -c's first (#3820), while this suite runs.
    const char* prev_no_tape = getenv("BUSTER_NO_TAPE");
    const bool had_no_tape = prev_no_tape != NULL;
    char saved_no_tape[64] = { 0 };
    if (had_no_tape)
    {
        snprintf(saved_no_tape, sizeof(saved_no_tape), "%s", prev_no_tape);
    }
    setenv("BUSTER_NO_TAPE", "1", 1);
    if (made && corpus != NULL)
    {
        check_units_test_corpus(&tally, executable, corpus, options, option_count, directory);
    }
    else if (made)
    {
#if !BUSTER_SANITIZER_RESOURCES
        // The reservations' chain, beside the sections before its place (check_units_test_limits_start).
        CheckUnitsTestBeside limits = check_units_test_limits_start(&tally, directory);
#endif
        check_units_test_programs(&tally, executable, clang, directory, programs != 0 ? programs : 1);
        check_units_test_diagnostics(&tally, executable, directory);
        check_units_test_tape(&tally, executable, directory);
        check_units_test_tape_links(&tally, executable, directory);
        check_units_test_fatals(&tally, executable, directory);
        check_units_test_preprocessed(&tally, executable, directory);
        check_units_test_root_image(&tally, executable, directory);
        check_units_test_refusals(&tally, executable, directory);
        check_units_test_merge(&tally, executable, directory);
        check_units_test_selectany(&tally, executable, clang, directory);
        check_units_test_bounds(&tally, executable, directory);
        check_units_test_merge_lease(&tally);
        check_units_test_shared(&tally, executable, directory);
        check_units_test_memory(&tally, executable, directory);
#if BUSTER_SANITIZER_RESOURCES
        // The detectors map shadow of their own, whose high-water mark the parent's VmPeak keeps above its VmSize: a
        // probe inherits that peak, which hides the growth a limit would fail at, and a limit below the shadow stops
        // the detector at its start. The plain builds, whose peak is the run's own, check every reservation's failure.
        printf("  reservations: not failed in turn under a sanitizer, whose shadow grows the address space\n");
#else
        check_units_test_limits_finish(&tally, &limits, directory);
#endif
        check_units_test_jobserver(&tally, executable, directory);
        check_units_test_unstarted(&tally, executable, directory);
        check_units_test_corpus_harness(&tally, executable, directory);
        check_units_test_benchmark(&tally, executable, directory);
    }
    if (made && !keep && tally.failures == 0)
    {
        char* remove[] = { "rm", "-rf", directory, NULL };
        check_units_test_run("/", remove, "/dev/null", "/dev/null", false);
    }
    else if (made)
    {
        printf("  kept %s\n", directory);
    }
    printf("check units: %llu checks, %llu failures\n", (unsigned long long)tally.checks, (unsigned long long)tally.failures);
    if (had_no_tape)
    {
        setenv("BUSTER_NO_TAPE", saved_no_tape, 1);
    }
    else
    {
        unsetenv("BUSTER_NO_TAPE");
    }
    return tally.failures == 0 ? 0 : 1;
}
