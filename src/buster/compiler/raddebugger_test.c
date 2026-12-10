// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// test-raddebugger (#3880): the RAD Debugger's Linux programs, built by this compiler, against the same programs built
// by clang.
//
//   build/compiler test-raddebugger --clang PATH --tree DIR [--builds LIST] [--directory DIR] [--keep]
//
// --tree's DIR is the RAD Debugger's tree at the commit tools/ci/fetch-raddebugger.sh fetches (the one the tape path's
// RAD work was checked against, #3743), whose generated sources are checked in. Its five Linux unity units (metagen's,
// raddbg_server's, radbin's, radlink's and raddbg's) are compiled each to an object with build.sh's debug options (-O0
// -g, its definitions and search directories, and raddbg's icon and FreeType's flags from pkg-config) but its -W
// options, which every build replaces by -w, and linked by clang as build.sh links them: with BLAKE3's assembly, which
// clang assembles once for every build, -latomic, -lpthread -lm -lrt -ldl, and for raddbg X11, Xext, Xfixes, Xrandr, GL,
// EGL and FreeType (pkg-config's). clang -O0 (--clang) builds the reference; --builds names the others, a
// comma-separated list of `tier0` (-c --no-tape), `tier1` (-c --no-tape --tier1) and `tape` (-c --tape, which -g
// needs), `tape` by default. The CI comparison requests all three. Each build compiles its units at once. The tape path's build checks
// each object's .comment for the tape marker. For a unit the path leaves, the failure line gives the reason from
// BUSTER_TEST_TAPE_BAILS. It compiles each unit by `-c --tape-pipe` too (#3743, sqlite_test_piped), whose object must be
// --tape's byte for byte, compiled again where the two compiles read other clocks (rad_test_pipe_same); its line says
// whether those compiles piped. Each build then runs, in order:
// - metagen over a copy of the tree's sources without their generated files, from its build directory, where build.sh
//   runs it (it finds the sources from its own path: a copy of each build's program is run there, and removed after
//   the run): the generated files it writes are compared;
// - radbin --rdi of clang's radbin, raddbg_server and raddbg (DWARF to RAD's debug information), and --breakpad of
//   raddbg_server;
// - raddbg --bin --rdi of raddbg_server (the debugger's own copy of the converters; no window is opened);
// - radlink /BREPRO of a Windows program of seven objects that clang compiles for x86_64-pc-windows-msvc with CodeView
//   from C this command writes (rad_test_windows): its PE, PDB and RDI; and radbin --rdi of clang's PDB.
// Every run of a command happens in the same directory, DIR/run, with HOME there too (metagen and radlink print the
// directory they work in): a copy of its inputs, its standard input /dev/null, its standard output and errors into one
// file. Each build's run must have clang's build's exit status and output, and leave the same files, byte for byte
// (diff -r); clang's run must have exited 0 and written the run's own outputs, so that two failures don't agree.
// Every run that writes an RDI is pinned to one worker (--thread_count:1 for radbin and raddbg's --bin, which is
// radbin's entry point; /RAD_WORKERS:1 for radlink): at their default the count is the processor count
// (get_nprocs(), linux_base.c) and the RDI's lane-numbered records differ with it, and with the lanes' finish order
// where they truly run in parallel, whoever built the program (#4468: the same clang radbin's RDI at 4, 16 and 96
// faked processors is three files, stable at one thread (--breakpad's bytes never move)). One thread numbers the
// records in sequence, so the bytes compare what the builds decide. radlink's threads still make two things no
// build decides: the order of its printed lines, compared sorted, and its PDB's numbers for its modules' streams,
// so the PDB is compared as clang's build's radbin --rdi of it, made in the run's
// directory after each build's link (its PE and RDI are compared as they are). A
// compile, a link or a run has 600 s, 600 s or 120 s. DIR is a new directory under --directory ($TMPDIR, or /tmp),
// removed at the end unless --keep or a failure; each compile's errors are in DIR/BUILD/NAME.log, printed on a failure.
//
// Layout: rad_test_start and rad_test_finish (a process in the background), rad_test_flags (pkg-config's words),
// rad_test_windows (the Windows fixture), rad_test_build (one build's programs), rad_test_inputs and rad_test_check (a
// run by every build, against the reference), run_raddebugger_tests (the command). The processes, paths and the tape
// path's .comment are test-sqlite's helpers (sqlite_test.c, in this unit before this file).

#define BUSTER_RAD_TEST_BUILDS 4
#define BUSTER_RAD_TEST_PROGRAMS 5
#define BUSTER_RAD_TEST_ARGUMENTS 64
#define BUSTER_RAD_TEST_FLAG_WORDS 24
#define BUSTER_RAD_TEST_COMPILE_SECONDS 600
#define BUSTER_RAD_TEST_RUN_SECONDS 120

typedef enum RadTestBuild
{
    RAD_TEST_CLANG,
    RAD_TEST_TIER0,
    RAD_TEST_TIER1,
    RAD_TEST_TAPE,
} RadTestBuild;

static const char* const rad_test_build_names[BUSTER_RAD_TEST_BUILDS] = {
    "clang -O0",
    "Tier 0",
    "--tier1",
    "--tape",
};

// Each build's name in --builds and its directory's.
static const char* const rad_test_build_files[BUSTER_RAD_TEST_BUILDS] = {
    "clang",
    "tier0",
    "tier1",
    "tape",
};

typedef enum RadTestProgramIndex
{
    RAD_TEST_METAGEN,
    RAD_TEST_SERVER,
    RAD_TEST_RADBIN,
    RAD_TEST_RADLINK,
    RAD_TEST_RADDBG,
} RadTestProgramIndex;

typedef struct RadTestProgram RadTestProgram;
struct RadTestProgram
{
    const char* unit;   // under the tree's src/
    const char* name;   // the program, build.sh's name for it
};

static const RadTestProgram rad_test_programs[BUSTER_RAD_TEST_PROGRAMS] = {
    [RAD_TEST_METAGEN] = { .unit = "metagen/metagen_main.c", .name = "metagen" },
    [RAD_TEST_SERVER] = { .unit = "raddbg_server/raddbg_server_main.c", .name = "raddbg_server" },
    [RAD_TEST_RADBIN] = { .unit = "radbin/radbin_main.c", .name = "radbin" },
    [RAD_TEST_RADLINK] = { .unit = "linker/lnk.c", .name = "radlink" },
    [RAD_TEST_RADDBG] = { .unit = "raddbg/raddbg_main.c", .name = "raddbg" },
};

// build.sh's debug options (cc_debug, cc_common) but its -W options, which -w replaces: the path takes no -W option
// but -w, and an output doesn't depend on a warning. build.sh's git hash definitions are the pinned commit's.
static const char* const rad_test_options[] = {
    "-O0",
    "-g",
    "-DBUILD_DEBUG=1",
    "-mcx16",
    "-D_GNU_SOURCE",
    "-D_USE_MATH_DEFINES",
    "-Dstrdup=_strdup",
    "-Dgnu_printf=printf",
    "-DBUILD_GIT_HASH=\"5b0d5f6\"",
    "-DBUILD_GIT_HASH_FULL=5b0d5f67a46af5fffa52322e95a116dabf393103",
    "-w",
};

#define BUSTER_RAD_TEST_OPTIONS (sizeof(rad_test_options) / sizeof(rad_test_options[0]))

// BLAKE3's assembly, which build.sh assembles into blake3.a.
static const char* const rad_test_blake3[] = {
    "sse2",
    "sse41",
    "avx2",
    "avx512",
};

#define BUSTER_RAD_TEST_BLAKE3 (sizeof(rad_test_blake3) / sizeof(rad_test_blake3[0]))

// The Windows program's objects (rad_test_windows): five of generated functions, its entry and its support.
#define BUSTER_RAD_TEST_WINDOWS_UNITS 5
#define BUSTER_RAD_TEST_WINDOWS_FUNCTIONS 48
#define BUSTER_RAD_TEST_WINDOWS_OBJECTS (BUSTER_RAD_TEST_WINDOWS_UNITS + 2)

// What a run's directory starts with.
typedef enum RadTestInputs
{
    RAD_TEST_INPUT_SOURCES,   // the tree's src without its generated files, and an empty build directory
    RAD_TEST_INPUT_PROGRAM,   // clang's build of the program `input` names
    RAD_TEST_INPUT_WINDOWS,   // the Windows program's objects
    RAD_TEST_INPUT_PDB,       // the radlink run's PE and PDB, from clang's build
} RadTestInputs;

typedef struct RadTestRun RadTestRun;
struct RadTestRun
{
    const char* name;            // what the lines call it
    const char* slug;            // its results' directory
    uint32_t program;            // RadTestProgramIndex
    uint32_t inputs;             // RadTestInputs
    const char* input;           // RAD_TEST_INPUT_PROGRAM's program
    const char* directory;       // where it runs under the run's directory, or NULL for there
    bool beside;                 // the program runs as a copy in that directory (removed after the run)
    bool unordered;              // its threads print lines in the order they finish: its outputs' lines are compared sorted
    const char* converted;       // a file whose bytes change from run to run of one build: compared as the reference
                                 // build's radbin --rdi of it, NAME.rdi, made in the run's directory (diff -r skips NAME)
    const char* arguments[16];   // NULL-ended; RAD_TEST_INPUT_WINDOWS's runs get the objects' names after these
    const char* outputs[5];      // files clang's run must write, NULL-ended
};

static const RadTestRun rad_test_runs[] = {
    {
        .name = "metagen",
        .slug = "metagen",
        .program = RAD_TEST_METAGEN,
        .inputs = RAD_TEST_INPUT_SOURCES,
        .directory = "build",
        .beside = true,
        .outputs = { "src/raddbg/generated/raddbg.meta.h", "src/codeview/generated/codeview.meta.h", NULL },
    },
    {
        .name = "radbin --rdi radbin",
        .slug = "rdi-radbin",
        .program = RAD_TEST_RADBIN,
        .inputs = RAD_TEST_INPUT_PROGRAM,
        .input = "radbin",
        .arguments = { "--rdi", "radbin", "--out:radbin.rdi", "--thread_count:1", NULL },
        .outputs = { "radbin.rdi", NULL },
    },
    {
        .name = "radbin --rdi raddbg_server",
        .slug = "rdi-raddbg_server",
        .program = RAD_TEST_RADBIN,
        .inputs = RAD_TEST_INPUT_PROGRAM,
        .input = "raddbg_server",
        .arguments = { "--rdi", "raddbg_server", "--out:raddbg_server.rdi", "--thread_count:1", NULL },
        .outputs = { "raddbg_server.rdi", NULL },
    },
    {
        .name = "radbin --rdi raddbg",
        .slug = "rdi-raddbg",
        .program = RAD_TEST_RADBIN,
        .inputs = RAD_TEST_INPUT_PROGRAM,
        .input = "raddbg",
        .arguments = { "--rdi", "raddbg", "--out:raddbg.rdi", "--thread_count:1", NULL },
        .outputs = { "raddbg.rdi", NULL },
    },
    {
        .name = "radbin --breakpad raddbg_server",
        .slug = "breakpad-raddbg_server",
        .program = RAD_TEST_RADBIN,
        .inputs = RAD_TEST_INPUT_PROGRAM,
        .input = "raddbg_server",
        .arguments = { "--breakpad", "raddbg_server", "--out:raddbg_server.sym", "--thread_count:1", NULL },
        .outputs = { "raddbg_server.sym", NULL },
    },
    {
        .name = "raddbg --bin --rdi raddbg_server",
        .slug = "bin-rdi-raddbg_server",
        .program = RAD_TEST_RADDBG,
        .inputs = RAD_TEST_INPUT_PROGRAM,
        .input = "raddbg_server",
        .arguments = { "--bin", "--rdi", "raddbg_server", "--out:raddbg_server.rdi", "--thread_count:1", NULL },
        .outputs = { "raddbg_server.rdi", NULL },
    },
    {
        // (radlink reads an argument that starts with a slash as an option: the objects are named from the directory.
        // /RAD_WORKERS:1 pins its pool to one worker, as every RDI run above is pinned. Its threads still write the
        // PDB and print their lines in the order they finish, and the PDB numbers its modules' streams so: two runs
        // of one build differ there under load, the buster#3880 merge queue's ASan row found. The PE and the RDI are
        // the same bytes every time.)
        .name = "radlink /BREPRO of the Windows program",
        .slug = "radlink",
        .program = RAD_TEST_RADLINK,
        .inputs = RAD_TEST_INPUT_WINDOWS,
        .unordered = true,
        .converted = "windows.pdb",
        .arguments = { "/BREPRO", "/NODEFAULTLIB", "/ENTRY:mainCRTStartup", "/SUBSYSTEM:CONSOLE", "/DEBUG:FULL", "/RAD_DEBUG", "/RAD_WORKERS:1", "/OUT:windows.exe", NULL },
        .outputs = { "windows.exe", "windows.pdb", "windows.rdi", "windows.pdb.rdi", NULL },
    },
    {
        .name = "radbin --rdi of radlink's PDB",
        .slug = "rdi-pdb",
        .program = RAD_TEST_RADBIN,
        .inputs = RAD_TEST_INPUT_PDB,
        .arguments = { "--rdi", "windows.pdb", "--out:pdb.rdi", "--thread_count:1", NULL },
        .outputs = { "pdb.rdi", NULL },
    },
};

#define BUSTER_RAD_TEST_RUNS (sizeof(rad_test_runs) / sizeof(rad_test_runs[0]))

typedef struct RadTest RadTest;
struct RadTest
{
    const char* clang;
    char tree[PATH_MAX];
    char directory[PATH_MAX];
    bool builds[BUSTER_RAD_TEST_BUILDS];
    // pkg-config's words: raddbg's compile flags (FreeType's) and its libraries.
    char* graphical_flags[BUSTER_RAD_TEST_FLAG_WORDS];
    uint32_t graphical_flag_count;
    char* graphical_libraries[BUSTER_RAD_TEST_FLAG_WORDS];
    uint32_t graphical_library_count;
};

// Starts argv (argv[0] looked up in PATH) in the background, its standard input /dev/null and its standard output and
// errors into `output`, with `environment` (null: none) set, for at most `seconds` (an alarm, which execve keeps).
// Returns its process, or -1.
static pid_t rad_test_start(char* const* argv, const char* output, const char* environment, uint32_t seconds)
{
    const pid_t child = fork();
    if (child == 0)
    {
        if (environment != NULL)
        {
            putenv((char*)environment);
        }
        alarm(seconds);
        const int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
        const int out = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (null != -1 && out != -1 && dup2(null, STDIN_FILENO) != -1 && dup2(out, STDOUT_FILENO) != -1 && dup2(out, STDERR_FILENO) != -1)
        {
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    return child;
}

// The exit status of a process rad_test_start started: 128 and the signal's number for one a signal ended, or -1.
static int rad_test_finish(pid_t child)
{
    int status = 0;
    const bool waited = child != -1 && waitpid(child, &status, 0) == child;
    int result = -1;
    if (waited && WIFEXITED(status))
    {
        result = WEXITSTATUS(status);
    }
    else if (waited && WIFSIGNALED(status))
    {
        result = 128 + WTERMSIG(status);
    }
    return result;
}

// Formats into `path`, PATH_MAX bytes, from three strings; false if it doesn't fit (sqlite_test_path takes two).
static bool rad_test_path(char* path, const char* format, const char* a, const char* b, const char* c)
{
    const int length = snprintf(path, PATH_MAX, format, a, b, c);
    return length > 0 && length < PATH_MAX;
}

// pkg-config's words for `arguments` (its options and modules) into `words` (BUSTER_RAD_TEST_FLAG_WORDS), each in the
// arena. Returns how many, or -1 if pkg-config failed or printed too many.
static int32_t rad_test_flags(Arena* arena, RadTest* t, char** arguments, const char* name, char** words)
{
    char output[PATH_MAX];
    const bool named = sqlite_test_path(output, "%s/pkg-config-%s.txt", t->directory, name);
    const int status = named ? sqlite_test_spawn_with(arguments, NULL, output, NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) : -1;
    char* text = status == 0 ? measure_compile_read(arena, output) : NULL;
    int32_t count = text != NULL ? 0 : -1;
    char* saved = NULL;
    char* word = text != NULL ? strtok_r(text, " \t\n", &saved) : NULL;
    while (word != NULL && count >= 0)
    {
        if (count < BUSTER_RAD_TEST_FLAG_WORDS)
        {
            words[count] = word;
            count += 1;
        }
        else
        {
            count = -1;
        }
        word = strtok_r(NULL, " \t\n", &saved);
    }
    if (count < 0)
    {
        const char* printed = named ? measure_compile_read(arena, output) : NULL;
        printf("test-raddebugger: pkg-config's %s for raddbg (X11, Xext, Xfixes, Xrandr, GL, EGL and FreeType's development packages): FAILED (status %d)\n%s", name, status,
               printed != NULL ? printed : "");
    }
    return count;
}

// Appends formatted text to `buffer` (`capacity` bytes, `*length` used). Returns whether it fit.
static bool rad_test_append(char* buffer, uint64_t capacity, uint64_t* length, const char* format, ...) __attribute__((format(printf, 4, 5)));
static bool rad_test_append(char* buffer, uint64_t capacity, uint64_t* length, const char* format, ...)
{
    va_list list;
    va_start(list, format);
    const int written = *length < capacity ? vsnprintf(buffer + *length, capacity - *length, format, list) : -1;
    va_end(list);
    const bool fit = written >= 0 && *length + (uint64_t)written < capacity;
    *length += fit ? (uint64_t)written : 0;
    return fit;
}

// Writes `length` bytes to a new file at `path`. Returns whether it wrote them all.
static bool rad_test_write(const char* path, const char* text, uint64_t length)
{
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const bool written = file != -1 && write(file, text, length) == (ssize_t)length;
    if (file != -1)
    {
        close(file);
    }
    return written;
}

// The Windows program's object `u`'s name, without its extension: w0 to w4, wmain, wsupport.
static void rad_test_windows_name(char name[16], uint32_t u)
{
    if (u < BUSTER_RAD_TEST_WINDOWS_UNITS)
    {
        snprintf(name, 16, "w%u", u);
    }
    else
    {
        snprintf(name, 16, "%s", u == BUSTER_RAD_TEST_WINDOWS_UNITS ? "wmain" : "wsupport");
    }
}

// The Windows program radlink links, written into DIR/windows as C and compiled there by clang for
// x86_64-pc-windows-msvc, -O0 with CodeView, into w0.obj to w4.obj, wmain.obj and wsupport.obj. Each of w0.c to w4.c has
// a record type, a table of strings and 48 functions that use them and call nothing, and one function that calls them
// all; wmain.c's entry calls those, and wsupport.c has what clang's code for them asks of a C runtime the link doesn't
// have (memset, for a record's zero initializer, and _fltused, for floating point). Original to this command; nothing of
// it runs. Returns whether the seven objects were made.
static bool rad_test_windows(Arena* arena, RadTest* t)
{
    char directory[PATH_MAX];
    bool ok = sqlite_test_path(directory, "%s/%s", t->directory, "windows") && mkdir(directory, 0755) == 0;
    const uint64_t capacity = UINT64_C(1) << 20;
    const uint64_t mark = arena->length;
    char* text = BUSTER_ARENA_PUSH_ARRAY(arena, char, capacity);
    ok = ok && text != NULL;
    for (uint32_t u = 0; ok && u < BUSTER_RAD_TEST_WINDOWS_OBJECTS; u += 1)
    {
        uint64_t length = 0;
        char name[16];
        rad_test_windows_name(name, u);
        if (u < BUSTER_RAD_TEST_WINDOWS_UNITS)
        {
            ok = rad_test_append(text, capacity, &length, "struct Item%u\n{\n    int count;\n    long long total;\n    double scale;\n    char label[16];\n    struct Item%u* next;\n};\n", u, u);
            ok = ok && rad_test_append(text, capacity, &length, "static const char* const names%u[32] = {", u);
            for (uint32_t s = 0; ok && s < 32u; s += 1)
            {
                ok = rad_test_append(text, capacity, &length, " \"n%u_%u\",", u, s);
            }
            ok = ok && rad_test_append(text, capacity, &length, " };\n");
            for (uint32_t f = 0; ok && f < BUSTER_RAD_TEST_WINDOWS_FUNCTIONS; f += 1)
            {
                ok = rad_test_append(text, capacity, &length,
                                     "int step%u_%u(int x, struct Item%u* item)\n{\n    int r = x * %u;\n    if (item)\n    {\n        item->count += r;\n"
                                     "        item->scale = (double)item->total * 0.25 + x;\n    }\n    for (int k = 0; k < (x & 7); k += 1)\n    {\n"
                                     "        r ^= (int)names%u[(x + k) & 31][1] + k;\n    }\n    return r + %u;\n}\n",
                                     u, f, u, (u * 31u + f * 7u) % 97u + 1u, u, f);
            }
            ok = ok && rad_test_append(text, capacity, &length, "int chain%u(int x)\n{\n    struct Item%u item = { 0 };\n    int t = 0;\n", u, u);
            for (uint32_t f = 0; ok && f < BUSTER_RAD_TEST_WINDOWS_FUNCTIONS; f += 1)
            {
                ok = rad_test_append(text, capacity, &length, "    t += step%u_%u(x + %u, &item);\n", u, f, f);
            }
            ok = ok && rad_test_append(text, capacity, &length, "    return t + item.count;\n}\n");
        }
        else if (u == BUSTER_RAD_TEST_WINDOWS_UNITS)
        {
            for (uint32_t c = 0; ok && c < BUSTER_RAD_TEST_WINDOWS_UNITS; c += 1)
            {
                ok = rad_test_append(text, capacity, &length, "int chain%u(int x);\n", c);
            }
            ok = ok && rad_test_append(text, capacity, &length, "int mainCRTStartup(void)\n{\n    int t = 0;\n");
            for (uint32_t c = 0; ok && c < BUSTER_RAD_TEST_WINDOWS_UNITS; c += 1)
            {
                ok = rad_test_append(text, capacity, &length, "    t += chain%u(t);\n", c);
            }
            ok = ok && rad_test_append(text, capacity, &length, "    return t & 0xff;\n}\n");
        }
        else
        {
            ok = rad_test_append(text, capacity, &length,
                                 "int _fltused = 0;\nvoid* memset(void* destination, int value, unsigned long long count)\n{\n"
                                 "    unsigned char* p = destination;\n    while (count != 0)\n    {\n        *p = (unsigned char)value;\n"
                                 "        p += 1;\n        count -= 1;\n    }\n    return destination;\n}\n");
        }
        char source[PATH_MAX];
        char object[PATH_MAX];
        char log[PATH_MAX];
        ok = ok && sqlite_test_path(source, "%s/%s.c", directory, name) && sqlite_test_path(object, "%s/%s.obj", directory, name) &&
             sqlite_test_path(log, "%s/%s.log", directory, name) && rad_test_write(source, text, length);
        char* arguments[] = { (char*)t->clang, "--target=x86_64-pc-windows-msvc", "-c", "-O0", "-g", "-gcodeview", "-fno-builtin", "-fno-stack-protector", "-w", source, "-o", object, NULL };
        const int status = ok ? sqlite_test_spawn_with(arguments, NULL, log, NULL, NULL, BUSTER_RAD_TEST_COMPILE_SECONDS) : -1;
        if (ok && status != 0)
        {
            const char* printed = measure_compile_read(arena, log);
            printf("test-raddebugger: clang's %s.obj for x86_64-pc-windows-msvc: FAILED (status %d)\n%s", name, status, printed != NULL ? printed : "");
        }
        ok = ok && status == 0;
    }
    arena_pop_to(arena, mark);
    printf("test-raddebugger: the Windows program's %u objects: %s\n", (uint32_t)BUSTER_RAD_TEST_WINDOWS_OBJECTS, ok ? "compiled" : "FAILED");
    return ok;
}

// The first line's reason in a BUSTER_TEST_TAPE_BAILS file (reason, a tab, the unit's path), into `reason`
// (`capacity` bytes); empty where it has none.
static void rad_test_bail_reason(Arena* arena, const char* path, char* reason, uint64_t capacity)
{
    const uint64_t mark = arena->length;
    const char* text = measure_compile_read(arena, path);
    uint64_t length = 0;
    while (text != NULL && text[length] != 0 && text[length] != '\t' && text[length] != '\n' && length + 1 < capacity)
    {
        reason[length] = text[length];
        length += 1;
    }
    reason[length] = 0;
    arena_pop_to(arena, mark);
}

// The pipe's check's files of one unit (rad_test_build): the --tape object, the --tape-pipe one, its compile's output and
// its BUSTER_TEST_TAPE_PIPED setting, and the --tape object and output of a compile again.
typedef struct RadTestPipe RadTestPipe;
struct RadTestPipe
{
    char object[PATH_MAX];
    char piped[PATH_MAX];
    char log[PATH_MAX];
    char windows[PATH_MAX];
    char setting[PATH_MAX + 32];
    char again[PATH_MAX];
    char again_log[PATH_MAX];
};

// The most distinct strings a compile's clock leaves in an object that rad_test_stamps keeps, and the pipe's check's
// compiles again where two compiles' clocks differed.
#define BUSTER_RAD_TEST_STAMPS 8
#define BUSTER_RAD_TEST_CLOCK_TRIES 3

static inline bool rad_test_digit(char c)
{
    return c >= '0' && c <= '9';
}

// The strings a compile's clock leaves in the object at `path`, __TIME__'s ("hh:mm:ss") and __DATE__'s ("Mmm dd
// yyyy"), each distinct one once, into `stamps`. Returns how many: one more than BUSTER_RAD_TEST_STAMPS where there are
// more. (A byte at a time: it reads an object only after the pipe's check found it differ.)
static uint32_t rad_test_stamps(Arena* arena, const char* path, char stamps[BUSTER_RAD_TEST_STAMPS][12])
{
    const uint64_t mark = arena->length;
    struct stat status;
    const char* bytes = stat(path, &status) == 0 ? measure_compile_read(arena, path) : NULL;
    const uint64_t size = bytes != NULL ? (uint64_t)status.st_size : 0;
    uint32_t count = 0;
    for (uint64_t i = 0; i + 11 <= size && count <= BUSTER_RAD_TEST_STAMPS; i += 1)
    {
        const char* const c = bytes + i;
        const bool time = rad_test_digit(c[0]) && rad_test_digit(c[1]) && c[2] == ':' && rad_test_digit(c[3]) && rad_test_digit(c[4]) && c[5] == ':' &&
                          rad_test_digit(c[6]) && rad_test_digit(c[7]);
        const bool date = c[0] >= 'A' && c[0] <= 'Z' && c[1] >= 'a' && c[1] <= 'z' && c[2] >= 'a' && c[2] <= 'z' && c[3] == ' ' && (c[4] == ' ' || rad_test_digit(c[4])) &&
                          rad_test_digit(c[5]) && c[6] == ' ' && rad_test_digit(c[7]) && rad_test_digit(c[8]) && rad_test_digit(c[9]) && rad_test_digit(c[10]);
        char stamp[12] = { 0 };
        memcpy(stamp, c, time ? 8u : date ? 11u : 0u);
        bool known = !time && !date;
        for (uint32_t k = 0; !known && k < count; k += 1)
        {
            known = memcmp(stamps[k], stamp, sizeof(stamp)) == 0;
        }
        if (!known && count < BUSTER_RAD_TEST_STAMPS)
        {
            memcpy(stamps[count], stamp, sizeof(stamp));
        }
        count += !known;
    }
    arena_pop_to(arena, mark);
    return count;
}

// Whether the compiles of the objects at `a` and `b` read the same clock: the same strings of it in both.
static bool rad_test_same_clock(Arena* arena, const char* a, const char* b)
{
    char first[BUSTER_RAD_TEST_STAMPS][12];
    char second[BUSTER_RAD_TEST_STAMPS][12];
    const uint32_t count = rad_test_stamps(arena, a, first);
    bool same = count <= BUSTER_RAD_TEST_STAMPS && rad_test_stamps(arena, b, second) == count;
    for (uint32_t i = 0; same && i < count; i += 1)
    {
        bool found = false;
        for (uint32_t k = 0; k < count; k += 1)
        {
            found = found || memcmp(first[i], second[k], sizeof(first[i])) == 0;
        }
        same = found;
    }
    return same;
}

// The pipe's check of one unit (sqlite_test_piped): whether its --tape-pipe object (`piped`, by `pipe_arguments`) is its
// --tape object (`object`), byte for byte. lnk.c embeds __TIME__ and every unit __DATE__, and the path's string
// merging keeps one copy or two of another string depending on them, so two compiles a second apart differ by more than
// the stamps. Where the objects differ and so do their clocks, both are compiled again at once, --tape's into `again`
// (`tape_arguments` with that output, at `output`), at most BUSTER_RAD_TEST_CLOCK_TRIES times: objects of one clock
// that differ are the pipe's failure. `*tries` receives how many times they were compiled again.
static bool rad_test_pipe_same(Arena* arena, char** tape_arguments, uint32_t output, char** pipe_arguments, const RadTestPipe* pipe, uint32_t* tries)
{
    bool same = measure_compile_same(arena, pipe->object, pipe->piped);
    bool clocks = !same && !rad_test_same_clock(arena, pipe->object, pipe->piped);
    char* const object = tape_arguments[output];
    tape_arguments[output] = (char*)pipe->again;
    *tries = 0;
    while (!same && clocks && *tries < BUSTER_RAD_TEST_CLOCK_TRIES)
    {
        // The pipe's log says the last compile's windows alone (the driver appends a line a compile).
        unlink(pipe->windows);
        const pid_t tape = rad_test_start(tape_arguments, pipe->again_log, NULL, BUSTER_RAD_TEST_COMPILE_SECONDS);
        const pid_t piped = rad_test_start(pipe_arguments, pipe->log, pipe->setting, BUSTER_RAD_TEST_COMPILE_SECONDS);
        const int tape_status = rad_test_finish(tape);
        const int piped_status = rad_test_finish(piped);
        const bool compiled = tape_status == 0 && piped_status == 0;
        same = compiled && measure_compile_same(arena, pipe->again, pipe->piped);
        clocks = compiled && !same && !rad_test_same_clock(arena, pipe->again, pipe->piped);
        *tries += 1;
    }
    tape_arguments[output] = object;
    return same;
}

// Builds build `b`'s programs into DIR/BUILD/NAME: its five units compiled at once into DIR/BUILD/NAME.o (each's errors
// in DIR/BUILD/NAME.log), the tape path's checked to be that path's objects, then each linked by clang. The tape path's
// build compiles each unit by `-c --tape-pipe` too, at the same time, into DIR/BUILD/NAME.pipe.o, which must be the same
// bytes (rad_test_pipe_same). Returns whether every program was built.
static bool rad_test_build(Arena* arena, RadTest* t, uint32_t b, char blake3[BUSTER_RAD_TEST_BLAKE3][PATH_MAX])
{
    char build[PATH_MAX];
    char include_src[PATH_MAX + 2];
    char include_local[PATH_MAX + 2];
    bool ok = sqlite_test_path(build, "%s/%s", t->directory, rad_test_build_files[b]) && mkdir(build, 0755) == 0 &&
              snprintf(include_src, sizeof(include_src), "-I%s/src/", t->tree) < (int)sizeof(include_src) &&
              snprintf(include_local, sizeof(include_local), "-I%s/local/", t->tree) < (int)sizeof(include_local);
    char sources[BUSTER_RAD_TEST_PROGRAMS][PATH_MAX];
    char objects[BUSTER_RAD_TEST_PROGRAMS][PATH_MAX];
    char logs[BUSTER_RAD_TEST_PROGRAMS][PATH_MAX];
    char bails[BUSTER_RAD_TEST_PROGRAMS][PATH_MAX];
    char bail_settings[BUSTER_RAD_TEST_PROGRAMS][PATH_MAX + 32];
    pid_t compiles[BUSTER_RAD_TEST_PROGRAMS];
    // The pipe's check's (the tape path's build alone): each unit's compile by --tape-pipe beside its --tape one.
    RadTestPipe* const pipes = b == RAD_TEST_TAPE ? BUSTER_ARENA_PUSH_ARRAY(arena, RadTestPipe, BUSTER_RAD_TEST_PROGRAMS) : NULL;
    char* tape_arguments[BUSTER_RAD_TEST_PROGRAMS][BUSTER_RAD_TEST_ARGUMENTS + 1];
    char* pipe_arguments[BUSTER_RAD_TEST_PROGRAMS][BUSTER_RAD_TEST_ARGUMENTS + 2];
    uint32_t outputs[BUSTER_RAD_TEST_PROGRAMS];
    pid_t piped_compiles[BUSTER_RAD_TEST_PROGRAMS];
    char fault[256];
    const char* const fault_option = sqlite_test_pipe_fault(fault, sizeof(fault));
    ok = ok && (b != RAD_TEST_TAPE || pipes != NULL);
    for (uint32_t p = 0; p < BUSTER_RAD_TEST_PROGRAMS; p += 1)
    {
        const char* const name = rad_test_programs[p].name;
        ok = ok && sqlite_test_path(sources[p], "%s/src/%s", t->tree, rad_test_programs[p].unit) && sqlite_test_path(objects[p], "%s/%s.o", build, name) &&
             sqlite_test_path(logs[p], "%s/%s.log", build, name) && sqlite_test_path(bails[p], "%s/%s.bails", build, name) &&
             snprintf(bail_settings[p], sizeof(bail_settings[p]), "BUSTER_TEST_TAPE_BAILS=%s", bails[p]) < (int)sizeof(bail_settings[p]);
        RadTestPipe* const pipe = pipes != NULL ? pipes + p : NULL;
        ok = ok && (pipe == NULL || (sqlite_test_path(pipe->object, "%s/%s.o", build, name) && sqlite_test_path(pipe->piped, "%s/%s.pipe.o", build, name) &&
                                     sqlite_test_path(pipe->log, "%s/%s.pipe.log", build, name) && sqlite_test_path(pipe->windows, "%s/%s.pipe.windows", build, name) &&
                                     sqlite_test_path(pipe->again, "%s/%s.again.o", build, name) && sqlite_test_path(pipe->again_log, "%s/%s.again.log", build, name) &&
                                     snprintf(pipe->setting, sizeof(pipe->setting), "BUSTER_TEST_TAPE_PIPED=%s", pipe->windows) < (int)sizeof(pipe->setting)));
        char** const arguments = tape_arguments[p];
        uint32_t count = 0;
        arguments[count++] = b == RAD_TEST_CLANG ? (char*)t->clang : "/proc/self/exe";
        arguments[count++] = "-c";
        if (b == RAD_TEST_TIER0 || b == RAD_TEST_TIER1)
        {
            arguments[count++] = "--no-tape";
        }
        if (b == RAD_TEST_TIER1)
        {
            arguments[count++] = "--tier1";
        }
        const uint32_t mode = count;
        if (b == RAD_TEST_TAPE)
        {
            arguments[count++] = "--tape";
        }
        for (uint32_t o = 0; o < BUSTER_RAD_TEST_OPTIONS; o += 1)
        {
            arguments[count++] = (char*)rad_test_options[o];
        }
        arguments[count++] = include_src;
        arguments[count++] = include_local;
        if (p == RAD_TEST_RADDBG)
        {
            // build.sh's cc_icon and cc_font_provider, raddbg's alone.
            arguments[count++] = "-DLNX_WM_ICON=1";
            for (uint32_t w = 0; w < t->graphical_flag_count; w += 1)
            {
                arguments[count++] = t->graphical_flags[w];
            }
        }
        arguments[count++] = sources[p];
        arguments[count++] = "-o";
        outputs[p] = count;
        arguments[count++] = objects[p];
        arguments[count] = NULL;
        compiles[p] = ok ? rad_test_start(arguments, logs[p], b == RAD_TEST_TAPE ? bail_settings[p] : NULL, BUSTER_RAD_TEST_COMPILE_SECONDS) : -1;
        piped_compiles[p] = -1;
        if (pipe != NULL)
        {
            // The same compile with the front on a thread of its own, at the same time (the clocks rad_test_pipe_same
            // compares are the closer).
            memcpy(pipe_arguments[p], arguments, sizeof(tape_arguments[p]));
            pipe_arguments[p][mode] = "--tape-pipe";
            pipe_arguments[p][outputs[p]] = pipe->piped;
            pipe_arguments[p][count] = (char*)fault_option;
            pipe_arguments[p][count + 1] = NULL;
            piped_compiles[p] = ok ? rad_test_start(pipe_arguments[p], pipe->log, pipe->setting, BUSTER_RAD_TEST_COMPILE_SECONDS) : -1;
        }
    }
    uint32_t compiled = 0;
    for (uint32_t p = 0; p < BUSTER_RAD_TEST_PROGRAMS; p += 1)
    {
        const int status = rad_test_finish(compiles[p]);
        const int piped_status = rad_test_finish(piped_compiles[p]);
        bool unit_ok = status == 0;
        if (b == RAD_TEST_TAPE && compiles[p] != -1)
        {
            // The object must be the tape path's: a unit it leaves is the direct path's or the full pipeline's, whose
            // build is another build's (BUSTER_TEST_TAPE_BAILS names the path's reason).
            char reason[512];
            rad_test_bail_reason(arena, bails[p], reason, sizeof(reason));
            const bool taken = unit_ok && sqlite_test_tape_object(objects[p]);
            const char* const unit = strrchr(rad_test_programs[p].unit, '/') + 1;
            if (taken)
            {
                printf("test-raddebugger: --tape's %s: the tape path's object\n", unit);
            }
            else
            {
                printf("test-raddebugger: --tape's %s: the tape path left it (FAILED: %s; the compile exited %d)\n", unit, reason[0] != 0 ? reason : "its object is another path's", status);
            }
            // The pipe's check, of an object the tape path wrote.
            const bool piped_compiled = piped_status == 0;
            bool pipe_same = !taken;
            if (taken)
            {
                uint32_t tries = 0;
                pipe_same = piped_compiled && rad_test_pipe_same(arena, tape_arguments[p], outputs[p], pipe_arguments[p], pipes + p, &tries);
                SqliteTestPiped piped = { 0 };
                sqlite_test_piped(arena, pipes[p].windows, &piped);
                char words[256];
                char again[96] = "";
                if (tries != 0)
                {
                    snprintf(again, sizeof(again), " (compiled again %u time%s: the clocks __TIME__ and __DATE__ read differed)", tries, tries == 1u ? "" : "s");
                }
                printf("test-raddebugger: --tape-pipe's %s: %s%s, %s\n", unit, pipe_same ? "--tape's object" : piped_compiled ? "another object than --tape's (FAILED)" : "its compile FAILED", again,
                       sqlite_test_piped_words(&piped, words, sizeof(words)));
                if (!piped_compiled)
                {
                    const char* printed = measure_compile_read(arena, pipes[p].log);
                    printf("%s", printed != NULL ? printed : "");
                }
            }
            unit_ok = taken && pipe_same;
        }
        if (status != 0)
        {
            const char* printed = measure_compile_read(arena, logs[p]);
            printf("test-raddebugger: %s's %s: FAILED (status %d)\n%s", rad_test_build_names[b], rad_test_programs[p].unit, status, printed != NULL ? printed : "");
        }
        compiled += unit_ok;
    }
    ok = ok && compiled == BUSTER_RAD_TEST_PROGRAMS;
    // build.sh's link: `-Wl,--start-group OBJECT blake3.a -latomic -Wl,--end-group -lpthread -lm -lrt -ldl`, and raddbg's
    // libraries; BLAKE3's objects themselves, which its dispatch calls every one of, for blake3.a.
    for (uint32_t p = 0; ok && p < BUSTER_RAD_TEST_PROGRAMS; p += 1)
    {
        char program[PATH_MAX];
        char log[PATH_MAX];
        char* arguments[BUSTER_RAD_TEST_ARGUMENTS + 1];
        uint32_t count = 0;
        ok = sqlite_test_path(program, "%s/%s", build, rad_test_programs[p].name) && sqlite_test_path(log, "%s/%s.link.log", build, rad_test_programs[p].name);
        arguments[count++] = (char*)t->clang;
        arguments[count++] = "-Wl,--start-group";
        arguments[count++] = objects[p];
        for (uint32_t a = 0; a < BUSTER_RAD_TEST_BLAKE3; a += 1)
        {
            arguments[count++] = blake3[a];
        }
        arguments[count++] = "-latomic";
        arguments[count++] = "-Wl,--end-group";
        arguments[count++] = "-lpthread";
        arguments[count++] = "-lm";
        arguments[count++] = "-lrt";
        arguments[count++] = "-ldl";
        for (uint32_t w = 0; p == RAD_TEST_RADDBG && w < t->graphical_library_count; w += 1)
        {
            arguments[count++] = t->graphical_libraries[w];
        }
        arguments[count++] = "-o";
        arguments[count++] = program;
        arguments[count] = NULL;
        const int status = ok ? sqlite_test_spawn_with(arguments, NULL, log, NULL, NULL, BUSTER_RAD_TEST_COMPILE_SECONDS) : -1;
        if (ok && status != 0)
        {
            const char* printed = measure_compile_read(arena, log);
            printf("test-raddebugger: %s's %s: its link FAILED (status %d)\n%s", rad_test_build_names[b], rad_test_programs[p].name, status, printed != NULL ? printed : "");
        }
        ok = ok && status == 0;
    }
    printf("test-raddebugger: %s's programs: %s\n", rad_test_build_names[b], ok ? "built" : "FAILED");
    return ok;
}

// Fills run `r`'s inputs' directory, DIR/inputs/SLUG, from which each build's run directory is copied.
static bool rad_test_inputs(RadTest* t, uint32_t r, const char* inputs)
{
    const RadTestRun* const run = &rad_test_runs[r];
    bool ok = mkdir(inputs, 0755) == 0;
    char from[PATH_MAX];
    char to[PATH_MAX];
    if (run->inputs == RAD_TEST_INPUT_SOURCES)
    {
        // The tree's sources without their generated files, which metagen writes again.
        char build[PATH_MAX];
        ok = ok && sqlite_test_path(from, "%s/%s", t->tree, "src") && sqlite_test_path(to, "%s/%s", inputs, "src") && sqlite_test_path(build, "%s/%s", inputs, "build");
        char* copy[] = { "cp", "-R", from, to, NULL };
        char* prune[] = { "find", to, "-path", "*/generated/*", "-type", "f", "-delete", NULL };
        ok = ok && sqlite_test_spawn_with(copy, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0 &&
             sqlite_test_spawn_with(prune, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0 && mkdir(build, 0755) == 0;
    }
    else if (run->inputs == RAD_TEST_INPUT_PROGRAM)
    {
        ok = ok && sqlite_test_path(from, "%s/clang/%s", t->directory, run->input) && sqlite_test_path(to, "%s/%s", inputs, run->input);
        char* copy[] = { "cp", from, to, NULL };
        ok = ok && sqlite_test_spawn_with(copy, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0;
    }
    else if (run->inputs == RAD_TEST_INPUT_WINDOWS)
    {
        for (uint32_t u = 0; ok && u < BUSTER_RAD_TEST_WINDOWS_OBJECTS; u += 1)
        {
            char name[16];
            rad_test_windows_name(name, u);
            ok = sqlite_test_path(from, "%s/windows/%s.obj", t->directory, name) && sqlite_test_path(to, "%s/%s.obj", inputs, name);
            char* copy[] = { "cp", from, to, NULL };
            ok = ok && sqlite_test_spawn_with(copy, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0;
        }
    }
    else
    {
        static const char* const files[] = { "windows.exe", "windows.pdb" };
        for (uint32_t f = 0; ok && f < 2u; f += 1)
        {
            ok = sqlite_test_path(from, "%s/results/radlink-clang/%s", t->directory, files[f]) && sqlite_test_path(to, "%s/%s", inputs, files[f]);
            char* copy[] = { "cp", from, to, NULL };
            ok = ok && sqlite_test_spawn_with(copy, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0;
        }
    }
    return ok;
}

// Orders two lines (qsort's comparison of `char*`s).
static int rad_test_line_order(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// Whether the files `a` and `b` hold the same lines in some order: a program whose threads print as they finish
// prints its lines in an order no build decides (radlink's "File ... written").
static bool rad_test_same_lines(Arena* arena, const char* a, const char* b)
{
    const uint64_t mark = arena->length;
    char* texts[2] = { measure_compile_read(arena, a), measure_compile_read(arena, b) };
    char** lines[2] = { NULL, NULL };
    uint64_t counts[2] = { 0, 0 };
    bool same = texts[0] != NULL && texts[1] != NULL;
    for (uint32_t f = 0; same && f < 2u; f += 1)
    {
        uint64_t newlines = 0;
        for (const char* c = texts[f]; *c != 0; c += 1)
        {
            newlines += *c == '\n';
        }
        lines[f] = BUSTER_ARENA_PUSH_ARRAY(arena, char*, newlines + 1);
        same = lines[f] != NULL;
        char* start = texts[f];
        for (char* c = texts[f]; same && *c != 0; c += 1)
        {
            if (*c == '\n')
            {
                *c = 0;
                lines[f][counts[f]] = start;
                counts[f] += 1;
                start = c + 1;
            }
        }
        if (same && *start != 0)
        {
            lines[f][counts[f]] = start;
            counts[f] += 1;
        }
        if (same)
        {
            qsort(lines[f], counts[f], sizeof(char*), rad_test_line_order);
        }
    }
    same = same && counts[0] == counts[1];
    for (uint64_t i = 0; same && i < counts[0]; i += 1)
    {
        same = strcmp(lines[0][i], lines[1][i]) == 0;
    }
    arena_pop_to(arena, mark);
    return same;
}

// Runs run `r` by every build, each in DIR/run (a copy of its inputs, which then becomes DIR/results/SLUG-BUILD, its
// output DIR/results/SLUG-BUILD.txt), and checks the others' against clang's. Returns whether they agree.
static bool rad_test_check(Arena* arena, RadTest* t, uint32_t r)
{
    const RadTestRun* const run = &rad_test_runs[r];
    char inputs[PATH_MAX];
    char directory[PATH_MAX];
    char home[PATH_MAX + 8];
    char working[PATH_MAX];
    bool ok = sqlite_test_path(inputs, "%s/inputs/%s", t->directory, run->slug) && sqlite_test_path(directory, "%s/%s", t->directory, "run") &&
              snprintf(home, sizeof(home), "HOME=%s", directory) < (int)sizeof(home) &&
              sqlite_test_path(working, "%s/%s", directory, run->directory != NULL ? run->directory : ".") && rad_test_inputs(t, r, inputs);
    char results[BUSTER_RAD_TEST_BUILDS][PATH_MAX];
    char outputs[BUSTER_RAD_TEST_BUILDS][PATH_MAX];
    int statuses[BUSTER_RAD_TEST_BUILDS] = { 0 };
    // run->converted's conversion, by the reference build's radbin, in each build's run directory.
    int conversions[BUSTER_RAD_TEST_BUILDS] = { 0 };
    char converter[PATH_MAX];
    char converted_output[PATH_MAX + 8];
    ok = ok && sqlite_test_path(converter, "%s/clang/%s", t->directory, rad_test_programs[RAD_TEST_RADBIN].name) &&
         snprintf(converted_output, sizeof(converted_output), "--out:%s.rdi", run->converted != NULL ? run->converted : "") < (int)sizeof(converted_output);
    for (uint32_t b = 0; ok && b < BUSTER_RAD_TEST_BUILDS; b += 1)
    {
        if (b == RAD_TEST_CLANG || t->builds[b])
        {
            char built[PATH_MAX];
            char program[PATH_MAX];
            char contents[PATH_MAX];
            ok = rad_test_path(built, "%s/%s/%s", t->directory, rad_test_build_files[b], rad_test_programs[run->program].name) &&
                 (run->beside ? sqlite_test_path(program, "%s/%s", working, rad_test_programs[run->program].name) : sqlite_test_path(program, "%s%s", built, "")) &&
                 rad_test_path(results[b], "%s/results/%s-%s", t->directory, run->slug, rad_test_build_files[b]) &&
                 rad_test_path(outputs[b], "%s/results/%s-%s.txt", t->directory, run->slug, rad_test_build_files[b]) &&
                 sqlite_test_path(contents, "%s/%s", inputs, ".") && mkdir(directory, 0755) == 0;
            char* copy[] = { "cp", "-R", contents, directory, NULL };
            char* place[] = { "cp", built, program, NULL };
            ok = ok && sqlite_test_spawn_with(copy, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0 &&
                 (!run->beside || sqlite_test_spawn_with(place, NULL, "/dev/null", NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0);
            char* arguments[BUSTER_RAD_TEST_ARGUMENTS + 1];
            char names[BUSTER_RAD_TEST_WINDOWS_OBJECTS][24];
            uint32_t count = 0;
            arguments[count++] = program;
            for (uint32_t a = 0; run->arguments[a] != NULL; a += 1)
            {
                arguments[count++] = (char*)run->arguments[a];
            }
            for (uint32_t u = 0; run->inputs == RAD_TEST_INPUT_WINDOWS && u < BUSTER_RAD_TEST_WINDOWS_OBJECTS; u += 1)
            {
                char name[16];
                rad_test_windows_name(name, u);
                snprintf(names[u], sizeof(names[u]), "%s.obj", name);
                arguments[count++] = names[u];
            }
            arguments[count] = NULL;
            statuses[b] = ok ? sqlite_test_spawn_with(arguments, working, outputs[b], NULL, home, BUSTER_RAD_TEST_RUN_SECONDS) : -1;
            char* convert[] = { converter, "--rdi", (char*)run->converted, converted_output, "--thread_count:1", NULL };
            char log[PATH_MAX];
            ok = ok && statuses[b] != -1 && (run->converted == NULL || sqlite_test_path(log, "%s/%s.log", directory, run->converted));
            conversions[b] = ok && run->converted != NULL ? sqlite_test_spawn_with(convert, directory, log, NULL, home, BUSTER_RAD_TEST_RUN_SECONDS) : 0;
            ok = ok && conversions[b] != -1 && (!run->beside || unlink(program) == 0) && rename(directory, results[b]) == 0;
        }
    }
    // The reference must have done its work: status 0 and the run's own outputs, so that two failures don't agree.
    for (uint32_t o = 0; ok && o < 5u && run->outputs[o] != NULL; o += 1)
    {
        char output[PATH_MAX];
        struct stat status;
        const bool written = sqlite_test_path(output, "%s/%s", results[RAD_TEST_CLANG], run->outputs[o]) && stat(output, &status) == 0 && S_ISREG(status.st_mode) && status.st_size > 0;
        if (!written)
        {
            printf("test-raddebugger: run %s: clang -O0's run didn't write %s (FAILED)\n", run->name, run->outputs[o]);
        }
        ok = written;
    }
    if (ok && (statuses[RAD_TEST_CLANG] != 0 || conversions[RAD_TEST_CLANG] != 0))
    {
        printf("test-raddebugger: run %s: clang -O0's run exited %d, its conversion %d (FAILED)\n", run->name, statuses[RAD_TEST_CLANG], conversions[RAD_TEST_CLANG]);
        ok = false;
    }
    const bool reference = ok;
    for (uint32_t b = RAD_TEST_TIER0; reference && b < BUSTER_RAD_TEST_BUILDS; b += 1)
    {
        if (t->builds[b])
        {
            char differences[PATH_MAX];
            const bool named = rad_test_path(differences, "%s/results/%s-%s.diff", t->directory, run->slug, rad_test_build_files[b]);
            char* compare[] = { "diff", "-r", "-q", results[RAD_TEST_CLANG], results[b], NULL };
            char* compare_converted[] = { "diff", "-r", "-q", "-x", (char*)run->converted, results[RAD_TEST_CLANG], results[b], NULL };
            const bool files = named && sqlite_test_spawn_with(run->converted != NULL ? compare_converted : compare, NULL, differences, NULL, NULL, BUSTER_RAD_TEST_RUN_SECONDS) == 0;
            const bool printed = run->unordered ? rad_test_same_lines(arena, outputs[b], outputs[RAD_TEST_CLANG]) : measure_compile_same(arena, outputs[b], outputs[RAD_TEST_CLANG]);
            const bool same = statuses[b] == statuses[RAD_TEST_CLANG] && conversions[b] == conversions[RAD_TEST_CLANG] && printed && files;
            if (!same)
            {
                const uint64_t mark = arena->length;
                const char* reference_text = measure_compile_read(arena, outputs[RAD_TEST_CLANG]);
                const char* text = measure_compile_read(arena, outputs[b]);
                const char* listed = named ? measure_compile_read(arena, differences) : NULL;
                char output[64];
                snprintf(output, sizeof(output), printed ? "the same" : "different from line %llu",
                         (unsigned long long)(printed || reference_text == NULL || text == NULL ? 0 : sqlite_test_first_difference(reference_text, text)));
                printf("test-raddebugger: run %s: %s's DIFFERS from clang -O0's: status %d against %d (conversion %d against %d), output %s (%s against %s), files %s\n%s", run->name,
                       rad_test_build_names[b], statuses[b], statuses[RAD_TEST_CLANG], conversions[b], conversions[RAD_TEST_CLANG], output, outputs[b], outputs[RAD_TEST_CLANG],
                       files ? "the same" : "different:", files || listed == NULL ? "" : listed);
                arena_pop_to(arena, mark);
            }
            ok = ok && same;
        }
    }
    if (ok)
    {
        printf("test-raddebugger: run %s: every build's outputs are clang -O0's\n", run->name);
    }
    return ok;
}

// --builds' list into t->builds. Returns whether every name is one of tier0, tier1 and tape, each at most once.
static bool rad_test_builds(RadTest* t, const char* list)
{
    bool valid = list[0] != 0;
    const char* name = list;
    while (valid && name != NULL)
    {
        const char* const comma = strchr(name, ',');
        const size_t length = comma != NULL ? (size_t)(comma - name) : strlen(name);
        uint32_t found = 0;
        for (uint32_t b = RAD_TEST_TIER0; b < BUSTER_RAD_TEST_BUILDS; b += 1)
        {
            const bool same = strlen(rad_test_build_files[b]) == length && strncmp(name, rad_test_build_files[b], length) == 0;
            found = same ? b : found;
        }
        valid = found != 0 && !t->builds[found];
        if (valid)
        {
            t->builds[found] = true;
        }
        name = comma != NULL ? comma + 1 : NULL;
    }
    return valid;
}

static int run_raddebugger_tests(int argc, char** argv)
{
    // --tape is one thread, and --tape-pipe the pipe, whatever the command's environment asks of every compile.
    unsetenv("BUSTER_TAPE_PIPE");
    RadTest t = { 0 };
    const char* parent = getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp";
    const char* tree = NULL;
    const char* builds = "tape";
    bool keep = false;
    bool valid = true;
    int i = 1;
    while (valid && i < argc)
    {
        const bool pair = i + 1 < argc;
        const bool flag = strcmp(argv[i], "--keep") == 0;
        if (flag)
        {
            keep = true;
        }
        else if (strcmp(argv[i], "--clang") == 0 && pair)
        {
            t.clang = argv[i + 1];
        }
        else if (strcmp(argv[i], "--tree") == 0 && pair)
        {
            tree = argv[i + 1];
        }
        else if (strcmp(argv[i], "--builds") == 0 && pair)
        {
            builds = argv[i + 1];
        }
        else if (strcmp(argv[i], "--directory") == 0 && pair)
        {
            parent = argv[i + 1];
        }
        else
        {
            valid = false;
        }
        i += flag ? 1 : 2;
    }
    valid = valid && t.clang != NULL && tree != NULL && rad_test_builds(&t, builds);
    // The tree and the work directory absolute: the units' search directories name the first, and the runs start in
    // directories under the second.
    const bool found = valid && realpath(tree, t.tree) != NULL;
    const int length = found ? snprintf(t.directory, sizeof(t.directory), "%s/test-raddebugger-XXXXXX", parent) : -1;
    char absolute[PATH_MAX];
    const bool made = length > 0 && (size_t)length + 64 < sizeof(t.directory) && mkdtemp(t.directory) != NULL && realpath(t.directory, absolute) != NULL &&
                      strlen(absolute) + 64 < sizeof(t.directory);
    if (made)
    {
        memcpy(t.directory, absolute, strlen(absolute) + 1);
    }
    int result = 1;
    if (!valid)
    {
        fprintf(stderr, "usage: test-raddebugger --clang PATH --tree DIR [--builds tier0,tier1,tape] [--directory DIR] [--keep]\n");
    }
    else if (!found)
    {
        fprintf(stderr, "error: can't find the tree %s: %s\n", tree, strerror(errno));
    }
    else if (!made)
    {
        fprintf(stderr, "error: can't make a directory under %s: %s\n", parent, strerror(errno));
    }
    else
    {
        Arena arena = arena_reserve(UINT64_C(1) << 32);
        uint32_t built = 1;
        for (uint32_t b = RAD_TEST_TIER0; b < BUSTER_RAD_TEST_BUILDS; b += 1)
        {
            built += t.builds[b];
        }
        printf("test-raddebugger: the RAD Debugger's %u programs by %u builds, in %s\n", (uint32_t)BUSTER_RAD_TEST_PROGRAMS, built, t.directory);
        // raddbg's flags and libraries, as build.sh asks pkg-config for them.
        char* cflags[] = { "pkg-config", "--cflags", "freetype2", NULL };
        char* libraries[] = { "pkg-config", "--libs", "x11", "xext", "xfixes", "xrandr", "gl", "egl", "freetype2", NULL };
        const int32_t flag_count = rad_test_flags(&arena, &t, cflags, "cflags", t.graphical_flags);
        const int32_t library_count = rad_test_flags(&arena, &t, libraries, "libs", t.graphical_libraries);
        t.graphical_flag_count = flag_count > 0 ? (uint32_t)flag_count : 0;
        t.graphical_library_count = library_count > 0 ? (uint32_t)library_count : 0;
        bool ok = flag_count >= 0 && library_count >= 0;
        // BLAKE3's assembly, by clang, for every build.
        char blake3[BUSTER_RAD_TEST_BLAKE3][PATH_MAX];
        for (uint32_t a = 0; ok && a < BUSTER_RAD_TEST_BLAKE3; a += 1)
        {
            char source[PATH_MAX];
            char log[PATH_MAX];
            ok = sqlite_test_path(source, "%s/src/third_party/blake3/blake3_%s_x86-64_unix.S", t.tree, rad_test_blake3[a]) &&
                 sqlite_test_path(blake3[a], "%s/blake3-%s.o", t.directory, rad_test_blake3[a]) && sqlite_test_path(log, "%s/blake3-%s.log", t.directory, rad_test_blake3[a]);
            char* arguments[] = { (char*)t.clang, "-c", "-g", source, "-o", blake3[a], NULL };
            const int status = ok ? sqlite_test_spawn_with(arguments, NULL, log, NULL, NULL, BUSTER_RAD_TEST_COMPILE_SECONDS) : -1;
            if (ok && status != 0)
            {
                const char* printed = measure_compile_read(&arena, log);
                printf("test-raddebugger: BLAKE3's %s assembly: FAILED (status %d)\n%s", rad_test_blake3[a], status, printed != NULL ? printed : "");
            }
            ok = ok && status == 0;
        }
        for (uint32_t b = 0; ok && b < BUSTER_RAD_TEST_BUILDS; b += 1)
        {
            if (b == RAD_TEST_CLANG || t.builds[b])
            {
                ok = rad_test_build(&arena, &t, b, blake3);
            }
        }
        char directory[PATH_MAX];
        ok = ok && rad_test_windows(&arena, &t) && sqlite_test_path(directory, "%s/%s", t.directory, "inputs") && mkdir(directory, 0755) == 0 &&
             sqlite_test_path(directory, "%s/%s", t.directory, "results") && mkdir(directory, 0755) == 0;
        uint32_t failed = ok ? 0 : 1;
        for (uint32_t r = 0; ok && r < BUSTER_RAD_TEST_RUNS; r += 1)
        {
            // Every run, whatever the ones before it found; the PDB's needs the link's reference, which its own check
            // requires.
            const bool agreed = rad_test_check(&arena, &t, r);
            failed += !agreed;
            ok = agreed || rad_test_runs[r].inputs != RAD_TEST_INPUT_WINDOWS;
        }
        ok = ok && failed == 0;
        if (ok)
        {
            printf("test-raddebugger: %u runs of the RAD Debugger's programs: every build agrees with clang -O0's\n", (uint32_t)BUSTER_RAD_TEST_RUNS);
        }
        else
        {
            fflush(stdout);
            fprintf(stderr, "test-raddebugger: %u FAILED; kept %s\n", failed, t.directory);
        }
        result = ok ? 0 : 1;
        if (ok && !keep)
        {
            char* remove[] = { "rm", "-rf", t.directory, NULL };
            sqlite_test_spawn(remove, NULL, "/dev/null", NULL);
        }
        arena_release(&arena);
    }
    return result;
}
