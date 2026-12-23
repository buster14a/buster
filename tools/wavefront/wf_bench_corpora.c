// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --corpora, part of wf_bench.c: buster-wf-cc's throughput on the seven pinned corpora, 9700x.yml's "Benchmark
// Wavefront throughput" and /bench's. From the repository root it runs wf_bench, this executable, once a corpus:
// sqlite3.c, Lua's 33 units, musl's 1,336, c-testsuite's 220 and the RAD Debugger's raddbg, radbin and linker.
//
// The corpora are tools/ci/fetch-pinned.c's `wavefront` layout in $BUSTER_CAMPAIGN_DIRECTORY/wavefront-inputs, or
// $BUSTER_WAVEFRONT_CORPUS, _LUA, _CTEST and _RAD. The compiler is build/buster-wf-cc, or with BENCH_HEAD_BINARY and
// BENCH_BASE_BINARY (/bench's) the buster-wf-cc beside each. BENCH_WAVEFRONT_MODE pairs them: `compare` with the base a
// second time, `balanced` runs main, head, head and main, whose means no arm's place in the round favours, and anything
// else without. BENCH_WAVEFRONT_REPS or BUSTER_WAVEFRONT_REPS is the count of rounds, 11 by default. It runs on the first
// CPU it may use. --sweep (wf_bench_sweep.c) sets the rest: BENCH_WAVEFRONT_COPIES, the fresh copies an arm (1);
// BENCH_WAVEFRONT_ONLY, the corpora to run, by label and separated by commas, where `shell` adds SQLite's shell.c;
// BENCH_WAVEFRONT_RAW, a directory for each corpus's samples; and BENCH_WAVEFRONT_FLAGS, one more flag for the compiler.
// Layout: wfb_words (arguments), wfb_corpora_units (the units' files), wfb_corpora_rad (the RAD Debugger's flags),
// wfb_corpora_run (one corpus), wfb_corpora_main.

#include <dirent.h>
#include <limits.h>
#include <stdarg.h>

typedef struct WfbWords WfbWords;
struct WfbWords
{
    char** items;
    size_t count;
    size_t capacity;
};

__attribute__((noreturn, format(printf, 1, 2))) static void wfb_corpora_die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("wavefront bench: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

__attribute__((format(printf, 1, 2))) static char* wfb_text(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    if (vasprintf(&text, format, arguments) < 0)
    {
        wfb_corpora_die("out of memory");
    }
    va_end(arguments);
    return text;
}

static void wfb_word(WfbWords* words, const char* word)
{
    if (words->count + 1u >= words->capacity)
    {
        words->capacity = words->capacity == 0u ? 256u : 2u * words->capacity;
        words->items = realloc(words->items, words->capacity * sizeof(words->items[0]));
        if (words->items == NULL)
        {
            wfb_corpora_die("out of memory");
        }
    }
    words->items[words->count] = (char*)word;
    words->count += 1u;
    words->items[words->count] = NULL;
}

// Adds the words up to a null one.
static void wfb_words(WfbWords* words, ...)
{
    va_list arguments;
    va_start(arguments, words);
    for (const char* word = va_arg(arguments, const char*); word != NULL; word = va_arg(arguments, const char*))
    {
        wfb_word(words, word);
    }
    va_end(arguments);
}

static void wfb_words_all(WfbWords* words, const WfbWords* others)
{
    for (size_t i = 0u; i < others->count; i += 1u)
    {
        wfb_word(words, others->items[i]);
    }
}

static int wfb_word_order(const void* left, const void* right)
{
    return strcmp(*(char* const*)left, *(char* const*)right);
}

// The directory's entries of `type` (S_IFREG, those whose names end in .c, or S_IFDIR), as paths in the bytes' order.
static WfbWords wfb_corpora_entries(const char* directory, mode_t type)
{
    WfbWords paths = { 0 };
    DIR* stream = opendir(directory);
    for (struct dirent* entry = stream != NULL ? readdir(stream) : NULL; entry != NULL; entry = readdir(stream))
    {
        char* path = wfb_text("%s/%s", directory, entry->d_name);
        const size_t length = strlen(entry->d_name);
        const bool source = length > 2u && strcmp(entry->d_name + length - 2u, ".c") == 0;
        const bool dots = strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0;
        struct stat status;
        if (!dots && lstat(path, &status) == 0 && (status.st_mode & S_IFMT) == type && (type != S_IFREG || source))
        {
            wfb_word(&paths, path);
        }
    }
    if (stream != NULL)
    {
        closedir(stream);
    }
    if (paths.count != 0u)
    {
        qsort(paths.items, paths.count, sizeof(paths.items[0]), wfb_word_order);
    }
    return paths;
}

static const char* wfb_base_name(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// Adds the directory's C files, but `except` and, with `once`, those whose name one of the units has already.
static void wfb_corpora_units(WfbWords* units, const char* directory, const char* except, bool once)
{
    const WfbWords files = wfb_corpora_entries(directory, S_IFREG);
    for (size_t i = 0u; i < files.count; i += 1u)
    {
        const char* name = wfb_base_name(files.items[i]);
        bool wanted = except == NULL || strcmp(name, except) != 0;
        for (size_t k = 0u; once && wanted && k < units->count; k += 1u)
        {
            wanted = strcmp(wfb_base_name(units->items[k]), name) != 0;
        }
        if (wanted)
        {
            wfb_word(units, files.items[i]);
        }
    }
}

static void wfb_corpora_expect(const WfbWords* units, size_t count, const char* what)
{
    if (units->count != count)
    {
        wfb_corpora_die("expected %zu %s units, got %zu", count, what, units->count);
    }
}

// What a shell command prints, without its last line end; an empty text where it fails.
static char* wfb_corpora_ask(const char* command)
{
    char text[4096] = "";
    FILE* pipe = popen(command, "r");
    const size_t length = pipe != NULL ? fread(text, 1u, sizeof(text) - 1u, pipe) : 0u;
    text[length] = '\0';
    text[strcspn(text, "\n")] = '\0';
    const bool answered = pipe != NULL && pclose(pipe) == 0;
    return wfb_text("%s", answered ? text : "");
}

// The RAD Debugger's flags, from its build directory: with the 9700X's frozen headers beside it, or this machine's.
static WfbWords wfb_corpora_rad(const char* root)
{
    WfbWords flags = { 0 };
    wfb_words(&flags, "-c", "-w", "-O0", "-mcx16", "-DBUILD_DEBUG=1", "-D_GNU_SOURCE", "-D_USE_MATH_DEFINES", "-Dstrdup=_strdup", "-Dgnu_printf=printf",
              "-DLNX_WM_ICON=1", "-DBUILD_GIT_HASH=\"5b0d5f6\"", "-DBUILD_GIT_HASH_FULL=5b0d5f67a46af5fffa52322e95a116dabf393103", "-nostdinc", "-I../src",
              "-I../local", NULL);
    struct stat status;
    if (stat(wfb_text("%s/headers/gui", root), &status) == 0 && S_ISDIR(status.st_mode))
    {
        wfb_words(&flags, "-I../../headers/gui/freetype2", "-I../../headers/gui/libpng16", "-isystem", "../../headers/gui", "-isystem",
                  "../../headers/clang", "-isystem", "../../headers/system", NULL);
    }
    else
    {
        char* words = NULL;
        for (char* flag = strtok_r(wfb_corpora_ask("pkg-config --cflags freetype2 2> /dev/null"), " ", &words); flag != NULL; flag = strtok_r(NULL, " ", &words))
        {
            wfb_word(&flags, flag);
        }
        const char* given = getenv("BUSTER_CLANG_RESOURCE_DIR");
        const char* resource = given != NULL && given[0] != '\0' ? given : wfb_corpora_ask("clang -print-resource-dir 2> /dev/null");
        if (resource[0] != '\0')
        {
            wfb_words(&flags, "-isystem", wfb_text("%s/include", resource), NULL);
        }
        wfb_words(&flags, "-isystem", "/usr/include/x86_64-linux-gnu", "-isystem", "/usr/include", NULL);
    }
    return flags;
}

typedef struct WfbCorpora WfbCorpora;
struct WfbCorpora
{
    const char* self;
    const char* cpu;
    const char* reps;
    const char* mode;
    const char* head;
    const char* base;
    const char* work;
    const char* copies;
    const char* raw;
};

// Benchmarks one corpus, `arguments` to the compiler from `directory`: 0, or the status of the wf_bench that failed.
static int wfb_corpora_run(const WfbCorpora* run, const char* label, const char* bytes, const char* directory, const WfbWords* arguments)
{
    WfbWords command = { 0 };
    wfb_words(&command, run->self, "--cpu", run->cpu, "--reps", run->reps, NULL);
    if (run->mode[0] != '\0')
    {
        // Each arm runs from fresh copies of its executable (#5789): the same bytes in another file read up to 1.5% apart on
        // the 9700X, so main-again, a copy of its own, measures that. One copy an arm, the default, exposes that noise but
        // does not average it out: it cannot by itself clear a borderline 1% gate.
        wfb_words(&command, "--repeat", "2", "--sibling-max", "2", "--bytes", bytes, "-C", directory, "--copies", run->copies, "--copy-dir", run->work, NULL);
        if (run->raw[0] != '\0')
        {
            wfb_words(&command, "--raw", wfb_text("%s/%s.raw", run->raw, label), NULL);
        }
        wfb_words(&command, "--pair", "--", "main", run->base, NULL);
        wfb_words_all(&command, arguments);
        wfb_words(&command, ":::", "head", run->head, NULL);
        wfb_words_all(&command, arguments);
        const bool balanced = strcmp(run->mode, "balanced") == 0;
        if (balanced)
        {
            wfb_words(&command, ":::", "head-again", run->head, NULL);
            wfb_words_all(&command, arguments);
        }
        if (balanced || strcmp(run->mode, "compare") == 0)
        {
            wfb_words(&command, ":::", "main-again", run->base, NULL);
            wfb_words_all(&command, arguments);
        }
    }
    else
    {
        wfb_words(&command, "--sibling-max", "2", "--bytes", bytes, "-C", directory, "--", run->head, NULL);
        wfb_words_all(&command, arguments);
    }
    printf("wavefront-corpus %s\n", label);
    fflush(NULL);
    pid_t child = -1;
    int status = -1;
    const bool started = posix_spawn(&child, run->self, NULL, NULL, command.items, environ) == 0;
    pid_t waited = -1;
    do
    {
        waited = started ? waitpid(child, &status, 0) : -1;
    }
    while (waited < 0 && started && errno == EINTR);
    free(command.items);
    return !started || waited != child ? 1 : WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static const char* wfb_corpora_setting(const char* name, const char* fallback)
{
    const char* value = getenv(name);
    return value != NULL && value[0] != '\0' ? value : fallback;
}

// buster-wf-cc beside the executable that `name` names, or this tree's.
static const char* wfb_corpora_compiler(const char* name, const char* own)
{
    const char* binary = wfb_corpora_setting(name, "");
    const char* slash = strrchr(binary, '/');
    return binary[0] == '\0' ? own : wfb_text("%.*s/buster-wf-cc", slash != NULL ? (int)(slash - binary) : 1, slash != NULL ? binary : ".");
}

// Whether `only`, labels separated by commas, names `label`; an empty one names the seven corpora.
static bool wfb_corpora_named(const char* only, const char* label)
{
    const size_t length = strlen(label);
    bool named = only[0] == '\0' && strcmp(label, "shell") != 0;
    for (const char* at = only; !named && *at != '\0'; at += strcspn(at, ",") + (at[strcspn(at, ",")] == ',' ? 1u : 0u))
    {
        named = strcspn(at, ",") == length && strncmp(at, label, length) == 0;
    }
    return named;
}

static int wfb_corpora_main(const char* self)
{
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    int cpu = 0;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0)
    {
        wfb_corpora_die("can't read the CPUs it may use");
    }
    while (cpu + 1 < CPU_SETSIZE && !CPU_ISSET(cpu, &allowed))
    {
        cpu += 1;
    }
    char here[PATH_MAX];
    if (getcwd(here, sizeof(here)) == NULL)
    {
        wfb_corpora_die("can't read the working directory");
    }
    const char* inputs = wfb_text("%s/wavefront-inputs", wfb_corpora_setting("BUSTER_CAMPAIGN_DIRECTORY", ""));
    const char* corpus = wfb_corpora_setting("BUSTER_WAVEFRONT_CORPUS", wfb_text("%s/corpus", inputs));
    const char* rad_root = wfb_corpora_setting("BUSTER_WAVEFRONT_RAD", inputs);
    const char* own = wfb_text("%s/build/buster-wf-cc", here);
    const bool pair = wfb_corpora_setting("BENCH_HEAD_BINARY", "")[0] != '\0';

    WfbWords lua = { 0 };
    WfbWords musl = { 0 };
    WfbWords ctest = { 0 };
    wfb_corpora_units(&lua, wfb_corpora_setting("BUSTER_WAVEFRONT_LUA", wfb_text("%s/lua/src", inputs)), "luac.c", false);
    wfb_corpora_expect(&lua, 33u, "Lua");
    // musl's x86_64 sources stand in for the generic ones of the same name.
    const WfbWords parts = wfb_corpora_entries(wfb_text("%s/libc/musl/src", corpus), S_IFDIR);
    for (size_t pass = 0u; pass < 2u; pass += 1u)
    {
        for (size_t i = 0u; i < parts.count; i += 1u)
        {
            wfb_corpora_units(&musl, wfb_text("%s%s", parts.items[i], pass == 0u ? "/x86_64" : ""), NULL, true);
        }
    }
    wfb_corpora_expect(&musl, 1336u, "musl");
    wfb_corpora_units(&ctest, wfb_corpora_setting("BUSTER_WAVEFRONT_CTEST", wfb_text("%s/c-testsuite/tests/single-exec", inputs)), NULL, false);
    wfb_corpora_expect(&ctest, 220u, "c-testsuite");
    struct stat status;
    const char* nested = wfb_text("%s/raddebugger", rad_root);
    const char* rad_build = wfb_text("%s/build", stat(nested, &status) == 0 && S_ISDIR(status.st_mode) ? nested : rad_root);
    if (mkdir(rad_build, 0777) != 0 && errno != EEXIST)
    {
        wfb_corpora_die("can't make %s", rad_build);
    }

    char work[] = "/dev/shm/wavefront-bench.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        wfb_corpora_die("can't make a directory in /dev/shm");
    }
    static const char* const directories[] = { "sqlite", "lua", "musl", "ctest", "rad" };
    char* made[5];
    for (size_t i = 0u; i < 5u; i += 1u)
    {
        made[i] = wfb_text("%s/%s", work, directories[i]);
        mkdir(made[i], 0777);
    }
    WfbWords sqlite = { 0 };
    wfb_words(&sqlite, "-w", "-c", "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_LOAD_EXTENSION", wfb_text("-I%s/sqlite", corpus), wfb_text("%s/sqlite/sqlite3.c", corpus),
              "-o", wfb_text("%s/sqlite3.o", made[0]), NULL);
    WfbWords shell = { 0 };
    wfb_words(&shell, "-w", "-c", wfb_text("-I%s/sqlite", corpus), wfb_text("%s/sqlite/shell.c", corpus), "-o", wfb_text("%s/shell.o", made[0]), NULL);
    WfbWords lua_all = { 0 };
    wfb_words(&lua_all, "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c", NULL);
    wfb_words_all(&lua_all, &lua);
    WfbWords musl_all = { 0 };
    wfb_words(&musl_all, "-w", "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700", wfb_text("-I%s/libc/musl/arch/x86_64", corpus),
              wfb_text("-I%s/libc/musl/arch/generic", corpus), wfb_text("-I%s/musl-generated/obj/src/internal", corpus), wfb_text("-I%s/libc/musl/src/include", corpus),
              wfb_text("-I%s/libc/musl/src/internal", corpus), wfb_text("-I%s/musl-generated/obj/include", corpus), wfb_text("-I%s/libc/musl/include", corpus), "-c",
              NULL);
    wfb_words_all(&musl_all, &musl);
    WfbWords ctest_all = { 0 };
    wfb_words(&ctest_all, "-w", "-c", NULL);
    wfb_words_all(&ctest_all, &ctest);
    const WfbWords rad_flags = wfb_corpora_rad(rad_root);
    WfbWords rad[3] = { 0 };
    static const char* const rad_units[][2] = {
        { "../src/raddbg/raddbg_main.c", "raddbg.o" },
        { "../src/radbin/radbin_main.c", "radbin.o" },
        { "../src/linker/lnk.c", "lnk.o" },
    };
    for (size_t i = 0u; i < 3u; i += 1u)
    {
        wfb_words_all(&rad[i], &rad_flags);
        wfb_words(&rad[i], rad_units[i][0], "-o", wfb_text("%s/%s", made[4], rad_units[i][1]), NULL);
    }

    const WfbCorpora run = {
        .self = self,
        .cpu = wfb_text("%d", cpu),
        .reps = wfb_corpora_setting("BENCH_WAVEFRONT_REPS", wfb_corpora_setting("BUSTER_WAVEFRONT_REPS", "11")),
        .mode = wfb_corpora_setting("BENCH_WAVEFRONT_MODE", ""),
        .head = wfb_corpora_compiler("BENCH_HEAD_BINARY", own),
        .base = pair ? wfb_corpora_compiler("BENCH_BASE_BINARY", ".") : own,
        .work = work,
        .copies = wfb_corpora_setting("BENCH_WAVEFRONT_COPIES", "1"),
        .raw = wfb_corpora_setting("BENCH_WAVEFRONT_RAW", ""),
    };
    const struct
    {
        const char* label;
        const char* bytes;
        const char* directory;
        WfbWords* arguments;
    } corpora[] = {
        { "sqlite3", "9507037", made[0], &sqlite },
        { "lua33", "0", made[1], &lua_all },
        { "musl1336", "0", made[2], &musl_all },
        { "ctest220", "0", made[3], &ctest_all },
        { "raddbg", "0", rad_build, &rad[0] },
        { "radbin", "0", rad_build, &rad[1] },
        { "lnk", "0", rad_build, &rad[2] },
        { "shell", "1182638", made[0], &shell },
    };
    const char* only = wfb_corpora_setting("BENCH_WAVEFRONT_ONLY", "");
    const char* flag = wfb_corpora_setting("BENCH_WAVEFRONT_FLAGS", "");
    int result = 0;
    for (size_t i = 0u; result == 0 && i < sizeof(corpora) / sizeof(corpora[0]); i += 1u)
    {
        if (wfb_corpora_named(only, corpora[i].label))
        {
            if (flag[0] != '\0')
            {
                wfb_word(corpora[i].arguments, flag);
            }
            result = wfb_corpora_run(&run, corpora[i].label, corpora[i].bytes, corpora[i].directory, corpora[i].arguments);
        }
    }
    // The compiles' objects, one level down.
    for (size_t i = 0u; i < 5u; i += 1u)
    {
        DIR* stream = opendir(made[i]);
        for (struct dirent* entry = stream != NULL ? readdir(stream) : NULL; entry != NULL; entry = readdir(stream))
        {
            unlinkat(dirfd(stream), entry->d_name, 0);
        }
        if (stream != NULL)
        {
            closedir(stream);
        }
        rmdir(made[i]);
    }
    if (rmdir(work) != 0)
    {
        fprintf(stderr, "wavefront bench: can't remove %s\n", work);
    }
    return result;
}
