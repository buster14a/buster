// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The build's regressions (.github/workflows/build.yml; docs/commands/build.md). From the repository root, with clang,
// cmake, ctest and ninja on PATH:
//
//   cc -std=c17 -O2 -Wall -Wextra -Werror -o build-regression src/buster/tools/ci/build_regression.c && ./build-regression
//   ./build-regression --flags-only  # Just the fresh-tree ignored-flag regressions; cleans the selected build tree.
//   ./build-regression --driver-only  # Small build.sh helper fixtures; does not configure or build the compiler.
//   ./build-regression --parallel-codegen-only  # Small optimized-IR partition and dependency fixture.
//   ./build-regression --develop-only  # The Develop configuration's checks alone, on the selected tree.
//   ./build-regression --ownership-only [COMPILER]  # Whose each file is; reads the sources alone. COMPILER, which the check had until #6269, isn't used.
//
// It removes every tree under build/cmake (clean --all) and checks that
//   - each .c file of the base, the linker, their tests and build/compiler's tools is compiled once or belongs to another program that the check names, and
//     no file includes another's code but the programs' own files in src/buster/unity/, and none a file of src/samples/;
//   - driver helpers preserve version thresholds, description failures and publication without redundant copies;
//   - BUSTER_TOOLCHAIN refuses unknown values, takes PATH's release clang as it is and otherwise a staged toolchain only
//     once its marker is written, and never downloads in the check;
//   - the parallel native generation's split and join keep two units' private names apart, rebuild only the parts an
//     edit changed and stop on a failed step, also under AddressSanitizer and MemorySanitizer; the splitter links
//     llvm-config's system libraries at paths the host lacks by name, and split.c's start list (--first), which the
//     build no longer passes, puts the functions it names first in their named section (#1444);
//   - fresh build.sh, direct CMake and preset trees ignore hostile CFLAGS/LDFLAGS before probing C, including cached
//     global/configuration flags, in generated compile/link commands and real compiles;
//   - a clean --all during a build waits for it, and then removes every tree and the published files;
//   - a fresh ./build.sh --config Release builds and publishes the Release executable, buster-ld and the editor's compile
//     commands, and leaves no temporary file behind;
//   - buster-ld is one file in Release and an object for each file in Develop, Debug and a sanitizer's tree, unless --unity says otherwise;
//   - an unchanged build configures, compiles, links and publishes nothing;
//   - an edited .c file and a header rebuild their dependents alone (Ninja's plan against what the compiler says each source reads),
//     and an edited file is compiled, linked and published alone;
//   - Debug and Release share the tree, and switching back builds nothing and publishes that configuration's file;
//   - the Develop configuration builds beside them without changing Release's executable, doesn't optimize the tests, leaves the
//     benchmarks out with stand-ins that name Release, links the shared libraries that Release's executable links, is what ./build.sh builds without
//     --config, optimizes only the files whose code an edit changes, and after a series of edits, and after they are undone,
//     its programs are the same files a clean build makes;
//   - BUSTER_LINKER reruns the link, as does a BUSTER_LINKER
//     symlink that names another linker afterwards (#4212);
//   - buster-ld links the executable and itself by the build's own lines, and both run (#5848);
//   - a failed post-link step, a failed compile, an interrupt of the build's process group and a termination of
//     build.sh alone publish nothing and leave nothing running, a clean of the tree during its build waits for the
//     build, which publishes, and an invalid setting configures nothing;
//   - clean --config removes that configuration's outputs alone, and check-call-graph fails at once without them;
//   - the presets configure, build and test the same tree, and the print commands print NUL-delimited arguments;
//   - shifts link the padded executables, each shift once;
//   - with BUSTER_PARALLEL_CODEGEN=1, which no ordinary build sets, buster-ld's one file split after or before the optimizer, in a tree of its own, links, has the
//     start's functions in their order, links a program that runs, and is reused unchanged.
// It leaves the tree built. Each check prints what it checked; the first that fails stops it, after it restores the
// source it edits.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_REGRESSION_ENTRIES 4096
#define BUSTER_REGRESSION_INVALID_FLAG "buster-regression-invalid"

typedef struct Text Text;
struct Text
{
    char* data;
    size_t length;
};

// Each output's last entry in Ninja's log: its run's times and the output's time, which Ninja keeps when it compacts
// the log, so that two snapshots differ in the outputs whose commands ran between them.
typedef struct Snapshot Snapshot;
struct Snapshot
{
    char* outputs[BUSTER_REGRESSION_ENTRIES];
    char* entries[BUSTER_REGRESSION_ENTRIES];
    uint32_t count;
};

// Half of PATH_MAX, so that a file's name in one of them fits in a PATH_MAX buffer.
#define BUSTER_REGRESSION_PATH (PATH_MAX / 2)
static char work[BUSTER_REGRESSION_PATH];
static char root[BUSTER_REGRESSION_PATH];
static char tree[BUSTER_REGRESSION_PATH];
static char release[BUSTER_REGRESSION_PATH];
static char debug[BUSTER_REGRESSION_PATH];
static char develop[BUSTER_REGRESSION_PATH];
static char ninja_log[PATH_MAX];
static char session_toolchain_tool[PATH_MAX];
// The source a check edits, a unit of its own that Develop builds too, and its copy, which is put back however the
// program ends.
static const char* const edited_file = "src/buster/tools/dev/floors_benchmark.c";
static char edited_copy[PATH_MAX];
static bool edited;
// The longest compile of Release, for the checks that stop a build while it compiles.
static const char* const longest_source = "src/buster/linker/write_impl.c";
// The sources check_develop edits, each put back from its copy the same way.
static const char* const develop_edited[] = {
    "src/buster/linker/driver.c",
    "src/tests/linker/driver.c",
    "src/buster/base.h",
    "src/buster/system.h",
    "src/buster/arena.h",
    "src/buster/linker/wire.h",
};
#define BUSTER_REGRESSION_DEVELOP_EDITS (sizeof(develop_edited) / sizeof(develop_edited[0]))
static char develop_copies[BUSTER_REGRESSION_DEVELOP_EDITS][PATH_MAX];
static bool develop_saved[BUSTER_REGRESSION_DEVELOP_EDITS];

static void restore(void)
{
    if (edited)
    {
        char command[2 * PATH_MAX];
        snprintf(command, sizeof(command), "cp '%s' '%s'", edited_copy, edited_file);
        edited = system(command) != 0;
    }
    for (uint32_t i = 0; i < BUSTER_REGRESSION_DEVELOP_EDITS; i += 1)
    {
        if (develop_saved[i])
        {
            // Room for the whole array of copies' names, which is what GCC's -Wformat-truncation bounds an element by.
            char command[sizeof(develop_copies) + PATH_MAX];
            snprintf(command, sizeof(command), "cp '%s' '%s'", develop_copies[i], develop_edited[i]);
            develop_saved[i] = system(command) != 0;
        }
    }
}

static bool same_bytes(const char* a, const char* b);
static uint32_t occurrences(const char* path, const char* needle);

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("build-regression: FAILED: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    restore();
    exit(1);
}

static void pass(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("build-regression: ok: ", stdout);
    vprintf(format, arguments);
    fputc('\n', stdout);
    fflush(stdout);
    va_end(arguments);
}

static Text read_file(const char* path)
{
    Text text = { 0 };
    FILE* file = fopen(path, "rb");
    if (file == 0)
    {
        fail("can't read %s", path);
    }
    size_t capacity = 1 << 16;
    text.data = malloc(capacity);
    size_t count = 0;
    while (text.data != 0 && (count = fread(text.data + text.length, 1, capacity - text.length - 1, file)) != 0)
    {
        text.length += count;
        if (capacity - text.length - 1 == 0)
        {
            capacity *= 2;
            text.data = realloc(text.data, capacity);
        }
    }
    fclose(file);
    if (text.data == 0)
    {
        fail("out of memory reading %s", path);
    }
    text.data[text.length] = 0;
    return text;
}

static void write_file(const char* path, const char* text, mode_t mode)
{
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
    const size_t length = strlen(text);
    if (file < 0 || write(file, text, length) != (ssize_t)length || close(file) != 0)
    {
        fail("can't write %s", path);
    }
}

// Starts `argv` with `assignments` (NAME=VALUE) in its environment, its standard output and errors into `log` (or
// this program's when null), in a new session when `session`. Returns its process.
static pid_t start(const char* log, const char* const* assignments, char* const* argv, bool session)
{
    fflush(stdout);
    fflush(stderr);
    const pid_t child = fork();
    if (child == 0)
    {
        bool ready = !session || setsid() >= 0;
        for (uint32_t i = 0; ready && assignments != 0 && assignments[i] != 0; i += 1)
        {
            char* assignment = strdup(assignments[i]);
            char* equals = assignment != 0 ? strchr(assignment, '=') : 0;
            ready = equals != 0;
            if (ready)
            {
                *equals = 0;
                ready = setenv(assignment, equals + 1, 1) == 0;
            }
        }
        if (ready && log != 0)
        {
            const int file = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            ready = file >= 0 && dup2(file, STDOUT_FILENO) >= 0 && dup2(file, STDERR_FILENO) >= 0;
        }
        if (ready)
        {
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    if (child < 0)
    {
        fail("can't start %s", argv[0]);
    }
    return child;
}

// The exit status of `child`, or 128 and its signal's number.
static int finish(pid_t child)
{
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR)
    {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static int run(const char* log, const char* const* assignments, char* const* argv)
{
    return finish(start(log, assignments, argv, false));
}

// ./build.sh with `arguments` (null-terminated) and `assignments`, its output in work/build.log, which is printed when
// it fails. Returns its status when `may_fail`, and fails otherwise.
static int build_with(const char* const* assignments, int may_fail, ...)
{
    char* argv[16] = { "./build.sh" };
    uint32_t count = 1;
    va_list arguments;
    va_start(arguments, may_fail);
    for (char* argument = va_arg(arguments, char*); argument != 0 && count < 15; argument = va_arg(arguments, char*))
    {
        argv[count] = argument;
        count += 1;
    }
    va_end(arguments);
    argv[count] = 0;
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/build.log", work);
    const int status = run(log, assignments, argv);
    if (status != 0 && !may_fail)
    {
        fputs(read_file(log).data, stderr);
        fail("./build.sh %s failed with status %d", count > 1 ? argv[1] : "", status);
    }
    return status;
}

#define BUSTER_BUILD(...) build_with(0, false, __VA_ARGS__, (char*)0)
#define BUSTER_BUILD_ENV(assignments, ...) build_with(assignments, false, __VA_ARGS__, (char*)0)

// `argv`'s standard output and errors, which must succeed, as text.
static Text capture(char* const* argv)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/captured", work);
    const int status = run(log, 0, argv);
    if (status != 0)
    {
        fputs(read_file(log).data, stderr);
        fail("%s failed with status %d", argv[0], status);
    }
    return read_file(log);
}

// The single line `argv` prints, without its newline.
static void capture_line(char* const* argv, char* line, size_t size)
{
    Text text = capture(argv);
    char* newline = strchr(text.data, '\n');
    if (newline != 0)
    {
        *newline = 0;
    }
    snprintf(line, size, "%s", text.data);
    free(text.data);
}

static void snapshot(Snapshot* snapshot)
{
    Text log = read_file(ninja_log);
    snapshot->count = 0;
    char* line = strchr(log.data, '\n');
    while (line != 0 && line[1] != 0)
    {
        line += 1;
        char* end = strchr(line, '\n');
        if (end != 0)
        {
            *end = 0;
        }
        // start, end, the output's time, the output, the command's hash
        char* fields[5] = { line };
        uint32_t field = 1;
        for (char* tab = strchr(line, '\t'); tab != 0 && field < 5; tab = strchr(tab + 1, '\t'))
        {
            *tab = 0;
            fields[field] = tab + 1;
            field += 1;
        }
        if (field == 5)
        {
            char entry[256];
            snprintf(entry, sizeof(entry), "%s %s %s", fields[0], fields[1], fields[2]);
            uint32_t i = 0;
            while (i < snapshot->count && strcmp(snapshot->outputs[i], fields[3]) != 0)
            {
                i += 1;
            }
            if (i == snapshot->count && i < BUSTER_REGRESSION_ENTRIES)
            {
                snapshot->outputs[i] = strdup(fields[3]);
                snapshot->count += 1;
            }
            if (i < snapshot->count)
            {
                free(snapshot->entries[i]);
                snapshot->entries[i] = strdup(entry);
            }
        }
        line = end;
    }
    free(log.data);
}

static int compare_names(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// The file names of the outputs whose commands ran between `before` and now, sorted, each once and followed by a
// space, as "compiler compiler.link unit.c.o ".
static void ran_since(const Snapshot* before, char* names, size_t size)
{
    static Snapshot after;
    snapshot(&after);
    char* ran[BUSTER_REGRESSION_ENTRIES];
    uint32_t count = 0;
    for (uint32_t i = 0; i < after.count; i += 1)
    {
        uint32_t j = 0;
        while (j < before->count && strcmp(before->outputs[j], after.outputs[i]) != 0)
        {
            j += 1;
        }
        if (j == before->count || strcmp(before->entries[j], after.entries[i]) != 0)
        {
            const char* slash = strrchr(after.outputs[i], '/');
            ran[count] = (char*)(slash != 0 ? slash + 1 : after.outputs[i]);
            count += 1;
        }
    }
    qsort(ran, count, sizeof(ran[0]), compare_names);
    names[0] = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (i == 0 || strcmp(ran[i], ran[i - 1]) != 0)
        {
            strncat(names, ran[i], size - strlen(names) - 2);
            strcat(names, " ");
        }
    }
}

// `names` without buster-ld, which relinks with the executable on a link setting's change (#5465); the checks of that
// change require it separately.
static const char* without_linker(const char* names)
{
    static char kept[8192];
    const char* token = "buster-ld ";
    const char* found = strstr(names, token);
    kept[0] = 0;
    if (found == 0)
    {
        snprintf(kept, sizeof(kept), "%s", names);
    }
    else
    {
        snprintf(kept, sizeof(kept), "%.*s%s", (int)(found - names), names, found + strlen(token));
    }
    return kept;
}

static bool same_file(const char* a, const char* b)
{
    struct stat first;
    struct stat second;
    return stat(a, &first) == 0 && stat(b, &second) == 0 && first.st_dev == second.st_dev && first.st_ino == second.st_ino;
}

static struct stat status_of(const char* path)
{
    struct stat status;
    if (stat(path, &status) != 0)
    {
        fail("can't stat %s", path);
    }
    return status;
}

static bool same_time(struct stat a, struct stat b)
{
    return a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

// Whether build/compile_commands.json is the configuration `config`'s and has each file that the build compiles.
static bool compile_commands_of(const char* config)
{
    char cached[PATH_MAX];
    snprintf(cached, sizeof(cached), "%s/%s/compile_commands.json", tree, config);
    char* print[] = { "./build.sh", "print-sources", 0 };
    Text sources = capture(print);
    Text database = read_file("build/compile_commands.json");
    bool result = sources.length != 0 && same_bytes("build/compile_commands.json", cached);
    for (const char* source = sources.data; source < sources.data + sources.length; source += strlen(source) + 1)
    {
        char entry[PATH_MAX];
        snprintf(entry, sizeof(entry), "\"file\": \"%s\"", source);
        result = result && strstr(database.data, entry) != 0;
    }
    free(database.data);
    free(sources.data);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Whose each file is
//
// Every .c file of the base, the linker, their tests and build/compiler's tools has one owner: it is among the files that the build compiles (print-sources),
// once, or it is another program's. And no file includes the code of another, but for the programs' own files in src/buster/unity/. A test file that no program had
// would be compiled by nobody, and its tests would be missing without a word. The check reads the sources alone, and builds nothing.

// Files that aren't the build's, with who compiles them.
static const struct
{
    const char* file;
    const char* owner;
} ownership_others[] = {
    { "src/buster/string.c", "the tools that include it, and module-tests" },
    { "src/buster/sha256.c", "the tools that include it, and module-tests" },
    { "src/buster/json.c", "the tools that include it, and module-tests" },
    { "src/buster/file.c", "the tools that include it, and module-tests" },
    { "src/tests/string.c", "module-tests" },
    { "src/tests/sha256.c", "module-tests" },
    { "src/tests/json.c", "module-tests" },
    { "src/tests/file.c", "module-tests" },
    { "src/tests/cpu.c", "module-tests" },
    { "src/tests/os.c", "module-tests" },
    { "src/tests/isa.c", "wf_gates" },
    { "src/tests/arena_resources.c", "hosted-correctness.yml" },
    { "src/tests/lane_resources.c", "correctness.tests" },
    { "src/tests/linker/client.c", "correctness.tests" },
    { "src/tests/linker/daemon.c", "correctness.tests" },
    { "src/tests/fuzz.c", "a fuzzing build" },
    { "src/tests/fuzz_entry_override.c", "a fuzzing build" },
    { "src/tests/fuzz_entry_probe.c", "a fuzzing build" },
};
#define BUSTER_OWNERSHIP_OTHERS (sizeof(ownership_others) / sizeof(ownership_others[0]))

// Where the check looks for files.
static const char* const ownership_directories[] = {
    "src/buster", "src/buster/linker", "src/buster/unity", "src/tests", "src/tests/app", "src/tests/linker", "src/tests/tools/dev",
};

// How often a list of names, each ended by a zero byte, has `name`.
static uint32_t ownership_count(Text list, const char* name)
{
    uint32_t count = 0;
    for (const char* at = list.data; at < list.data + list.length; at += strlen(at) + 1)
    {
        count += strcmp(at, name) == 0 ? 1 : 0;
    }
    return count;
}

// What the lines of `text` include that no file but a program's own may: another file's code, or data that the tests read when they run.
typedef enum OwnershipIncludes
{
    OWNERSHIP_INCLUDES_NONE,
    OWNERSHIP_INCLUDES_CODE,
    OWNERSHIP_INCLUDES_DATA,
} OwnershipIncludes;

static OwnershipIncludes ownership_includes(const char* text)
{
    OwnershipIncludes found = OWNERSHIP_INCLUDES_NONE;
    for (const char* line = text; found == OWNERSHIP_INCLUDES_NONE && line != 0 && line[0] != 0;)
    {
        const char* const end = strchr(line, '\n');
        const size_t length = end != 0 ? (size_t)(end - line) : strlen(line);
        const char* at = line + strspn(line, " \t");
        if (at < line + length && *at == '#')
        {
            at += 1 + strspn(at + 1, " \t");
            const size_t word = strncmp(at, "include", 7) == 0 ? 7 : strncmp(at, "embed", 5) == 0 ? 5 : 0;
            const char* const name = at + word + strspn(at + word, " \t");
            const char* const close = word != 0 && (name[0] == '<' || name[0] == '"') ? strchr(name + 1, name[0] == '<' ? '>' : '"') : 0;
            const bool whole = close != 0 && close < line + length && close - name > 3;
            found = !whole                                                                    ? OWNERSHIP_INCLUDES_NONE
                    : memmem(name, (size_t)(close - name), "samples/", strlen("samples/")) != 0 ? OWNERSHIP_INCLUDES_DATA
                    : strncmp(close - 2, ".c", 2) == 0                                        ? OWNERSHIP_INCLUDES_CODE
                                                                                              : OWNERSHIP_INCLUDES_NONE;
        }
        line = end != 0 ? end + 1 : 0;
    }
    return found;
}

// What is wrong with a file whose text is `text`, given the build's list of sources, or null.
static const char* ownership_fault(const char* file, const char* text, Text sources)
{
    const char* fault = 0;
    const size_t length = strlen(file);
    if (length > 2 && strcmp(file + length - 2, ".c") == 0)
    {
        uint32_t others = 0;
        for (uint32_t i = 0; i < BUSTER_OWNERSHIP_OTHERS; i += 1)
        {
            others += strcmp(ownership_others[i].file, file) == 0 ? 1 : 0;
        }
        const uint32_t own = ownership_count(sources, file);
        fault = own + others == 0 ? "no program compiles it: name it in cmake/BusterSettings.cmake, or in a program's file in src/buster/unity/"
                : own > 1 ? "the build compiles it twice"
                : own + others > 1 ? "the build compiles it, and it is another program's too" : 0;
    }
    const OwnershipIncludes includes = ownership_includes(text);
    if (fault == 0 && includes == OWNERSHIP_INCLUDES_DATA)
    {
        fault = "it includes a file of src/samples/, which the tests read when they run";
    }
    if (fault == 0 && includes == OWNERSHIP_INCLUDES_CODE && strncmp(file, "src/buster/unity/", strlen("src/buster/unity/")) != 0)
    {
        fault = "it includes another file's code, which only the programs' files in src/buster/unity/ do";
    }
    return fault;
}

// Whether a command in `tests`, correctness.tests' text, compiles the entry of the program whose own file is `program`: the last file of code that this includes, which
// has none of the program's other code.
static bool ownership_entry_alone(const char* program, const char* tests)
{
    char entry[PATH_MAX] = { 0 };
    for (const char* line = program; line != 0; line = strchr(line, '\n') != 0 ? strchr(line, '\n') + 1 : 0)
    {
        const char* const name = strncmp(line, "#include <", 10) == 0 ? line + 10 : 0;
        const size_t length = name != 0 ? strcspn(name, ">\n") : 0;
        if (length > 2 && strncmp(name + length - 2, ".c", 2) == 0)
        {
            snprintf(entry, sizeof(entry), "src/%.*s", (int)length, name);
        }
    }
    bool alone = false;
    for (const char* line = tests; line != 0 && !alone; line = strchr(line, '\n') != 0 ? strchr(line, '\n') + 1 : 0)
    {
        alone = entry[0] != 0 && line[0] != '#' && memmem(line, strcspn(line, "\n"), entry, strlen(entry)) != 0;
    }
    return alone;
}

static void check_ownership_faults(void)
{
    static const char program[] = "#include <buster/base.h>\n#include <buster/linker/link.c>\n#include <buster/app/ld.c>\n";
    static const struct
    {
        const char* tests;
        bool alone;
    } entries[] = {
        { "== Test\n# src/buster/app/ld.c is its entry\nclang src/buster/unity/buster-ld.c -o ld\n", false },
        { "== Test\nclang src/buster/linker/link.c src/buster/app/ldc.c -o ldc\n", false },
        { "== Test\nclang src/buster/app/ld.c -o ld\n", true },
        { "== Test\nif true; then\n    clang -O2 src/buster/app/ld.c", true },
    };
    for (uint32_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i += 1)
    {
        if (ownership_entry_alone(program, entries[i].tests) != entries[i].alone)
        {
            fail("the ownership check is wrong about whether test %u compiles an entry alone", i);
        }
    }
    static const char list[] = "src/buster/app/main.c\0src/tests/linker/one.c\0src/tests/linker/two.c\0src/tests/linker/two.c\0src/tests/isa.c\0";
    const Text sources = { .data = (char*)list, .length = sizeof(list) - 1 };
    static const struct
    {
        const char* file;
        const char* text;
        const char* fault; // a part of it, or null
    } cases[] = {
        { "src/tests/linker/one.c", "#include <buster/base.h>\n// #include <buster/lane.c>\nint a;\n", 0 },
        { "src/tests/linker/two.c", "int a;\n", "twice" },
        { "src/tests/linker/three.c", "int a;\n", "no program compiles it" },
        { "src/tests/linker/three.h", "int a;\n", 0 },
        { "src/tests/linker/client.c", "int a;\n", 0 },
        { "src/tests/isa.c", "int a;\n", "another program's too" },
        { "src/tests/linker/one.c", "#include <buster/linker/link.c>\n", "another file's code" },
        { "src/tests/linker/one.c", "int a;\n  #  include\t\"link.c\"\n", "another file's code" },
        { "src/tests/linker/three.h", "#include \"link.c\"", "another file's code" },
        { "src/tests/linker/one.c", "#include <samples/linker/0001.c>\n", "src/samples/" },
        { "src/tests/linker/three.h", "static const char text[] = {\n#embed \"../../samples/linker/0001.txt\"\n};\n", "src/samples/" },
        { "src/tests/linker/one.c", "const char* path = \"src/samples/linker/0001.c\";\n", 0 },
        { "src/buster/unity/program.h", "#include <buster/linker/link.c>\n", 0 },
        { "src/tests/linker/one.c", "#include \"link.c.h\"\n#define LINK \"link.c\"\n", 0 },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const char* const fault = ownership_fault(cases[i].file, cases[i].text, sources);
        if ((fault == 0) != (cases[i].fault == 0) || (fault != 0 && strstr(fault, cases[i].fault) == 0))
        {
            fail("the ownership check says `%s` of case %u, not `%s`", fault != 0 ? fault : "nothing", i, cases[i].fault != 0 ? cases[i].fault : "nothing");
        }
    }
}

static void check_ownership(void)
{
    check_ownership_faults();
    char* print[] = { "./build.sh", "print-sources", 0 };
    const Text sources = capture(print);
    Text tests = read_file("src/buster/tools/ci/correctness.tests");
    uint32_t files = 0;
    uint32_t code = 0;
    for (uint32_t d = 0; d < sizeof(ownership_directories) / sizeof(ownership_directories[0]); d += 1)
    {
        DIR* const directory = opendir(ownership_directories[d]);
        if (directory == 0)
        {
            fail("can't read %s", ownership_directories[d]);
        }
        for (struct dirent* entry = readdir(directory); entry != 0; entry = readdir(directory))
        {
            const char* const dot = strrchr(entry->d_name, '.');
            if (dot != 0 && (strcmp(dot, ".c") == 0 || strcmp(dot, ".h") == 0))
            {
                char path[PATH_MAX];
                snprintf(path, sizeof(path), "%s/%s", ownership_directories[d], entry->d_name);
                Text text = read_file(path);
                const char* const fault = ownership_fault(path, text.data, sources);
                if (fault != 0)
                {
                    fail("%s: %s", path, fault);
                }
                if (strcmp(ownership_directories[d], "src/buster/unity") == 0 && ownership_entry_alone(text.data, tests.data))
                {
                    fail("correctness.tests compiles %s's entry alone, which has none of its other code", path);
                }
                free(text.data);
                files += 1;
                code += dot[1] == 'c' ? 1 : 0;
            }
        }
        closedir(directory);
    }
    for (const char* at = sources.data; at < sources.data + sources.length; at += strlen(at) + 1)
    {
        if (access(at, R_OK) != 0)
        {
            fail("the build names %s, which isn't there", at);
        }
    }
    for (uint32_t i = 0; i < BUSTER_OWNERSHIP_OTHERS; i += 1)
    {
        if (access(ownership_others[i].file, R_OK) != 0)
        {
            fail("%s, a file of %s, isn't there any more", ownership_others[i].file, ownership_others[i].owner);
        }
    }
    free(tests.data);
    free(sources.data);
    if (code < 100)
    {
        fail("the ownership check found %u files of code, fewer than there are", code);
    }
    pass("each of %u files of code has one owner, and none of %u files includes another's code", code, files);
}

// What each source of the build reads, as the compiler says it (-MM), which knows nothing of the build's own records.
typedef struct SourceFiles SourceFiles;
struct SourceFiles
{
    const char* source;
    char* files; // " src/buster/app/main.c src/buster/base.h ... "
};
static SourceFiles source_files[512];
static uint32_t source_file_count;

static void read_source_files(void)
{
    char* print_sources[] = { "./build.sh", "print-sources", 0 };
    char* print_flags[] = { "./build.sh", "print-compile-flags", "--config", "Release", 0 };
    Text sources = capture(print_sources);
    Text flags = capture(print_flags);
    char* argv[128] = { "clang" };
    uint32_t count = 1;
    for (char* flag = flags.data; flag < flags.data + flags.length && count < 120; flag += strlen(flag) + 1)
    {
        argv[count] = flag;
        count += 1;
    }
    argv[count] = "-MM";
    source_file_count = 0;
    for (char* source = sources.data; source < sources.data + sources.length && source_file_count < 512; source += strlen(source) + 1)
    {
        argv[count + 1] = source;
        argv[count + 2] = 0;
        Text text = capture(argv);
        for (size_t i = 0; i < text.length; i += 1)
        {
            text.data[i] = text.data[i] == '\n' || text.data[i] == '\\' ? ' ' : text.data[i];
        }
        source_files[source_file_count] = (SourceFiles){ .source = source, .files = text.data };
        source_file_count += 1;
    }
}

// The sources that the Release build compiles and that read the file `file`, without `src/`, sorted and each followed by a space. buster-ld is one file there, so
// its entry has no object of its own.
static void dependents(const char* file, char* names, size_t size)
{
    char wanted[PATH_MAX];
    snprintf(wanted, sizeof(wanted), " %s ", file);
    const char* found[BUSTER_REGRESSION_ENTRIES];
    uint32_t count = 0;
    for (uint32_t i = 0; i < source_file_count; i += 1)
    {
        if (strstr(source_files[i].files, wanted) != 0 && strcmp(source_files[i].source, "src/buster/app/ld.c") != 0)
        {
            found[count] = source_files[i].source + strlen("src/");
            count += 1;
        }
    }
    qsort(found, count, sizeof(found[0]), compare_names);
    names[0] = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        strncat(names, found[i], size - strlen(names) - 2);
        strcat(names, " ");
    }
}

// The sources that Ninja's plan for the Release executables compiles, as dependents gives them, and whether it plans anything.
static bool planned(char* names, size_t size)
{
    char* argv[] = { "ninja", "-C", tree, "-f", "build-Release.ninja", "-n", "compiler", "buster-ld", 0 };
    Text plan = capture(argv);
    char* found[BUSTER_REGRESSION_ENTRIES];
    uint32_t count = 0;
    bool work_to_do = false;
    static const char compiles[] = "] Compiling src/";
    for (char* line = strtok(plan.data, "\n"); line != 0; line = strtok(0, "\n"))
    {
        work_to_do = work_to_do || line[0] == '[';
        char* source = strstr(line, compiles);
        if (source != 0 && count < BUSTER_REGRESSION_ENTRIES)
        {
            found[count] = source + sizeof(compiles) - 1;
            count += 1;
        }
    }
    qsort(found, count, sizeof(found[0]), compare_names);
    names[0] = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        strncat(names, found[i], size - strlen(names) - 2);
        strcat(names, " ");
    }
    free(plan.data);
    return work_to_do;
}

// Which form buster-ld has in a configuration (--unity, cmake/BusterModules.cmake): one file, or an object for each. Ninja's inputs of its link say it.
static void check_form(const char* const* assignments, const char* unity, const char* config, bool one_file)
{
    char option[32];
    char log[PATH_MAX];
    snprintf(option, sizeof(option), "--unity=%s", unity);
    snprintf(log, sizeof(log), "%s/form.log", work);
    char* configure[] = { "./build.sh", "configure", option, "--config", (char*)config, 0 };
    char* print[] = { "./build.sh", "print-output", option, "--config", (char*)config, 0 };
    if (run(log, assignments, configure) != 0 || run(log, assignments, print) != 0)
    {
        fail("%s failed for %s in %s: %s", option, assignments != 0 ? assignments[0] : "the ordinary build", config, read_file(log).data);
    }
    Text output = read_file(log);
    char* const directory = strstr(output.data, "/compiler");
    if (directory == 0)
    {
        fail("print-output says %s", output.data);
    }
    *directory = 0;
    char* const name = strrchr(output.data, '/');
    char file[64];
    char target[64];
    snprintf(file, sizeof(file), "build-%s.ninja", config);
    snprintf(target, sizeof(target), "%s/buster-ld", config);
    *name = 0;
    char* query[] = { "ninja", "-C", output.data, "-f", file, "-t", "query", target, 0 };
    Text inputs = capture(query);
    const bool whole = strstr(inputs.data, "/objects/buster/unity/buster-ld.c.o\n") != 0;
    const bool parts = strstr(inputs.data, "/objects/buster/linker/link.") != 0 && strstr(inputs.data, "/objects/buster/app/ld.") != 0;
    if (whole != one_file || parts == one_file)
    {
        fail("%s in %s, %s: buster-ld is linked from%s%s:\n%s", option, config, assignments != 0 ? assignments[0] : "the ordinary build", whole ? " its one file" : "",
             parts ? " its modules" : "", inputs.data);
    }
    free(inputs.data);
    free(output.data);
}

static void check_forms(void)
{
    static const char* const sanitizer[] = { "BUSTER_SANITIZER=address", 0 };
    static const struct
    {
        const char* const* assignments;
        const char* unity;
        bool one_file[3]; // Release, Develop, Debug
    } forms[] = {
        { 0, "auto", { true, false, false } },
        { 0, "on", { true, true, true } },
        { 0, "off", { false, false, false } },
        { sanitizer, "auto", { false, false, false } },
        { sanitizer, "on", { true, true, true } },
    };
    static const char* const configurations[] = { "Release", "Develop", "Debug" };
    for (uint32_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i += 1)
    {
        for (uint32_t c = 0; c < 3; c += 1)
        {
            check_form(forms[i].assignments, forms[i].unity, configurations[c], forms[i].one_file[c]);
        }
        // Every form but the ordinary build's has a tree of its own, which nothing else needs.
        if (forms[i].assignments != 0 || strcmp(forms[i].unity, "auto") != 0)
        {
            char option[32];
            snprintf(option, sizeof(option), "--unity=%s", forms[i].unity);
            BUSTER_BUILD_ENV(forms[i].assignments, "clean", option);
        }
    }
    pass("buster-ld is one file in Release and its modules elsewhere, also under a sanitizer, unless --unity says otherwise");
}

static void sleep_seconds(unsigned seconds)
{
    struct timespec time = { .tv_sec = seconds };
    while (nanosleep(&time, &time) != 0 && errno == EINTR)
    {
    }
}

static bool contains_line(const char* path, const char* line)
{
    Text text = read_file(path);
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "\n%s\n", line);
    const bool found = strstr(text.data, pattern) != 0 || strncmp(text.data, pattern + 1, strlen(pattern + 1)) == 0;
    free(text.data);
    return found;
}

// Whether `executable`'s symbols, by nm, end a line with `symbol` (" T name" and the like).
static bool has_symbol(const char* executable, const char* symbol)
{
    char* argv[] = { "nm", (char*)executable, 0 };
    Text symbols = capture(argv);
    char pattern[256];
    snprintf(pattern, sizeof(pattern), "%s\n", symbol);
    const bool found = strstr(symbols.data, pattern) != 0;
    free(symbols.data);
    return found;
}

// How many symbols of `executable`, by nm, have the name `name`: one for each copy that its units have of a variable.
static uint32_t count_symbols(const char* executable, const char* name)
{
    char* argv[] = { "nm", (char*)executable, 0 };
    Text symbols = capture(argv);
    char pattern[256];
    snprintf(pattern, sizeof(pattern), " %s\n", name);
    uint32_t count = 0;
    for (const char* cursor = symbols.data; (cursor = strstr(cursor, pattern)) != 0; cursor += 1)
    {
        count += 1;
    }
    free(symbols.data);
    return count;
}

static bool same_bytes(const char* a, const char* b)
{
    Text first = read_file(a);
    Text second = read_file(b);
    const bool same = first.length == second.length && memcmp(first.data, second.data, first.length) == 0;
    free(first.data);
    free(second.data);
    return same;
}

static void check_ignored_flag_text(const char* path)
{
    Text text = read_file(path);
    if (strstr(text.data, BUSTER_REGRESSION_INVALID_FLAG) != 0)
    {
        fail("an ignored flag reached %s", path);
    }
    free(text.data);
}

// Each configure starts without a cache or compiler identity. The two environment variables are tested
// independently so a compile failure cannot hide a link failure. Real compiles complement Ninja's commands for
// the whole executable; the full harness's fresh build below also executes the link under both hostile variables.
static void check_ignored_flags(void)
{
    static const char* const names[] =
    {
        "build.sh with CFLAGS",
        "build.sh with LDFLAGS",
        "direct CMake with CFLAGS",
        "direct CMake with LDFLAGS",
        "a preset with CFLAGS",
        "a preset with LDFLAGS",
        "direct CMake with global and configuration cache flags"
    };
    static const char* const cflags[] = { "CFLAGS=-f" BUSTER_REGRESSION_INVALID_FLAG "-cflags", "LDFLAGS=", 0 };
    static const char* const ldflags[] = { "CFLAGS=", "LDFLAGS=-Wl,--" BUSTER_REGRESSION_INVALID_FLAG "-ldflags", 0 };
    static const char* const empty[] = { "CFLAGS=", "LDFLAGS=", 0 };
    static const char* const cache_flags[] =
    {
        "-DCMAKE_C_FLAGS=-f" BUSTER_REGRESSION_INVALID_FLAG "-cache-cflags",
        "-DCMAKE_C_FLAGS_DEBUG=-f" BUSTER_REGRESSION_INVALID_FLAG "-debug-cflags",
        "-DCMAKE_C_FLAGS_RELEASE=-f" BUSTER_REGRESSION_INVALID_FLAG "-release-cflags",
        "-DCMAKE_EXE_LINKER_FLAGS=-Wl,--" BUSTER_REGRESSION_INVALID_FLAG "-cache-ldflags",
        "-DCMAKE_EXE_LINKER_FLAGS_DEBUG=-Wl,--" BUSTER_REGRESSION_INVALID_FLAG "-debug-ldflags",
        "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=-Wl,--" BUSTER_REGRESSION_INVALID_FLAG "-release-ldflags"
    };
    static const char* const probe_logs[] =
    {
        "CMakeFiles/CMakeConfigureLog.yaml",
        "CMakeFiles/CMakeOutput.log",
        "CMakeFiles/CMakeError.log"
    };
    static const char* const configurations[] = { "Debug", "Release" };
    for (uint32_t test = 0; test < sizeof(names) / sizeof(names[0]); test += 1)
    {
        const bool wrapper = test < 2;
        const bool preset = test == 4 || test == 5;
        const bool cached = test == 6;
        const char* const* assignments = cached ? empty : test % 2 == 0 ? cflags : ldflags;
        char directory[PATH_MAX];
        char log[PATH_MAX];
        snprintf(log, sizeof(log), "%s/flags-%u.log", work, test);
        if (wrapper)
        {
            BUSTER_BUILD("clean");
            snprintf(directory, sizeof(directory), "%s", tree);
        }
        else
        {
            snprintf(directory, sizeof(directory), "%s/flags-%u", work, test);
        }
        char* configure[32] = { "cmake", "-B", directory };
        uint32_t count = 3;
        if (preset)
        {
            configure[count++] = "--preset";
            configure[count++] = "native";
        }
        else
        {
            configure[count++] = "-S";
            configure[count++] = root;
            configure[count++] = "-G";
            configure[count++] = "Ninja Multi-Config";
        }
        configure[count++] = "-DCMAKE_C_COMPILER=clang";
        configure[count++] = "-DCMAKE_C_COMPILER_LAUNCHER=";
        configure[count++] = "-DCMAKE_C_LINKER_LAUNCHER=";
        if (cached)
        {
            for (uint32_t flag = 0; flag < sizeof(cache_flags) / sizeof(cache_flags[0]); flag += 1)
            {
                configure[count++] = (char*)cache_flags[flag];
            }
        }
        configure[count] = 0;
        char* script[] = { "./build.sh", "configure", 0 };
        if (run(log, assignments, wrapper ? script : configure) != 0)
        {
            fputs(read_file(log).data, stderr);
            fail("%s failed to configure a fresh tree", names[test]);
        }
        check_ignored_flag_text(log);
        bool probed = false;
        for (uint32_t probe = 0; probe < sizeof(probe_logs) / sizeof(probe_logs[0]); probe += 1)
        {
            char path[PATH_MAX + 64];
            snprintf(path, sizeof(path), "%s/%s", directory, probe_logs[probe]);
            if (access(path, F_OK) == 0)
            {
                check_ignored_flag_text(path);
                Text text = read_file(path);
                probed = probed || strstr(text.data, "CMakeCCompilerABI.c") != 0;
                free(text.data);
            }
        }
        if (!probed)
        {
            fail("%s has no fresh C compiler ABI probe in its logs", names[test]);
        }
        for (uint32_t config = 0; config < sizeof(configurations) / sizeof(configurations[0]); config += 1)
        {
            char ninja_file[64];
            snprintf(ninja_file, sizeof(ninja_file), "build-%s.ninja", configurations[config]);
            char* commands[] = { "ninja", "-C", directory, "-f", ninja_file, "-t", "commands", "compiler", 0 };
            Text printed = capture(commands);
            if (strstr(printed.data, BUSTER_REGRESSION_INVALID_FLAG) != 0 || strstr(printed.data, "compiler.link") == 0)
            {
                fail("%s: %s has an ignored flag or no executable link command", names[test], configurations[config]);
            }
            free(printed.data);
            // One file with the precompiled system headers.
            char object[96];
            snprintf(object, sizeof(object), "%s/objects/buster/linker/response.c.o", configurations[config]);
            char* build[] = { "cmake", "--build", directory, "--config", (char*)configurations[config], "--parallel", "1", "--target", object, "--verbose", 0 };
            if (run(log, assignments, build) != 0)
            {
                fputs(read_file(log).data, stderr);
                fail("%s: the real %s compile failed", names[test], configurations[config]);
            }
            check_ignored_flag_text(log);
        }
        pass("%s: fresh probes, Debug/Release compile/link commands and real compiles ignore the flags", names[test]);
    }
    BUSTER_BUILD("clean");
}

// The fresh build, the unchanged one and the edits.
// Whether `text`, what a linker's --version printed, starts with lld's banner: BusterSettings.cmake's rule, LLD and its
// version after at most a vendor's word and its parenthesis (#6030).
static bool lld_banner(const char* text)
{
    const char* at = text;
    while ((*at >= 'A' && *at <= 'Z') || (*at >= 'a' && *at <= 'z'))
    {
        at += 1;
    }
    const char* product = text;
    if (at != text && at[0] == ' ' && strncmp(text, "LLD ", 4) != 0)
    {
        product = at + 1;
        const size_t inside = product[0] == '(' ? strcspn(product + 1, "()\n") : 0;
        if (product[0] == '(' && product[inside + 1] == ')' && product[inside + 2] == ' ')
        {
            product += inside + 3;
        }
    }
    return strncmp(product, "LLD ", 4) == 0 && product[4] >= '0' && product[4] <= '9';
}

static void check_incremental(void)
{
    char build_log[PATH_MAX];
    snprintf(build_log, sizeof(build_log), "%s/build.log", work);
    char temporary[PATH_MAX];
    snprintf(temporary, sizeof(temporary), "%s/tmp", work);
    mkdir(temporary, 0755);
    char tmpdir[PATH_MAX + 8];
    snprintf(tmpdir, sizeof(tmpdir), "TMPDIR=%s", temporary);
    const char* const scratch[] = { tmpdir, "CFLAGS=-f" BUSTER_REGRESSION_INVALID_FLAG "-cflags", "LDFLAGS=-Wl,--" BUSTER_REGRESSION_INVALID_FLAG "-ldflags", 0 };
    BUSTER_BUILD_ENV(scratch, "build", "--config", "Release", "--verbose");
    check_ignored_flag_text(build_log);
    if (access(release, X_OK) != 0 || !same_file("build/compiler", release))
    {
        fail("the fresh build didn't publish %s as build/compiler", release);
    }
    if (!compile_commands_of("Release"))
    {
        fail("build/compiler's compile commands aren't the Release configuration's alone");
    }
    char linker[BUSTER_REGRESSION_PATH + 16];
    snprintf(linker, sizeof(linker), "%.*s/buster-ld", (int)(strrchr(release, '/') - release), release);
    if (access(linker, X_OK) != 0 || !same_file("build/buster-ld", linker))
    {
        fail("the fresh build didn't publish %s as build/buster-ld", linker);
    }
    char names[8192];
    if (planned(names, sizeof(names)))
    {
        fail("a fresh build left work to do: %s", names);
    }
    char* leftover[] = { "find", temporary, "-mindepth", "1", "-print", "-quit", 0 };
    Text left = capture(leftover);
    if (left.length != 0)
    {
        fail("build.sh left %s behind", left.data);
    }
    pass("a fresh Release build publishes its executable, buster-ld and compile commands, and leaves no temporary file");
    check_forms();

    static Snapshot before;
    snapshot(&before);
    const struct stat compiler = status_of("build/compiler");
    char cache_path[PATH_MAX + 16];
    snprintf(cache_path, sizeof(cache_path), "%s/CMakeCache.txt", tree);
    const struct stat cache = status_of(cache_path);
    const struct stat commands = status_of("build/compile_commands.json");
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (!contains_line(build_log, "ninja: no work to do.") || names[0] != 0)
    {
        fail("an unchanged build ran %s", names);
    }
    if (status_of("build/compiler").st_ino != compiler.st_ino || !same_time(status_of(cache_path), cache) ||
        !same_time(status_of("build/compile_commands.json"), commands))
    {
        fail("an unchanged build configured the tree or published again");
    }
    pass("an unchanged build compiles, links and publishes nothing");

    // CMake writes the database when it configures: without its copy in the tree, which a clean of the configuration removes, build.sh configures again.
    char selected[PATH_MAX];
    snprintf(selected, sizeof(selected), "%s/Release/compile_commands.json", tree);
    if (unlink(selected) != 0)
    {
        fail("can't remove the tree's Release compile commands");
    }
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (names[0] != 0 || !compile_commands_of("Release") || status_of("build/compiler").st_ino != compiler.st_ino ||
        !same_time(status_of("build/compile_commands.json"), commands))
    {
        fail("a missing database in the tree ran %s or changed the published files", names);
    }
    if (unlink("build/compile_commands.json") != 0)
    {
        fail("can't remove the published compile commands");
    }
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (names[0] != 0 || !compile_commands_of("Release") || status_of("build/compiler").st_ino != compiler.st_ino)
    {
        fail("a missing published database ran %s or wasn't restored", names);
    }
    pass("missing cached or published compile commands are restored without compiling or linking");

    // The program's one file and the benchmarks that include a module's code are its dependents besides its own object, and a test's file has none.
    static const struct
    {
        const char* source;
        const char* owners;
    } files[] = {
        { "src/buster/tools/dev/floors_benchmark.c", "buster/unity/benchmark-floors.c " },
        { "src/buster/linker/link.c", 0 },
        { "src/buster/linker/link.h", 0 },
        { "src/buster/linker/link_internal.h", 0 },
        { "src/buster/linker/driver.c", "buster/linker/driver.c buster/unity/buster-ld.c " },
        { "src/buster/linker/literals.c", "buster/linker/literals.c buster/unity/buster-ld.c " },
        { "src/buster/app/ld.c", "buster/unity/buster-ld.c " },
        { "src/buster/app/main.c", "buster/app/main.c " },
        { "src/buster/isa.h", 0 },
        { "src/buster/string.h", 0 },
        { "src/buster/arena.c", 0 },
        { "src/buster/arena.h", 0 },
        { "src/tests/test.h", 0 },
        { "src/tests/arena.c", "tests/arena.c " },
        { "src/tests/app/main.c", "tests/app/main.c " },
        { "src/tests/tools/dev/profile.c", "tests/tools/dev/profile.c " },
        { "src/tests/linker/import.c", "tests/linker/import.c " },
        { "src/tests/linker/resolve.c", "tests/linker/resolve.c " },
        { "src/tests/linker/write_symbols.c", "tests/linker/write_symbols.c " },
    };
    read_source_files();
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        const char* source = files[i].source;
        static char expected[1u << 16];
        static char plan[1u << 16];
        dependents(source, expected, sizeof(expected));
        if (expected[0] == 0)
        {
            fail("no source of the build reads %s", source);
        }
        if (files[i].owners != 0 && strcmp(expected, files[i].owners) != 0)
        {
            fail("%s is included by %s; expected exactly %s", source, expected, files[i].owners);
        }
        const struct stat file = status_of(source);
        utimensat(AT_FDCWD, source, 0, 0);
        planned(plan, sizeof(plan));
        const struct timespec times[2] = { file.st_atim, file.st_mtim };
        utimensat(AT_FDCWD, source, times, 0);
        if (strcmp(plan, expected) != 0)
        {
            fail("%s: Ninja would compile %s, not %s", source, plan, expected);
        }
        if (planned(plan, sizeof(plan)))
        {
            fail("%s's time restored, Ninja still has work", source);
        }
        uint32_t count = 0;
        for (const char* space = strchr(expected, ' '); space != 0; space = strchr(space + 1, ' '))
        {
            count += 1;
        }
        pass("%s rebuilds its %u dependents alone", source, count);
    }
    snapshot(&before);
    const struct stat selected_before = status_of(selected);
    utimensat(AT_FDCWD, edited_file, 0, 0);
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (strcmp(names, "benchmark-floors.c.o compiler compiler.link ") != 0 || !same_file("build/compiler", release) ||
        !same_time(status_of(selected), selected_before))
    {
        fail("an edited file ran %s", names);
    }
    pass("an edited file is compiled, linked and published alone");
}

static void check_configurations(void)
{
    const struct stat release_status = status_of(release);
    BUSTER_BUILD("--config", "Debug");
    if (access(debug, X_OK) != 0 || !same_file("build/compiler", debug) || !compile_commands_of("Debug"))
    {
        fail("the Debug build didn't publish its executable and compile commands");
    }
    // A file with a copy of its own would start the C library again, or never. Only Debug shows one: Release drops what nothing writes.
    static const char* const startup[] = { "wf_libc_late", "wf_libc_late_init" };
    for (uint32_t i = 0; i < sizeof(startup) / sizeof(startup[0]); i += 1)
    {
        const uint32_t count = count_symbols(debug, startup[i]);
        if (count != 1)
        {
            fail("the objects of the Debug build have %u copies of %s, not one", count, startup[i]);
        }
    }
    if (!same_time(status_of(release), release_status))
    {
        fail("the Debug build changed the Release executable");
    }
    static Snapshot before;
    char names[8192];
    snapshot(&before);
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (names[0] != 0 || !same_file("build/compiler", release) || !compile_commands_of("Release"))
    {
        fail("switching back to Release ran %s or didn't publish it", names);
    }
    BUSTER_BUILD("--config", "Debug");
    ran_since(&before, names, sizeof(names));
    if (names[0] != 0 || !same_file("build/compiler", debug) || !compile_commands_of("Debug"))
    {
        fail("switching back to Debug ran %s or didn't publish it", names);
    }
    BUSTER_BUILD("build", "--config", "Release");
    pass("Debug and Release share the tree and switch without building");

    // GNU ld, which auto never takes by its path (a static build's is lld, then mold, then clang's default): another
    // linker than auto's, whichever of them this runner has.
    char* bfd[] = { "sh", "-c", "command -v ld.bfd", 0 };
    if (run("/dev/null", 0, bfd) == 0)
    {
        const char* const linker[] = { "BUSTER_LINKER=bfd", 0 };
        snapshot(&before);
        BUSTER_BUILD_ENV(linker, "build", "--config", "Release");
        ran_since(&before, names, sizeof(names));
        if (strcmp(without_linker(names), "compiler compiler.link ") != 0 || strstr(names, "buster-ld ") == 0)
        {
            fail("BUSTER_LINKER=bfd ran %s", names);
        }
        BUSTER_BUILD("build", "--config", "Release");
        pass("BUSTER_LINKER relinks the executable and buster-ld alone");
        // An absolute BUSTER_LINKER whose symlink named lld and then GNU ld (#4212): CMake chose lld's flags (-O0, the
        // start's order) by the file's --version, which GNU ld refuses, so the retarget configures and relinks, as the
        // stamp's linker identities make it, rather than relinking a touched object with the stale flags.
        char* which_lld[] = { "sh", "-c", "command -v ld.lld", 0 };
        char lld[PATH_MAX] = "";
        char gnu[PATH_MAX] = "";
        if (run("/dev/null", 0, which_lld) == 0)
        {
            capture_line(which_lld, lld, sizeof(lld));
            capture_line(bfd, gnu, sizeof(gnu));
        }
        char* lld_version[] = { lld, "--version", 0 };
        Text version = lld[0] != 0 ? capture(lld_version) : (Text){ 0 };
        const bool recognized = version.data != 0 && lld_banner(version.data);
        free(version.data);
        if (recognized)
        {
            char directory[PATH_MAX];
            char alias[PATH_MAX + 16];
            char assignment[PATH_MAX + 32];
            snprintf(directory, sizeof(directory), "%s/linker-alias", work);
            snprintf(alias, sizeof(alias), "%s/ld.lld", directory);
            snprintf(assignment, sizeof(assignment), "BUSTER_LINKER=%s", alias);
            mkdir(directory, 0700);
            unlink(alias);
            if (symlink(lld, alias) != 0)
            {
                fail("can't link %s to %s", alias, lld);
            }
            const char* const aliased[] = { assignment, 0 };
            BUSTER_BUILD_ENV(aliased, "build", "--config", "Release");
            unlink(alias);
            if (symlink(gnu, alias) != 0)
            {
                fail("can't link %s to %s", alias, gnu);
            }
            char object[PATH_MAX + 96];
            snprintf(object, sizeof(object), "%s/Release/objects/buster/app/main.c.o", tree);
            if (access(object, F_OK) == 0 && utimensat(AT_FDCWD, object, 0, 0) != 0)
            {
                fail("can't touch %s", object);
            }
            snapshot(&before);
            BUSTER_BUILD_ENV(aliased, "build", "--config", "Release");
            ran_since(&before, names, sizeof(names));
            if (strstr(names, "compiler.link ") == 0)
            {
                fail("a BUSTER_LINKER symlink retargeted from lld to GNU ld ran %s", names);
            }
            unlink(alias);
            rmdir(directory);
            BUSTER_BUILD("build", "--config", "Release");
            pass("a BUSTER_LINKER symlink retargeted from lld to GNU ld configures and relinks with GNU ld's flags");
        }
    }
    // A static link never by wild (#652): wild 0.10.0's static executables fault at their first TLS access, so wild by
    // any name, ld.wild through a symlink among them, links dynamically, and its units compile without
    // BUSTER_HOST_STATIC, which auto's static link's have.
    char* which_wild[] = { "sh", "-c", "command -v wild", 0 };
    if (run("/dev/null", 0, which_wild) == 0)
    {
        char wild[PATH_MAX];
        capture_line(which_wild, wild, sizeof(wild));
        char alias[PATH_MAX];
        snprintf(alias, sizeof(alias), "%s/ld.wild", work);
        unlink(alias);
        if (symlink(wild, alias) != 0)
        {
            fail("can't link %s to %s", alias, wild);
        }
        char assignment[PATH_MAX + 16];
        snprintf(assignment, sizeof(assignment), "BUSTER_LINKER=%s", alias);
        char* aliased[] = { "env", assignment, "./build.sh", "print-compile-flags", 0 };
        char* automatic[] = { "env", "BUSTER_LINKER=auto", "./build.sh", "print-compile-flags", 0 };
        Text aliased_flags = capture(aliased);
        Text automatic_flags = capture(automatic);
        const char* const define = "-DBUSTER_HOST_STATIC=1";
        const bool aliased_static = memmem(aliased_flags.data, aliased_flags.length, define, strlen(define)) != 0;
        const bool automatic_static = memmem(automatic_flags.data, automatic_flags.length, define, strlen(define)) != 0;
        free(aliased_flags.data);
        free(automatic_flags.data);
        if (aliased_static || !automatic_static)
        {
            fail("BUSTER_LINKER=%s (wild) %s statically, auto %s", alias, aliased_static ? "links" : "doesn't link", automatic_static ? "does" : "doesn't");
        }
        pass("a static link takes no wild, by any name, and auto's is static");
    }
}

// Whether the Release graph at `path` gives buster-ld's own link `option`. The own-linker target's links, which are always
// buster-ld's, have edges of their own.
static bool own_linker_given(const char* path, const char* option)
{
    static const char edge[] = "\nbuild Release/buster-ld:";
    Text graph = read_file(path);
    char* line = strstr(graph.data, edge);
    char* end = line != 0 ? strstr(line, "\n\n") : 0;
    if (end == 0)
    {
        fail("%s has no link of Release/buster-ld", path);
    }
    *end = 0;
    const bool given = strstr(line, option) != 0;
    free(graph.data);
    return given;
}

// The build's own lines with buster's linker (#5848): BUSTER_LINKER names a copy of the tree's buster-ld, which relinks
// the executable and buster-ld itself and compiles nothing, and both start. buster-ld's line needs
// --startup-applies-irelative there, which no other linker takes, so auto's link must not have it.
static void check_own_linker(void)
{
    static const char option[] = "--startup-applies-irelative";
    char graph[PATH_MAX];
    snprintf(graph, sizeof(graph), "%s/CMakeFiles/impl-Release.ninja", tree);
    char linker[PATH_MAX];
    char assignment[PATH_MAX + 16];
    snprintf(linker, sizeof(linker), "%s/own-buster-ld", work);
    snprintf(assignment, sizeof(assignment), "BUSTER_LINKER=%s", linker);
    char* copy[] = { "cp", "build/buster-ld", linker, 0 };
    if (run(0, 0, copy) != 0)
    {
        fail("can't copy build/buster-ld to %s", linker);
    }
    const bool given_before = own_linker_given(graph, option);
    const char* const own[] = { assignment, 0 };
    static Snapshot before;
    char names[8192];
    snapshot(&before);
    BUSTER_BUILD_ENV(own, "build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    const bool given_after = own_linker_given(graph, option);
    if (given_before || !given_after)
    {
        fail("%s is %s auto's link and %s buster-ld's", option, given_before ? "in" : "not in", given_after ? "in" : "not in");
    }
    if (strstr(names, "compiler.link ") == 0 || strstr(names, "buster-ld ") == 0 || strstr(names, ".c.o") != 0)
    {
        fail("BUSTER_LINKER=%s ran %s", linker, names);
    }
    // Statically linked, so that each start runs glibc's IFUNCs through the relocations its startup applied.
    char* linked[] = { "build/buster-ld", "--version", 0 };
    char* executable[] = { "build/compiler", "test-zstd", 0 };
    if (run(0, 0, linked) != 0 || run(0, 0, executable) != 0)
    {
        fail("an executable that buster-ld linked doesn't run");
    }
    unlink(linker);
    BUSTER_BUILD("build", "--config", "Release");
    pass("BUSTER_LINKER=buster-ld links the executable and buster-ld by the build's own lines, and both run");
}

// Waits up to `seconds` for `child`, and returns its status, or -1 if it is still running.
static int finish_within(pid_t child, unsigned seconds)
{
    int status = -1;
    for (unsigned tenth = 0; status < 0 && tenth < 10 * seconds; tenth += 1)
    {
        int raw = 0;
        if (waitpid(child, &raw, WNOHANG) == child)
        {
            status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
        }
        else
        {
            struct timespec time = { .tv_nsec = 100000000 };
            nanosleep(&time, 0);
        }
    }
    return status;
}

// A build, `build`'s ./build.sh in a session of its own, and 3 s into it, as it configures or compiles, a clean,
// `clean`'s: both must end, the clean after saying it waits for `waits_for`. Lock waits that go round would leave both
// waiting for good, which is reported after 600 s, once both are stopped.
static void overlap(char* const* build, char* const* clean, const char* waits_for, const char* what)
{
    char build_log[PATH_MAX];
    char clean_log[PATH_MAX];
    snprintf(build_log, sizeof(build_log), "%s/overlapping-build.log", work);
    snprintf(clean_log, sizeof(clean_log), "%s/overlapping-clean.log", work);
    const pid_t builder = start(build_log, 0, build, true);
    sleep_seconds(3);
    const pid_t cleaner = start(clean_log, 0, clean, true);
    const int built = finish_within(builder, 600);
    const int cleaned = finish_within(cleaner, 60);
    if (built < 0 || cleaned < 0)
    {
        kill(-builder, SIGTERM);
        kill(-cleaner, SIGTERM);
        finish_within(builder, 30);
        finish_within(cleaner, 30);
        fail("%s: the build and the clean still ran after 600 s, each waiting for the other", what);
    }
    Text said = read_file(clean_log);
    const bool waited = strstr(said.data, waits_for) != 0;
    free(said.data);
    if (built != 0 || cleaned != 0 || !waited)
    {
        fputs(read_file(build_log).data, stderr);
        fputs(read_file(clean_log).data, stderr);
        fail("%s: the build exited with %d and the clean with %d, %s waiting", what, built, cleaned, waited ? "after" : "without");
    }
}

// A clean --all while a Debug build configures and compiles the tree afresh: it waits for the build, which publishes,
// and then removes every tree and the published files.
static void check_clean_all(void)
{
    char* build[] = { "./build.sh", "--config", "Debug", 0 };
    char* clean[] = { "./build.sh", "clean", "--all", 0 };
    overlap(build, clean, "waiting for the other builds and cleans to end", "clean --all during a build");
    if (access("build/cmake", F_OK) == 0 || access("build/compiler", F_OK) == 0 || access("build/buster-ld", F_OK) == 0 ||
        access("build/compile_commands.json", F_OK) == 0)
    {
        fail("clean --all left a tree or a published file");
    }
    pass("clean --all waits for a build of a tree, then removes every tree and the published files");
}

// The number of times `needle` occurs in the file `path`.
static uint32_t occurrences(const char* path, const char* needle)
{
    Text text = read_file(path);
    uint32_t count = 0;
    for (const char* cursor = text.data; (cursor = strstr(cursor, needle)) != 0; cursor += strlen(needle))
    {
        count += 1;
    }
    free(text.data);
    return count;
}

// Replaces `replace` once, or adds `text` at the front or end of the file when `replace` is null. The first
// edit saves the file and its timestamps.
static void develop_edit(uint32_t index, const char* text, bool before, const char* replace)
{
    if (!develop_saved[index])
    {
        snprintf(develop_copies[index], sizeof(develop_copies[index]), "%s/develop-edit-%u.c", work, index);
        char* save[] = { "cp", "-p", (char*)develop_edited[index], develop_copies[index], 0 };
        if (run(0, 0, save) != 0)
        {
            fail("can't save %s", develop_edited[index]);
        }
        develop_saved[index] = true;
    }
    Text source = read_file(develop_edited[index]);
    const size_t length = strlen(text);
    const size_t replaced = replace == NULL ? 0 : strlen(replace);
    const char* position = before ? source.data : source.data + source.length;
    if (replace != NULL)
    {
        position = strstr(source.data, replace);
        if (position == NULL || strstr(position + replaced, replace) != NULL)
        {
            fail("expected one occurrence of %s in %s", replace, develop_edited[index]);
        }
    }
    char* edited_text = malloc(source.length - replaced + length + 1);
    if (edited_text == 0)
    {
        fail("out of memory editing %s", develop_edited[index]);
    }
    const size_t prefix = (size_t)(position - source.data);
    memcpy(edited_text, source.data, prefix);
    memcpy(edited_text + prefix, text, length);
    memcpy(edited_text + prefix + length, position + replaced, source.length - prefix - replaced + 1);
    write_file(develop_edited[index], edited_text, 0644);
    free(edited_text);
    free(source.data);
}

// Develop doesn't optimize the tests, and optimizes everything else: a test that took the other flags would only cost time, and nothing else would show it. Ninja's
// commands for each object say what its file is compiled with.
static void check_develop_tests(void)
{
    char* print[] = { "ninja", "-C", tree, "-f", "build-Develop.ninja", "-t", "commands", "compiler", "buster-ld", 0 };
    Text commands = capture(print);
    uint32_t counts[2] = { 0 };
    for (char* line = strtok(commands.data, "\n"); line != 0; line = strtok(0, "\n"))
    {
        const char* const object = strstr(line, " -x ir ") != 0 ? strstr(line, "/Develop/objects/") : 0;
        if (object != 0)
        {
            const bool test = strncmp(object, "/Develop/objects/tests/", 23) == 0;
            const bool unoptimized = strstr(line, " -O0 ") != 0;
            counts[test] += 1;
            if (unoptimized != test)
            {
                fail("Develop %s: %s", unoptimized ? "doesn't optimize a file of the product" : "optimizes a test", line);
            }
        }
    }
    free(commands.data);
    if (counts[0] < 30 || counts[1] < 30)
    {
        fail("Develop's commands compile %u tests and %u other files", counts[1], counts[0]);
    }
    pass("Develop compiles each of %u files in src/tests/ without the optimizer, and the %u others with it", counts[1], counts[0]);
}

// The sources whose lines in the last build's log begin with `verb`, sorted and each followed by a space.
static void sources_of(const char* verb, char* names, size_t size)
{
    char path[PATH_MAX];
    char wanted[64];
    snprintf(path, sizeof(path), "%s/build.log", work);
    snprintf(wanted, sizeof(wanted), "] %s src/", verb);
    Text log = read_file(path);
    char* found[BUSTER_REGRESSION_ENTRIES];
    uint32_t count = 0;
    for (char* line = strtok(log.data, "\n"); line != 0; line = strtok(0, "\n"))
    {
        char* const source = strstr(line, wanted);
        if (source != 0 && count < BUSTER_REGRESSION_ENTRIES)
        {
            found[count] = source + strlen(wanted) - 4;
            count += 1;
        }
    }
    qsort(found, count, sizeof(found[0]), compare_names);
    names[0] = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        strncat(names, found[i], size - strlen(names) - 2);
        strcat(names, " ");
    }
    free(log.data);
}

// Develop after the edit `what`: exactly the files `optimized` go through the optimizer (each followed by a space), at least `read` files are read again, and
// `links` programs are linked.
static void develop_build(const char* what, const char* optimized, uint32_t read, uint32_t links)
{
    char log[PATH_MAX];
    static char names[1u << 16];
    snprintf(log, sizeof(log), "%s/build.log", work);
    BUSTER_BUILD("--config", "Develop");
    sources_of("Optimizing", names, sizeof(names));
    const uint32_t reads = occurrences(log, "] Reading ");
    const uint32_t linked = occurrences(log, "] Linking ");
    if (strcmp(names, optimized) != 0 || reads < read || linked != links)
    {
        fail("%s: Develop optimized `%s`, not `%s`, read %u files, of at least %u, and linked %u programs, not %u", what, names, optimized, reads, read, linked, links);
    }
    pass("%s: Develop reads %u files again, optimizes %s and links %u programs", what, reads, optimized[0] != 0 ? optimized : "none ", linked);
}

// Develop's two programs, kept as work/NAME-compiler and work/NAME-buster-ld.
static void develop_keep(const char* name)
{
    char kept[2][PATH_MAX];
    snprintf(kept[0], sizeof(kept[0]), "%s/%s-compiler", work, name);
    snprintf(kept[1], sizeof(kept[1]), "%s/%s-buster-ld", work, name);
    char* compiler[] = { "cp", develop, kept[0], 0 };
    char* linker[] = { "cp", "build/buster-ld", kept[1], 0 };
    if (run(0, 0, compiler) != 0 || run(0, 0, linker) != 0)
    {
        fail("can't keep Develop's programs");
    }
}

static void develop_same(const char* name, const char* what)
{
    char kept[2][PATH_MAX];
    snprintf(kept[0], sizeof(kept[0]), "%s/%s-compiler", work, name);
    snprintf(kept[1], sizeof(kept[1]), "%s/%s-buster-ld", work, name);
    if (!same_bytes(develop, kept[0]) || !same_bytes("build/buster-ld", kept[1]))
    {
        fail("%s", what);
    }
}

// The Develop configuration (docs/commands/build.md, "Develop"; #2559): an object for each file, in two steps, the tests without the optimizer and the benchmarks
// left out. It leaves the sources and Release's executable as they were, and Develop's outputs cleaned.
static void check_develop(void)
{
    const struct stat release_status = status_of(release);
    // A clean build, which the edits' incremental builds below must come back to.
    BUSTER_BUILD("clean", "--config", "Develop");
    BUSTER_BUILD("--config", "Develop");
    if (access(develop, X_OK) != 0 || !same_file("build/compiler", develop) || !compile_commands_of("Develop"))
    {
        fail("the Develop build didn't publish its executable and compile commands");
    }
    develop_keep("clean");
    if (!same_time(status_of(release), release_status))
    {
        fail("the Develop build changed the Release executable");
    }
    char benchmark_log[PATH_MAX];
    snprintf(benchmark_log, sizeof(benchmark_log), "%s/develop-benchmark.log", work);
    char* benchmark[] = { develop, "benchmark-lanes", 0 };
    const int benchmark_status = run(benchmark_log, 0, benchmark);
    const bool named = occurrences(benchmark_log, "Develop's leaves lane_benchmark.c out") == 1 && occurrences(benchmark_log, "build Release") == 1;
    if (benchmark_status != 1 || !named)
    {
        fail("Develop's benchmark-lanes didn't fail naming the Release configuration: %s", read_file(benchmark_log).data);
    }
    char* started[] = { develop, "--help", 0 };
    Text log = capture(started);
    free(log.data);
    pass("Develop builds beside Release, which it leaves as it was, and its benchmark commands name Release");
    check_develop_tests();

    static Snapshot before;
    char names[8192];
    snapshot(&before);
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (names[0] != 0 || !same_file("build/compiler", release) || !compile_commands_of("Release"))
    {
        fail("switching to Release ran %s or didn't publish it", names);
    }
    // The default configuration (#2559): a build without --config is Develop's.
    BUSTER_BUILD("build");
    ran_since(&before, names, sizeof(names));
    if (names[0] != 0 || !same_file("build/compiler", develop) || !compile_commands_of("Develop"))
    {
        fail("a build without --config ran %s or didn't publish Develop", names);
    }
    pass("Release and Develop share the tree and switch without building, and a build without --config is Develop's");

    // The executables differ in code, not in what they write: the same shared library from the same object, clang's of
    // this file, optimized and with its debug information and unoptimized code.
    static const char* const flavors[][2] = { { "-O2", 0 }, { "-O0", "-g" } };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        char object[PATH_MAX];
        snprintf(object, sizeof(object), "%s/develop-object-%u.o", work, i);
        char* generate[] = { "clang", "-std=c17", (char*)flavors[i][0], "-fPIC", "-c", "-o", object, "src/buster/tools/ci/build_regression.c", (char*)flavors[i][1], 0 };
        log = capture(generate);
        free(log.data);
        char libraries[2][PATH_MAX];
        const char* compilers[2] = { release, develop };
        for (uint32_t c = 0; c < 2; c += 1)
        {
            snprintf(libraries[c], sizeof(libraries[c]), "%s/develop-library-%u-%u.so", work, i, c);
            char* link[] = { (char*)compilers[c], "link-foreign", "-shared", "-o", libraries[c], object, 0 };
            log = capture(link);
            free(log.data);
        }
        if (!same_bytes(libraries[0], libraries[1]))
        {
            fail("Release's and Develop's executables linked different shared libraries of clang's %s%s%s object of src/buster/tools/ci/build_regression.c",
                 flavors[i][0], flavors[i][1] != 0 ? " " : "", flavors[i][1] != 0 ? flavors[i][1] : "");
        }
    }
    pass("Release's and Develop's executables link the same shared libraries");

    // The edits, one after another (develop_edited): a function behind a file's last one, one in front of its first line and one in a test, then a declaration that
    // most files read and that changes no code, one in the header that is precompiled, one in front of a header's others, and a constant that one file uses.
    static const char appended[] = "\n__attribute__((used)) static const char* buster_regression_develop_appended(void)\n"
                                   "{\n    return \"develop appended\";\n}\n";
    static const char prepended[] = "__attribute__((used)) static const char* buster_regression_develop_prepended(void)\n"
                                    "{\n    return \"develop prepended\";\n}\n";
    static const char tested[] = "\n__attribute__((used)) static const char* buster_regression_develop_test(void)\n"
                                 "{\n    return \"develop test\";\n}\n";
    struct stat times[BUSTER_REGRESSION_DEVELOP_EDITS];
    for (uint32_t i = 0; i < BUSTER_REGRESSION_DEVELOP_EDITS; i += 1)
    {
        times[i] = status_of(develop_edited[i]);
    }
    develop_edit(0, appended, false, NULL);
    develop_build("a function behind linker/driver.c's last one", "src/buster/linker/driver.c ", 1, 2);
    develop_edit(0, prepended, true, NULL);
    develop_build("a function in front of linker/driver.c's first line", "src/buster/linker/driver.c ", 1, 2);
    develop_edit(1, tested, false, NULL);
    develop_build("a function in tests/linker/driver.c", "src/tests/linker/driver.c ", 1, 1);
    develop_edit(2, "\nint buster_regression_base(int value);\n", false, NULL);
    develop_build("a declaration in base.h", "", 80, 0);
    develop_edit(3, "\nint buster_regression_system(int value);\n", false, NULL);
    develop_build("a declaration in system.h", "", 80, 0);
    // In front of all of the header's other declarations, whose places in the file move by it.
    develop_edit(4, "int buster_regression_arena(int value);\n", true, NULL);
    develop_build("a declaration in arena.h", "", 50, 0);
    develop_edit(5, "(33u << 20)", false, "(32u << 20)");
    develop_build("a constant in linker/wire.h", "src/buster/linker/daemon.c ", 2, 2);

    // Nothing is stale after them: a clean build of the edited sources gives the same two files.
    develop_keep("edited");
    BUSTER_BUILD("clean", "--config", "Develop");
    BUSTER_BUILD("--config", "Develop");
    develop_same("edited", "Develop's programs after the edits aren't those of a clean build of the same sources");
    // The edits undone, at new times: the clean build's programs from before them.
    for (uint32_t i = 0; i < BUSTER_REGRESSION_DEVELOP_EDITS; i += 1)
    {
        char* undo[] = { "cp", develop_copies[i], (char*)develop_edited[i], 0 };
        if (develop_saved[i] && run(0, 0, undo) != 0)
        {
            fail("can't undo the edit of %s", develop_edited[i]);
        }
    }
    BUSTER_BUILD("--config", "Develop");
    develop_same("clean", "Develop's programs after the edits are undone aren't the clean build's");
    pass("after the edits, and after they are undone, Develop's programs are a clean build's");

    // The sources' times as they were, so that Release's objects stay current; Develop's, newer than them, stay so too.
    for (uint32_t i = 0; i < BUSTER_REGRESSION_DEVELOP_EDITS; i += 1)
    {
        char* put_back[] = { "cp", "-p", develop_copies[i], (char*)develop_edited[i], 0 };
        if (develop_saved[i] && run(0, 0, put_back) != 0)
        {
            fail("can't restore %s", develop_edited[i]);
        }
        develop_saved[i] = false;
        const struct timespec restored[2] = { times[i].st_atim, times[i].st_mtim };
        if (utimensat(AT_FDCWD, develop_edited[i], restored, 0) != 0)
        {
            fail("can't restore the time of %s", develop_edited[i]);
        }
    }
    snapshot(&before);
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (strstr(names, ".c.o") != 0 || !same_time(status_of(release), release_status))
    {
        fail("restoring the sources Develop's checks edited rebuilt Release's %s", names);
    }
}

// The last line `argv` prints, without its newline: a command's result after what it says on stderr.
static void capture_last_line(char* const* argv, char* line, size_t size)
{
    Text text = capture(argv);
    while (text.length > 0 && text.data[text.length - 1] == '\n')
    {
        text.length -= 1;
        text.data[text.length] = 0;
    }
    const char* last = strrchr(text.data, '\n');
    snprintf(line, size, "%s", last != 0 ? last + 1 : text.data);
    free(text.data);
}

// CI's toolchain, which build.sh builds with unless BUSTER_TOOLCHAIN=path (docs/commands/build.md, "The toolchain"),
// first on this program's PATH too, so that the trees it configures itself (the flags' fresh trees, the presets) use
// the clang build.sh's do: a preset configured with another would start build.sh's tree afresh.
static void ensure_session_toolchain(void)
{
    if (session_toolchain_tool[0] == 0)
    {
        snprintf(session_toolchain_tool, sizeof(session_toolchain_tool), "%s/session-toolchain", work);
        char log[PATH_MAX];
        snprintf(log, sizeof(log), "%s/session-toolchain-build.log", work);
        char* compile[] = {
            "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            "src/buster/tools/ci/session-toolchain.c", "-o", session_toolchain_tool, 0
        };
        if (run(log, 0, compile) != 0)
        {
            fputs(read_file(log).data, stderr);
            fail("can't compile src/buster/tools/ci/session-toolchain.c");
        }
    }
}

static void align_toolchain(void)
{
    const char* setting = getenv("BUSTER_TOOLCHAIN");
    if (setting == 0 || setting[0] == 0 || strcmp(setting, "ci") == 0)
    {
        ensure_session_toolchain();
        char source_env[PATH_MAX + 32];
        snprintf(source_env, sizeof(source_env), "BUSTER_SOURCE_ROOT=%s", root);
        char* identity_argv[] = { "env", source_env, session_toolchain_tool, "identity", 0 };
        char* version_argv[] = { "sh", "-c", "clang --version 2> /dev/null | head -n 1", 0 };
        char identity[512];
        char version[512];
        capture_line(identity_argv, identity, sizeof(identity));
        capture_line(version_argv, version, sizeof(version));
        if (strcmp(identity, version) != 0)
        {
            char* stage_argv[] = { "env", source_env, session_toolchain_tool, "stage", 0 };
            char directories[4 * PATH_MAX];
            capture_last_line(stage_argv, directories, sizeof(directories));
            const char* path = getenv("PATH");
            const size_t length = strlen(directories) + strlen(path != 0 ? path : "") + 2;
            char* joined = malloc(length);
            if (joined == 0)
            {
                fail("out of memory joining PATH");
            }
            snprintf(joined, length, "%s:%s", directories, path != 0 ? path : "");
            if (setenv("PATH", joined, 1) != 0)
            {
                fail("can't put CI's toolchain first on PATH");
            }
            free(joined);
            capture_line(version_argv, version, sizeof(version));
            if (strcmp(identity, version) != 0)
            {
                fail("CI's staged toolchain's clang is %s, not %s", version, identity);
            }
        }
    }
}

// The toolchain setting (#2628): an unknown value is refused; a PATH whose clang is the release's is used as it is,
// staging nothing; and any other PATH's clang gives way to the hosted layout staged in the cache, its marker the
// staging's last step. A stand-in plays the release there: a clang that reports the release's identity and runs the
// real one, beside the real CMake and Ninja, in a cache of its own. Each run has a curl that fails, so that a wrong
// decision to stage fails at once rather than downloading the release.
static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail("formatted path or command too long");
    }
}

static void link_bootstrap_tool(const char* directory, const char* name, const char* command_name)
{
    char which_command[128];
    format_text(which_command, sizeof(which_command), "command -v %s", command_name);
    char* which_argv[] = { "sh", "-c", which_command, 0 };
    char target[PATH_MAX];
    capture_line(which_argv, target, sizeof(target));
    if (target[0] == 0)
    {
        fail("the GCC bootstrap fixture needs %s on PATH", command_name);
    }
    char link_path[PATH_MAX + 64];
    format_text(link_path, sizeof(link_path), "%s/%s", directory, name);
    if (symlink(target, link_path) != 0)
    {
        fail("can't link %s into the GCC bootstrap fixture", command_name);
    }
}

static void check_toolchain(void)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/toolchain.log", work);
    const char* const bogus[] = { "BUSTER_TOOLCHAIN=bogus", 0 };
    char* output[] = { "./build.sh", "print-output", 0 };
    if (run(log, bogus, output) != 1 || occurrences(log, "BUSTER_TOOLCHAIN must be ci or path") != 1)
    {
        fputs(read_file(log).data, stderr);
        fail("BUSTER_TOOLCHAIN=bogus wasn't refused");
    }

    ensure_session_toolchain();
    char source_env[PATH_MAX + 32];
    snprintf(source_env, sizeof(source_env), "BUSTER_SOURCE_ROOT=%s", root);
    char identity[512];
    char* identity_argv[] = { "env", source_env, session_toolchain_tool, "identity", 0 };
    capture_line(identity_argv, identity, sizeof(identity));
    char real_clang[PATH_MAX];
    char real_cmake[PATH_MAX];
    char real_ninja[PATH_MAX];
    char* which_clang[] = { "sh", "-c", "command -v clang", 0 };
    char* which_cmake[] = { "sh", "-c", "command -v cmake", 0 };
    char* which_ninja[] = { "sh", "-c", "command -v ninja", 0 };
    capture_line(which_clang, real_clang, sizeof(real_clang));
    capture_line(which_cmake, real_cmake, sizeof(real_cmake));
    capture_line(which_ninja, real_ninja, sizeof(real_ninja));

    // Two caches, each with nothing staged, and the stand-ins' directory: a clang that isn't the release's and a curl
    // that fails.
    char staged_cache[PATH_MAX];
    char empty_cache[PATH_MAX];
    char stand_ins[PATH_MAX];
    char used[PATH_MAX];
    snprintf(staged_cache, sizeof(staged_cache), "%s/toolchain-staged", work);
    snprintf(empty_cache, sizeof(empty_cache), "%s/toolchain-empty", work);
    snprintf(stand_ins, sizeof(stand_ins), "%s/toolchain-stand-ins", work);
    snprintf(used, sizeof(used), "%s/toolchain-used", work);
    if (mkdir(staged_cache, 0755) != 0 || mkdir(empty_cache, 0755) != 0 || mkdir(stand_ins, 0755) != 0)
    {
        fail("can't make the toolchain fixture's directories");
    }
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/clang", stand_ins);
    write_file(path, "#!/bin/sh\necho 'clang version 0 (not the release)'\nexit 1\n", 0755);
    snprintf(path, sizeof(path), "%s/curl", stand_ins);
    write_file(path, "#!/bin/sh\necho 'curl: the toolchain check downloads nothing' >&2\nexit 6\n", 0755);

    // The staged cache's hosted layout: its root, its marker's line and its PATH directories (build tools, LLVM's, the
    // linkers').
    char staged_home[PATH_MAX + 32];
    snprintf(staged_home, sizeof(staged_home), "XDG_CACHE_HOME=%s", staged_cache);
    const char* const staged_environment[] = { staged_home, source_env, 0 };
    char* layout_argv[] = { session_toolchain_tool, "layout", 0 };
    if (run(log, staged_environment, layout_argv) != 0)
    {
        fputs(read_file(log).data, stderr);
        fail("session-toolchain layout failed");
    }
    Text layout = read_file(log);
    char* root = layout.data;
    char* key = strchr(root, '\n');
    char* directories = key != 0 ? strchr(key + 1, '\n') : 0;
    char* end = directories != 0 ? strchr(directories + 1, '\n') : 0;
    if (end == 0)
    {
        fail("session-toolchain layout didn't print a root, a key and directories: %s", layout.data);
    }
    *key++ = 0;
    *directories++ = 0;
    *end = 0;
    char* tools = directories;
    char* llvm = tools != 0 ? strchr(tools, ':') : 0;
    char* linkers = llvm != 0 ? strchr(llvm + 1, ':') : 0;
    if (linkers == 0)
    {
        fail("session-toolchain layout's directories aren't three: %s", directories);
    }
    *llvm++ = 0;
    *linkers++ = 0;
    char* make[] = { "mkdir", "-p", tools, llvm, linkers, 0 };
    if (run(0, 0, make) != 0)
    {
        fail("can't make the staged layout's directories");
    }
    const size_t script_size = 3 * PATH_MAX + 1024;
    char* script = malloc(script_size);
    if (script == 0)
    {
        fail("out of memory writing the stand-in clang");
    }
    snprintf(script, script_size,
             "#!/bin/sh\nif [ \"$1\" = --version ]; then\n    echo '%s'\n    exit 0\nfi\necho used >> '%s'\nexec '%s' \"$@\"\n", identity,
             used, real_clang);
    snprintf(path, sizeof(path), "%s/clang", llvm);
    write_file(path, script, 0755);
    free(script);
    char cmake_link[PATH_MAX + 32];
    char ninja_link[PATH_MAX + 32];
    snprintf(cmake_link, sizeof(cmake_link), "%s/cmake", tools);
    snprintf(ninja_link, sizeof(ninja_link), "%s/ninja", tools);
    if (symlink(real_cmake, cmake_link) != 0 || symlink(real_ninja, ninja_link) != 0)
    {
        fail("can't link the real CMake and Ninja into the staged layout");
    }

    char stand_in_path[2 * PATH_MAX + 4096];
    snprintf(stand_in_path, sizeof(stand_in_path), "PATH=%s:%s", stand_ins, getenv("PATH"));
    char* flags[] = { "./build.sh", "print-compile-flags", 0 };

    // The release first on PATH is used as it is, with nothing staged in the cache.
    char empty_home[PATH_MAX + 32];
    char release_path[3 * PATH_MAX + 4096];
    snprintf(empty_home, sizeof(empty_home), "XDG_CACHE_HOME=%s", empty_cache);
    snprintf(release_path, sizeof(release_path), "PATH=%s:%s:%s", llvm, stand_ins, getenv("PATH"));
    const char* const release_first[] = { empty_home, release_path, 0 };
    if (run(log, release_first, flags) != 0 || access(used, F_OK) != 0)
    {
        fputs(read_file(log).data, stderr);
        fail("build.sh didn't take PATH's release clang as it was");
    }
    char* staged_anything[] = { "find", empty_cache, "-mindepth", "1", "!", "-path", "*/ci-tools-2/*", "!", "-type", "d", "-print", "-quit", 0 };
    Text left = capture(staged_anything);
    if (left.length != 0)
    {
        fail("build.sh staged %s with the release first on PATH", left.data);
    }
    free(left.data);
    unlink(used);

    // Marked, the staged layout goes first on PATH: the stand-in's clang answers the description's queries.
    const char* const staged[] = { staged_home, stand_in_path, 0 };
    char marker[PATH_MAX + 32];
    char marker_line[64];
    snprintf(marker, sizeof(marker), "%s/.complete", root);
    snprintf(marker_line, sizeof(marker_line), "%s\n", key);
    write_file(marker, marker_line, 0644);
    if (run(log, staged, flags) != 0 || access(used, F_OK) != 0)
    {
        fputs(read_file(log).data, stderr);
        fail("build.sh didn't build with the marked staged toolchain");
    }
    unlink(used);

    // Unmarked, the layout is a partial staging, which build.sh stages afresh (taking it away first), and the failing
    // curl stops: it fails, naming BUSTER_TOOLCHAIN=path, and runs no clang.
    unlink(marker);
    if (run(log, staged, flags) == 0 || occurrences(log, "BUSTER_TOOLCHAIN=path builds with PATH's") != 1 || access(used, F_OK) == 0)
    {
        fputs(read_file(log).data, stderr);
        fail("build.sh used an unmarked staged toolchain, or didn't fail naming BUSTER_TOOLCHAIN=path");
    }
    free(layout.data);
    pass("BUSTER_TOOLCHAIN refuses unknown values; CI's toolchain is PATH's release as it is, or else the staged one once marked");

    // An empty cache with GCC on PATH and no Clang: build.sh selects the bootstrap compiler and passes it to every
    // helper session-toolchain.c compiles, so staging gets through compiling hosted-release to acquisition; the failing
    // curl stops it before any download.
    char gcc_bin[PATH_MAX];
    char gcc_cache[PATH_MAX];
    format_text(gcc_bin, sizeof(gcc_bin), "%s/toolchain-gcc-bin", work);
    format_text(gcc_cache, sizeof(gcc_cache), "%s/toolchain-gcc-cache", work);
    if (mkdir(gcc_bin, 0755) != 0 || mkdir(gcc_cache, 0755) != 0)
    {
        fail("can't make the GCC bootstrap fixture's directories");
    }
    link_bootstrap_tool(gcc_bin, "cc", "gcc");
    link_bootstrap_tool(gcc_bin, "gcc", "gcc");
    static const char* const bootstrap_tools[] = {
        "bash", "cat", "dirname", "mkdir", "mktemp", "rm", "mv", "as", "ld", "zstd", "tar", "sha256sum", "flock", "sleep"
    };
    for (uint32_t i = 0; i < sizeof(bootstrap_tools) / sizeof(bootstrap_tools[0]); i += 1)
    {
        link_bootstrap_tool(gcc_bin, bootstrap_tools[i], bootstrap_tools[i]);
    }
    char gcc_curl[PATH_MAX + 64];
    format_text(gcc_curl, sizeof(gcc_curl), "%s/curl", gcc_bin);
    write_file(gcc_curl, "#!/bin/sh\necho 'curl: the GCC bootstrap fixture downloads nothing' >&2\nexit 6\n", 0755);
    char gcc_path[PATH_MAX + 32];
    char gcc_home[PATH_MAX + 64];
    format_text(gcc_path, sizeof(gcc_path), "PATH=%s", gcc_bin);
    format_text(gcc_home, sizeof(gcc_home), "XDG_CACHE_HOME=%s", gcc_cache);
    const char* const gcc_environment[] = { "BUSTER_TOOLCHAIN=ci", gcc_path, gcc_home, 0 };
    char* gcc_build[] = { "./build.sh", "--config", "Release", 0 };
    if (run(log, gcc_environment, gcc_build) == 0)
    {
        fputs(read_file(log).data, stderr);
        fail("build.sh with GCC on PATH and no Clang built a compiler through a download-free fixture");
    }
    Text gcc_log = read_file(log);
    char helper_path[PATH_MAX + 64];
    format_text(helper_path, sizeof(helper_path), "%s/buster/ci-tools-2/hosted-release", gcc_cache);
    if (strstr(gcc_log.data, "couldn't compile hosted-release") != 0 ||
        strstr(gcc_log.data, "couldn't acquire the release inputs") == 0 || access(helper_path, X_OK) != 0)
    {
        fputs(gcc_log.data, stderr);
        free(gcc_log.data);
        fail("build.sh with GCC on PATH and no Clang didn't reach acquisition with a compiled hosted-release helper");
    }
    free(gcc_log.data);
    pass("an empty cache with GCC on PATH and no Clang compiles the staging helpers");
}

static void check_failures(void)
{
    // A post-link step that fails, by an nm that does.
    ino_t inode = status_of("build/compiler").st_ino;
    const struct stat commands = status_of("build/compile_commands.json");
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/nm", work);
    mkdir(directory, 0755);
    char nm[PATH_MAX + 4];
    snprintf(nm, sizeof(nm), "%s/nm", directory);
    write_file(nm, "#!/bin/sh\nexit 3\n", 0755);
    char path[PATH_MAX * 2];
    snprintf(path, sizeof(path), "PATH=%s:%s", directory, getenv("PATH"));
    const char* const fake[] = { path, 0 };
    if (build_with(fake, true, "build", "--config", "Release", (char*)0) == 0)
    {
        fail("a failed post-link step succeeded");
    }
    if (status_of("build/compiler").st_ino != inode || access(release, F_OK) == 0 ||
        !same_time(status_of("build/compile_commands.json"), commands))
    {
        fail("a failed post-link step published build/compiler or left %s", release);
    }
    BUSTER_BUILD("build", "--config", "Release");
    if (!same_file("build/compiler", release))
    {
        fail("the build after a failed post-link step didn't publish");
    }

    // A compile that fails.
    inode = status_of("build/compiler").st_ino;
    snprintf(edited_copy, sizeof(edited_copy), "%s/unit.c", work);
    Text unit = read_file(edited_file);
    write_file(edited_copy, unit.data, 0644);
    edited = true;
    FILE* file = fopen(edited_file, "a");
    if (file == 0 || fputs("int buster_build_regression(void) { return }\n", file) < 0 || fclose(file) != 0)
    {
        fail("can't edit %s", edited_file);
    }
    const int status = build_with(0, true, "build", "--config", "Release", (char*)0);
    write_file(edited_file, unit.data, 0644);
    edited = false;
    free(unit.data);
    if (status == 0 || status_of("build/compiler").st_ino != inode)
    {
        fail("a failed compile succeeded or published build/compiler");
    }

    // An interrupt of the build's process group, as a terminal's, and a termination of build.sh alone, as
    // timeout(1)'s: buster-ld's one file, the longest compile, takes 44 s in a session's container, so each comes while
    // it compiles.
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/interrupted.log", work);
    char* argv[] = { "./build.sh", "--config", "Release", 0 };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        utimensat(AT_FDCWD, longest_source, 0, 0);
        const pid_t child = start(log, 0, argv, true);
        sleep_seconds(3);
        if (i == 0)
        {
            kill(-child, SIGINT);
        }
        else
        {
            kill(child, SIGTERM);
        }
        const int result = finish_within(child, 30);
        if (result != (i == 0 ? 130 : 143))
        {
            fail("an %s build exited with %d", i == 0 ? "interrupted" : "terminated", result);
        }
        if (status_of("build/compiler").st_ino != inode)
        {
            fail("an %s build published build/compiler", i == 0 ? "interrupted" : "terminated");
        }
        // Nothing of the stopped build may still hold the tree, which the next build would wait for.
        const pid_t next = start(0, 0, argv, false);
        if (finish_within(next, 600) != 0)
        {
            fail("the build after an %s one failed or waited", i == 0 ? "interrupted" : "terminated");
        }
        inode = status_of("build/compiler").st_ino;
    }
    if (!same_file("build/compiler", release))
    {
        fail("the build after an interrupt didn't publish");
    }

    // A clean of the tree while a build compiles in it: the clean waits for the build, which publishes. It takes the
    // Debug executable check_configurations built.
    if (access(debug, X_OK) != 0)
    {
        fail("the Debug executable a clean during a build of its tree must remove wasn't there");
    }
    utimensat(AT_FDCWD, longest_source, 0, 0);
    char* clean_debug[] = { "./build.sh", "clean", "--config", "Debug", 0 };
    overlap(argv, clean_debug, "waiting for another build or clean", "a clean of a tree during its build");
    if (!same_file("build/compiler", release) || access(debug, F_OK) == 0)
    {
        fail("a clean during a build of its tree didn't wait for its publication or didn't clean");
    }

    // An invalid setting, which must configure nothing.
    const char* const invalid[] = { "BUSTER_SANITIZER=invalid", 0 };
    if (build_with(invalid, true, "configure", (char*)0) == 0 || access("build/cmake/CMakeCache.txt", F_OK) == 0)
    {
        fail("an invalid setting configured a tree");
    }
    pass("a failed post-link step, a failed compile, an interrupt, a termination and an invalid setting publish nothing, "
         "and a clean during a build waits for it");

    // That clean, of a configuration, took its outputs alone: Release builds nothing after it. Then check-call-graph
    // fails before capturing.
    static Snapshot before;
    char names[8192];
    snapshot(&before);
    BUSTER_BUILD("build", "--config", "Release");
    ran_since(&before, names, sizeof(names));
    if (access(debug, F_OK) == 0 || strstr(names, ".c.o") != 0 || !same_file("build/compiler", release))
    {
        fail("clean --config Debug took more or less than the Debug configuration's outputs: Release then ran %s", names);
    }
    char check_log[PATH_MAX];
    snprintf(check_log, sizeof(check_log), "%s/build.log", work);
    const char* const own[] = { "BUSTER_COMPILER=", 0 };
    const int checked = build_with(own, true, "check-call-graph", "--config", "Debug", (char*)0);
    Text said = read_file(check_log);
    const bool missing = strstr(said.data, "is missing") != 0 && strstr(said.data, "Capturing") == 0;
    free(said.data);
    if (checked == 0 || !missing)
    {
        fail("check-call-graph without a Debug executable didn't fail before capturing");
    }
    pass("clean --config removes that configuration's outputs, and check-call-graph needs its executable");
}

static void check_presets_and_prints(void)
{
    char native[PATH_MAX + 32];
    snprintf(native, sizeof(native), "%s/build/cmake/native", root);
    if (strcmp(tree, native) == 0)
    {
        char log[PATH_MAX];
        snprintf(log, sizeof(log), "%s/preset.log", work);
        char* configure[] = { "cmake", "--preset", "native", 0 };
        char* release_build[] = { "cmake", "--build", "--preset", "release", 0 };
        char* debug_build[] = { "cmake", "--build", "--preset", "debug", 0 };
        char* release_test[] = { "ctest", "--preset", "release-build", 0 };
        char* debug_test[] = { "ctest", "--preset", "debug-build", 0 };
        static Snapshot before;
        char names[8192];
        if (run(log, 0, configure) != 0)
        {
            fail("cmake --preset native failed");
        }
        snapshot(&before);
        if (run(log, 0, release_build) != 0)
        {
            fail("the release preset's build failed");
        }
        ran_since(&before, names, sizeof(names));
        if (names[0] != 0)
        {
            fail("the release preset rebuilt %s", names);
        }
        if (run(log, 0, debug_build) != 0 || run(0, 0, release_test) != 0 || run(0, 0, debug_test) != 0)
        {
            fail("the debug preset's build or the presets' tests failed");
        }
        pass("the presets configure, build and test the build.sh tree");
    }

    char* sources[] = { "./build.sh", "print-sources", 0 };
    char* flags[] = { "./build.sh", "print-compile-flags", 0 };
    Text printed = capture(sources);
    if (printed.length == 0 || printed.data[printed.length - 1] != 0 || strcmp(printed.data, "src/buster/app/main.c") != 0)
    {
        fail("print-sources didn't print NUL-terminated sources, main.c first");
    }
    free(printed.data);
    printed = capture(flags);
    if (printed.length == 0 || printed.data[printed.length - 1] != 0)
    {
        fail("print-compile-flags didn't print NUL-terminated arguments");
    }
    free(printed.data);
    pass("the print commands print NUL-delimited arguments");
}

static void check_experiments(void)
{
    // The shifted links, 64 given twice.
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/shifts", work);
    BUSTER_BUILD("shifts", directory, "src/buster/lane.c", "0", "64", "64");
    for (uint32_t i = 0; i < 2; i += 1)
    {
        char executable[PATH_MAX + 16];
        snprintf(executable, sizeof(executable), "%s/compiler-%s", directory, i == 0 ? "0" : "64");
        if (!has_symbol(executable, " buster_shift_padding"))
        {
            fail("%s has no padding", executable);
        }
    }
    char shifted[PATH_MAX + 16];
    snprintf(shifted, sizeof(shifted), "%s/compiler-64", directory);
    char* started[] = { shifted, "--help", 0 };
    if (same_bytes(shifted, "build/compiler") || run("/dev/null", 0, started) != 0)
    {
        fail("compiler-64 is build/compiler, or doesn't run");
    }
    BUSTER_BUILD("build", "--config", "Release");
    pass("shifts link padded executables, each shift once");
}

static void on_signal(int number)
{
    restore();
    signal(number, SIG_DFL);
    raise(number);
}

static void driver_function(FILE* file, const Text* script, const char* name)
{
    char marker[128];
    snprintf(marker, sizeof(marker), "\n%s()\n{\n", name);
    const char* begin = strstr(script->data, marker);
    const char* end = begin != 0 ? strstr(begin, "\n}\n") : 0;
    if (end == 0 || fwrite(begin + 1, 1, (size_t)(end + 3 - begin - 1), file) != (size_t)(end + 3 - begin - 1))
    {
        fail("can't extract build.sh's %s", name);
    }
}

// Real publication in disposable trees, with only cp/ln wrapped to count work and inject partial staging failures.
// Final mtimes alone would miss a no-op that copied and then deleted the unchanged database on every invocation.
static void check_driver(void)
{
    Text script = read_file("build.sh");
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/driver", work);
    if (mkdir(directory, 0755) != 0 || chdir(directory) != 0)
    {
        fail("can't make the driver fixture");
    }
    FILE* file = fopen("driver.sh", "w");
    if (file == 0 || fputs("#!/usr/bin/env bash\nset -euo pipefail\nshopt -s inherit_errexit\n", file) == EOF)
    {
        fail("can't create the driver fixture script");
    }
    driver_function(file, &script, "version_at_least");
    driver_function(file, &script, "describe");
    driver_function(file, &script, "publish");
    free(script.data);
    if (fputs(
        "root=$PWD\ntree=$root/tree\nconfig=Release\nbinary=$tree/$config/compiler\nlinker=$tree/$config/buster-ld\nsettings=()\nclang=clang\n"
        "cp()\n{\n"
        "    local source=\"${@: -2:1}\" output=\"${!#}\"\n"
        "    printf '%s\\n' \"$source\" >> \"$root/copies\"\n"
        "    if { [[ $failure == database* && $source == *.json ]]; } || { [[ $failure == compiler && $source == \"$binary\" ]]; }; then\n"
        "        [ \"$failure\" = database ] || printf partial > \"$output\"\n"
        "        return 23\n"
        "    fi\n"
        "    command cp \"$@\"\n}\n"
        "ln()\n{\n"
        "    [ \"$failure\" != fallback ] && [ \"$failure\" != compiler ] || return 23\n"
        "    command ln \"$@\"\n}\n"
        "case $1 in\n"
        "    version) version_at_least \"$2\" \"$3\" ;;\n"
        "    describe) cmake=$2; describe sanitizer-flags | tr '\\n' '\\0' ;;\n"
        "    publish) failure=$2; with_linker=0; [ ! -f \"$linker\" ] || with_linker=1; publish ;;\n"
        "esac\n", file) == EOF || fclose(file) != 0)
    {
        fail("can't finish the driver fixture script");
    }
    static const struct
    {
        const char* actual;
        const char* minimum;
        int status;
    } versions[] = {
        { "3.24.9", "3.25", 1 },
        { "3.25", "3.25", 0 },
        { "3.25.0-rc1", "3.25", 0 },
        { "3.100.1", "3.25", 0 },
        { "4.0.0", "3.25", 0 },
        { "2.99.0", "3.25", 1 },
        { "1.09.9", "1.10", 1 },
        { "1.10.0", "1.10", 0 },
        { "1.13.2\nadditional version output\n", "1.10", 0 },
        { "1.9.9\n1.13.2\n", "1.10", 1 },
        { "", "3.25", 1 },
        { "invalid 4.4.3", "3.25", 1 },
    };
    for (uint32_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i += 1)
    {
        char* argv[] = { "bash", "driver.sh", "version", (char*)versions[i].actual, (char*)versions[i].minimum, 0 };
        if (run("version.log", 0, argv) != versions[i].status)
        {
            fail("version '%s' didn't honor minimum %s", versions[i].actual, versions[i].minimum);
        }
    }
    write_file("cmake",
        "#!/usr/bin/env bash\nset -eu\n"
        "[ \"${BUSTER_DRIVER_STATUS:-0}\" = 0 ] || exit \"$BUSTER_DRIVER_STATUS\"\n"
        "for argument in \"$@\"; do\n"
        "    case $argument in -DBUSTER_PRINT_OUTPUT=*) output=${argument#*=} ;; esac\n"
        "done\n"
        "printf '%s' \"${BUSTER_DRIVER_DESCRIPTION-}\" > \"$output\"\n", 0755);
    const char* const description[] = { "BUSTER_DRIVER_DESCRIPTION=first\nsecond\n", 0 };
    const char* const empty[] = { "BUSTER_DRIVER_DESCRIPTION=", 0 };
    const char* const failed[] = { "BUSTER_DRIVER_STATUS=23", 0 };
    char* describe[] = { "bash", "driver.sh", "describe", "./cmake", 0 };
    if (run("description.log", description, describe) != 0)
    {
        fail("the driver description failed");
    }
    Text output = read_file("description.log");
    if (output.length != sizeof("first\0second") || memcmp(output.data, "first\0second", sizeof("first\0second")) != 0)
    {
        fail("the driver description lost its argument boundaries");
    }
    free(output.data);
    if (run("description.log", empty, describe) != 0 || status_of("description.log").st_size != 0 ||
        run("description.log", failed, describe) != 23 || status_of("description.log").st_size != 0)
    {
        fail("an empty or failed driver description changed status or output");
    }
    static const struct
    {
        const char* name;
        const char* failure;
        bool same_compiler;
        bool same_database;
        bool missing_published;
        bool missing_cached;
        uint32_t copies;
        bool succeeds;
        // The tree has a buster-ld (#5465); build/ always holds an older one, which a tree without one removes.
        bool tree_linker;
        // The tree has an executable: one that only --target buster-ld has built has none, and removes build/compiler.
        bool tree_compiler;
    } publications[] = {
        { "unchanged", "", true, true, false, false, 0, true, false, true },
        { "new compiler, same database", "", false, true, false, false, 0, true, false, true },
        { "changed database", "", false, false, false, false, 1, true, false, true },
        { "missing published database", "", false, false, true, false, 1, true, false, true },
        { "missing cached database", "", false, false, false, true, 1, false, false, true },
        { "failed database copy", "database", false, false, false, false, 1, false, false, true },
        { "partial database copy", "database-partial", false, false, false, false, 1, false, false, true },
        { "hardlink fallback", "fallback", false, false, false, false, 2, true, false, true },
        { "failed compiler staging", "compiler", false, false, false, false, 2, false, false, true },
        { "buster-ld", "", true, true, false, false, 0, true, true, true },
        { "buster-ld, hardlink fallback", "fallback", false, false, false, false, 3, true, true, true },
        { "buster-ld, failed compiler staging", "compiler", false, false, false, false, 3, false, true, true },
        { "buster-ld alone", "", false, false, false, false, 1, true, true, false },
        { "buster-ld alone, failed database copy", "database", false, false, false, false, 1, false, true, false },
    };
    for (uint32_t i = 0; i < sizeof(publications) / sizeof(publications[0]); i += 1)
    {
        char name[32];
        snprintf(name, sizeof(name), "publication-%u", i);
        if (mkdir(name, 0755) != 0 || chdir(name) != 0 || mkdir("build", 0755) != 0 || mkdir("tree", 0755) != 0 || mkdir("tree/Release", 0755) != 0)
        {
            fail("can't make a publication fixture");
        }
        const char* compiler = publications[i].same_compiler ? "old compiler\n" : "new compiler\n";
        const char* commands = publications[i].same_database ? "old database\n" : "new database\n";
        if (publications[i].tree_compiler)
        {
            write_file("tree/Release/compiler", compiler, 0755);
        }
        write_file("build/buster-ld", "old linker\n", 0755);
        write_file("expected.linker", "old linker\n", 0644);
        if (publications[i].tree_linker)
        {
            write_file("tree/Release/buster-ld", "new linker\n", 0755);
        }
        if (publications[i].same_compiler)
        {
            if (link("tree/Release/compiler", "build/compiler") != 0)
            {
                fail("can't link the fixture compiler");
            }
        }
        else
        {
            write_file("build/compiler", "old compiler\n", 0755);
        }
        if (!publications[i].missing_published)
        {
            write_file("build/compile_commands.json", "old database\n", 0644);
        }
        if (!publications[i].missing_cached)
        {
            write_file("tree/Release/compile_commands.json", commands, 0644);
        }
        write_file("expected.compiler", publications[i].succeeds ? compiler : "old compiler\n", 0644);
        write_file("expected.commands", publications[i].succeeds ? commands : "old database\n", 0644);
        write_file("copies", "", 0644);
        const struct stat before_compiler = status_of("build/compiler");
        const struct stat before_commands = publications[i].missing_published ? (struct stat){ 0 } : status_of("build/compile_commands.json");
        char* argv[] = { "bash", "../driver.sh", "publish", (char*)publications[i].failure, 0 };
        const int status = run("publication.log", 0, argv);
        Text copied = read_file("copies");
        uint32_t copies = 0;
        for (size_t byte = 0; byte < copied.length; byte += 1)
        {
            copies += copied.data[byte] == '\n';
        }
        free(copied.data);
        const bool compiler_removed = !publications[i].tree_compiler && publications[i].succeeds;
        const bool compiler_kept = compiler_removed ? access("build/compiler", F_OK) != 0 : same_bytes("build/compiler", "expected.compiler");
        if ((status == 0) != publications[i].succeeds || copies != publications[i].copies ||
            !compiler_kept || !same_bytes("build/compile_commands.json", "expected.commands") ||
            ((!publications[i].succeeds || publications[i].same_compiler) && status_of("build/compiler").st_ino != before_compiler.st_ino) ||
            ((!publications[i].succeeds || publications[i].same_database) &&
             (status_of("build/compile_commands.json").st_ino != before_commands.st_ino || !same_time(status_of("build/compile_commands.json"), before_commands))))
        {
            fputs(read_file("publication.log").data, stderr);
            fail("publication '%s': status %d, copies %u (expected %u), or published state changed", publications[i].name, status, copies, publications[i].copies);
        }
        const bool linker_published = publications[i].tree_linker && publications[i].succeeds;
        const bool linker_removed = !publications[i].tree_linker && publications[i].succeeds;
        if ((linker_published && !same_bytes("build/buster-ld", "tree/Release/buster-ld")) ||
            (linker_removed && access("build/buster-ld", F_OK) == 0) ||
            (!publications[i].succeeds && !same_bytes("build/buster-ld", "expected.linker")))
        {
            fail("publication '%s' published, kept or removed build/buster-ld wrongly", publications[i].name);
        }
        if (publications[i].succeeds)
        {
            write_file("tree/Release/compile_commands.json", "later cached database\n", 0644);
            if (!same_bytes("build/compile_commands.json", "expected.commands") ||
                (publications[i].tree_compiler && access("build/compiler", X_OK) != 0))
            {
                fail("publication '%s' aliased the cached database or lost executable permissions", publications[i].name);
            }
        }
        DIR* published = opendir("build");
        if (published == 0)
        {
            fail("can't inspect publication temporary files");
        }
        for (struct dirent* entry = readdir(published); entry != 0; entry = readdir(published))
        {
            if (strncmp(entry->d_name, ".compiler.", 10) == 0 || strncmp(entry->d_name, ".buster-ld.", 11) == 0 ||
                strncmp(entry->d_name, ".compile_commands.json.", 23) == 0)
            {
                fail("publication '%s' left temporary %s", publications[i].name, entry->d_name);
            }
        }
        closedir(published);
        if (chdir("..") != 0)
        {
            fail("can't leave the publication fixture");
        }
    }
    if (chdir(root) != 0)
    {
        fail("can't return to %s", root);
    }
    pass("driver versions and descriptions retain their contracts; publication skips unchanged copies, publishes or removes buster-ld with the "
         "executable, removes build/compiler for a tree without one, and preserves every output on staging failure");
}

// BusterCodegen.cmake's mapping of llvm-config's system libraries: one named by a path the host lacks (the official
// release names Ubuntu's static zstd, which the 9700X's Arch host has as /usr/lib/libzstd.so) links by its name, and
// every other entry is kept as given, in its order. Hosted runners have Ubuntu's paths, so their builds never map one.
static void check_codegen_system_libraries(void)
{
    char present[PATH_MAX];
    char script[PATH_MAX];
    char text[6 * PATH_MAX];
    char expected[3 * PATH_MAX];
    snprintf(present, sizeof(present), "%s/libpresent.a", work);
    snprintf(script, sizeof(script), "%s/system-libraries.cmake", work);
    write_file(present, "!<arch>\n", 0644);
    // The host's library directories: one with a development link (libdevelopment.so) and its runtime file, one with
    // a runtime file alone (libruntime.so.2), its longer name's too.
    char directories[PATH_MAX];
    char file[PATH_MAX + 64];
    snprintf(directories, sizeof(directories), "%s/system-libraries", work);
    mkdir(directories, 0755);
    snprintf(file, sizeof(file), "%s/libdevelopment.so", directories);
    write_file(file, "", 0644);
    snprintf(file, sizeof(file), "%s/libdevelopment.so.1", directories);
    write_file(file, "", 0644);
    snprintf(file, sizeof(file), "%s/libruntime.so.2.5", directories);
    write_file(file, "", 0644);
    snprintf(file, sizeof(file), "%s/libruntime.so.2", directories);
    write_file(file, "", 0644);
    snprintf(text, sizeof(text),
        "set(BUSTER_CODEGEN_LIBRARY_DIRECTORIES \"%s/absent\" \"%s\")\n"
        "include(\"%s/cmake/BusterCodegen.cmake\")\n"
        "buster_codegen_system_libraries(libraries -lrt /buster-absent/x86_64-linux-gnu/libzstd.a \"%s\" /buster-absent/libxml2.so.2 "
        "/buster-absent/libdevelopment.a /buster-absent/libruntime.a -lm)\n"
        "message(\"libraries: ${libraries}\")\n",
        directories, directories, root, present);
    write_file(script, text, 0644);
    snprintf(expected, sizeof(expected), "libraries: -lrt;-lzstd;%s;-lxml2;-ldevelopment;%s/libruntime.so.2;-lm\n", present, directories);
    char* argv[] = { "cmake", "-P", script, 0 };
    Text log = capture(argv);
    if (strcmp(log.data, expected) != 0)
    {
        fail("BusterCodegen.cmake's system libraries: expected \"%s\", got \"%s\"", expected, log.data);
    }
    free(log.data);
    pass("llvm-config's system libraries at paths the host lacks link by name, or by their runtime file's path where the host has no development file, the others as given");
}

// BusterSettings.cmake takes a linker for lld by its --version, with or without a distribution's name before LLD (#6030):
// it links with -O0 (#652) and the start's code order (#1444). No other linker's version reads as lld's.
static void check_linker_versions(void)
{
    static const struct
    {
        const char* version;
        // The end of the linker's script after it prints `version`.
        const char* end;
        bool lld;
    } cases[] = {
        { "LLD 23.1.4 (compatible with GNU linkers)", "exit 0", true },
        { "Ubuntu LLD 23.1.8 (compatible with GNU linkers)", "exit 0", true },
        { "Android (1234, based on r5) LLD 21.0.0 (compatible with GNU linkers)", "exit 0", true },
        { "GNU ld (GNU Binutils for Ubuntu) 2.46", "exit 0", false },
        { "mold 2.41.0 (compatible with GNU ld)", "exit 0", false },
        { "Wild 0.10.0 (compatible with GNU linkers)", "exit 0", false },
        { "buster link-foreign (GNU ld-compatible, development build)", "exit 0", false },
        // Others that name LLD: in their banner, on a later line, and in the diagnostic of a --version that fails.
        { "mold 2.41.0 (compatible with GNU ld and LLD 23)", "exit 0", false },
        { "GNU ld (reads the options of LLD 23.1.8) 2.46", "exit 0", false },
        { "Other linker 1.0", "echo 'LLD 23.1.8 is compatible'; exit 0", false },
        { "Ubuntu LLD 23.1.8 (compatible with GNU linkers)", "exit 1", false },
        { "Other linker 1.0", "echo 'LLD 23.1.8 not found' >&2; exit 0", false },
    };
    char linker[PATH_MAX];
    char script[PATH_MAX];
    char text[4 * PATH_MAX];
    snprintf(linker, sizeof(linker), "%s/versioned-linker", work);
    snprintf(script, sizeof(script), "%s/linker-versions.cmake", work);
    snprintf(text, sizeof(text),
        "cmake_minimum_required(VERSION 3.25)\n"
        "include(\"%s/cmake/BusterSettings.cmake\")\n"
        "set(BUSTER_LINKER \"%s\")\n"
        "buster_settings_linker()\n"
        "string(FIND \"${buster_linker_flags}\" \"-Wl,-O0\" option)\n"
        "if((buster_lld AND option EQUAL -1) OR (NOT buster_lld AND NOT option EQUAL -1))\n"
        "    message(FATAL_ERROR \"lld ${buster_lld} with the flags ${buster_linker_flags}\")\n"
        "endif()\n"
        "message(\"lld: ${buster_lld}\")\n",
        root, linker);
    write_file(script, text, 0644);
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        snprintf(text, sizeof(text), "#!/bin/sh\necho '%s'\n%s\n", cases[i].version, cases[i].end);
        write_file(linker, text, 0755);
        char* argv[] = { "cmake", "-P", script, 0 };
        Text log = capture(argv);
        if (strcmp(log.data, cases[i].lld ? "lld: TRUE\n" : "lld: FALSE\n") != 0)
        {
            fail("BusterSettings.cmake on a linker that prints \"%s\" and ends with \"%s\": lld expected %s, got \"%s\"", cases[i].version, cases[i].end,
                 cases[i].lld ? "TRUE" : "FALSE", log.data);
        }
        // The retargeting check above reads the banner of a linker whose --version succeeds by the same rule.
        if (strcmp(cases[i].end, "exit 0") == 0 && lld_banner(cases[i].version) != cases[i].lld)
        {
            fail("lld_banner and BusterSettings.cmake disagree on \"%s\"", cases[i].version);
        }
        free(log.data);
    }
    pass("a linker is lld by its --version, with or without a distribution's name before it, and no other linker is");
}

// Exercise the real CMake split/merge helpers on two independent translation units with colliding private names.
// Copies keep the source edits, malformed IR and export-manifest failures inside the disposable fixture tree.
static void check_split_first(void);
static void check_join_unreferenced(void);
static void check_split_padded_starts(void);

// Whether every "command" of `path` compiles into the configuration `config`'s objects, by its
// -o argument (CMake 3.25's entries have no "output"), and there is one.
static bool compile_commands_file_of(const char* path, const char* config)
{
    Text text = read_file(path);
    char directory[64];
    snprintf(directory, sizeof(directory), ".dir/%s/", config);
    uint32_t count = 0;
    bool result = true;
    for (char* command = strstr(text.data, "\"command\""); command != 0; command = strstr(command + 1, "\"command\""))
    {
        char* end = strchr(command, '\n');
        if (end != 0)
        {
            *end = 0;
        }
        char* object = strstr(command, " -o ");
        char* after = object != 0 ? strchr(object + 4, ' ') : 0;
        if (after != 0)
        {
            *after = 0;
        }
        result = result && object != 0 && strstr(object, directory) != 0;
        count += 1;
        command = end != 0 ? end : command + strlen(command);
    }
    free(text.data);
    return result && count != 0;
}

static void check_parallel_codegen(void)
{
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/codegen", work);
    if (mkdir(directory, 0755) != 0 || chdir(directory) != 0 || mkdir("source", 0755) != 0)
    {
        fail("can't create the parallel-codegen fixture");
    }
    const char* files[] = { "CMakeLists.txt", "fixture_test.h", "checker_test.c", "backend_test.c", "main_test.c" };
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        char input[PATH_MAX];
        char output[PATH_MAX];
        snprintf(input, sizeof(input), "%s/src/samples/tools/codegen/%s", root, files[i]);
        snprintf(output, sizeof(output), "source/%s", files[i]);
        Text source = read_file(input);
        write_file(output, source.data, 0644);
        free(source.data);
    }
    char module[PATH_MAX];
    snprintf(module, sizeof(module), "-DBUSTER_CODEGEN_MODULE_DIR=%s/cmake", root);
    char* configure[] = { "cmake", "-S", "source", "-B", "out", "-G", "Ninja Multi-Config",
        "-DCMAKE_C_COMPILER=clang", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", module, "-DBUSTER_FIXTURE_FAIL_SPLIT=OFF", 0 };
    char* build[] = { "cmake", "--build", "out", "--config", "Release", "--parallel", "1", 0 };
    char* execute[] = { "out/Release/codegen_fixture", 0 };
    Text log = capture(configure);
    free(log.data);
    log = capture(build);
    free(log.data);
    log = capture(execute);
    free(log.data);
    const char* alpha = "out/Release/codegen/main_unit_checker/native.o";
    const char* beta = "out/Release/codegen/main_unit_backend/native.o";
    const char* binary = "out/Release/codegen_fixture";
    const struct stat initial_alpha = status_of(alpha);
    const struct stat initial_beta = status_of(beta);
    const struct stat initial_binary = status_of(binary);
    const char* exports = "out/Release/codegen/main_unit_checker/exports.txt";
    const struct stat initial_exports = status_of(exports);
    // BusterCodegen.cmake's eight code parts and the data part (src/buster/tools/codegen/split.c).
    enum
    {
        BUSTER_CODEGEN_FIXTURE_PARTITIONS = 9,
    };
    char partitions[BUSTER_CODEGEN_FIXTURE_PARTITIONS][PATH_MAX];
    struct stat initial_partitions[BUSTER_CODEGEN_FIXTURE_PARTITIONS];
    for (uint32_t part = 0; part < BUSTER_CODEGEN_FIXTURE_PARTITIONS; part += 1)
    {
        snprintf(partitions[part], sizeof(partitions[part]), "out/Release/codegen/main_unit_checker/part%u.bc", part);
        initial_partitions[part] = status_of(partitions[part]);
    }
    char* copy_alpha[] = { "cp", (char*)alpha, "expected-alpha.o", 0 };
    char* copy_beta[] = { "cp", (char*)beta, "expected-beta.o", 0 };
    if (run(0, 0, copy_alpha) != 0 || run(0, 0, copy_beta) != 0)
    {
        fail("can't preserve the native-code fixture outputs");
    }
    Text database = read_file("out/compile_commands.json");
    uint32_t commands = 0;
    for (const char* cursor = database.data; (cursor = strstr(cursor, "\"command\"")) != 0; cursor += 9)
    {
        commands += 1;
    }
    if (commands != 3 || strstr(database.data, ".bc") != 0 || !compile_commands_file_of("out/compile_commands.json", "Release"))
    {
        fail("generated IR jobs leaked into the source compilation database");
    }
    free(database.data);
    log = capture(build);
    if (strstr(log.data, "no work to do") == 0 || !same_time(status_of(alpha), initial_alpha) ||
        !same_time(status_of(beta), initial_beta) || !same_time(status_of(binary), initial_binary))
    {
        fail("an unchanged parallel-codegen graph rebuilt an output: %s", log.data);
    }
    free(log.data);
    Text original_checker = read_file("source/checker_test.c");
    // A real source-byte change with identical optimized IR, then a timestamp-only change, must both keep every
    // partition and export mtime. Their completed split stamps alone must not schedule native work or relink.
    for (uint32_t edit = 0; edit < 2; edit += 1)
    {
        if (edit == 0)
        {
            FILE* comment = fopen("source/checker_test.c", "a");
            if (comment == 0 || fputs("\n// A source-only edit reuses unchanged optimized partitions.\n", comment) == EOF || fclose(comment) != 0)
            {
                fail("can't append the checker fixture comment");
            }
        }
        else if (utimensat(AT_FDCWD, "source/checker_test.c", 0, 0) != 0)
        {
            fail("can't update the checker fixture timestamp");
        }
        log = capture(build);
        if (strstr(log.data, "checker_test.c.o") == 0 || strstr(log.data, "Partitioning main_unit_checker's") == 0 ||
            strstr(log.data, "native part") != 0 || strstr(log.data, "Combining") != 0 || strstr(log.data, "Linking") != 0 ||
            !same_time(status_of(alpha), initial_alpha) || !same_time(status_of(beta), initial_beta) ||
            !same_time(status_of(binary), initial_binary) || !same_time(status_of(exports), initial_exports))
        {
            fail("an unchanged optimized module repeated native work or changed an export mtime: %s", log.data);
        }
        free(log.data);
        for (uint32_t part = 0; part < BUSTER_CODEGEN_FIXTURE_PARTITIONS; part += 1)
        {
            if (!same_time(status_of(partitions[part]), initial_partitions[part]))
            {
                fail("a source-only edit rewrote unchanged partition %u", part);
            }
        }
    }

    // Change one private data initializer without changing the module's declarations or public boundary. Exactly
    // its defining part, the data part, must compile again; the code parts and the other translation unit are reused.
    char* initializer = strstr(original_checker.data, "private_data = 10");
    char* value = initializer != 0 ? strstr(initializer, "10") : 0;
    if (value == 0)
    {
        fail("can't find the private data initializer");
    }
    value[1] = '1';
    write_file("source/checker_test.c", original_checker.data, 0644);
    value[1] = '0';
    log = capture(build);
    uint32_t changed_partitions = 0;
    uint32_t native_jobs = 0;
    for (uint32_t part = 0; part < BUSTER_CODEGEN_FIXTURE_PARTITIONS; part += 1)
    {
        changed_partitions += !same_time(status_of(partitions[part]), initial_partitions[part]);
    }
    for (const char* cursor = log.data; (cursor = strstr(cursor, "Generating main_unit_checker's native part")) != 0; cursor += 1)
    {
        native_jobs += 1;
    }
    if (changed_partitions != 1 || native_jobs != 1 || strstr(log.data, "main_unit_backend") != 0 ||
        strstr(log.data, "Combining main_unit_checker's") == 0 || strstr(log.data, "Linking") == 0 ||
        same_time(status_of(alpha), initial_alpha) || same_bytes(alpha, "expected-alpha.o") ||
        !same_time(status_of(beta), initial_beta) || !same_time(status_of(exports), initial_exports))
    {
        fail("a private content edit didn't rebuild exactly its native partition and unit: %s", log.data);
    }
    free(log.data);
    write_file("source/checker_test.c", original_checker.data, 0644);
    free(original_checker.data);
    log = capture(build);
    free(log.data);
    if (!same_bytes(alpha, "expected-alpha.o") || !same_time(status_of(beta), initial_beta))
    {
        fail("restoring the private initializer didn't restore deterministic native output");
    }
    const struct stat before_main_alpha = status_of(alpha);
    if (utimensat(AT_FDCWD, "source/main_test.c", 0, 0) != 0)
    {
        fail("can't update the unrelated fixture source");
    }
    log = capture(build);
    if (strstr(log.data, "Partitioning") != 0 || strstr(log.data, "Combining") != 0 ||
        !same_time(status_of(alpha), before_main_alpha) || !same_time(status_of(beta), initial_beta))
    {
        fail("an unrelated source edit repeated cached native generation: %s", log.data);
    }
    free(log.data);
    if (unlink("out/Release/codegen/main_unit_checker/part3.bc") != 0)
    {
        fail("can't remove a generated IR partition");
    }
    log = capture(build);
    if (strstr(log.data, "Partitioning main_unit_checker's") == 0 || strstr(log.data, "main_unit_backend") != 0 ||
        !same_bytes(alpha, "expected-alpha.o") || !same_bytes(beta, "expected-beta.o"))
    {
        fail("a missing partition wasn't restored in its own unit: %s", log.data);
    }
    free(log.data);

    // A failed backend and a failed export restoration must both stop before replacing the native object or link.
    const struct stat before_failure_alpha = status_of(alpha);
    const struct stat before_failure_binary = status_of(binary);
    write_file("out/Release/codegen/main_unit_checker/part3.bc", "invalid LLVM IR\n", 0644);
    if (run("backend-failure.log", 0, build) == 0 || !same_time(status_of(alpha), before_failure_alpha) ||
        !same_time(status_of(binary), before_failure_binary))
    {
        fail("a failed IR backend replaced a completed native object or executable");
    }
    if (unlink("out/Release/codegen/main_unit_checker/part3.bc") != 0)
    {
        fail("can't remove the malformed IR partition");
    }
    log = capture(build);
    free(log.data);
    Text original_exports = read_file(exports);
    write_file(exports, "missing_public_definition\n", 0644);
    const struct stat before_merge_alpha = status_of(alpha);
    const struct stat before_merge_binary = status_of(binary);
    if (run("merge-failure.log", 0, build) == 0 || !same_time(status_of(alpha), before_merge_alpha) ||
        !same_time(status_of(binary), before_merge_binary))
    {
        fail("a failed public-symbol restoration replaced a completed output");
    }
    write_file(exports, original_exports.data, 0644);
    free(original_exports.data);
    log = capture(build);
    free(log.data);
    configure[10] = "-DBUSTER_FIXTURE_FAIL_SPLIT=ON";
    log = capture(configure);
    free(log.data);
    const struct stat before_split_binary = status_of(binary);
    if (run("split-failure.log", 0, build) == 0 || !same_time(status_of(binary), before_split_binary))
    {
        fail("a failed splitter replaced the completed executable");
    }
    configure[10] = "-DBUSTER_FIXTURE_FAIL_SPLIT=OFF";
    log = capture(configure);
    free(log.data);
    log = capture(build);
    free(log.data);

    // C-to-IR cannot diagnose target assembly. The native jobs must retain -Werror for those late diagnostics.
    Text original_source = read_file("source/checker_test.c");
    FILE* warning = fopen("source/checker_test.c", "a");
    if (warning == 0 || fputs("\n__attribute__((used)) static int codegen_warning(int value)\n{\n"
        "    __asm__ volatile(\".warning \\\"codegen diagnostic fixture\\\"\" : \"+r\"(value));\n"
        "    return value;\n}\n", warning) == EOF || fclose(warning) != 0)
    {
        fail("can't append the inline-assembly diagnostic fixture");
    }
    const struct stat before_warning_binary = status_of(binary);
    if (run("warning-failure.log", 0, build) == 0 || !same_time(status_of(binary), before_warning_binary))
    {
        fail("the partition backend accepted an inline-assembly warning under -Werror");
    }
    Text diagnostic = read_file("warning-failure.log");
    if (strstr(diagnostic.data, "codegen diagnostic fixture") == 0 || strstr(diagnostic.data, "-Winline-asm") == 0)
    {
        fail("the inline-assembly fixture failed without its intended diagnostic: %s", diagnostic.data);
    }
    free(diagnostic.data);
    write_file("source/checker_test.c", original_source.data, 0644);
    free(original_source.data);
    log = capture(build);
    free(log.data);
    log = capture(execute);
    free(log.data);
    if (!same_bytes(alpha, "expected-alpha.o") || !same_bytes(beta, "expected-beta.o"))
    {
        fail("recovered native partitions weren't deterministic");
    }
    log = capture(build);
    if (strstr(log.data, "no work to do") == 0)
    {
        fail("the recovered codegen graph was not unchanged: %s", log.data);
    }
    free(log.data);
    check_split_first();
    check_join_unreferenced();
    check_split_padded_starts();
    if (chdir(root) != 0)
    {
        fail("can't return to %s", root);
    }
    pass("parallel native jobs preserve private function/data/TLS and public/weak bindings, source ownership, caching, failures and -Werror");
}

// The line of `text` that holds `needle`, as a string of its own in `line`, or false when none does.
static bool line_holding(const char* text, const char* needle, char* line, size_t size)
{
    const char* found = strstr(text, needle);
    bool held = found != 0;
    if (held)
    {
        const char* start = found;
        while (start != text && start[-1] != '\n')
        {
            start -= 1;
        }
        const char* end = strchr(found, '\n');
        const size_t length = end != 0 ? (size_t)(end - start) : strlen(start);
        snprintf(line, size, "%.*s", (int)length, start);
    }
    return held;
}

// The start's order inside a named section (#1444, src/buster/tools/codegen/split.c --first, which the build no longer
// passes: no unit has code in .text.buster_checker since #5156), run in the parallel-codegen fixture's directory with
// the splitter it built: the functions a list names that a module defines in a named section go first in that section,
// in the
// list's order, and the rest keep theirs; a listed function outside any named section, and a name the module doesn't
// define, move nothing; and a list that moves nothing fails the split.
static void check_split_first(void)
{
    write_file("first.c",
               "#pragma clang section text = \".text.fixture_first\"\n"
               "__attribute__((noinline)) int first_a(int x) { return x + 1; }\n"
               "__attribute__((noinline)) int first_b(int x) { return x * 3; }\n"
               "__attribute__((noinline)) int first_c(int x) { return x - 5; }\n"
               "__attribute__((noinline)) int first_d(int x) { return x ^ 7; }\n"
               "#pragma clang section text = \"\"\n"
               "__attribute__((noinline)) int first_plain(int x) { return x << 1; }\n"
               "int first_entry(int x) { return first_a(x) + first_b(x) + first_c(x) + first_d(x) + first_plain(x); }\n",
               0644);
    write_file("first.txt", "first_c\nfirst_missing\nfirst_plain\nfirst_a\n", 0644);
    write_file("stale.txt", "first_missing\nfirst_plain\n", 0644);
    char* compile[] = { "clang", "-O2", "-emit-llvm", "-c", "first.c", "-o", "first.bc", 0 };
    char* parts[] = { "mkdir", "-p", "first-parts", "stale-parts", 0 };
    char* split[] = { "out/codegen-tools/split", "first.bc", "1", "first-parts", "--first", "first.txt", 0 };
    char* stale[] = { "out/codegen-tools/split", "first.bc", "1", "stale-parts", "--first", "stale.txt", 0 };
    char* generate[] = { "clang", "-c", "-x", "ir", "first-parts/part0.bc", "-o", "first-parts/part0.o", 0 };
    char* sections[] = { "readelf", "-SW", "first-parts/part0.o", 0 };
    char* symbols[] = { "readelf", "-sW", "first-parts/part0.o", 0 };
    Text log = capture(compile);
    free(log.data);
    log = capture(parts);
    free(log.data);
    log = capture(split);
    free(log.data);
    if (run("stale-split.log", 0, stale) == 0)
    {
        fail("the split took a start list that names no function of the module's named sections");
    }
    log = capture(generate);
    free(log.data);
    // The section's index, then its functions by address.
    Text table = capture(sections);
    char line[512];
    unsigned index = 0;
    const char* bracket = line_holding(table.data, " .text.fixture_first ", line, sizeof(line)) ? strchr(line, '[') : 0;
    if (bracket == 0 || sscanf(bracket + 1, "%u", &index) != 1)
    {
        fail("the split's part has no .text.fixture_first: %s", table.data);
    }
    free(table.data);
    // The section's functions (readelf -sW: Num: Value Size Type Bind Vis Ndx Name), by address.
    Text listing = capture(symbols);
    unsigned long long values[8];
    char names[8][64];
    uint32_t count = 0;
    for (char* row = strtok(listing.data, "\n"); row != 0; row = strtok(0, "\n"))
    {
        unsigned long long value = 0;
        char type[16];
        char section[16];
        char name[64];
        if (sscanf(row, "%*s %llx %*s %15s %*s %*s %15s %63s", &value, type, section, name) == 4 && strcmp(type, "FUNC") == 0 &&
            (unsigned)strtoul(section, 0, 10) == index && strcmp(section, "UND") != 0 && count < 8)
        {
            uint32_t at = count;
            while (at != 0 && values[at - 1] > value)
            {
                values[at] = values[at - 1];
                memcpy(names[at], names[at - 1], sizeof(names[at]));
                at -= 1;
            }
            values[at] = value;
            snprintf(names[at], sizeof(names[at]), "%s", name);
            count += 1;
        }
    }
    free(listing.data);
    char order[8 * 64 + 8] = "";
    for (uint32_t i = 0; i < count; i += 1)
    {
        snprintf(order + strlen(order), sizeof(order) - strlen(order), "%s ", names[i]);
    }
    if (strcmp(order, "first_c first_a first_b first_d ") != 0)
    {
        fail("the split's start list didn't put first_c and first_a first in .text.fixture_first, the rest in order: %s", order);
    }
    pass("the split puts a start list's functions of a named section first in it, in the list's order, and refuses a stale list");
}

// The join's unreferenced sections (src/buster/tools/codegen/unreferenced.c, #2559), run in the parallel-codegen
// fixture's directory with the tool it built, on two parts as presplit leaves them: an aliased function
// (NAME.buster_split) that no part calls goes, with the static function only it calls and the jump table it alone
// reads; one another part calls stays, as do the parts' exports and what they call; and an aliased function that only
// dead code calls goes too.
static void check_join_unreferenced(void)
{
    write_file("unreferenced_a.c",
               "__attribute__((noinline)) static int lone(int x) { return x * 5; }\n"
               "__attribute__((noinline)) static int kept(int x) { return x + 2; }\n"
               "__attribute__((visibility(\"hidden\"))) int dead(int x) __asm__(\"dead.buster_split\");\n"
               "__attribute__((visibility(\"hidden\"))) int live(int x) __asm__(\"live.buster_split\");\n"
               "int dead(int x)\n"
               "{\n"
               "    switch (x)\n"
               "    {\n"
               "    case 0: return lone(x);\n"
               "    case 1: return lone(x + 3) ^ 9;\n"
               "    case 2: return x * x + 7;\n"
               "    case 3: return lone(x) - 11;\n"
               "    case 4: return x << 3;\n"
               "    case 5: return lone(x * 7);\n"
               "    case 6: return 99 - x;\n"
               "    default: return 0;\n"
               "    }\n"
               "}\n"
               "int unreferenced_entry(int x) { return kept(x) + live(x); }\n",
               0644);
    write_file("unreferenced_b.c",
               "const char same_name __attribute__((section(\".rodata.twice\"))) = 1;\n"
               "__attribute__((noinline)) static int orphan(int x) { return x - 4; }\n"
               "__attribute__((visibility(\"hidden\"))) int dead_too(int x) __asm__(\"dead_too.buster_split\");\n"
               "__attribute__((visibility(\"hidden\"))) int chained(int x) __asm__(\"chained.buster_split\");\n"
               "__attribute__((visibility(\"hidden\"))) int live(int x) __asm__(\"live.buster_split\");\n"
               "__attribute__((noinline)) int chained(int x) { return x * 11; }\n"
               "int dead_too(int x) { return orphan(x) + chained(x); }\n"
               "int live(int x) { return x ^ 3; }\n",
               0644);
    // File-qualified script entries affect every section with that spelling in the part.
    write_file("unreferenced_names.s",
               ".section .rodata.twice,\"a\",@progbits,unique,1\n.byte 1\n"
               ".section .rodata.twice,\"a\",@progbits,unique,2\n.byte 2\n"
               ".section .rodata.shared,\"a\",@progbits,unique,3\n.byte 3\n"
               ".section .rodata.shared,\"a\",@progbits,unique,4\n.globl shared\nshared: .byte 4\n",
               0644);
    // The fixture's units split after the optimizer, whose join doesn't run the tool: its target builds it.
    char* tools[] = { "cmake", "--build", "out", "--config", "Release", "--target", "buster_codegen_splitter", 0 };
    char* compile_a[] = { "clang", "-O2", "-ffunction-sections", "-c", "unreferenced_a.c", "-o", "unreferenced_a.o", 0 };
    char* compile_b[] = { "clang", "-O2", "-ffunction-sections", "-c", "unreferenced_b.c", "-o", "unreferenced_b.o", 0 };
    char* compile_names[] = { "clang", "-c", "unreferenced_names.s", "-o", "unreferenced_names.o", 0 };
    char* find[] = { "out/codegen-tools/unreferenced", "unreferenced.lines", "unreferenced_a.o", "unreferenced_b.o", "unreferenced_names.o", 0 };
    char* sections[] = { "readelf", "-SW", "unreferenced_a.o", 0 };
    Text log = capture(tools);
    free(log.data);
    log = capture(compile_a);
    free(log.data);
    log = capture(compile_b);
    free(log.data);
    log = capture(compile_names);
    free(log.data);
    log = capture(find);
    free(log.data);
    Text lines = read_file("unreferenced.lines");
    const char* const gone[] = {
        "\"unreferenced_a.o\"(.text.dead.buster_split)",
        "\"unreferenced_a.o\"(.text.lone)",
        "\"unreferenced_b.o\"(.text.dead_too.buster_split)",
        "\"unreferenced_b.o\"(.text.orphan)",
        "\"unreferenced_b.o\"(.text.chained.buster_split)",
    };
    const char* const kept[] = { "(.text.kept)", "(.text.live.buster_split)", "(.text.unreferenced_entry)", "(.rodata.shared)", "\"unreferenced_b.o\"(.rodata.twice)" };
    if (occurrences("unreferenced.lines", "\"unreferenced_names.o\"(.rodata.twice)") != 2)
    {
        fail("the join must emit one line per dead section sharing a spelling in its part: %s", lines.data);
    }
    for (uint32_t i = 0; i < sizeof(gone) / sizeof(gone[0]); i += 1)
    {
        if (strstr(lines.data, gone[i]) == 0)
        {
            fail("the join's unreferenced sections lack %s: %s", gone[i], lines.data);
        }
    }
    for (uint32_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i += 1)
    {
        if (strstr(lines.data, kept[i]) != 0)
        {
            fail("the join's unreferenced sections name the live %s: %s", kept[i], lines.data);
        }
    }
    // The dead function's jump table, where the code generator gave it one.
    Text table = capture(sections);
    if (strstr(table.data, " .rodata.dead.buster_split ") != 0 && strstr(lines.data, "\"unreferenced_a.o\"(.rodata.dead.buster_split)") == 0)
    {
        fail("the join's unreferenced sections keep the dead function's jump table: %s", lines.data);
    }
    free(table.data);
    free(lines.data);
    pass("the join discards the parts' aliased functions no live code calls, with what only they reach, and keeps the rest");
}

// The part a plan starts each part at, from the split's --report lines ("split: part P: functions [I, J), ..."), into
// `starts` (at most 8 parts); how many it printed.
static uint32_t split_report_starts(const char* report, uint32_t* starts)
{
    uint32_t count = 0;
    for (const char* line = strstr(report, "split: part "); line != 0 && count < 8; line = strstr(line + 1, "split: part "))
    {
        unsigned part = 0;
        unsigned first = 0;
        if (sscanf(line, "split: part %u: functions [%u,", &part, &first) == 2 && part == count)
        {
            starts[count] = first;
            count += 1;
        }
    }
    return count;
}

// A sanitizer build's plan (#2639, src/buster/tools/codegen/split.c --padded-starts and --codegen-costs), run in the
// parallel-codegen fixture's directory with the splitter it built. Three heavy functions, then a 64-byte-aligned one
// and a fourth heavy one, in two parts: Release's plan starts the second part at the aligned function, since a part
// starts at a function
// of the greatest alignment it holds, and leaves three heavy functions in the first; --padded-starts starts it at the
// third heavy one, before the aligned function, and the relocatable link of the parts pads its start so that the aligned
// function stays aligned. --codegen-costs plans too.
static void check_split_padded_starts(void)
{
    char source[16384] = "";
    const char* const heavy[] = { "pad_x", "pad_y", "pad_z", "pad_wide", "pad_u" };
    for (uint32_t f = 0; f < 5; f += 1)
    {
        size_t at = strlen(source);
        if (f == 3)
        {
            snprintf(source + at, sizeof(source) - at, "__attribute__((noinline, aligned(64))) int pad_wide(const int* p) { return p[0] + 1; }\n");
        }
        else
        {
            at += (size_t)snprintf(source + at, sizeof(source) - at, "__attribute__((noinline)) int %s(const int* p) { return 0", heavy[f]);
            for (uint32_t term = 0; term < 150; term += 1)
            {
                at += (size_t)snprintf(source + at, sizeof(source) - at, " ^ p[%u] * %u", term, 2 * term + 3);
            }
            snprintf(source + at, sizeof(source) - at, ";\n}\n");
        }
    }
    const size_t at = strlen(source);
    snprintf(source + at, sizeof(source) - at, "int pad_entry(const int* p) { return pad_x(p) + pad_y(p) + pad_z(p) + pad_wide(p) + pad_u(p); }\n");
    write_file("padded.c", source, 0644);
    // Unvectorized, so that the heavy functions' instructions are many.
    char* compile[] = { "clang", "-O2", "-fno-vectorize", "-fno-slp-vectorize", "-emit-llvm", "-c", "padded.c", "-o", "padded.bc", 0 };
    char* parts[] = { "mkdir", "-p", "release-parts", "padded-parts", "costs-parts", 0 };
    char* release[] = { "out/codegen-tools/split", "padded.bc", "2", "release-parts", "--report", 0 };
    char* padded[] = { "out/codegen-tools/split", "padded.bc", "2", "padded-parts", "--report", "--padded-starts", 0 };
    char* costs[] = { "out/codegen-tools/split", "padded.bc", "2", "costs-parts", "--report", "--codegen-costs", "--padded-starts", 0 };
    char* generate0[] = { "clang", "-c", "-x", "ir", "padded-parts/part0.bc", "-o", "padded-parts/part0.o", 0 };
    char* generate1[] = { "clang", "-c", "-x", "ir", "padded-parts/part1.bc", "-o", "padded-parts/part1.o", 0 };
    char* join[] = { "ld", "-r", "padded-parts/part0.o", "padded-parts/part1.o", "-o", "padded-parts/joined.o", 0 };
    char* symbols[] = { "readelf", "-sW", "padded-parts/joined.o", 0 };
    Text log = capture(compile);
    free(log.data);
    log = capture(parts);
    free(log.data);
    uint32_t release_starts[8];
    uint32_t padded_starts[8];
    uint32_t costs_starts[8];
    log = capture(release);
    const uint32_t release_count = split_report_starts(log.data, release_starts);
    free(log.data);
    log = capture(padded);
    const uint32_t padded_count = split_report_starts(log.data, padded_starts);
    free(log.data);
    log = capture(costs);
    const uint32_t costs_count = split_report_starts(log.data, costs_starts);
    free(log.data);
    // The module's functions in order: pad_x 0, pad_y 1, pad_z 2, pad_wide 3, pad_u 4, pad_entry 5.
    if (release_count != 2 || release_starts[1] != 3)
    {
        fail("Release's plan didn't start the second part at the aligned function pad_wide (3): %u parts, %u", release_count, release_count == 2 ? release_starts[1] : 0);
    }
    if (padded_count != 2 || padded_starts[1] != 2 || costs_count != 2 || costs_starts[1] != 2)
    {
        fail("the padded plans didn't start the second part at pad_z (2), before pad_wide: %u", padded_count == 2 ? padded_starts[1] : 0);
    }
    log = capture(generate0);
    free(log.data);
    log = capture(generate1);
    free(log.data);
    log = capture(join);
    free(log.data);
    // readelf -sW: Num: Value Size Type Bind Vis Ndx Name.
    Text listing = capture(symbols);
    char line[512];
    unsigned long long value = 1;
    if (!line_holding(listing.data, " pad_wide", line, sizeof(line)) || sscanf(line, "%*s %llx", &value) != 1 || value % 64 != 0)
    {
        fail("the joined parts of the padded plan left pad_wide unaligned (%llx): %s", value, listing.data);
    }
    free(listing.data);
    pass("a sanitizer build's plan starts a part before an aligned function, which the relocatable link keeps aligned");
}

// The parts of a sanitizer build's units (#2639), on the fixture's two units: AddressSanitizer's joined objects keep
// their module constructor's comdat group, which llvm-objcopy clears and the join restores
// (src/buster/tools/codegen/comdat.c), so that the executable has one constructor for every unit, as single compiles
// give it; MemorySanitizer's keep their constructor's retained section, which llvm.used gives it; and both executables
// run.
static void check_parallel_codegen_sanitizers(void)
{
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/codegen", work);
    if (chdir(directory) != 0)
    {
        fail("can't enter the parallel-codegen fixture");
    }
    const char* const sanitizers[] = { "address", "memory" };
    for (uint32_t i = 0; i < sizeof(sanitizers) / sizeof(sanitizers[0]); i += 1)
    {
        char tree[64];
        char setting[128];
        char module[PATH_MAX];
        char executable[PATH_MAX];
        char native[PATH_MAX];
        snprintf(tree, sizeof(tree), "out-%s", sanitizers[i]);
        snprintf(setting, sizeof(setting), "-DBUSTER_FIXTURE_SANITIZER=%s", sanitizers[i]);
        snprintf(module, sizeof(module), "-DBUSTER_CODEGEN_MODULE_DIR=%s/cmake", root);
        snprintf(executable, sizeof(executable), "%s/Release/codegen_fixture", tree);
        snprintf(native, sizeof(native), "%s/Release/codegen/main_unit_checker/native.o", tree);
        char* configure[] = { "cmake", "-S", "source", "-B", tree, "-G", "Ninja Multi-Config", "-DCMAKE_C_COMPILER=clang", module, setting, 0 };
        char* build[] = { "cmake", "--build", tree, "--config", "Release", "--parallel", "1", 0 };
        char* execute[] = { executable, 0 };
        Text log = capture(configure);
        free(log.data);
        log = capture(build);
        if (strstr(log.data, "Combining main_unit_checker's native parts") == 0)
        {
            fail("the %s fixture's units weren't generated in parts: %s", sanitizers[i], log.data);
        }
        free(log.data);
        // A sanitizer build's parts are planned for its longest part (BusterCodegen.cmake), Release's not.
        char rules[PATH_MAX];
        snprintf(rules, sizeof(rules), "%s/CMakeFiles/impl-Release.ninja", tree);
        Text graph = read_file(rules);
        if (strstr(graph.data, "--codegen-costs;--padded-starts") == 0)
        {
            fail("the %s fixture's split doesn't plan with --codegen-costs and --padded-starts", sanitizers[i]);
        }
        free(graph.data);
        if (i == 0)
        {
            graph = read_file("out/CMakeFiles/impl-Release.ninja");
            if (strstr(graph.data, "--padded-starts") != 0)
            {
                fail("the fixture's Release split plans as a sanitizer build's");
            }
            free(graph.data);
        }
        log = capture(execute);
        free(log.data);
        char line[512];
        if (i == 0)
        {
            char* groups[] = { "readelf", "-gW", native, 0 };
            Text text = capture(groups);
            if (!line_holding(text.data, "[asan.module_ctor]", line, sizeof(line)) || strncmp(line, "COMDAT group section", 20) != 0)
            {
                fail("the joined AddressSanitizer object lost its constructor's comdat group: %s", text.data);
            }
            free(text.data);
            char* symbols[] = { "nm", executable, 0 };
            text = capture(symbols);
            uint32_t constructors = 0;
            for (const char* cursor = text.data; (cursor = strstr(cursor, " asan.module_ctor\n")) != 0; cursor += 1)
            {
                constructors += 1;
            }
            if (constructors != 1)
            {
                fail("the AddressSanitizer fixture has %u module constructors, not its units' one", constructors);
            }
            free(text.data);
        }
        else
        {
            char* sections[] = { "readelf", "-SW", native, 0 };
            Text text = capture(sections);
            if (!line_holding(text.data, ".text.msan.module_ctor", line, sizeof(line)) || strstr(line, "AXR") == 0)
            {
                fail("the joined MemorySanitizer object lost its constructor's retained section: %s", text.data);
            }
            free(text.data);
        }
    }
    if (chdir(root) != 0)
    {
        fail("can't return to %s", root);
    }
    pass("sanitizer builds' parts keep AddressSanitizer's comdat constructor (one for every unit) and MemorySanitizer's retained one, and run");
}

// The address of the function `name` in `symbols` (nm's), also under the name that a part gave it, or 0 if there is none or two have it.
static unsigned long long function_address(const char* symbols, const char* name)
{
    unsigned long long address = 0;
    uint32_t count = 0;
    const size_t length = strlen(name);
    for (const char* cursor = symbols; (cursor = strstr(cursor, name)) != 0; cursor += length)
    {
        const bool whole = cursor[length] == '\n' || strncmp(cursor + length, ".buster_split\n", 14) == 0;
        // "ADDRESS t NAME": the name starts a line's third field.
        if (whole && cursor >= symbols + 2 && cursor[-1] == ' ' && (cursor[-2] == 't' || cursor[-2] == 'T'))
        {
            const char* line = cursor;
            while (line != symbols && line[-1] != '\n')
            {
                line -= 1;
            }
            const unsigned long long own = strtoull(line, 0, 16);
            count += count == 0 || own != address ? 1 : 0;
            address = own;
        }
    }
    return count == 1 ? address : 0;
}

// The linker's functions that a small link runs stand in the program in the order that cmake/BusterLdStartOrder.txt names them in (#1444): the ones that have
// a section of their own in `joined`, the parts' object. The C library's come from its archive, and those of the start check share a section.
static uint32_t check_start_order(const char* executable, const char* joined)
{
    char* listing[] = { "nm", (char*)executable, 0 };
    char* own[] = { "readelf", "-SW", (char*)joined, 0 };
    Text symbols = capture(listing);
    Text object = capture(own);
    Text list = read_file("cmake/BusterLdStartOrder.txt");
    unsigned long long last = 0;
    uint32_t checked = 0;
    for (char* row = strtok(list.data, "\n"); row != 0; row = strtok(0, "\n"))
    {
        char name[256];
        char wanted[272];
        char renamed[288];
        if (sscanf(row, "- %255s", name) == 1)
        {
            snprintf(wanted, sizeof(wanted), " .text.%s ", name);
            snprintf(renamed, sizeof(renamed), " .text.%s.buster_split ", name);
            const unsigned long long address = strstr(object.data, wanted) != 0 || strstr(object.data, renamed) != 0 ? function_address(symbols.data, name) : 0;
            if (address != 0 && address < last)
            {
                fail("%s stands in front of the function that cmake/BusterLdStartOrder.txt names before it", name);
            }
            last = address != 0 ? address : last;
            checked += address != 0 ? 1 : 0;
        }
    }
    free(list.data);
    free(object.data);
    free(symbols.data);
    if (checked < 100)
    {
        fail("the start's order was checked for %u functions of buster-ld", checked);
    }
    return checked;
}

// buster-ld's one file in parts (BUSTER_PARALLEL_CODEGEN=1, which no ordinary build sets): split before the optimizer with BUSTER_RELEASE_PARTS=1, and after it
// without. The parts' names say which.
static void check_linker_in_parts(void)
{
    static const char* const before[] = {
        "BUSTER_PARALLEL_CODEGEN=1", "BUSTER_RELEASE_PARTS=1", "BUSTER_DEBUG_INFO=0", "BUSTER_SANITIZER=none",
        "BUSTER_FUZZ_AVAILABLE=0", "BUSTER_FUZZ_ENTRY=", "BUSTER_BUILD_DEFINES=", 0,
    };
    static const char* const after[] = {
        "BUSTER_PARALLEL_CODEGEN=1", "BUSTER_RELEASE_PARTS=0", "BUSTER_DEBUG_INFO=0", "BUSTER_SANITIZER=none",
        "BUSTER_FUZZ_AVAILABLE=0", "BUSTER_FUZZ_ENTRY=", "BUSTER_BUILD_DEFINES=", 0,
    };
    static const struct
    {
        const char* const* settings;
        const char* parts;
    } builds[] = {
        { before, "parts" },
        { after, "codegen" },
    };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        const char* const* const settings = builds[i].settings;
        BUSTER_BUILD_ENV(settings, "build", "--config", "Release", "--target", "buster-ld");
        char* print[] = { "./build.sh", "print-output", "--config", "Release", 0 };
        char log[PATH_MAX];
        snprintf(log, sizeof(log), "%s/parts-output.log", work);
        if (run(log, settings, print) != 0)
        {
            fail("can't find buster-ld in parts");
        }
        Text output = read_file(log);
        char* const name = strstr(output.data, "/compiler");
        if (name == 0)
        {
            fail("print-output says %s", output.data);
        }
        *name = 0;
        char linker[PATH_MAX];
        char joined[PATH_MAX];
        char part[PATH_MAX];
        snprintf(linker, sizeof(linker), "%s/buster-ld", output.data);
        snprintf(joined, sizeof(joined), "%s/%s/buster-ld/native.o", output.data, builds[i].parts);
        snprintf(part, sizeof(part), "%s/%s/buster-ld/part7.o", output.data, builds[i].parts);
        free(output.data);
        if (access(joined, F_OK) != 0 || access(part, F_OK) != 0)
        {
            fail("buster-ld was compiled whole, not in parts: no %s or %s", joined, part);
        }
        const uint32_t ordered = check_start_order(linker, joined);
        // Statically linked, it applies its own relocations at each start, and links itself a program that runs.
        static const char program[] = "int main(void) { return 7; }\n";
        char source[PATH_MAX];
        char executable[PATH_MAX];
        char option[PATH_MAX + 16];
        snprintf(source, sizeof(source), "%s/parts.c", work);
        snprintf(executable, sizeof(executable), "%s/parts-program", work);
        snprintf(option, sizeof(option), "--ld-path=%s", linker);
        write_file(source, program, 0644);
        char* link[] = { "clang", source, "-o", executable, option, 0 };
        char* linked[] = { executable, 0 };
        if (run(log, 0, link) != 0 || run(0, 0, linked) != 7)
        {
            fail("buster-ld in parts doesn't link a program that runs: %s", read_file(log).data);
        }
        const struct stat status = status_of(linker);
        BUSTER_BUILD_ENV(settings, "build", "--config", "Release", "--target", "buster-ld");
        if (!same_time(status_of(linker), status) || !same_file("build/buster-ld", linker))
        {
            fail("an unchanged build of buster-ld in parts made it again or didn't publish it");
        }
        pass("buster-ld split %s the optimizer links, has %u functions of a small link in their order, and links a program that runs", i == 0 ? "before" : "after", ordered);
    }
}

// The checks that build no compiler: whose each file is, build.sh's helpers and toolchain, and the parallel native generation's splitter and joiner.
static void check_fixtures(void)
{
    check_ownership();
    check_driver();
    check_toolchain();
    check_codegen_system_libraries();
    check_linker_versions();
    check_parallel_codegen();
    check_parallel_codegen_sanitizers();
}

// The selected configurations' executables and their tree, which the checks of the build.sh tree compare.
static void capture_outputs(void)
{
    char* output[] = { "./build.sh", "print-output", "--config", "Release", 0 };
    char* output_debug[] = { "./build.sh", "print-output", "--config", "Debug", 0 };
    char* output_develop[] = { "./build.sh", "print-output", "--config", "Develop", 0 };
    capture_line(output, release, sizeof(release));
    capture_line(output_debug, debug, sizeof(debug));
    capture_line(output_develop, develop, sizeof(develop));
    snprintf(tree, sizeof(tree), "%s", release);
    *strrchr(tree, '/') = 0;
    *strrchr(tree, '/') = 0;
    snprintf(ninja_log, sizeof(ninja_log), "%s/.ninja_log", tree);
}

// Every configuration has a rule for all that its programs and check-call-graph need, before anything is built. The check reads Develop's texts whatever it checks, so a
// file that only Develop's build can make is missing where nobody has built it, as in CI's row, which builds Release alone.
static void check_rules(void)
{
    static const char* const configurations[] = { "Debug", "Develop", "Release" };
    for (uint32_t i = 0; i < sizeof(configurations) / sizeof(configurations[0]); i += 1)
    {
        static const char* const kinds[] = { "code", "test" };
        for (uint32_t k = 0; k < 2; k += 1)
        {
            char header[PATH_MAX];
            snprintf(header, sizeof(header), "%s/%s/system-%s.pch", tree, configurations[i], kinds[k]);
            if (unlink(header) != 0 && errno != ENOENT)
            {
                fail("can't remove %s: %s", header, strerror(errno));
            }
        }
    }
    BUSTER_BUILD("configure");
    for (uint32_t i = 0; i < sizeof(configurations) / sizeof(configurations[0]); i += 1)
    {
        char rules[64];
        char log[PATH_MAX];
        snprintf(rules, sizeof(rules), "build-%s.ninja", configurations[i]);
        snprintf(log, sizeof(log), "%s/rules.log", work);
        char* plan[] = { "ninja", "-C", tree, "-f", rules, "-n", "compiler", "buster-ld", "call-graph-ir", 0 };
        if (run(log, 0, plan) != 0)
        {
            fail("%s can't make all that its programs and check-call-graph need: %s", configurations[i], read_file(log).data);
        }
    }
    pass("each configuration has a rule for all that its programs and check-call-graph need");
}

// A fresh tree, whose probes ignore hostile flags.
static void check_fresh_tree(void)
{
    BUSTER_BUILD("clean");
    check_rules();
    check_ignored_flags();
}

// Release's executable, which check_develop compares with Develop's. After check_configurations it is current, and this
// builds nothing.
static void build_release(void)
{
    BUSTER_BUILD("build", "--config", "Release");
}

// The full run, in its order, and the item of build.yml's regressions row (drawn.yml's r1 to r3,
// src/buster/tools/ci/vector-draw.c) that runs each step under --shard K/3: 0 for every item. An item runs its own
// steps in this order, so every check runs once over the three, and a step that one before it set up keeps its item
// (#4618). In merge-queue run 49324264206, before #5156 deleted the C compile path's units and the self-built checks,
// the full run took 1,624 s on one runner: the fixtures 24 s; the fresh tree, clean --all, the incremental checks (a
// fresh Release build, 370 s), the configurations, the failures, the presets and the experiments 765 s; the Develop and
// self-built checks 498 s, after a Release build of their own; and the compiler in parts, its own tree, 337 s.
typedef struct RegressionStep RegressionStep;
struct RegressionStep
{
    void (*run)(void);
    uint32_t shard;
};

#define BUSTER_REGRESSION_SHARDS 3u

static const RegressionStep regression_steps[] = {
    { check_fixtures, 3 },
    { capture_outputs, 0 },
    { check_fresh_tree, 1 },
    { check_clean_all, 1 },
    { check_incremental, 1 },
    { check_configurations, 1 },
    { build_release, 2 },
    { check_own_linker, 2 },
    { check_develop, 2 },
    { check_failures, 1 },
    { check_presets_and_prints, 1 },
    { check_experiments, 1 },
    { check_linker_in_parts, 3 },
};
#define BUSTER_REGRESSION_STEPS (sizeof(regression_steps) / sizeof(regression_steps[0]))

// `K/N` for --shard: N the row's items, BUSTER_REGRESSION_SHARDS, and K one of them; 0 for anything else, in which a
// shard that disagreed with the row's count would leave checks unrun or run them twice.
static uint32_t parse_shard(const char* text)
{
    char* slash = 0;
    char* end = 0;
    const unsigned long shard = text[0] >= '1' && text[0] <= '9' ? strtoul(text, &slash, 10) : 0;
    const bool divided = slash != 0 && slash[0] == '/' && slash[1] >= '1' && slash[1] <= '9';
    const unsigned long shards = divided ? strtoul(slash + 1, &end, 10) : 0;
    const bool valid = divided && end != 0 && end[0] == 0 && shards == BUSTER_REGRESSION_SHARDS && shard >= 1 && shard <= shards;
    return valid ? (uint32_t)shard : 0;
}

int main(int argc, char** argv)
{
    const bool flags_only = argc == 2 && strcmp(argv[1], "--flags-only") == 0;
    const bool driver_only = argc == 2 && strcmp(argv[1], "--driver-only") == 0;
    const bool codegen_only = argc == 2 && strcmp(argv[1], "--parallel-codegen-only") == 0;
    const bool ownership_only = (argc == 2 || argc == 3) && strcmp(argv[1], "--ownership-only") == 0;
    const bool develop_only = argc == 2 && strcmp(argv[1], "--develop-only") == 0;
    const bool sharded = argc == 3 && strcmp(argv[1], "--shard") == 0;
    const uint32_t shard = sharded ? parse_shard(argv[2]) : 0;
    if (sharded && shard == 0)
    {
        fail("--shard takes K/%u, K from 1 to %u, not %s", BUSTER_REGRESSION_SHARDS, BUSTER_REGRESSION_SHARDS, argv[2]);
    }
    if (argc != 1 && !flags_only && !driver_only && !ownership_only && !codegen_only && !develop_only && !sharded)
    {
        fail("usage: build-regression [--shard K/%u | --flags-only | --driver-only | --parallel-codegen-only | --develop-only | --ownership-only [COMPILER]]",
             BUSTER_REGRESSION_SHARDS);
    }
    // Every item owns a step, and no step names an item the row lacks.
    uint32_t owned = 0;
    for (uint32_t i = 0; i < BUSTER_REGRESSION_STEPS; i += 1)
    {
        if (regression_steps[i].shard > BUSTER_REGRESSION_SHARDS)
        {
            fail("step %u names item %u of %u", i, regression_steps[i].shard, BUSTER_REGRESSION_SHARDS);
        }
        owned |= regression_steps[i].shard != 0 ? 1u << (regression_steps[i].shard - 1) : 0;
    }
    if (owned != (1u << BUSTER_REGRESSION_SHARDS) - 1)
    {
        fail("an item of the %u runs no step", BUSTER_REGRESSION_SHARDS);
    }
    if (getcwd(root, sizeof(root)) == 0 || access("build.sh", X_OK) != 0)
    {
        fail("run it from the repository root");
    }
    const char* temporary = getenv("TMPDIR");
    snprintf(work, sizeof(work), "%s/build-regression-XXXXXX", temporary != 0 && temporary[0] != 0 ? temporary : "/tmp");
    if (mkdtemp(work) == 0)
    {
        fail("can't make a directory under %s", work);
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    align_toolchain();
    if (argc == 1 || sharded)
    {
        for (uint32_t i = 0; i < BUSTER_REGRESSION_STEPS; i += 1)
        {
            if (shard == 0 || regression_steps[i].shard == 0 || regression_steps[i].shard == shard)
            {
                regression_steps[i].run();
            }
        }
    }
    if (ownership_only)
    {
        check_ownership();
    }
    if (driver_only)
    {
        check_driver();
        check_toolchain();
    }
    if (codegen_only)
    {
        check_codegen_system_libraries();
        check_linker_versions();
        check_parallel_codegen();
        check_parallel_codegen_sanitizers();
    }
    if (flags_only || develop_only)
    {
        capture_outputs();
    }
    if (develop_only)
    {
        build_release();
        check_develop();
    }
    if (flags_only)
    {
        check_fresh_tree();
    }
    char* remove[] = { "rm", "-rf", work, 0 };
    run(0, 0, remove);
    return 0;
}
