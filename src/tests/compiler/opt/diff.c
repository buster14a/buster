// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The optimizing path against -O0 and clang on whole programs, and the function that a wrong one is wrong in (#5524,
// Opt-3.3c).
//
//   wf_opt_diff csmith --seeds A..B [options]                Csmith's programs for the seeds A to B
//   wf_opt_diff yarpgen --seeds A..B [options]               YARPGen's programs for the seeds A to B (#6036)
//   wf_opt_diff units [options] FILE.c...                    given programs, which print what they compute and end
//   wf_opt_diff bisect --test COMMAND [options] -- ARGS...   the function at fault in a unit of a larger program
//   wf_opt_diff self-test [options]                          planted faults must be found, and named, in time
//
// Options: --wf-opt BIN and --wf-cc BIN (the drivers), --objcheck BIN (wf_objcheck, #5837), --clang BIN, --csmith BIN,
// --csmith-include DIR, --yarpgen BIN, --known FILE, --allow-refusals, --inline, --jobs N, --dir DIR (kept; by default a directory that is
// removed when nothing is wrong).
//
// A program's answer is its exit status and what it prints. clang gives it at -O0 and at -O2, and where the two differ, or
// the program doesn't end in time, the program is left out and counted. buster-cc and buster-opt at -O1, -O2 and -O3
// must give the same answer. buster-opt has --opt-strict and --opt-verify, so a function that takes -O0's code is a failure
// too, and so is one whose IR, selection or allocation a verifier rejects. A level whose object is another's byte for byte
// isn't run again. With --objcheck the object of a right program must be well formed too. Before a wrong answer counts, clang's
// sanitizers run the program, and one that they stop is left out.
//
// A wrong program is searched for its function (diff_bisect): --bisect-fn=0..K gives the optimizer the first K + 1 functions and
// -O0's lowering the rest, so the search ends at the least K whose answer is that of the whole program optimized, after at most
// ceil(log2(functions)) programs. It first runs the two ends. Right with nothing optimized and wrong with everything, function
// K's optimized code is wrong; the other way round its code from -O0 is. When both ends are wrong, no function is named.
//
// --known has `CASE TAB COMPILER TAB RESULT TAB ISSUE` for each failure that is known, COMPILER being O0, O1, O2 or O3 and RESULT
// how the report's text for it begins: `wrong: it prints something else`. A failure that it doesn't list fails the run, and so
// does a listed one that is right, that fails in another way, or whose case the run leaves out or doesn't have. So a fix
// removes its lines, and a fault of another kind in the same program isn't taken for the known one.
//
// --inline makes each generated function but main `always_inline` (#6090). With YARPGen, and for Csmith's even seeds, nothing defines
// it but inline, so its calls have to take its body. For odd seeds it's `static`: the inliner decides, and a function may be both
// inlined and called. Bodies grow with each other, so some programs are past the inliner's limits: --allow-refusals goes with it.
//
// Layout: processes and files; programs (diff_compile, diff_link, diff_answers); the search (DiffTarget, diff_probe,
// diff_bisect); one case (diff_judge); many (diff_run_cases, diff_report); the faulty compiler and the self-test; main.
#define _GNU_SOURCE
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../search.h"

#define BUSTER_DIFF_LEVELS 3u
#define BUSTER_DIFF_MAX_JOBS 64u
#define BUSTER_DIFF_MAX_ARGS 64u
#define BUSTER_DIFF_MAX_KNOWN 4096u
#define BUSTER_DIFF_NAME_BYTES 128u
#define BUSTER_DIFF_COMPILE_SECONDS 60u // and a generator's: Csmith takes 12 for some seeds
#define BUSTER_DIFF_NOTHING UINT32_C(1000000000) // a --bisect-fn index that no function has
#define BUSTER_DIFF_TIMEOUT (128 + SIGALRM)
#define BUSTER_DIFF_MARK UINT32_C(0x5a5a0000) // the self-test's functions have it, plus their index, as a constant
#define BUSTER_DIFF_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

// How many seconds a program may run.
typedef struct DiffLimits DiffLimits;
struct DiffLimits
{
    uint32_t optimized;   // clang -O2's
    uint32_t unoptimized; // clang -O0's
    uint32_t ours;        // ours, and the sanitizers'
};

// Csmith's programs end within milliseconds, or never. But clang -O2 sometimes removes a loop that takes many seconds in clang -O0's code, and
// twice as long in ours. Such a program is left out, so that no right one of ours is stopped and counts as wrong.
static const DiffLimits diff_csmith_limits = { 1u, 6u, 20u };
// YARPGen's always end, but their arrays take some of them about a second.
static const DiffLimits diff_yarpgen_limits = { 5u, 20u, 20u };
// --quick: for the self-test's program that only ours doesn't end.
static const DiffLimits diff_quick_limits = { 1u, 2u, 3u };

typedef struct DiffCfg DiffCfg;
struct DiffCfg
{
    char self[PATH_MAX];
    const char* wf_opt[5]; // the optimizing driver, or the self-test's faulty compiler and its arguments
    uint32_t wf_opt_words;
    const char* fault_name; // --fault NAME INDEX: the self-test's faulty compiler (diff_faulty_cc)
    const char* fault_index;
    const char* wf_cc;
    bool has_legacy_driver;
    WfSearch search;
    const char* objcheck;
    const char* clang;
    const char* csmith;
    const char* csmith_include;
    const char* yarpgen;
    bool from_yarpgen; // the seeds are YARPGen's, and not Csmith's
    bool inline_all;   // --inline
    const DiffLimits* limits;
    const char* known;
    const char* test;
    char dir[PATH_MAX - 512];
    bool keep_dir;
    bool allow_refusals;
    uint32_t jobs;
    uint32_t seed_first;
    uint32_t seed_last;
    char* const* files; // the units mode's programs
    uint32_t file_count;
};

// ---------------------------------------------------------------------------
// 1. Processes and files
// ---------------------------------------------------------------------------

// ARGV's exit status, 128 and its signal, or -1. What it prints goes to OUT, or both streams with ERR NULL.
static int diff_exec(char* const argv[], const char* cwd, const char* out, const char* err, uint32_t seconds)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int in = open("/dev/null", O_RDONLY);
        const int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const int fd_err = err != NULL ? open(err, O_WRONLY | O_CREAT | O_TRUNC, 0644) : fd;
        if (in >= 0 && fd >= 0 && fd_err >= 0 && (cwd == NULL || chdir(cwd) == 0) && dup2(in, STDIN_FILENO) >= 0 && dup2(fd, STDOUT_FILENO) >= 0 &&
            dup2(fd_err, STDERR_FILENO) >= 0)
        {
            (void)alarm(seconds);
            (void)execvp(argv[0], argv);
        }
        _exit(127);
    }
    int status = -1;
    pid_t got = -1;
    do
    {
        got = pid > 0 ? waitpid(pid, &status, 0) : -1;
    }
    while (got < 0 && pid > 0 && errno == EINTR);
    return got != pid || pid <= 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
}

// PATH's bytes with a NUL after them, or NULL.
static char* diff_read(const char* path, size_t* bytes)
{
    char* data = NULL;
    *bytes = 0u;
    const int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd >= 0 && fstat(fd, &st) == 0)
    {
        data = malloc((size_t)st.st_size + 1u);
        while (data != NULL && *bytes < (size_t)st.st_size)
        {
            const ssize_t got = read(fd, data + *bytes, (size_t)st.st_size - *bytes);
            if (got <= 0)
            {
                free(data);
                data = NULL;
            }
            else
            {
                *bytes += (size_t)got;
            }
        }
        if (data != NULL)
        {
            data[*bytes] = '\0';
        }
    }
    if (fd >= 0)
    {
        (void)close(fd);
    }
    return data;
}

static bool diff_write(const char* path, const void* data, size_t bytes)
{
    FILE* const file = fopen(path, "wb");
    const bool wrote = file != NULL && fwrite(data, 1u, bytes, file) == bytes;
    return file != NULL && fclose(file) == 0 && wrote;
}

static bool diff_same_file(const char* a, const char* b)
{
    size_t bytes_a = 0u;
    size_t bytes_b = 0u;
    char* const data_a = diff_read(a, &bytes_a);
    char* const data_b = diff_read(b, &bytes_b);
    const bool same = data_a != NULL && data_b != NULL && bytes_a == bytes_b && memcmp(data_a, data_b, bytes_a) == 0;
    free(data_a);
    free(data_b);
    return same;
}

// Removes DIR, which this program made, and the files in it. It has no directories.
static void diff_remove_dir(const char* dir)
{
    DIR* const d = opendir(dir);
    const struct dirent* entry = NULL;
    while (d != NULL && (entry = readdir(d)) != NULL)
    {
        if (entry->d_name[0] != '.')
        {
            (void)unlinkat(dirfd(d), entry->d_name, 0);
        }
    }
    if (d != NULL)
    {
        (void)closedir(d);
    }
    (void)rmdir(dir);
}

// ---------------------------------------------------------------------------
// 2. Programs
// ---------------------------------------------------------------------------

// Compiles with the optimizing driver: ARGS, which has the unit, its level and its flags, then --bisect-fn=FIRST..LAST and
// what MODE says. Its messages are in LOG.
static int diff_compile(const DiffCfg* cfg, uint32_t level, char* const* args, uint32_t arg_count, uint32_t first, uint32_t last, const char* mode, const char* object, const char* log)
{
    char* argv[BUSTER_DIFF_MAX_ARGS + BUSTER_SEARCH_ARGS + 16];
    char range[64];
    uint32_t n = 0;
    snprintf(range, sizeof(range), "--bisect-fn=%u..%u", first, last);
    if (cfg->search.modes != NULL && level >= 1 && level <= 3)
    {
        const WfCommand* const cmd = &cfg->search.command[level];
        for (uint32_t i = 0; i < cmd->count; i += 1)
        {
            argv[n] = cmd->words[i];
            n += 1;
        }
    }
    else
    {
        for (uint32_t i = 0; i < cfg->wf_opt_words; i += 1)
        {
            argv[n] = (char*)cfg->wf_opt[i];
            n += 1;
        }
    }
    for (uint32_t i = 0; i < arg_count && i < BUSTER_DIFF_MAX_ARGS; i += 1)
    {
        argv[n] = args[i];
        n += 1;
    }
    argv[n] = range;
    argv[n + 1] = (char*)mode;
    argv[n + 2] = "-o";
    argv[n + 3] = (char*)object;
    argv[n + 4] = NULL;
    (void)unlink(object);
    return diff_exec(argv, NULL, log, NULL, BUSTER_DIFF_COMPILE_SECONDS);
}

static bool diff_link(const DiffCfg* cfg, const char* object, const char* exe, const char* log)
{
    char* argv[] = { (char*)cfg->clang, (char*)object, "-lm", "-o", (char*)exe, NULL };
    return diff_exec(argv, NULL, log, NULL, BUSTER_DIFF_COMPILE_SECONDS) == 0;
}

// Runs EXE in DIR; its answer is the status and the text in OUT.
static int diff_run_exe(const char* exe, const char* dir, const char* out, uint32_t seconds)
{
    char* argv[] = { (char*)exe, NULL };
    return diff_exec(argv, dir, out, NULL, seconds);
}

// ---------------------------------------------------------------------------
// 3. The search
// ---------------------------------------------------------------------------

// A unit whose optimized code is wrong, and how to see that: COMMAND on the object, or else the program's answer.
typedef struct DiffTarget DiffTarget;
struct DiffTarget
{
    char* const* args;
    uint32_t arg_count;
    uint32_t level;      // 1..3 when selecting from cfg->search.command[], or 0 for legacy wf_opt
    const char* dir;     // where the search keeps its files
    const char* command; // a shell command that ends with 0 when the program with the object $OBJECT is right
    int status;
    const char* answer;
};

typedef struct DiffCulprit DiffCulprit;
struct DiffCulprit
{
    bool found;
    bool plain; // its code from -O0 is wrong, and not its optimized code
    bool alone; // optimizing this function alone changes the answer too
    uint32_t index;
    uint32_t functions;
    uint32_t steps;
    char name[BUSTER_DIFF_NAME_BYTES];
    char why[160]; // why nothing was found
};

static uint32_t diff_log2_ceil(uint32_t n)
{
    return n <= 1u ? 0u : 32u - (uint32_t)__builtin_clz(n - 1u);
}

// Whether the program is right with the functions FIRST to LAST optimized. A unit that doesn't compile or link isn't.
static bool diff_probe(const DiffCfg* cfg, const DiffTarget* t, uint32_t first, uint32_t last)
{
    char object[PATH_MAX], exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(object, sizeof(object), "%s/bisect.o", t->dir);
    snprintf(exe, sizeof(exe), "%s/bisect", t->dir);
    snprintf(out, sizeof(out), "%s/bisect.out", t->dir);
    snprintf(log, sizeof(log), "%s/bisect.log", t->dir);
    bool right = diff_compile(cfg, t->level, t->args, t->arg_count, first, last, "--opt-list", object, log) == 0;
    if (right && t->command != NULL)
    {
        char* argv[] = { "/bin/sh", "-c", (char*)t->command, NULL };
        right = setenv("OBJECT", object, 1) == 0 && diff_exec(argv, NULL, log, NULL, 600u) == 0;
    }
    else if (right)
    {
        right = diff_link(cfg, object, exe, log) && diff_run_exe(exe, t->dir, out, cfg->limits->ours) == t->status && diff_same_file(out, t->answer);
    }
    return right;
}

// How many functions the unit of T has, and the name of the one with the index WANT, as --opt-list says. 0 if it can't.
static uint32_t diff_functions(const DiffCfg* cfg, const DiffTarget* t, uint32_t want, char* name)
{
    char object[PATH_MAX], log[PATH_MAX], line[512];
    snprintf(object, sizeof(object), "%s/list.o", t->dir);
    snprintf(log, sizeof(log), "%s/list.log", t->dir);
    uint32_t count = 0u;
    FILE* const file = diff_compile(cfg, t->level, t->args, t->arg_count, BUSTER_DIFF_NOTHING, BUSTER_DIFF_NOTHING, "--opt-list", object, log) == 0 ? fopen(log, "r") : NULL;
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        uint32_t index = 0u;
        char found[BUSTER_DIFF_NAME_BYTES];
        if (sscanf(line, "wf_opt_fn: %u %127s", &index, found) == 2)
        {
            count += 1u;
            if (index == want && name != NULL)
            {
                snprintf(name, BUSTER_DIFF_NAME_BYTES, "%s", found);
            }
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return count;
}

// Finds the function whose code makes T's program wrong.
static DiffCulprit diff_bisect(const DiffCfg* cfg, const DiffTarget* t)
{
    DiffCulprit c = { 0 };
    c.functions = diff_functions(cfg, t, 0u, NULL);
    const bool none = c.functions != 0u && diff_probe(cfg, t, BUSTER_DIFF_NOTHING, BUSTER_DIFF_NOTHING);
    const bool every = c.functions != 0u && diff_probe(cfg, t, 0u, c.functions - 1u);
    if (c.functions == 0u)
    {
        snprintf(c.why, sizeof(c.why), "the unit has no functions, or doesn't compile with nothing optimized");
    }
    else if (none == every)
    {
        snprintf(c.why, sizeof(c.why), "it is %s with nothing optimized, and with every function optimized", none ? "right" : "wrong");
    }
    else
    {
        // The program is as with nothing optimized when the first FEW functions are, and as with everything when the first MANY are.
        uint32_t few = 0u;
        uint32_t many = c.functions;
        while (many - few > 1u)
        {
            const uint32_t middle = few + (many - few) / 2u;
            const bool as_none = diff_probe(cfg, t, 0u, middle - 1u) == none;
            few = as_none ? middle : few;
            many = as_none ? many : middle;
            c.steps += 1u;
        }
        c.found = true;
        c.plain = every;
        c.index = many - 1u;
        c.alone = diff_probe(cfg, t, c.index, c.index) != none;
        (void)diff_functions(cfg, t, c.index, c.name);
    }
    return c;
}

// Prints what the search says.
static void diff_print_culprit(const DiffCulprit* c)
{
    if (c->found)
    {
        printf("%sfunction %u of %u, '%s', in %u steps; %s\n", c->plain ? "-O0's code of " : "", c->index, c->functions, c->name, c->steps,
               c->plain ? (c->alone ? "right when it alone is optimized" : "wrong when it alone is optimized")
                        : (c->alone ? "wrong alone too" : "right when it alone is optimized"));
    }
    else
    {
        printf("no function: %s\n", c->why);
    }
}

// ---------------------------------------------------------------------------
// 4. One case
// ---------------------------------------------------------------------------

typedef enum DiffVerdict
{
    DIFF_RIGHT,
    DIFF_WRONG,   // another answer than clang's
    DIFF_REFUSED, // doesn't compile, or a function takes -O0's code
    DIFF_MALFORMED, // the right answer from an object that the object checker rejects
    DIFF_NOT_RUN,
} DiffVerdict;

typedef enum DiffLeftOut
{
    DIFF_USED,
    DIFF_NO_PROGRAM, // the generator or clang failed
    DIFF_NO_END,     // it runs too long
    DIFF_SLOW,       // it runs too long without optimization
    DIFF_NO_ANSWER,  // clang's levels disagree
    DIFF_UNDEFINED,  // a sanitizer stopped it
    DIFF_LEFT_OUT_KINDS,
} DiffLeftOut;

enum
{
    DIFF_O0,
    DIFF_O1,
    DIFF_O2,
    DIFF_O3,
    DIFF_COMPILERS,
};

static const char* const diff_compiler_names[DIFF_COMPILERS] = { "O0", "O1", "O2", "O3" };

// What every compiler gets. With --float, Csmith reads an int through a pointer to float and the reverse, which clang refuses
// by default and which only these two options make defined.
#define BUSTER_DIFF_FLAGS "-w", "-Wno-incompatible-pointer-types", "-fno-strict-aliasing"

typedef struct DiffCase DiffCase;
struct DiffCase
{
    bool done;
    DiffLeftOut left_out;
    DiffVerdict verdict[DIFF_COMPILERS];
    bool crashed[DIFF_COMPILERS];
    bool link_failed[DIFF_COMPILERS];
    char reason[DIFF_COMPILERS][160];
    DiffCulprit culprit; // of the first optimized level that is wrong, or else of buster-cc's program
    uint32_t opt_culprit_level;
    DiffCulprit plain_culprit;
};

// Csmith's options by seed, so that a range of seeds covers each. Every set keeps the programs' behavior defined.
static const char* const diff_csmith_sets[][6] = {
    { NULL },
    { "--float", NULL },
    { "--no-packed-struct", "--max-expr-complexity", "20", NULL },
    { "--max-funcs", "15", "--inline-function", NULL },
    { "--builtins", "--disable-builtin-kinds", "x86", NULL },
    { "--no-volatiles", "--no-volatile-pointers", NULL },
};

// Writes the program for SEED to PATH, in DIR: Csmith leaves a file platform.info in the directory where it runs.
static bool diff_csmith(const DiffCfg* cfg, uint32_t seed, const char* path, const char* dir, const char* log)
{
    char* argv[16];
    char number[16];
    uint32_t n = 0u;
    snprintf(number, sizeof(number), "%u", seed);
    argv[n++] = (char*)cfg->csmith;
    argv[n++] = "--seed";
    argv[n++] = number;
    const char* const* const set = diff_csmith_sets[seed % BUSTER_DIFF_COUNT(diff_csmith_sets)];
    for (uint32_t i = 0u; set[i] != NULL; i += 1u)
    {
        argv[n++] = (char*)set[i];
    }
    argv[n++] = "-o";
    argv[n++] = (char*)path;
    argv[n] = NULL;
    return diff_exec(argv, dir, log, NULL, BUSTER_DIFF_COMPILE_SECONDS) == 0;
}

// YARPGen's program for SEED as the one unit PATH, in DIR. YARPGen writes func.c, with the code under test, driver.c, which
// defines the variables, calls it and prints their hash, and init.h, which declares them. PATH includes the two in that order,
// so that each variable is declared before it is defined, and the search for a wrong function covers both files.
static bool diff_yarpgen(const DiffCfg* cfg, uint32_t seed, const char* path, const char* dir, const char* log)
{
    static const char unit[] = "#include \"func.c\"\n#include \"driver.c\"\n";
    char number[32];
    snprintf(number, sizeof(number), "--seed=%u", seed);
    char* argv[] = { (char*)cfg->yarpgen, "--std=c", "--out-dir=.", "--check-algo=hash", number, NULL };
    return diff_exec(argv, dir, log, NULL, BUSTER_DIFF_COMPILE_SECONDS) == 0 && diff_write(path, unit, sizeof(unit) - 1u);
}

// Makes the functions of the generated file PATH, but main, `always_inline`, and with NEEDED ones that nothing defines but inline (C17
// 6.7.4p7). Their declarations and definitions begin a line: with `static` in Csmith's files, where variables do too, and with
// `void` in YARPGen's.
static bool diff_inline_all(const DiffCfg* cfg, const char* path, bool needed)
{
    const char* const always = needed ? "inline __attribute__((always_inline)) " : "static __attribute__((always_inline)) ";
    const size_t added = strlen(always);
    size_t bytes = 0u;
    char* const text = diff_read(path, &bytes);
    size_t lines = 1u;
    for (size_t i = 0u; i < bytes; i += 1u)
    {
        lines += text[i] == '\n' ? 1u : 0u;
    }
    char* const out = text != NULL ? malloc(bytes + lines * added) : NULL;
    size_t length = 0u;
    size_t at = 0u;
    while (out != NULL && at < bytes)
    {
        const char* const line = text + at;
        const size_t left = strcspn(line, "\n");
        const char* const name = strstr(line, "func_");
        const bool made = cfg->from_yarpgen ? strncmp(line, "void ", 5u) == 0 : strncmp(line, "static ", 7u) == 0 && name != NULL && name < line + left;
        const size_t skip = made && !cfg->from_yarpgen ? 7u : 0u;
        const size_t rest = left - skip + (at + left < bytes ? 1u : 0u);
        memcpy(out + length, always, made ? added : 0u);
        length += made ? added : 0u;
        memcpy(out + length, line + skip, rest);
        length += rest;
        at += left + 1u;
    }
    const bool ok = out != NULL && diff_write(path, out, length);
    free(out);
    free(text);
    return ok;
}

// The last nonempty line of LOG. For --known, remove the driver's "(UNIT): " or "UNIT:LINE: error: " prefix.
// The source path changes between runs. Only look for a location on a compiler refusal for that exact file.
static void diff_last_line(const char* log, const char* unit, char* out, size_t cap)
{
    char line[PATH_MAX + 512];
    const size_t path = unit != NULL ? strlen(unit) : 0u;
    FILE* const file = fopen(log, "r");
    out[0] = '\0';
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        line[strcspn(line, "\n")] = '\0';
        if (line[0] != '\0')
        {
            const char* const end = strstr(line, "): ");
            const char* reason = end != NULL ? end + 3 : line;
            if (path != 0u && strncmp(line, unit, path) == 0 && line[path] == ':')
            {
                static const char marker[] = ": error: ";
                const char* const number = line + path + 1u;
                const size_t digits = strspn(number, "0123456789");
                if (digits != 0u && strncmp(number + digits, marker, sizeof(marker) - 1u) == 0)
                {
                    reason = number + digits + sizeof(marker) - 1u;
                }
            }
            snprintf(out, cap, "%.150s", reason);
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
}

// The first line of LOG, without the path before its first ": " and the word FAIL, for a report.
static void diff_first_line(const char* log, char* out, size_t cap)
{
    char line[512] = "";
    FILE* const file = fopen(log, "r");
    const bool read = file != NULL && fgets(line, sizeof(line), file) != NULL;
    line[strcspn(line, "\n")] = '\0';
    const char* const message = strstr(line, ": ");
    const char* const text = !read ? "the object checker says nothing" : message != NULL ? message + 2 : line;
    snprintf(out, cap, "%.150s", strncmp(text, "FAIL ", 5u) == 0 ? text + 5 : text);
    if (file != NULL)
    {
        (void)fclose(file);
    }
}

// What clang says of UNIT: its answer, in ANSWER and *STATUS, or why the program is left out.
static DiffLeftOut diff_reference(const DiffCfg* cfg, const char* unit, const char* dir, const char* answer, int* status)
{
    static const char* const levels[2] = { "-O2", "-O0" };
    char exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX], include[PATH_MAX];
    snprintf(exe, sizeof(exe), "%s/clang", dir);
    snprintf(out, sizeof(out), "%s/clang.out", dir);
    snprintf(log, sizeof(log), "%s/clang.log", dir);
    snprintf(include, sizeof(include), "-I%s", cfg->csmith_include);
    DiffLeftOut left_out = DIFF_USED;
    for (uint32_t i = 0u; i < 2u && left_out == DIFF_USED; i += 1u)
    {
        char* argv[] = { (char*)cfg->clang, BUSTER_DIFF_FLAGS, (char*)levels[i], include, (char*)unit, "-lm", "-o", exe, NULL };
        const bool built = diff_exec(argv, NULL, log, NULL, BUSTER_DIFF_COMPILE_SECONDS) == 0;
        const int got = built ? diff_run_exe(exe, dir, i == 0u ? answer : out, i == 0u ? cfg->limits->optimized : cfg->limits->unoptimized) : -1;
        const DiffLeftOut late = i == 0u ? DIFF_NO_END : DIFF_SLOW;
        left_out = !built || got == 127 ? DIFF_NO_PROGRAM : got == BUSTER_DIFF_TIMEOUT ? late : DIFF_USED;
        if (i == 0u)
        {
            *status = got;
        }
        else if (left_out == DIFF_USED && (got != *status || !diff_same_file(answer, out)))
        {
            left_out = DIFF_NO_ANSWER;
        }
    }
    return left_out;
}

// Whether clang's sanitizers stop the program. Csmith's packed members have misaligned addresses, which every compiler here
// allows, so that check is off.
static bool diff_is_undefined(const DiffCfg* cfg, const char* unit, const char* dir)
{
    static const char* const kinds[2] = { "-fsanitize=address,undefined", "-fsanitize=memory" };
    char exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX], include[PATH_MAX];
    snprintf(exe, sizeof(exe), "%s/san", dir);
    snprintf(out, sizeof(out), "%s/san.out", dir);
    snprintf(log, sizeof(log), "%s/san.log", dir);
    snprintf(include, sizeof(include), "-I%s", cfg->csmith_include);
    bool undefined = false;
    for (uint32_t i = 0u; i < 2u && !undefined; i += 1u)
    {
        char* argv[] = {
            (char*)cfg->clang, BUSTER_DIFF_FLAGS, "-O1", (char*)kinds[i], "-fno-sanitize=alignment", "-fno-sanitize-recover=all", include, (char*)unit, "-lm", "-o", exe, NULL,
        };
        (void)setenv("ASAN_OPTIONS", "exitcode=99:detect_leaks=0", 1);
        (void)setenv("UBSAN_OPTIONS", "exitcode=99", 1);
        (void)setenv("MSAN_OPTIONS", "exitcode=99", 1);
        undefined = diff_exec(argv, NULL, log, NULL, BUSTER_DIFF_COMPILE_SECONDS) == 0 && diff_run_exe(exe, dir, out, cfg->limits->ours) == 99;
    }
    return undefined;
}

// Links OBJECT and compares its answer with clang's.
static DiffVerdict diff_answers(const DiffCfg* cfg, const char* object, const char* dir, const char* name, const char* answer, int status, char* reason, size_t cap, bool* link_failed)
{
    char exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(exe, sizeof(exe), "%s/%s", dir, name);
    snprintf(out, sizeof(out), "%s/%s.out", dir, name);
    snprintf(log, sizeof(log), "%s/%s.link.log", dir, name);
    DiffVerdict verdict = DIFF_REFUSED;
    *link_failed = false;
    if (!diff_link(cfg, object, exe, log))
    {
        *link_failed = true;
        diff_last_line(log, NULL, reason, cap);
    }
    else
    {
        const int got = diff_run_exe(exe, dir, out, cfg->limits->ours);
        verdict = got == status && diff_same_file(out, answer) ? DIFF_RIGHT : DIFF_WRONG;
        if (verdict == DIFF_WRONG && got != status)
        {
            snprintf(reason, cap, "it ends with %d and not %d", got, status);
        }
        else if (verdict == DIFF_WRONG)
        {
            snprintf(reason, cap, "it prints something else");
        }
        else if (cfg->objcheck != NULL)
        {
            char* argv[] = { (char*)cfg->objcheck, "--jobs", "1", (char*)object, NULL };
            if (diff_exec(argv, NULL, log, NULL, BUSTER_DIFF_COMPILE_SECONDS) != 0)
            {
                verdict = DIFF_MALFORMED;
                diff_first_line(log, reason, cap);
            }
        }
    }
    return verdict;
}

// Judges UNIT, with DIR for its files.
static void diff_judge(const DiffCfg* cfg, const char* unit, const char* dir, DiffCase* result)
{
    static const char* const levels[BUSTER_DIFF_LEVELS] = { "-O1", "-O2", "-O3" };
    char answer[PATH_MAX], include[PATH_MAX], object[DIFF_COMPILERS][PATH_MAX], log[PATH_MAX];
    int status = 0;
    snprintf(answer, sizeof(answer), "%s/answer", dir);
    snprintf(include, sizeof(include), "-I%s", cfg->csmith_include);
    for (uint32_t c = 0u; c < DIFF_COMPILERS; c += 1u)
    {
        snprintf(object[c], sizeof(object[c]), "%s/%s.o", dir, diff_compiler_names[c]);
        result->verdict[c] = DIFF_NOT_RUN;
        result->crashed[c] = false;
        result->link_failed[c] = false;
    }
    result->opt_culprit_level = 0;
    memset(&result->plain_culprit, 0, sizeof(result->plain_culprit));
    result->left_out = diff_reference(cfg, unit, dir, answer, &status);
    if (result->left_out == DIFF_USED && (cfg->wf_cc != NULL || cfg->search.modes != NULL))
    {
        char* argv[BUSTER_SEARCH_ARGS + 16];
        uint32_t n = 0;
        if (cfg->search.modes != NULL)
        {
            const WfCommand* const cmd = &cfg->search.command[0];
            for (uint32_t i = 0; i < cmd->count; i += 1)
            {
                argv[n] = cmd->words[i];
                n += 1;
            }
        }
        else
        {
            argv[n] = (char*)cfg->wf_cc;
            n += 1;
        }
        char* const tail[] = { BUSTER_DIFF_FLAGS, include, "-c", (char*)unit, "-o", object[DIFF_O0] };
        for (uint32_t i = 0; i < BUSTER_DIFF_COUNT(tail); i += 1)
        {
            argv[n] = tail[i];
            n += 1;
        }
        argv[n] = NULL;
        snprintf(log, sizeof(log), "%s/O0.log", dir);
        const int compiled = diff_exec(argv, NULL, log, NULL, BUSTER_DIFF_COMPILE_SECONDS);
        if (compiled != 0)
        {
            result->verdict[DIFF_O0] = DIFF_REFUSED;
            result->crashed[DIFF_O0] = compiled > 128;
            diff_last_line(log, unit, result->reason[DIFF_O0], sizeof(result->reason[DIFF_O0]));
        }
        else
        {
            result->verdict[DIFF_O0] = diff_answers(cfg, object[DIFF_O0], dir, "O0", answer, status, result->reason[DIFF_O0], sizeof(result->reason[DIFF_O0]), &result->link_failed[DIFF_O0]);
        }
    }
    for (uint32_t l = 0u; l < BUSTER_DIFF_LEVELS && result->left_out == DIFF_USED; l += 1u)
    {
        const uint32_t c = DIFF_O1 + l;
        char* mode_args[] = { BUSTER_DIFF_FLAGS, "--opt-verify", include, "-c", (char*)unit };
        char* legacy_args[] = { BUSTER_DIFF_FLAGS, (char*)levels[l], "--opt-verify", include, "-c", (char*)unit };
        char* const* const args = cfg->search.modes != NULL ? mode_args : legacy_args;
        const uint32_t arg_count = cfg->search.modes != NULL ? BUSTER_DIFF_COUNT(mode_args) : BUSTER_DIFF_COUNT(legacy_args);
        uint32_t same = DIFF_O1;
        snprintf(log, sizeof(log), "%s/%s.log", dir, diff_compiler_names[c]);
        const int compiled = diff_compile(cfg, l + 1, args, arg_count, 0, BUSTER_DIFF_NOTHING, "--opt-strict", object[c], log);
        while (compiled == 0 && same < c && (result->verdict[same] == DIFF_REFUSED || !diff_same_file(object[same], object[c])))
        {
            same += 1u;
        }
        if (compiled != 0)
        {
            result->verdict[c] = DIFF_REFUSED;
            result->crashed[c] = compiled > 128;
            diff_last_line(log, unit, result->reason[c], sizeof(result->reason[c]));
        }
        else if (same < c)
        {
            result->verdict[c] = result->verdict[same];
            result->link_failed[c] = result->link_failed[same];
            memcpy(result->reason[c], result->reason[same], sizeof(result->reason[c]));
        }
        else
        {
            result->verdict[c] = diff_answers(cfg, object[c], dir, diff_compiler_names[c], answer, status, result->reason[c], sizeof(result->reason[c]), &result->link_failed[c]);
        }
        if (result->verdict[c] == DIFF_WRONG && !result->culprit.found && result->culprit.why[0] == '\0')
        {
            const DiffTarget target = { args, arg_count, l + 1, dir, NULL, status, answer };
            result->culprit = diff_bisect(cfg, &target);
            result->opt_culprit_level = c;
        }
    }
    if (result->verdict[DIFF_O0] == DIFF_WRONG && result->verdict[DIFF_O2] == DIFF_RIGHT)
    {
        char* mode_args[] = { BUSTER_DIFF_FLAGS, include, "-c", (char*)unit };
        char* legacy_args[] = { BUSTER_DIFF_FLAGS, "-O2", include, "-c", (char*)unit };
        char* const* const args = cfg->search.modes != NULL ? mode_args : legacy_args;
        const uint32_t arg_count = cfg->search.modes != NULL ? BUSTER_DIFF_COUNT(mode_args) : BUSTER_DIFF_COUNT(legacy_args);
        const DiffTarget target = { args, arg_count, 2, dir, NULL, status, answer };
        result->plain_culprit = diff_bisect(cfg, &target);
        if (!result->culprit.found && result->culprit.why[0] == '\0')
        {
            result->culprit = result->plain_culprit;
        }
    }
    bool wrong = false;
    for (uint32_t c = 0u; c < DIFF_COMPILERS; c += 1u)
    {
        wrong = wrong || result->verdict[c] == DIFF_WRONG;
    }
    if (wrong && diff_is_undefined(cfg, unit, dir))
    {
        result->left_out = DIFF_UNDEFINED;
    }
}

// ---------------------------------------------------------------------------
// 5. Many cases
// ---------------------------------------------------------------------------

static uint32_t diff_case_count(const DiffCfg* cfg)
{
    return cfg->file_count != 0u ? cfg->file_count : cfg->seed_last - cfg->seed_first + 1u;
}

// The name of case I: its seed, or its file without directories.
static void diff_case_name(const DiffCfg* cfg, uint32_t i, char* out, size_t cap)
{
    if (cfg->file_count == 0u)
    {
        snprintf(out, cap, "%u", cfg->seed_first + i);
    }
    else
    {
        const char* const slash = strrchr(cfg->files[i], '/');
        snprintf(out, cap, "%s", slash != NULL ? slash + 1 : cfg->files[i]);
    }
}

static bool diff_is_wrong(const DiffCase* c)
{
    bool wrong = false;
    for (uint32_t k = 0u; k < DIFF_COMPILERS && c->left_out == DIFF_USED; k += 1u)
    {
        wrong = wrong || c->verdict[k] == DIFF_WRONG || c->verdict[k] == DIFF_REFUSED || c->verdict[k] == DIFF_MALFORMED;
    }
    return wrong;
}

static void diff_run_case(const DiffCfg* cfg, uint32_t i, DiffCase* result)
{
    char dir[PATH_MAX - 256], unit[PATH_MAX], log[PATH_MAX], name[BUSTER_DIFF_NAME_BYTES];
    diff_case_name(cfg, i, name, sizeof(name));
    snprintf(dir, sizeof(dir), "%s/%u-%.100s", cfg->dir, i, name);
    snprintf(log, sizeof(log), "%s/generator.log", dir);
    bool ok = mkdir(dir, 0755) == 0 || errno == EEXIST;
    if (cfg->file_count != 0u)
    {
        ok = ok && realpath(cfg->files[i], unit) != NULL;
    }
    else
    {
        // With --dir an earlier run's program may be here, and it must not stand in for a file that the generator doesn't write.
        static const char* const files[] = { "init.h", "func.c", "driver.c", "case.c" };
        for (uint32_t f = 0u; f < BUSTER_DIFF_COUNT(files); f += 1u)
        {
            snprintf(unit, sizeof(unit), "%s/%s", dir, files[f]);
            ok = ok && (unlink(unit) == 0 || errno == ENOENT);
        }
        ok = ok && (cfg->from_yarpgen ? diff_yarpgen : diff_csmith)(cfg, cfg->seed_first + i, unit, dir, log);
        for (uint32_t f = cfg->from_yarpgen ? 1u : 3u; f < (cfg->from_yarpgen ? 3u : 4u) && cfg->inline_all && ok; f += 1u)
        {
            char file[PATH_MAX];
            snprintf(file, sizeof(file), "%s/%s", dir, files[f]);
            ok = diff_inline_all(cfg, file, cfg->from_yarpgen || (cfg->seed_first + i) % 2u == 0u);
        }
    }
    if (ok)
    {
        diff_judge(cfg, unit, dir, result);
    }
    else
    {
        result->left_out = DIFF_NO_PROGRAM;
    }
    result->done = true;
    if (!diff_is_wrong(result))
    {
        diff_remove_dir(dir);
    }
}

// Judges every case into RESULTS, which the workers share. Whether each worker ended well.
static bool diff_run_cases(const DiffCfg* cfg, DiffCase* results)
{
    const uint32_t count = diff_case_count(cfg);
    const uint32_t workers = cfg->jobs < count ? cfg->jobs : count;
    uint32_t* const next = mmap(NULL, sizeof(uint32_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    pid_t pids[BUSTER_DIFF_MAX_JOBS];
    bool ok = next != MAP_FAILED;
    (void)fflush(NULL);
    for (uint32_t w = 0u; w < workers && ok; w += 1u)
    {
        pids[w] = fork();
        if (pids[w] == 0)
        {
            uint32_t i = __atomic_fetch_add(next, 1u, __ATOMIC_RELAXED);
            while (i < count)
            {
                diff_run_case(cfg, i, &results[i]);
                i = __atomic_fetch_add(next, 1u, __ATOMIC_RELAXED);
            }
            _exit(0);
        }
    }
    const bool started = ok;
    for (uint32_t w = 0u; w < workers && started; w += 1u)
    {
        int status = -1;
        ok = pids[w] > 0 && waitpid(pids[w], &status, 0) == pids[w] && status == 0 && ok;
    }
    return ok;
}

typedef struct DiffKnown DiffKnown;
struct DiffKnown
{
    char name[BUSTER_DIFF_NAME_BYTES];
    char compiler[8];
    char result[160];
    char issue[32];
    bool failed;   // as listed
    char now[200]; // what happened instead, if anything did
};

// Reads the known failures into KNOWN. Their count, or UINT32_MAX when the file can't be read or has another line.
static uint32_t diff_read_known(const char* path, DiffKnown* known)
{
    uint32_t count = 0u;
    char line[512];
    FILE* const file = path != NULL ? fopen(path, "r") : NULL;
    bool ok = path == NULL || file != NULL;
    while (ok && file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        if (line[0] != '/' && line[0] != '\n')
        {
            DiffKnown* const k = &known[count];
            memset(k, 0, sizeof(*k));
            ok = count + 1u < BUSTER_DIFF_MAX_KNOWN && sscanf(line, "%127[^\t]\t%7[^\t]\t%159[^\t]\t%31[^\t\n]", k->name, k->compiler, k->result, k->issue) == 4 && k->issue[0] == '#';
            count += 1u;
            if (!ok)
            {
                fprintf(stderr, "%s: no `CASE TAB COMPILER TAB RESULT TAB ISSUE`: %s", path, line);
            }
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return ok ? count : UINT32_MAX;
}

static DiffKnown* diff_find_known(DiffKnown* known, uint32_t count, const char* name, const char* compiler)
{
    DiffKnown* found = NULL;
    for (uint32_t i = 0u; i < count && found == NULL; i += 1u)
    {
        found = strcmp(known[i].name, name) == 0 && strcmp(known[i].compiler, compiler) == 0 ? &known[i] : NULL;
    }
    return found;
}

// What of a run's cases a report counts.
typedef struct DiffTotals DiffTotals;
struct DiffTotals
{
    uint32_t left_out[DIFF_LEFT_OUT_KINDS];
    uint32_t right[DIFF_COMPILERS];
    uint32_t wrong[DIFF_COMPILERS];
    uint32_t refused[DIFF_COMPILERS];
    uint32_t malformed[DIFF_COMPILERS];
    uint32_t known;
    uint32_t failures; // that aren't listed
    uint32_t stale;    // listed ones that didn't happen as listed
};

static const char* const diff_left_out_names[DIFF_LEFT_OUT_KINDS] = { "", "no program", "no end in time", "too slow without optimization", "clang's levels disagree", "undefined" };

static char* diff_read_event_source(const DiffCfg* cfg, uint32_t i, const char* name)
{
    char* source = NULL;
    if (cfg->file_count != 0)
    {
        size_t bytes = 0;
        source = diff_read(cfg->files[i], &bytes);
        if (source != NULL && bytes > 65536)
        {
            source[65536] = '\0';
        }
    }
    else if (cfg->from_yarpgen)
    {
        static const char* const parts[3] = { "init.h", "func.c", "driver.c" };
        source = calloc(1, 65537);
        size_t used = 0;
        for (uint32_t p = 0; source != NULL && p < 3 && used < 65536; p += 1)
        {
            char fpath[PATH_MAX];
            snprintf(fpath, sizeof(fpath), "%s/%u-%.100s/%s", cfg->dir, i, name, parts[p]);
            size_t plen = 0;
            char* const text = diff_read(fpath, &plen);
            if (text != NULL)
            {
                const int hdr = snprintf(source + used, 65537 - used, "/* %s */\n", parts[p]);
                if (hdr > 0 && used + (size_t)hdr < 65536)
                {
                    used += (size_t)hdr;
                }
                const size_t avail = 65536 - used;
                const size_t take = plen < avail ? plen : avail;
                if (take > 0)
                {
                    memcpy(source + used, text, take);
                    used += take;
                    source[used] = '\0';
                }
                free(text);
            }
        }
    }
    else
    {
        char unit_path[PATH_MAX];
        snprintf(unit_path, sizeof(unit_path), "%s/%u-%.100s/case.c", cfg->dir, i, name);
        size_t bytes = 0;
        source = diff_read(unit_path, &bytes);
        if (source != NULL && bytes > 65536)
        {
            source[65536] = '\0';
        }
    }
    return source;
}

static void diff_emit_case_events(const DiffCfg* cfg, uint32_t i, const char* name, const DiffCase* c)
{
    if (cfg->search.output != NULL && c->left_out == DIFF_USED)
    {
        bool any = false;
        for (uint32_t k = 0; k < DIFF_COMPILERS; k += 1)
        {
            const DiffVerdict v = c->verdict[k];
            any = any || v == DIFF_WRONG || v == DIFF_MALFORMED || v == DIFF_REFUSED;
        }
        if (any)
        {
            char* const source = diff_read_event_source(cfg, i, name);
            char token[BUSTER_DIFF_NAME_BYTES + 16];
            const char* const prefix = cfg->file_count != 0 ? "unit" : cfg->from_yarpgen ? "yarpgen" : "csmith";
            snprintf(token, sizeof(token), "%s:%s", prefix, name);
            for (uint32_t k = 0; k < DIFF_COMPILERS; k += 1)
            {
                const DiffVerdict v = c->verdict[k];
                if (v == DIFF_WRONG || v == DIFF_MALFORMED || v == DIFF_REFUSED)
                {
                    const bool is_fallback = v == DIFF_REFUSED && !c->crashed[k] && !c->link_failed[k] &&
                        (strstr(c->reason[k], "--opt-strict") != NULL ||
                         (strstr(c->reason[k], "fallback") != NULL && strstr(c->reason[k], "incompatible with -O0 fallback") == NULL));
                    const char* const kind = v == DIFF_WRONG ? "wrong"
                        : (v == DIFF_MALFORMED || c->link_failed[k]) ? "malformed"
                        : c->crashed[k] ? "crash"
                        : is_fallback ? "fallback"
                        : "refused";
                    char message[384];
                    if (v == DIFF_WRONG && k == DIFF_O0 && c->plain_culprit.found)
                    {
                        snprintf(message, sizeof(message), "%s | culprit=%s (O0)", c->reason[k], c->plain_culprit.name);
                    }
                    else if (v == DIFF_WRONG && k >= DIFF_O1 && k == c->opt_culprit_level && c->culprit.found && !c->culprit.plain)
                    {
                        snprintf(message, sizeof(message), "%s | culprit=%s (opt)", c->reason[k], c->culprit.name);
                    }
                    else
                    {
                        snprintf(message, sizeof(message), "%s", c->reason[k]);
                    }
                    wf_search_event(&cfg->search, token, kind, diff_compiler_names[k], message, source != NULL ? source : "");
                }
            }
            free(source);
        }
    }
}

// Prints what is wrong with the case NAME and adds it to TOTALS.
static void diff_report_case(const DiffCfg* cfg, uint32_t i, const DiffCase* c, DiffKnown* known, uint32_t known_count, DiffTotals* totals)
{
    char name[BUSTER_DIFF_NAME_BYTES];
    diff_case_name(cfg, i, name, sizeof(name));
    totals->left_out[c->left_out] += 1u;
    diff_emit_case_events(cfg, i, name, c);
    for (uint32_t k = 0u; k < DIFF_COMPILERS; k += 1u)
    {
        static const char* const kinds[] = { [DIFF_RIGHT] = "right", [DIFF_WRONG] = "wrong", [DIFF_REFUSED] = "refused", [DIFF_MALFORMED] = "malformed", [DIFF_NOT_RUN] = "not run" };
        const DiffVerdict v = c->left_out == DIFF_USED ? c->verdict[k] : DIFF_NOT_RUN;
        DiffKnown* const entry = diff_find_known(known, known_count, name, diff_compiler_names[k]);
        const bool bad = v == DIFF_WRONG || v == DIFF_MALFORMED || (v == DIFF_REFUSED && !cfg->allow_refusals);
        char result[200];
        snprintf(result, sizeof(result), "%s: %s", kinds[v], c->left_out != DIFF_USED ? diff_left_out_names[c->left_out] : c->reason[k]);
        totals->right[k] += v == DIFF_RIGHT ? 1u : 0u;
        totals->wrong[k] += v == DIFF_WRONG ? 1u : 0u;
        totals->refused[k] += v == DIFF_REFUSED ? 1u : 0u;
        totals->malformed[k] += v == DIFF_MALFORMED ? 1u : 0u;
        const bool as_listed = bad && entry != NULL && strncmp(result, entry->result, strlen(entry->result)) == 0;
        if (entry != NULL)
        {
            entry->failed = as_listed;
            snprintf(entry->now, sizeof(entry->now), "%s", v == DIFF_RIGHT ? "right" : result);
        }
        if (as_listed)
        {
            totals->known += 1u;
        }
        else if (bad && entry == NULL)
        {
            totals->failures += 1u;
            printf("  FAIL %s: %s is %s\n", name, diff_compiler_names[k], result);
        }
    }
    if (c->left_out == DIFF_SLOW)
    {
        printf("  %s is left out: clang -O0's program takes more than %u seconds\n", name, cfg->limits->unoptimized);
    }
    else if (c->left_out != DIFF_USED && c->left_out != DIFF_NO_END)
    {
        // Few programs are left out like this. The generator may have been too slow, or clang refuses what it wrote.
        printf("  %s is left out: %s\n", name, diff_left_out_names[c->left_out]);
    }
    if (c->left_out == DIFF_USED && (c->culprit.found || c->culprit.why[0] != '\0'))
    {
        printf("       %s: ", name);
        diff_print_culprit(&c->culprit);
    }
}

// Prints the run's totals. Whether everything is as it must be.
static bool diff_report(const DiffCfg* cfg, const DiffCase* results, DiffKnown* known, uint32_t known_count, bool workers_ok)
{
    const uint32_t count = diff_case_count(cfg);
    DiffTotals totals = { 0 };
    uint32_t lost = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        lost += results[i].done ? 0u : 1u;
        if (results[i].done)
        {
            diff_report_case(cfg, i, &results[i], known, known_count, &totals);
        }
    }
    for (uint32_t i = 0u; i < known_count; i += 1u)
    {
        if (!known[i].failed)
        {
            totals.stale += 1u;
            printf("  FAIL %s: %s is %s, and %s lists it for %s as %s\n", known[i].name, known[i].compiler, known[i].now[0] != '\0' ? known[i].now : "not in this run", cfg->known,
                   known[i].issue, known[i].result);
        }
    }
    bool events_ok = cfg->search.output == NULL || (fflush(cfg->search.output) == 0 && !ferror(cfg->search.output));
    if (workers_ok && lost == 0 && events_ok && cfg->search.output != NULL)
    {
        wf_search_total(&cfg->search, count, totals.left_out[DIFF_USED]);
        events_ok = fflush(cfg->search.output) == 0 && !ferror(cfg->search.output);
    }
    printf("%u programs, %u compared with clang's answers", count, totals.left_out[DIFF_USED]);
    for (uint32_t k = 1u; k < DIFF_LEFT_OUT_KINDS; k += 1u)
    {
        if (totals.left_out[k] != 0u)
        {
            printf(", %u left out: %s", totals.left_out[k], diff_left_out_names[k]);
        }
    }
    printf("\n");
    for (uint32_t k = 0u; k < DIFF_COMPILERS; k += 1u)
    {
        printf("  %s: %u right, %u wrong, %u refused", diff_compiler_names[k], totals.right[k], totals.wrong[k], totals.refused[k]);
        if (cfg->objcheck != NULL)
        {
            printf(", %u malformed", totals.malformed[k]);
        }
        printf("\n");
    }
    printf("  %u known failures, %u new, %u listed that didn't happen%s\n", totals.known, totals.failures, totals.stale, lost != 0u ? ", and some programs were never judged" : "");
    // A run in which the optimizer, or clang, answers for few programs says nothing.
    return events_ok && lost == 0u && totals.failures == 0u && totals.stale == 0u && totals.right[DIFF_O2] != 0u && totals.left_out[DIFF_USED] * 2u >= count;
}

static int diff_campaign(DiffCfg* cfg)
{
    static DiffKnown known[BUSTER_DIFF_MAX_KNOWN];
    const uint32_t count = diff_case_count(cfg);
    const uint32_t known_count = diff_read_known(cfg->known, known);
    DiffCase* const results = mmap(NULL, sizeof(DiffCase) * count, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    const bool prepared = known_count != UINT32_MAX && results != MAP_FAILED;
    const bool workers_ok = prepared && diff_run_cases(cfg, results);
    const bool ok = prepared && diff_report(cfg, results, known, known_count, workers_ok) && workers_ok;
    if (ok && !cfg->keep_dir)
    {
        diff_remove_dir(cfg->dir);
    }
    else
    {
        printf("  files: %s\n", cfg->dir);
    }
    return ok ? 0 : 1;
}

static int diff_bisect_unit(const DiffCfg* cfg, char* const* args, uint32_t arg_count)
{
    const DiffTarget target = { args, arg_count, 0, cfg->dir, cfg->test, 0, NULL };
    const DiffCulprit c = diff_bisect(cfg, &target);
    diff_print_culprit(&c);
    if (!cfg->keep_dir)
    {
        diff_remove_dir(cfg->dir);
    }
    return c.found ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 6. Self-test
// ---------------------------------------------------------------------------

// The bytes of the function NAME in the object DATA, or NULL.
static uint8_t* diff_function_bytes(uint8_t* data, size_t bytes, const char* name, uint64_t* size)
{
    uint8_t* found = NULL;
    const Elf64_Ehdr* const header = (const Elf64_Ehdr*)data;
    const Elf64_Shdr* const sections = data != NULL && bytes > sizeof(*header) ? (const Elf64_Shdr*)(data + header->e_shoff) : NULL;
    for (uint32_t s = 0u; sections != NULL && s < header->e_shnum && found == NULL; s += 1u)
    {
        const Elf64_Sym* const syms = sections[s].sh_type == SHT_SYMTAB ? (const Elf64_Sym*)(data + sections[s].sh_offset) : NULL;
        const char* const names = syms != NULL ? (const char*)data + sections[sections[s].sh_link].sh_offset : NULL;
        for (uint64_t i = 0u; syms != NULL && i < sections[s].sh_size / sizeof(Elf64_Sym) && found == NULL; i += 1u)
        {
            if (ELF64_ST_TYPE(syms[i].st_info) == STT_FUNC && strcmp(names + syms[i].st_name, name) == 0)
            {
                found = data + sections[syms[i].st_shndx].sh_offset + syms[i].st_value;
                *size = syms[i].st_size;
            }
        }
    }
    return found;
}

// Runs ARGV with this process's streams, or with none when QUIET. Its exit status, or -1.
static int diff_pass(char* const argv[], bool quiet)
{
    int status = -1;
    if (quiet)
    {
        status = diff_exec(argv, NULL, "/dev/null", NULL, BUSTER_DIFF_COMPILE_SECONDS);
    }
    else
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            (void)execvp(argv[0], argv);
            _exit(127);
        }
        const bool ended = pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status);
        status = ended ? WEXITSTATUS(status) : -1;
    }
    return status;
}

// A compiler with a fault: `faulty-cc REAL NAME INDEX ARGS...` is the driver REAL, but its optimized code for the function
// NAME has a wrong constant: the one that the self-test's function INDEX has. Whether the function is optimized is read from
// the object, where its bytes then aren't those that it has with nothing optimized. So what --bisect-fn does is tested, and
// not assumed. With `!` after INDEX the constant is wrong in -O0's code too, and with `-` only there.
static int diff_faulty_cc(int argc, char** argv)
{
    char* args[BUSTER_DIFF_MAX_ARGS + 16u];
    char plain_path[PATH_MAX], nothing[64];
    char* end = NULL;
    const char* object = "";
    uint32_t n = 0u;
    uint32_t range_at = 0u;
    uint32_t object_at = 0u;
    const uint32_t constant = BUSTER_DIFF_MARK + (uint32_t)strtoul(argv[4], &end, 10);
    const bool in_plain = end[0] == '!' || end[0] == '-';
    const bool in_optimized = end[0] != '-';
    args[n++] = argv[2];
    for (int i = 5; i < argc && n < BUSTER_DIFF_MAX_ARGS; i += 1)
    {
        range_at = strncmp(argv[i], "--bisect-fn=", 12u) == 0 ? n : range_at;
        object_at = strcmp(argv[i], "-o") == 0 ? n + 1u : object_at;
        args[n++] = argv[i];
    }
    args[n] = NULL;
    int status = object_at < n && range_at != 0u ? diff_pass(args, false) : 98;
    if (status == 0)
    {
        object = args[object_at];
        snprintf(nothing, sizeof(nothing), "--bisect-fn=%u", BUSTER_DIFF_NOTHING);
        snprintf(plain_path, sizeof(plain_path), "%s.plain", object);
        args[range_at] = nothing;
        args[object_at] = plain_path;
        status = diff_pass(args, true) == 0 ? 0 : 98;
    }
    if (status == 0)
    {
        size_t bytes = 0u;
        size_t plain_bytes = 0u;
        uint64_t size = 0u;
        uint64_t plain_size = 0u;
        char* const data = diff_read(object, &bytes);
        char* const plain = diff_read(plain_path, &plain_bytes);
        uint8_t* const code = diff_function_bytes((uint8_t*)data, bytes, argv[3], &size);
        const uint8_t* const plain_code = diff_function_bytes((uint8_t*)plain, plain_bytes, argv[3], &plain_size);
        uint8_t* const at = code != NULL ? memmem(code, size, &constant, sizeof(constant)) : NULL;
        const bool optimized = code != NULL && plain_code != NULL && (size != plain_size || memcmp(code, plain_code, size) != 0);
        if (at == NULL || plain_code == NULL)
        {
            fprintf(stderr, "faulty-cc: %s has no function %s with the constant %#x\n", object, argv[3], constant);
            status = 98;
        }
        else if (optimized ? in_optimized : in_plain)
        {
            at[0] ^= 0x40u;
            status = diff_write(object, data, bytes) ? 0 : 98;
        }
        free(data);
        free(plain);
        (void)unlink(plain_path);
    }
    return status;
}

// A program of FUNCTIONS functions, f0 to the last but one and then main, each with a constant of its own, and in EXPECT what
// it prints.
static bool diff_write_program(const char* path, const char* expect, uint32_t functions)
{
    FILE* const file = fopen(path, "w");
    FILE* const text = fopen(expect, "w");
    const bool ok = file != NULL && text != NULL;
    if (ok)
    {
        fprintf(file, "int printf(const char* format, ...);\n");
        for (uint32_t i = 0u; i + 1u < functions; i += 1u)
        {
            fprintf(file, "__attribute__((noinline)) int f%u(int x) { return x * 3 + %#x; }\n", i, BUSTER_DIFF_MARK + i);
        }
        fprintf(file, "int main(int argc, char** argv)\n{\n    (void)argv;\n");
        for (uint32_t i = 0u; i + 1u < functions; i += 1u)
        {
            fprintf(file, "    printf(\"%%d\\n\", f%u(argc));\n", i);
            fprintf(text, "%d\n", (int)(BUSTER_DIFF_MARK + i + 3u));
        }
        fprintf(file, "    printf(\"%%d\\n\", argc + %#x);\n    return 0;\n}\n", BUSTER_DIFF_MARK + functions - 1u);
        fprintf(text, "%d\n", (int)(BUSTER_DIFF_MARK + functions));
    }
    const bool closed_file = file == NULL || fclose(file) == 0;
    const bool closed_text = text == NULL || fclose(text) == 0;
    return ok && closed_file && closed_text;
}

// One check of the self-test: a command of this program, its exit status, and what it must print.
typedef struct DiffCheck DiffCheck;
struct DiffCheck
{
    const char* what;
    const char* fault; // the faulty function and its index, or NULL for the real driver
    const char* index;
    uint32_t functions; // of a generated program that is searched, or 0
    const char* unit;   // else a program that is judged
    const char* known;  // the text of --known, or NULL
    int status;         // of a judged program: 0 or 1, plus 2 with an object checker that rejects everything, plus 4 with --inline, plus 8 with --quick
    const char* says;
};

// The faults are in code that a function has of its own.
#define BUSTER_DIFF_PRELUDE "int printf(const char* format, ...);\n__attribute__((noinline)) int f0(int x) { return x * 3 + 0x5a5a0000; }\n"
#define BUSTER_DIFF_PLAIN BUSTER_DIFF_PRELUDE "int main(void)\n{\n    printf(\"%d\\n\", f0(1));\n    return 0;\n}\n"

// A program that waits SECONDS if the preprocessor's CONDITION holds.
#define BUSTER_DIFF_WAITS(condition, seconds) \
    "unsigned sleep(unsigned seconds);\n" BUSTER_DIFF_PRELUDE "int main(void)\n{\n#if " condition "\n    (void)sleep(" seconds ");\n#endif\n    printf(\"%d\\n\", f0(1));\n    return 0;\n}\n"
#define BUSTER_DIFF_CLANG_O0 "defined(__clang__) && !defined(__OPTIMIZE__)"
#define BUSTER_DIFF_ENDLESS "int main(void)\n{\n    volatile int x = 1;\n    while (x)\n    {\n    }\n    return 0;\n}\n"
// B1 lowers no inline assembly, so `g` takes -O0's code.
#define BUSTER_DIFF_REFUSED "int g(int x) { __asm__(\"mfence\"); return x; }\nint main(void) { return g(0); }\n"
// The same 2 GiB limit as in yarpgen_known.tsv. The declaration leaves clang's executable small.
#define BUSTER_DIFF_BIG "extern int a[536870912];\nint main(void) { return 0; }\n"
#define BUSTER_DIFF_FUNC "#include \"init.h\"\nvoid f0(int x) { total = x * 3 + 0x5a5a0000; }\n"
#define BUSTER_DIFF_KEPT "#include \"init.h\"\n__attribute__((noinline)) void f0(int x) { total = x * 3 + 0x5a5a0000; }\n"
#define BUSTER_DIFF_LISTED(result) "unit.c\tO1\t" result "\t#1\nunit.c\tO2\t" result "\t#1\nunit.c\tO3\t" result "\t#1\n"

static const DiffCheck diff_checks[] = {
    { "a fault in the only function", "main", "0", 1u, NULL, NULL, 0, "function 0 of 1, 'main', in 0 steps; wrong alone too" },
    { "a fault in the first of 2", "f0", "0", 2u, NULL, NULL, 0, "function 0 of 2, 'f0', in 1 steps; wrong alone too" },
    { "a fault in the last of 2", "main", "1", 2u, NULL, NULL, 0, "function 1 of 2, 'main', in 1 steps; wrong alone too" },
    { "a fault in the first of 3", "f0", "0", 3u, NULL, NULL, 0, "function 0 of 3, 'f0', in 1 steps; wrong alone too" },
    { "a fault in the second of 3", "f1", "1", 3u, NULL, NULL, 0, "function 1 of 3, 'f1', in 2 steps; wrong alone too" },
    { "a fault in the last of 3", "main", "2", 3u, NULL, NULL, 0, "function 2 of 3, 'main', in 2 steps; wrong alone too" },
    { "a fault in the first of 64", "f0", "0", 64u, NULL, NULL, 0, "function 0 of 64, 'f0', in 6 steps; wrong alone too" },
    { "a fault in the 32nd of 64", "f31", "31", 64u, NULL, NULL, 0, "function 31 of 64, 'f31', in 6 steps; wrong alone too" },
    { "a fault in the last of 64", "main", "63", 64u, NULL, NULL, 0, "function 63 of 64, 'main', in 6 steps; wrong alone too" },
    { "a fault in the 33rd of 65", "f32", "32", 65u, NULL, NULL, 0, "function 32 of 65, 'f32', in " },
    { "a fault in the last of 65", "main", "64", 65u, NULL, NULL, 0, "function 64 of 65, 'main', in " },
    { "a fault in the 58th of 100", "f57", "57", 100u, NULL, NULL, 0, "function 57 of 100, 'f57', in " },
    { "no fault", NULL, NULL, 5u, NULL, NULL, 1, "no function: it is right with nothing optimized, and with every function optimized" },
    { "a fault in -O0's code too", "f1", "1!", 5u, NULL, NULL, 1, "no function: it is wrong with nothing optimized, and with every function optimized" },
    { "a fault in -O0's code of the first of 3", "f0", "0-", 3u, NULL, NULL, 0, "-O0's code of function 0 of 3, 'f0', in 1 steps; right when it alone is optimized" },
    { "a fault in -O0's code of the 41st of 64", "f40", "40-", 64u, NULL, NULL, 0, "-O0's code of function 40 of 64, 'f40', in 6 steps; right when it alone is optimized" },
    { "a right program", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, NULL, 0, "O2: 1 right, 0 wrong, 0 refused" },
    { "a wrong program", "f0", "0", 0u, BUSTER_DIFF_PLAIN, NULL, 1, "function 0 of 2, 'f0', in 1 steps; wrong alone too" },
    { "a wrong program that is known", "f0", "0", 0u, BUSTER_DIFF_PLAIN, BUSTER_DIFF_LISTED("wrong: it prints something else"), 1, "3 known failures, 0 new, 0 listed that didn't happen" },
    { "a known failure that is right", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, "unit.c\tO2\twrong: it prints\t#1\n", 1, "0 known failures, 0 new, 1 listed that didn't happen" },
    { "a known wrong answer that is another one now", "f0", "0", 0u, BUSTER_DIFF_PLAIN, BUSTER_DIFF_LISTED("wrong: it ends with 139"), 1,
      "O2 is wrong: it prints something else, and " },
    { "a known wrong answer that is a refusal now", NULL, NULL, 0u, BUSTER_DIFF_REFUSED, BUSTER_DIFF_LISTED("wrong: it prints something else"), 1,
      "0 known failures, 0 new, 3 listed that didn't happen" },
    { "a known failure in a program that is left out", NULL, NULL, 0u, BUSTER_DIFF_ENDLESS, "unit.c\tO2\twrong: it prints\t#1\n", 1, "O2 is not run: no end in time, and " },
    { "a known failure of a program that the run doesn't have", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, "gone.c\tO2\twrong: it prints\t#1\n", 1, "FAIL gone.c: O2 is not in this run, and " },
    { "a list with a line that names no issue", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, "unit.c\tO2\twrong\n", 1, "no `CASE TAB COMPILER TAB RESULT TAB ISSUE`" },
    { "a function that takes -O0's code", NULL, NULL, 0u, BUSTER_DIFF_REFUSED, NULL, 1, "O2 is refused: --opt-strict: 'g' can't be optimized: inline assembly" },
    { "a known refusal with a source location", NULL, NULL, 0u, BUSTER_DIFF_BIG, BUSTER_DIFF_LISTED("refused: type or object size reaches 2^31 bytes"), 1,
      "3 known failures, 0 new, 0 listed that didn't happen" },
    { "a different refusal at the same location", NULL, NULL, 0u, BUSTER_DIFF_BIG, BUSTER_DIFF_LISTED("refused: array dimension reaches 2^31"), 1,
      "O2 is refused: type or object size reaches 2^31 bytes, and " },
    { "a program that doesn't end", NULL, NULL, 0u, BUSTER_DIFF_ENDLESS, NULL, 1,
      "1 programs, 0 compared with clang's answers, 1 left out: no end in time" },
    { "a program that is slow without optimization, but not too slow", NULL, NULL, 0u, BUSTER_DIFF_WAITS(BUSTER_DIFF_CLANG_O0, "4"), NULL, 0, "O2: 1 right, 0 wrong, 0 refused" },
    { "a wrong program that is slow without optimization", "f0", "0", 0u, BUSTER_DIFF_WAITS(BUSTER_DIFF_CLANG_O0, "4"), NULL, 1, "function 0 of 2, 'f0', in 1 steps; wrong alone too" },
    { "a program that is too slow without optimization", NULL, NULL, 0u, BUSTER_DIFF_WAITS(BUSTER_DIFF_CLANG_O0, "9"), NULL, 1, "  unit.c is left out: clang -O0's program takes more than 6 seconds\n" },
    { "a program that only ours doesn't end", NULL, NULL, 0u, BUSTER_DIFF_WAITS("!defined(__clang__)", "1000"), NULL, 9, "O2 is wrong: it ends with 142 and not 0" },
    { "an object that the checker rejects", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, NULL, 3, "O2: 0 right, 0 wrong, 0 refused, 1 malformed" },
    { "a rejected object that is known", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, BUSTER_DIFF_LISTED("malformed: the object checker says nothing"), 3,
      "3 known failures, 0 new, 0 listed that didn't happen" },
    { "a known wrong answer whose object is rejected now", NULL, NULL, 0u, BUSTER_DIFF_PLAIN, BUSTER_DIFF_LISTED("wrong: it prints something else"), 3,
      "O2 is malformed: the object checker says nothing, and " },
    { "a program that isn't C", NULL, NULL, 0u, "int main(void) { return x; }\n", NULL, 1, "  unit.c is left out: no program\n" },
    { "a wrong program that is undefined", "f0", "0", 0u,
      BUSTER_DIFF_PRELUDE "int main(int argc, char** argv)\n{\n    int big = 2147483647;\n    volatile int sum = big + argc;\n    (void)argv;\n"
                          "    (void)sum;\n    printf(\"%d\\n\", f0(1));\n    return 0;\n}\n",
      NULL, 1, "1 programs, 0 compared with clang's answers, 1 left out: undefined" },
};

// The same for the yarpgen mode: `unit` is the func.c that diff_write_generator's script writes, NULL for a script that
// fails, or "" for one that succeeds without writing func.c. Every check finds a right func.c of an earlier run in the case's directory.
static const DiffCheck diff_yarpgen_checks[] = {
    { "a right program of YARPGen's", NULL, NULL, 0u, BUSTER_DIFF_FUNC, NULL, 0, "O2: 1 right, 0 wrong, 0 refused" },
    { "a wrong program of YARPGen's, in func.c", "f0", "0", 0u, BUSTER_DIFF_KEPT, NULL, 1, "function 0 of 2, 'f0', in 1 steps; wrong alone too" },
    { "a wrong program of YARPGen's, in driver.c", "main", "1", 0u, BUSTER_DIFF_KEPT, NULL, 1, "function 1 of 2, 'main', in 1 steps; wrong alone too" },
    { "a wrong program of YARPGen's that is known by its seed", "f0", "0", 0u, BUSTER_DIFF_KEPT,
      "7\tO1\twrong: it prints\t#1\n7\tO2\twrong: it prints\t#1\n7\tO3\twrong: it prints\t#1\n", 1, "3 known failures, 0 new, 0 listed that didn't happen" },
    { "a right program of YARPGen's with --inline", NULL, NULL, 0u, BUSTER_DIFF_FUNC, NULL, 4, "O2: 1 right, 0 wrong, 0 refused" },
    { "a fault in a function that has no code of its own with --inline", "f0", "0", 0u, BUSTER_DIFF_FUNC, NULL, 5, "O2 is refused: faulty-cc: " },
    { "a wrong program of YARPGen's with --inline: main alone can't take f0's body, and has -O0's code", "main", "1", 0u, BUSTER_DIFF_FUNC, NULL, 5,
      "function 1 of 2, 'main', in 1 steps; right when it alone is optimized" },
    { "a YARPGen that fails", NULL, NULL, 0u, NULL, NULL, 1, "  7 is left out: no program\n" },
    { "a YARPGen that succeeds without func.c, which an earlier run left", NULL, NULL, 0u, "", NULL, 1, "1 programs, 0 compared with clang's answers, 1 left out: no program" },
};

#define BUSTER_DIFF_CHECKS (BUSTER_DIFF_COUNT(diff_checks) + BUSTER_DIFF_COUNT(diff_yarpgen_checks))

// A generator with YARPGen's command line and files, as the shell script PATH: for the seed 7 alone it writes the program whose
// func.c is FUNC. With FUNC NULL it writes the files and fails, and with FUNC empty it
// writes no func.c and succeeds.
static bool diff_write_generator(const char* path, const char* func)
{
    char script[2048];
    const int length = snprintf(script, sizeof(script),
                                "#!/bin/sh\n[ \"$*\" = '--std=c --out-dir=. --check-algo=hash --seed=7' ] || exit 1\n"
                                "cat > init.h << 'END'\nextern int total;\nEND\n"
                                "cat > %s << 'END'\n%sEND\n"
                                "cat > driver.c << 'END'\nint printf(const char* format, ...);\nint total = 0;\nvoid f0(int x);\n"
                                "int main(void)\n{\n    volatile int one = 1;\n    f0(one);\n    printf(\"%%d %%d\\n\", total, one + 0x5a5a0001);\n    return 0;\n}\nEND\n"
                                "exit %d\n",
                                func != NULL && func[0] == '\0' ? "/dev/null" : "func.c", func != NULL ? func : BUSTER_DIFF_FUNC, func != NULL ? 0 : 1);
    return length > 0 && (size_t)length < sizeof(script) && diff_write(path, script, (size_t)length) && chmod(path, 0755) == 0;
}

static bool diff_check(const DiffCfg* cfg, uint32_t i)
{
    const bool yarpgen = i >= BUSTER_DIFF_COUNT(diff_checks);
    const DiffCheck* const c = yarpgen ? &diff_yarpgen_checks[i - BUSTER_DIFF_COUNT(diff_checks)] : &diff_checks[i];
    char dir[PATH_MAX - 256], unit[PATH_MAX], expect[PATH_MAX], known[PATH_MAX], out[PATH_MAX], generator[PATH_MAX], command[3u * PATH_MAX];
    char* argv[32];
    uint32_t n = 0u;
    snprintf(dir, sizeof(dir), "%s/check-%u", cfg->dir, i);
    snprintf(unit, sizeof(unit), "%s/unit.c", dir);
    snprintf(expect, sizeof(expect), "%s/expect", dir);
    snprintf(known, sizeof(known), "%s/known", dir);
    snprintf(out, sizeof(out), "%s/check.out", dir);
    snprintf(generator, sizeof(generator), "%s/yarpgen", dir);
    // The command runs in DIR, so that the generator's path is a relative one.
    snprintf(command, sizeof(command), "'%s' \"$OBJECT\" -o \"$OBJECT.exe\" && \"$OBJECT.exe\" > \"$OBJECT.out\" && cmp -s \"$OBJECT.out\" '%s'", cfg->clang, expect);
    bool ok = mkdir(dir, 0755) == 0;
    argv[n++] = (char*)cfg->self;
    argv[n++] = c->functions != 0u ? "bisect" : yarpgen ? "yarpgen" : "units";
    argv[n++] = "--wf-opt";
    argv[n++] = (char*)cfg->wf_opt[0];
    argv[n++] = "--clang";
    argv[n++] = (char*)cfg->clang;
    argv[n++] = "--dir";
    argv[n++] = dir;
    if (c->fault != NULL)
    {
        argv[n++] = "--fault";
        argv[n++] = (char*)c->fault;
        argv[n++] = (char*)c->index;
    }
    if ((c->status & 2) != 0)
    {
        argv[n++] = "--objcheck";
        argv[n++] = "/bin/false";
    }
    if ((c->status & 4) != 0)
    {
        argv[n++] = "--inline";
    }
    if ((c->status & 8) != 0)
    {
        argv[n++] = "--quick";
    }
    if (c->known != NULL)
    {
        ok = ok && diff_write(known, c->known, strlen(c->known));
        argv[n++] = "--known";
        argv[n++] = known;
    }
    if (c->functions != 0u)
    {
        ok = ok && diff_write_program(unit, expect, c->functions);
        argv[n++] = "--test";
        argv[n++] = command;
        argv[n++] = "--";
        argv[n++] = "-O2";
        argv[n++] = "-c";
        argv[n++] = unit;
    }
    else if (yarpgen)
    {
        char stale[PATH_MAX];
        snprintf(stale, sizeof(stale), "%s/0-7", dir);
        ok = ok && diff_write_generator(generator, c->unit) && mkdir(stale, 0755) == 0;
        snprintf(stale, sizeof(stale), "%s/0-7/func.c", dir);
        ok = ok && diff_write(stale, BUSTER_DIFF_FUNC, sizeof(BUSTER_DIFF_FUNC) - 1u);
        argv[n++] = "--yarpgen";
        argv[n++] = "./yarpgen";
        argv[n++] = "--seeds";
        argv[n++] = "7";
    }
    else
    {
        ok = ok && diff_write(unit, c->unit, strlen(c->unit));
        argv[n++] = unit;
    }
    argv[n] = NULL;
    size_t bytes = 0u;
    const int status = ok ? diff_exec(argv, yarpgen ? dir : NULL, out, NULL, 300u) : -1;
    char* const text = diff_read(out, &bytes);
    uint32_t steps = 0u;
    const char* const in = text != NULL ? strstr(text, "', in ") : NULL;
    const bool counted = c->functions == 0u || c->status != 0 || (in != NULL && sscanf(in, "', in %u steps", &steps) == 1 && steps <= diff_log2_ceil(c->functions));
    ok = ok && status == (c->status & 1) && text != NULL && strstr(text, c->says) != NULL && counted;
    if (!ok)
    {
        fprintf(stderr, "wf_opt_diff self-test: FAIL: %s: status %d and not %d, and it must say \"%s\"%s:\n%s\n", c->what, status, c->status & 1, c->says,
                counted ? "" : " in at most ceil(log2(functions)) steps", text != NULL ? text : "");
    }
    free(text);
    return ok;
}

// Checks --modes with a multi-word subcommand (#7187) and --events recording both a wrong level and a refusal.
static bool diff_check_search(const DiffCfg* cfg)
{
    char dir[PATH_MAX];
    char stub[PATH_MAX];
    char modes[PATH_MAX];
    char unit[PATH_MAX];
    char events[PATH_MAX];
    char out[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/check-search", cfg->dir);
    snprintf(stub, sizeof(stub), "%s/buster-stub", dir);
    snprintf(modes, sizeof(modes), "%s/modes.tsv", dir);
    snprintf(unit, sizeof(unit), "%s/case.c", dir);
    snprintf(events, sizeof(events), "%s/events.tsv", dir);
    snprintf(out, sizeof(out), "%s/out.log", dir);
    char script[4096];
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "set -e\n"
             "sub=\"$1\"; shift\n"
             "if [ \"$sub\" != \"cc\" ]; then echo 'bad subcommand' >&2; exit 2; fi\n"
             "mode=\"$1\"; shift\n"
             "if [ \"$mode\" = \"wrong\" ]; then exec \"%s\" faulty-cc \"%s\" f0 0 \"$@\"; fi\n"
             "if [ \"$mode\" = \"refuse\" ]; then echo 'stub: error: planted refusal' >&2; exit 1; fi\n"
             "exec \"%s\" \"$@\"\n",
             cfg->self, cfg->wf_opt[0], cfg->wf_opt[0]);
    char table[4096];
    snprintf(table, sizeof(table),
             "# profile\tlevel\tcommand\n"
             "v3/base/plain\tO0\t%s\tcc\tok\t-O0\n"
             "v3/base/plain\tO1\t%s\tcc\trefuse\t-O1\n"
             "v3/base/plain\tO2\t%s\tcc\twrong\t-O2\n"
             "v3/base/plain\tO3\t%s\tcc\tok\t-O3\n",
             stub, stub, stub, stub);
    bool ok = (mkdir(dir, 0755) == 0 || errno == EEXIST) &&
              diff_write(stub, script, strlen(script)) &&
              chmod(stub, 0755) == 0 &&
              diff_write(modes, table, strlen(table)) &&
              diff_write(unit, BUSTER_DIFF_PLAIN, strlen(BUSTER_DIFF_PLAIN));
    char* argv[] = {
        (char*)cfg->self,
        "units",
        "--modes",
        modes,
        "--profile",
        "v3/base/plain",
        "--events",
        events,
        "--clang",
        (char*)cfg->clang,
        "--jobs",
        "1",
        unit,
        NULL,
    };
    const int status = ok ? diff_exec(argv, NULL, out, NULL, 120) : -1;
    size_t ev_bytes = 0;
    char* const ev = ok ? diff_read(events, &ev_bytes) : NULL;
    const bool has_refuse = ev != NULL && strstr(ev, "unit:case.c\trefused\tO1\t") != NULL && strstr(ev, "planted refusal") != NULL;
    const bool has_wrong = ev != NULL && strstr(ev, "unit:case.c\twrong\tO2\t") != NULL;
    const bool has_total = ev != NULL && strstr(ev, "total\t1\t1\n") != NULL;
    ok = ok && status == 1 && has_refuse && has_wrong && has_total;
    if (!ok)
    {
        fprintf(stderr, "wf_opt_diff self-test: FAIL: mode table and events (status=%d)\n%s\n", status, ev != NULL ? ev : "");
    }
    free(ev);
    return ok;
}

static int diff_self_test(const DiffCfg* cfg)
{
    const uint32_t count = BUSTER_DIFF_CHECKS;
    const uint32_t workers = cfg->jobs < count ? cfg->jobs : count;
    pid_t pids[BUSTER_DIFF_MAX_JOBS];
    bool ok = true;
    (void)fflush(NULL);
    for (uint32_t w = 0u; w < workers; w += 1u)
    {
        pids[w] = fork();
        if (pids[w] == 0)
        {
            bool all = true;
            for (uint32_t i = w; i < count; i += workers)
            {
                all = diff_check(cfg, i) && all;
            }
            _exit(all ? 0 : 1);
        }
    }
    for (uint32_t w = 0u; w < workers; w += 1u)
    {
        int status = -1;
        ok = pids[w] > 0 && waitpid(pids[w], &status, 0) == pids[w] && status == 0 && ok;
    }
    ok = diff_check_search(cfg) && ok;
    if (ok)
    {
        printf("wf_opt_diff self-test: %u checks PASS\n", count + 1);
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 7. Main
// ---------------------------------------------------------------------------

// The directories that a self-test leaves in cfg->dir, and their files.
static void diff_remove_checks(const DiffCfg* cfg)
{
    char dir[PATH_MAX];
    for (uint32_t i = 0u; i < BUSTER_DIFF_CHECKS; i += 1u)
    {
        snprintf(dir, sizeof(dir), "%s/check-%u", cfg->dir, i);
        DIR* const d = opendir(dir);
        const struct dirent* entry = NULL;
        while (d != NULL && (entry = readdir(d)) != NULL)
        {
            char inner[PATH_MAX + 300u];
            snprintf(inner, sizeof(inner), "%s/%s", dir, entry->d_name);
            if (entry->d_name[0] != '.' && entry->d_type == DT_DIR)
            {
                diff_remove_dir(inner);
            }
        }
        if (d != NULL)
        {
            (void)closedir(d);
        }
        diff_remove_dir(dir);
    }
    snprintf(dir, sizeof(dir), "%s/check-search", cfg->dir);
    diff_remove_dir(dir);
    diff_remove_dir(cfg->dir);
}

static bool diff_parse_seeds(DiffCfg* cfg, const char* text)
{
    char* end = NULL;
    const unsigned long first = strtoul(text, &end, 10);
    const bool range = end != text && end[0] == '.' && end[1] == '.';
    const char* const second = range ? end + 2 : text;
    const unsigned long last = strtoul(second, &end, 10);
    const bool ok = end != second && end[0] == '\0' && first <= last && last < UINT32_MAX && last - first < 10000000u;
    cfg->seed_first = (uint32_t)first;
    cfg->seed_last = (uint32_t)last;
    return ok;
}

static uint32_t diff_cpus(void)
{
    cpu_set_t set;
    const uint32_t count = sched_getaffinity(0, sizeof(set), &set) == 0 ? (uint32_t)CPU_COUNT(&set) : 1u;
    return count < BUSTER_DIFF_MAX_JOBS ? count : BUSTER_DIFF_MAX_JOBS;
}

// The tool BIN for a run in another directory: a path is made absolute, and a name without a `/` is left for the PATH.
static const char* diff_tool_path(const char* bin)
{
    char* const path = strchr(bin, '/') != NULL ? realpath(bin, NULL) : NULL;
    return path != NULL ? path : bin;
}

// Reads the options from ARGV[AT] on. The index of the first argument that isn't one, or -1 for a bad option.
static int diff_options(DiffCfg* cfg, int argc, char** argv, int at)
{
    int i = at;
    bool ok = true;
    bool more = true;
    while (ok && more && i < argc)
    {
        const char* const a = argv[i];
        const char* const value = i + 1 < argc ? argv[i + 1] : NULL;
        int taken = value != NULL ? 2 : 0;
        if (strcmp(a, "--allow-refusals") == 0)
        {
            cfg->allow_refusals = true;
            taken = 1;
        }
        else if (strcmp(a, "--inline") == 0)
        {
            cfg->inline_all = true;
            taken = 1;
        }
        else if (strcmp(a, "--quick") == 0)
        {
            cfg->limits = &diff_quick_limits;
            taken = 1;
        }
        else if (a[0] != '-' || strcmp(a, "--") == 0)
        {
            more = false;
        }
        else if (value == NULL)
        {
            ok = false;
        }
        else if (strcmp(a, "--wf-opt") == 0)
        {
            cfg->wf_opt[0] = diff_tool_path(value);
            cfg->has_legacy_driver = true;
        }
        else if (strcmp(a, "--wf-cc") == 0)
        {
            cfg->wf_cc = value;
            cfg->has_legacy_driver = true;
        }
        else if (strcmp(a, "--modes") == 0 || strcmp(a, "--profile") == 0 || strcmp(a, "--events") == 0)
        {
            ok = wf_search_option(&cfg->search, a, value);
        }
        else if (strcmp(a, "--objcheck") == 0)
        {
            cfg->objcheck = value;
        }
        else if (strcmp(a, "--clang") == 0)
        {
            cfg->clang = diff_tool_path(value);
        }
        else if (strcmp(a, "--csmith") == 0)
        {
            cfg->csmith = diff_tool_path(value);
        }
        else if (strcmp(a, "--csmith-include") == 0)
        {
            cfg->csmith_include = value;
        }
        else if (strcmp(a, "--yarpgen") == 0)
        {
            cfg->yarpgen = diff_tool_path(value);
        }
        else if (strcmp(a, "--known") == 0)
        {
            cfg->known = value;
        }
        else if (strcmp(a, "--test") == 0)
        {
            cfg->test = value;
        }
        else if (strcmp(a, "--seeds") == 0)
        {
            ok = diff_parse_seeds(cfg, value);
        }
        else if (strcmp(a, "--jobs") == 0)
        {
            cfg->jobs = (uint32_t)strtoul(value, NULL, 10);
            ok = cfg->jobs != 0u && cfg->jobs <= BUSTER_DIFF_MAX_JOBS;
        }
        else if (strcmp(a, "--dir") == 0)
        {
            cfg->keep_dir = true;
            ok = strlen(value) < sizeof(cfg->dir) - 1u && (mkdir(value, 0755) == 0 || errno == EEXIST) && realpath(value, cfg->dir) != NULL;
        }
        else if (strcmp(a, "--fault") == 0 && i + 2 < argc)
        {
            cfg->fault_name = value;
            cfg->fault_index = argv[i + 2];
            taken = 3;
        }
        else
        {
            ok = false;
        }
        i += more ? taken : 0;
    }
    if (!ok)
    {
        fprintf(stderr, "wf_opt_diff: bad option, or a value that isn't one: %s\n", argv[i < argc ? i : argc - 1]);
    }
    return ok ? i : -1;
}

int main(int argc, char** argv)
{
    static DiffCfg cfg;
    const char* const mode = argc >= 2 ? argv[1] : "";
    int result = 2;
    if (strcmp(mode, "faulty-cc") == 0 && argc > 5)
    {
        result = diff_faulty_cc(argc, argv);
    }
    else
    {
        cfg.clang = "clang";
        cfg.csmith = "csmith";
        cfg.csmith_include = "/usr/include/csmith";
        cfg.yarpgen = "yarpgen";
        cfg.from_yarpgen = strcmp(mode, "yarpgen") == 0;
        cfg.limits = cfg.from_yarpgen ? &diff_yarpgen_limits : &diff_csmith_limits;
        cfg.jobs = diff_cpus();
        const int rest = argc >= 2 ? diff_options(&cfg, argc, argv, 2) : -1;
        const bool generated = (cfg.from_yarpgen || strcmp(mode, "csmith") == 0) && cfg.seed_last != 0u && rest == argc;
        const bool units = strcmp(mode, "units") == 0 && rest > 0 && rest < argc;
        const bool bisect = strcmp(mode, "bisect") == 0 && cfg.test != NULL && rest > 0 && rest + 1 < argc && strcmp(argv[rest], "--") == 0 &&
                            (uint32_t)(argc - rest) < BUSTER_DIFF_MAX_ARGS;
        const bool self_test = strcmp(mode, "self-test") == 0 && rest == argc;
        const bool has_modes = cfg.search.modes != NULL || cfg.search.profile != NULL;
        const bool has_events = cfg.search.events != NULL;
        const bool modes_ok = (cfg.search.modes == NULL) == (cfg.search.profile == NULL) &&
                              (!has_modes || (!cfg.has_legacy_driver && cfg.fault_name == NULL && (generated || units)));
        const bool events_ok = !has_events || (cfg.known == NULL && (generated || units));
        const bool driver_ok = has_modes || cfg.wf_opt[0] != NULL;
        const ssize_t length = readlink("/proc/self/exe", cfg.self, sizeof(cfg.self) - 1u);
        if (rest < 0 || !driver_ok || !modes_ok || !events_ok || length <= 0 || !(generated || units || bisect || self_test))
        {
            fprintf(stderr, "usage: wf_opt_diff csmith --seeds A..B | yarpgen --seeds A..B | units FILE.c... | bisect --test COMMAND -- ARGS... | self-test, with\n"
                            "       --wf-opt BIN [--wf-cc BIN] [--modes FILE --profile HOST/TARGET/RELOCATION] [--events FILE]\n"
                            "       [--objcheck BIN] [--clang BIN] [--csmith BIN] [--csmith-include DIR]\n"
                            "       [--yarpgen BIN] [--known FILE] [--allow-refusals] [--inline] [--jobs N] [--dir DIR]\n");
        }
        else if (!cfg.keep_dir && (snprintf(cfg.dir, sizeof(cfg.dir), "%s/wf_opt_diff.XXXXXX", getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp") < 0 || mkdtemp(cfg.dir) == NULL))
        {
            fprintf(stderr, "wf_opt_diff: can't make a directory: %s\n", strerror(errno));
        }
        else if (wf_search_open(&cfg.search, has_modes ? 15 : 0))
        {
            cfg.wf_opt_words = 1u;
            if (cfg.fault_name != NULL)
            {
                cfg.wf_opt[2] = cfg.wf_opt[0];
                cfg.wf_opt[0] = cfg.self;
                cfg.wf_opt[1] = "faulty-cc";
                cfg.wf_opt[3] = cfg.fault_name;
                cfg.wf_opt[4] = cfg.fault_index;
                cfg.wf_opt_words = 5u;
            }
            if (generated || units)
            {
                cfg.files = units ? argv + rest : NULL;
                cfg.file_count = units ? (uint32_t)(argc - rest) : 0u;
                result = diff_campaign(&cfg);
            }
            else if (bisect)
            {
                result = diff_bisect_unit(&cfg, argv + rest + 1, (uint32_t)(argc - rest - 1));
            }
            else
            {
                result = diff_self_test(&cfg);
                if (result == 0 && !cfg.keep_dir)
                {
                    diff_remove_checks(&cfg);
                }
            }
            const bool closed = wf_search_close(&cfg.search);
            if (!closed)
            {
                fprintf(stderr, "wf_opt_diff: can't write %s\n", cfg.search.events);
                result = 1;
            }
        }
        else if (!cfg.keep_dir)
        {
            diff_remove_dir(cfg.dir);
        }
    }
    return result;
}
