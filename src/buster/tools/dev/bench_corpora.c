// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --corpora, part of tools/dev/bench.c: buster-cc's throughput on the seven pinned corpora, 9700x.yml's
// "Benchmark Wavefront throughput" and /bench's. From the repository root it runs wf_bench, this executable, once a
// corpus. tools/dev/corpora.h says what each corpus is: a run ends before it times anything if a file or a flag isn't
// the table's.
//
// The corpora are src/buster/tools/ci/fetch-pinned.c's `wavefront` layout in
// $BUSTER_CAMPAIGN_DIRECTORY/wavefront-inputs, or $BUSTER_WAVEFRONT_CORPUS, _LUA, _CTEST and _RAD. The compiler is
// build/buster-cc, or with BENCH_HEAD_BINARY and BENCH_BASE_BINARY (/bench's) the buster-cc beside each.
// BENCH_WAVEFRONT_MODE pairs them: `compare` with the base a second time, `balanced` runs main, head, head and main,
// whose means no arm's place in the round favours, and anything else without. BENCH_WAVEFRONT_REPS or
// BUSTER_WAVEFRONT_REPS is the count of rounds, 11 by default. It runs on the first CPU it may use. --sweep
// (tools/dev/bench_sweep.c) sets the rest: BENCH_WAVEFRONT_COPIES, the fresh copies an arm (1); BENCH_WAVEFRONT_ONLY,
// the corpora to run, by label and separated by commas, where `shell` adds SQLite's shell.c; BENCH_WAVEFRONT_RAW, a
// directory for each corpus's samples; BENCH_WAVEFRONT_FLAGS, one more flag for the compiler; and
// BENCH_WAVEFRONT_BASE_FLAGS, an optional separate flag for the base arm (defaults to BENCH_WAVEFRONT_FLAGS when
// unset; empty passes none).
//
// `wf_bench --corpora check` times nothing: it prints what this machine's eight corpora have, and fails if one differs.
// Layout: wfb_words (arguments), wfb_corpora_roots (where the corpora are, and the headers of the RAD Debugger's libraries),
// wfb_corpora_run (one corpus), wfb_corpora_main.

#include <limits.h>
#include <stdarg.h>

#include "corpora.h"
#include "scratch.h"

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

// The flags for the headers of the RAD Debugger's libraries and of the system, from its build directory: the 9700X's frozen
// ones beside it, or this machine's.
static WfbWords wfb_corpora_headers(const char* root)
{
    WfbWords flags = { 0 };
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

// The corpus of buster-cxx, which reads a unit up to the index of its declarations: one with most of libstdc++'s headers, those
// of the machine, for both sides the same.
#define BUSTER_WFB_HEADERS "headers"
static const char wfb_headers[] =
    "#include <algorithm>\n#include <any>\n#include <array>\n#include <atomic>\n#include <bitset>\n#include <chrono>\n#include <complex>\n#include <deque>\n#include <filesystem>\n"
    "#include <functional>\n#include <future>\n#include <iomanip>\n#include <iostream>\n#include <list>\n#include <map>\n#include <memory>\n#include <mutex>\n#include <numeric>\n"
    "#include <optional>\n#include <queue>\n#include <random>\n#include <regex>\n#include <set>\n#include <sstream>\n#include <string>\n#include <thread>\n#include <tuple>\n"
    "#include <unordered_map>\n#include <variant>\n#include <vector>\n";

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
    const char* sweep_receipt;
};

static bool wfb_corpora_same_footprint(const WfbWords* a, const WfbWords* b, bool copies)
{
    bool same = a->count == b->count;
    size_t bytes_a = 0u;
    size_t bytes_b = 0u;
    for (size_t i = copies ? 1u : 0u; same && i < a->count; i += 1u)
    {
        bytes_a += strlen(a->items[i]) + 1u;
        bytes_b += strlen(b->items[i]) + 1u;
    }
    return same && bytes_a == bytes_b;
}

// Benchmarks one corpus, passing each arm its own command (executable and arguments) from `directory`: 0, or the status of the wf_bench that failed.
// In paired mode, wf_bench --pair gives every copy an equal-length path; when paired arms still differ in argument
// count, argument length or executable path length, --equalize-stack pads their environments so both sides start with
// the same stack footprint (#445, #7190). Equal-footprint pairs keep the exact legacy command line and environment.
static int wfb_corpora_run(const WfbCorpora* run, const char* label, const char* bytes, const char* directory, const WfbWords* base_command, const WfbWords* head_command)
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
        if (run->sweep_receipt != NULL)
        {
            wfb_words(&command, "--sweep-receipt", run->sweep_receipt, NULL);
        }
        if (!wfb_corpora_same_footprint(base_command, head_command, atoi(run->copies) > 0))
        {
            wfb_word(&command, "--equalize-stack");
        }
        wfb_words(&command, "--pair", "--", "main", NULL);
        wfb_words_all(&command, base_command);
        wfb_words(&command, ":::", "head", NULL);
        wfb_words_all(&command, head_command);
        const bool balanced = strcmp(run->mode, "balanced") == 0;
        if (balanced)
        {
            wfb_words(&command, ":::", "head-again", NULL);
            wfb_words_all(&command, head_command);
        }
        if (balanced || strcmp(run->mode, "compare") == 0)
        {
            wfb_words(&command, ":::", "main-again", NULL);
            wfb_words_all(&command, base_command);
        }
    }
    else
    {
        wfb_words(&command, "--sibling-max", "2", "--bytes", bytes, "-C", directory, "--", NULL);
        wfb_words_all(&command, head_command);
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

static void wfb_corpora_flags(const char** base_flag, const char** head_flag)
{
    const char* const head = wfb_corpora_setting("BENCH_WAVEFRONT_FLAGS", "");
    const char* const base_env = getenv("BENCH_WAVEFRONT_BASE_FLAGS");
    *head_flag = head;
    *base_flag = base_env != NULL ? base_env : head;
}

static WfbWords wfb_corpora_side_command(const char* binary, const WfbWords* common, const char* flag)
{
    WfbWords command = { 0 };
    wfb_word(&command, binary);
    wfb_words_all(&command, common);
    if (flag != NULL && flag[0] != '\0')
    {
        wfb_word(&command, flag);
    }
    return command;
}

// Where this machine has the corpora.
static WfCorporaRoots wfb_corpora_roots(void)
{
    const char* inputs = wfb_text("%s/wavefront-inputs", wfb_corpora_setting("BUSTER_CAMPAIGN_DIRECTORY", ""));
    const char* rad = wfb_corpora_setting("BUSTER_WAVEFRONT_RAD", inputs);
    const char* nested = wfb_text("%s/raddebugger", rad);
    const WfbWords headers = wfb_corpora_headers(rad);
    struct stat status;
    return (WfCorporaRoots){
        .corpus = wfb_corpora_setting("BUSTER_WAVEFRONT_CORPUS", wfb_text("%s/corpus", inputs)),
        .lua = wfb_corpora_setting("BUSTER_WAVEFRONT_LUA", wfb_text("%s/lua/src", inputs)),
        .ctest = wfb_corpora_setting("BUSTER_WAVEFRONT_CTEST", wfb_text("%s/c-testsuite/tests/single-exec", inputs)),
        .rad = stat(nested, &status) == 0 && S_ISDIR(status.st_mode) ? nested : rad,
        .headers = headers.items,
        .header_count = (uint32_t)headers.count,
    };
}

// Prints what a corpus has, and with MACHINE which headers of this machine its units read. False, with what is wrong, if it isn't
// the table's.
static bool wfb_corpora_is_right(const WfCorpus* corpus, bool machine)
{
    char hash[17], own[17];
    uint32_t headers = 0u;
    const char* wrong = wf_corpora_check(corpus, hash);
    printf("inputs of %s: %u units, hash %s", corpus->kind->label, corpus->units.count, hash);
    if (machine && !wf_corpora_machine(corpus, "clang", &headers, own))
    {
        printf("; clang doesn't say which headers of this machine they read");
    }
    else if (machine && headers != 0u)
    {
        printf("; %u headers of this machine, hash %s", headers, own);
    }
    printf("\n");
    if (wrong != NULL)
    {
        fflush(stdout);
        fprintf(stderr, "wavefront bench: %s\n", wrong);
    }
    return wrong == NULL;
}

// buster-cc beside the executable that `name` names, or this tree's.
static const char* wfb_corpora_compiler(const char* name, const char* own)
{
    const char* binary = wfb_corpora_setting(name, "");
    const char* slash = strrchr(binary, '/');
    return binary[0] == '\0' ? own : wfb_text("%.*s/buster-cc", slash != NULL ? (int)(slash - binary) : 1, slash != NULL ? binary : ".");
}

// Whether `only`, labels separated by commas, names `label`; an empty one names the seven corpora.
static bool wfb_corpora_named(const char* only, const char* label)
{
    const size_t length = strlen(label);
    // C++'s corpus runs only by name, since no C driver can read it.
    bool named = only[0] == '\0' && strcmp(label, "shell") != 0 && strcmp(label, BUSTER_WFB_HEADERS) != 0;
    for (const char* at = only; !named && *at != '\0'; at += strcspn(at, ",") + (at[strcspn(at, ",")] == ',' ? 1u : 0u))
    {
        named = strcspn(at, ",") == length && strncmp(at, label, length) == 0;
    }
    return named;
}

// With CHECK it only says what the corpora have.
static int wfb_corpora_main(const char* self, bool check, const char* sweep_receipt)
{
    // The order that they are timed in.
    static const WfCorpusId order[WF_CORPORA] = {
        WF_CORPUS_SQLITE3, WF_CORPUS_LUA33, WF_CORPUS_MUSL1336, WF_CORPUS_CTEST220, WF_CORPUS_RADDBG, WF_CORPUS_RADBIN, WF_CORPUS_LNK, WF_CORPUS_SHELL,
    };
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
    const char* own = wfb_text("%s/build/buster-cc", here);
    const bool pair = wfb_corpora_setting("BENCH_HEAD_BINARY", "")[0] != '\0';
    const char* only = check ? "sqlite3,shell,lua33,musl1336,ctest220,raddbg,radbin,lnk" : wfb_corpora_setting("BENCH_WAVEFRONT_ONLY", "");
    const char* head_flag = "";
    const char* base_flag = "";
    wfb_corpora_flags(&base_flag, &head_flag);
    const WfCorporaRoots roots = wfb_corpora_roots();
    WfCorpus corpora[WF_CORPORA];
    bool right = true;
    for (size_t i = 0u; i < WF_CORPORA; i += 1u)
    {
        corpora[i] = wf_corpora_load(&roots, order[i]);
        right = (!wfb_corpora_named(only, corpora[i].kind->label) || wfb_corpora_is_right(&corpora[i], check)) && right;
    }

    char work[] = "/dev/shm/wavefront-bench.XXXXXX";
    if (right && !check && mkdtemp(work) == NULL)
    {
        wfb_corpora_die("can't make a directory in /dev/shm");
    }
    const WfScratch scratch = right && !check ? wf_scratch_watch(work, false) : (WfScratch){ .fd = -1, .watcher = -1 };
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
        .sweep_receipt = sweep_receipt,
    };
    int result = right ? 0 : 1;
    char* made[WF_CORPORA] = { NULL };
    for (size_t i = 0u; result == 0 && !check && i < WF_CORPORA; i += 1u)
    {
        const WfCorpus* const corpus = &corpora[i];
        const char* label = corpus->kind->label;
        if (wfb_corpora_named(only, label))
        {
            made[i] = wfb_text("%s/%s", work, label);
            if (mkdir(made[i], 0777) != 0 || (corpus->directory != NULL && mkdir(corpus->directory, 0777) != 0 && errno != EEXIST))
            {
                wfb_corpora_die("can't make the directories for %s", label);
            }
            WfbWords arguments = { 0 };
            for (uint32_t k = 0u; k < corpus->flags.count; k += 1u)
            {
                wfb_word(&arguments, corpus->flags.items[k]);
            }
            for (uint32_t k = 0u; k < corpus->units.count; k += 1u)
            {
                wfb_word(&arguments, corpus->units.items[k]);
            }
            if (corpus->units.count == 1u)
            {
                wfb_words(&arguments, "-o", wfb_text("%s/%s.o", made[i], label), NULL);
            }
            WfbWords base_command = wfb_corpora_side_command(run.base, &arguments, base_flag);
            WfbWords head_command = wfb_corpora_side_command(run.head, &arguments, head_flag);
            result = wfb_corpora_run(&run, label, corpus->kind->bytes, corpus->directory != NULL ? corpus->directory : made[i], &base_command, &head_command);
            free(base_command.items);
            free(head_command.items);
            free(arguments.items);
        }
    }
    if (right && !check && wfb_corpora_named(only, BUSTER_WFB_HEADERS))
    {
        const char* const unit = wfb_text("%s/headers.cpp", work);
        FILE* const file = fopen(unit, "w");
        if (file == NULL || fputs(wfb_headers, file) < 0 || fclose(file) != 0)
        {
            wfb_corpora_die("can't write %s", unit);
        }
        WfbWords arguments = { 0 };
        wfb_words(&arguments, "-std=c++17", "--index", unit, NULL);
        WfbWords base_command = wfb_corpora_side_command(run.base, &arguments, "");
        WfbWords head_command = wfb_corpora_side_command(run.head, &arguments, "");
        result = wfb_corpora_run(&run, BUSTER_WFB_HEADERS, "0", work, &base_command, &head_command);
        free(base_command.items);
        free(head_command.items);
        free(arguments.items);
        (void)unlink(unit);
    }
    if (right && !check)
    {
        (void)wf_scratch_end(scratch, work);
    }
    return result;
}
