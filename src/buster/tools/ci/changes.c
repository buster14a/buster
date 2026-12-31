// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The 9700X workflow's selector: what a pull request's job runs on the 9700X, from the files the merge changes and the
// workflow's steps it changes. The `changes` job (.github/workflows/9700x.yml) builds it with the hosted runner's clang,
// checks it (--self-test) and runs it:
//
//   changes --event pull_request --files LIST --base-workflow BASE.yml --workflow HEAD.yml [--root DIR] [--output FILE]
//   changes --event push --workflow HEAD.yml [--output FILE]
//   changes --event push --files LIST --base-workflow BASE.yml --workflow HEAD.yml [--root DIR] [--output FILE]
//   changes --event merge_group --files LIST --workflow HEAD.yml [--base-root BASE] [--root DIR] [--output FILE]
//   changes --measured MESSAGE --files LIST --base-commit COMMIT --tree TREE --receipt FILE [--root DIR]
//   changes --self-test [--root DIR]
//
// `--measured` is the merge queue's too (#6269, docs/structure.md, "The move"). A candidate that moves code, by its map or by
// a list of names that comes into force (src/buster/tools/ci/moves.h), has to be the one that was measured: MESSAGE, the last
// commit's of its pull request, has a line `Measured-Base:` with COMMIT, which the candidate starts from, a line
// `Measured-Tree:` with TREE, the candidate's, and a line `Measured-Receipt:` with a commit of buster-performance and the
// record there, both of which go into FILE, for src/buster/tools/ci/receipt.c. Any other candidate passes and leaves FILE
// empty.
//
// LIST holds the merge's changed paths, one a line (`git diff --no-renames --name-only HEAD^1 HEAD`); BASE.yml is the
// base's workflow, empty where it has none; BASE, a directory holding the base's version of each changed file the base
// has, at its path, from which a candidate's CMake files changed in comments alone call no auxiliary workflow. It appends the outputs to FILE (GITHUB_OUTPUT) as `name=value` lines, in
// `changes_output_names`' order, and prints what it found. The outputs:
//
// - code: whether the merge changes anything but documentation (docs/**, *.md), docs/performance aside;
// - baselines, foreign, performance: whether the steps gated on it (`needs.changes.outputs.NAME !=
//   'false'`) run, from the sources they measure or a change to such a step; performance gates the readers' job
//   (`performance`, #5464), which a change to that job runs;
// - glue: whether the CI glue fixtures (the job `glue`) run: a change to a path BUSTER_CHANGES_GLUE_PATHS names
//   (#5464);
// - measure: the plain benchmarks to run, `,NAME,NAME,` by `changes_benchmarks`' names, or `all`;
// - auxiliary: a merge-queue candidate's auxiliary workflows, `,NAME,NAME,` by `changes_auxiliary`' names, or `,`.
//
// A push sets code alone and measure to all. A push given its first-parent change (the nightly mode's, docs/ci.md) is
// targeted instead: it decides as a pull request on that change, but code is always true: every main revision runs its
// own hosted rows, including documentation-only changes (#1271; plain alone in the nightly mode, #2057), and
// a push of several commits can bring code that its head's own change doesn't show. A merge-queue candidate
// (`merge_group`, #1430) runs the full integration contract whatever it changes, documentation alone included: code,
// measure all, the CI glue fixtures and the performance readers' job; the hardware-only
// outputs stay false, since a candidate never runs the 9700X job. Its auxiliary output names the workflows whose own
// pull request paths its change touches (build.yml's), which it calls (changes_auxiliary_decide), except through a
// CMake file whose change is to
// comments alone (changes_comment_only: build.yml's regressions take 35 minutes, for a comment); every other
// event's is `,`, since those workflows run on their own triggers. `changes_decide` is the
// decision; `changes_self_test` checks it on fixtures and checks the tables against the workflow and the sources at
// --root (the repository by default), and checks the workflow's policies: the hosted gate's (changes_hosted_policy),
// main's trigger and the hosted scope the evidence job decides (changes_main_policy), the hosted rows' workflow
// (.github/workflows/hosted-correctness.yml, which the test job calls for each row: changes_row_policy) and its shards,
// their list, their N and the counts the test job gives each row alike (changes_shard_policy), the vector row's probe
// (src/buster/tools/ci/vector-probe.c), target and claims against isa.h's predicate and the build's flags
// (changes_vector_policy, #2033), and the AVX-512 jobs' draws (.github/workflows/drawn.yml: changes_drawn_policy, #2924). The row workflow's steps are not the selector's: no
// step there is gated on an output. The selector is CI
// tooling outside the compile path and has no vector path: it reads a few hundred lines and files.
//
// Layout: Text and Arena; reading files; the tables (changes_benchmarks); the workflow's steps
// (changes_split_steps); a unit's include closure (changes_includes); changes_decide; changes_print; the self-test;
// main.

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <regex.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "moves.h"

#define BUSTER_CHANGES_ARENA_BYTES (UINT64_C(1) << 32)
#define BUSTER_CHANGES_PATH_BYTES 4096
#define BUSTER_CHANGES_WORKFLOW ".github/workflows/9700x.yml"
// The hosted correctness row that 9700x.yml's test job calls: its shards, and the build of a portable row's compiler.
#define BUSTER_CHANGES_ROW_WORKFLOW ".github/workflows/hosted-correctness.yml"
#define BUSTER_CHANGES_ROW_WORKFLOW_USES "./" BUSTER_CHANGES_ROW_WORKFLOW
// The test job's rows (the x86-64 rows are gone with the scalar host, #2924, and the hosted `native` plain row with
// #5464): the vector row alone (#2033), whose sanitizer lists its configurations: the plain configuration on a pull
// request and in the `plain` scope, the plain and sanitizer configurations as one pool of items everywhere else.
#define BUSTER_CHANGES_HOST_ARCHES "        host_arch: [vector]"
#define BUSTER_CHANGES_VECTOR_ROWS "        sanitizer: ${{ fromJSON((github.event_name == 'pull_request' || needs.evidence.outputs.scope == 'plain') && '[\"none\"]' || '[\"none address thread memory\"]') }}"
// The host predicate, the build's explicit vector target, the draws' probe of it and the script that builds the probe
// (changes_vector_policy).
#define BUSTER_CHANGES_HOST_ISA "src/buster/isa.h"
// Where the benchmarks that are units of their own are.
#define BUSTER_CHANGES_UNITS "src/buster/unity/"
#define BUSTER_CHANGES_SETTINGS "cmake/BusterSettings.cmake"
#define BUSTER_CHANGES_PROBE "src/buster/tools/ci/vector-probe.c"
#define BUSTER_CHANGES_DRAW_SCRIPT "src/buster/tools/ci/vector-draw.c"

typedef struct Text Text;
struct Text
{
    const char* data;
    size_t length;
};

typedef struct TextList TextList;
struct TextList
{
    Text* items;
    uint32_t count;
    uint32_t capacity;
};

typedef struct Arena Arena;
struct Arena
{
    char* base;
    size_t used;
    size_t capacity;
};

// Every allocation comes from one reservation, which a run never releases: the process is short.
static Arena changes_arena;

static void changes_fatal(const char* message, const char* detail)
{
    fprintf(stderr, "changes: %s%s%s\n", message, detail != NULL ? ": " : "", detail != NULL ? detail : "");
    exit(2);
}

static void* arena_push(size_t size)
{
    size_t start = (changes_arena.used + 15) & ~(size_t)15;
    if (changes_arena.base == NULL || start > changes_arena.capacity || size > changes_arena.capacity - start)
    {
        changes_fatal("out of memory", NULL);
    }
    changes_arena.used = start + size;
    return changes_arena.base + start;
}

static Text text_c(const char* string)
{
    Text text = {
        .data = string,
        .length = strlen(string),
    };
    return text;
}

static bool text_equal(Text a, Text b)
{
    return a.length == b.length && (a.length == 0 || memcmp(a.data, b.data, a.length) == 0);
}

static bool text_equal_c(Text a, const char* b)
{
    return text_equal(a, text_c(b));
}

static bool text_starts_with(Text text, const char* prefix)
{
    size_t length = strlen(prefix);
    return text.length >= length && memcmp(text.data, prefix, length) == 0;
}

// A copy of the text with a NUL after it, for libc.
static const char* text_terminated(Text text)
{
    char* copy = arena_push(text.length + 1);
    if (text.length != 0)
    {
        memcpy(copy, text.data, text.length);
    }
    copy[text.length] = 0;
    return copy;
}

static Text text_concat(Text a, Text b)
{
    char* data = arena_push(a.length + b.length + 1);
    if (a.length != 0)
    {
        memcpy(data, a.data, a.length);
    }
    if (b.length != 0)
    {
        memcpy(data + a.length, b.data, b.length);
    }
    data[a.length + b.length] = 0;
    Text text = {
        .data = data,
        .length = a.length + b.length,
    };
    return text;
}

static void list_append(TextList* list, Text text)
{
    if (list->count == list->capacity)
    {
        uint32_t capacity = list->capacity != 0 ? list->capacity * 2 : 64;
        Text* items = arena_push(sizeof(Text) * capacity);
        if (list->count != 0)
        {
            memcpy(items, list->items, sizeof(Text) * list->count);
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count] = text;
    list->count += 1;
}

static bool list_contains(const TextList* list, Text text)
{
    bool found = false;
    for (uint32_t i = 0; i < list->count && !found; i += 1)
    {
        found = text_equal(list->items[i], text);
    }
    return found;
}

// The next line of the text from *offset, without its newline; false at the end. A last line without a newline is a
// line, as awk and grep read it.
static bool text_next_line(Text text, size_t* offset, Text* line)
{
    bool found = *offset < text.length;
    if (found)
    {
        const char* start = text.data + *offset;
        const char* end = memchr(start, '\n', text.length - *offset);
        size_t length = end != NULL ? (size_t)(end - start) : text.length - *offset;
        line->data = start;
        line->length = length;
        *offset += length + (end != NULL ? 1 : 0);
    }
    return found;
}

// Each line a NUL-terminated item, for regexec.
static TextList text_lines(Text text)
{
    TextList list = { 0 };
    size_t offset = 0;
    Text line;
    while (text_next_line(text, &offset, &line))
    {
        list_append(&list, text_c(text_terminated(line)));
    }
    return list;
}

static const char* path_join(const char* root, Text path)
{
    char* joined = arena_push(strlen(root) + path.length + 2);
    sprintf(joined, "%s/%.*s", root, (int)path.length, path.data);
    return joined;
}

// The whole file, NUL-terminated; false when it can't be read.
static bool read_file(const char* path, Text* text)
{
    FILE* file = fopen(path, "rb");
    bool result = file != NULL;
    if (result)
    {
        size_t capacity = 1 << 16;
        size_t length = 0;
        char* data = malloc(capacity);
        while (result && data != NULL && !feof(file))
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity);
                if (grown == NULL)
                {
                    free(data);
                }
                data = grown;
            }
            if (data != NULL)
            {
                length += fread(data + length, 1, capacity - length, file);
                result = !ferror(file);
            }
        }
        result = result && data != NULL;
        if (result)
        {
            *text = text_concat((Text){ .data = data, .length = length }, (Text){ 0 });
        }
        free(data);
        fclose(file);
    }
    return result;
}

static bool regular_file(const char* path)
{
    struct stat status;
    return stat(path, &status) == 0 && S_ISREG(status.st_mode);
}

// --- The tables ---

// The outputs whose steps are gated on them, in `changes_write_outputs`' order.
typedef enum ChangesFixed
{
    CHANGES_BASELINES,
    CHANGES_FOREIGN,
    CHANGES_GLUE,
    CHANGES_PERFORMANCE,
    CHANGES_FIXED_COUNT,
} ChangesFixed;

static const char* const changes_fixed_names[CHANGES_FIXED_COUNT] = {
    [CHANGES_BASELINES] = "baselines",
    [CHANGES_FOREIGN] = "foreign",
    [CHANGES_GLUE] = "glue",
    [CHANGES_PERFORMANCE] = "performance",
};

// The paths whose change runs the CI glue fixtures on a pull request (#5464; 9700x.yml's job `glue`): the workflows,
// the CI tools and their fixtures, the hooks of Git and the agents, the paired reader the job self-tests, the build's description, and the compiler
// sources the fixtures copy (bench-run.c's profile.c and profile_order.h, bench-request.c's import_benchmark.c, and the
// base's modules that the tools include), and build-benchmarks.c's reader of the drivers' flags. A merge-queue candidate runs them whatever it changes.
#define BUSTER_CHANGES_GLUE_PATHS "\\.github/.*|\\.githooks/.*|\\.claude/hooks/.*|\\.agents/(hooks|skills)/.*|src/buster/tools/ci/.*|src/tests/tools/ci/.*|src/samples/tools/.*|src/buster/tools/dev/performance/paired\\.c|build\\.sh|CMakeLists\\.txt|CMakePresets\\.json|cmake/.*|src/buster/(string|sha256|file|os|os_calls|base)\\.(c|h)|src/buster/tools/dev/(profile\\.c|profile_order\\.h|import_benchmark\\.c|driver_flags\\.h)"

// The workflows a merge-queue candidate calls where they apply (#1430), by file stem: .github/workflows/NAME.yml, which
// 9700x.yml's job auxiliary-NAME calls. Each runs on its own for a pull request that changes a path its
// `pull_request` trigger lists; a candidate calls it on the same rule, read from that list, over its own change.
#define BUSTER_CHANGES_AUXILIARY_COUNT 1u
static const char* const changes_auxiliary[BUSTER_CHANGES_AUXILIARY_COUNT] = { "build" };

typedef struct ChangesBenchmark ChangesBenchmark;
struct ChangesBenchmark
{
    const char* name;
    // The benchmark's one file in src/buster/unity/, whose includes it measures; or, for the compiler, `sources`.
    const char* unit;
    // The one file of a program that it starts, whose includes it measures too.
    const char* started;
    // ERE alternatives of the files under src/buster/compiler/ that define the functions it calls, transitively.
    const char* sources;
    // ERE alternatives of any repository path (repo-relative, no leading slash) whose change selects this benchmark.
    const char* paths;
};

// The plain benchmarks, by the name their commands take after benchmark- or measure-, in strcmp's order (the
// self-test checks it): each runs where `contains(env.MEASURE, ',NAME,')`, on a pull request that changes what it
// measures or its own step, and on every push.
//
// The `sources` of main.c's units' benchmarks name the files that define the functions their commands reach, through
// the units' entry points (checked against the units' LLVM IR on 2026-10-28, #679, and narrowed to the files that
// remain since #5156). The lists still name files their benchmarks don't reach (most of them tests); those only cost a
// run.
static const ChangesBenchmark changes_benchmarks[] = {
    {
        .name = "executable",
        .unit = "benchmark-executable.c",
    },
    {
        .name = "foreign",
        .unit = "benchmark-foreign.c",
    },
    {
        .name = "import",
        .unit = "benchmark-import.c",
    },
    {
        .name = "lanes",
        .unit = "benchmark-lanes.c",
    },
    {
        .name = "link",
        .unit = "benchmark-link.c",
        .started = "buster-ld.c",
    },
    {
        .name = "wavefront",
        .sources = "[a-z0-9_]*",
        // C's engine and optimizer without the C++ front end, its drivers, its tests and its tools.
        .paths = "src/buster/compiler/([a-z0-9_]*|opt/.*)\\.(c|h)|src/buster/(os|cpu)\\.(c|h)|src/buster/app/(cc|cc_start|opt|cxx)\\.c|src/buster/app/(cc_glibc\\.allow|cc\\.(ld|layout|order)|drivers\\.flags)|src/tests/compiler/.*\\.(c|h)|src/buster/tools/dev/(bench|driver_flags|hot_functions|memtrace|opt_bench|pad|revisions|t3_trips)[a-z_]*\\.(c|h)",
    },
};

#define BUSTER_CHANGES_BENCHMARK_COUNT (sizeof(changes_benchmarks) / sizeof(changes_benchmarks[0]))

// A path's ERE, matched against a whole line as grep -Ex matches it.
static regex_t changes_regex(const char* prefix, const char* body, const char* suffix)
{
    char* pattern = arena_push(strlen(prefix) + strlen(body) + strlen(suffix) + 8);
    sprintf(pattern, "^%s(%s)%s$", prefix, body, suffix);
    regex_t regex;
    int error = regcomp(&regex, pattern, REG_EXTENDED | REG_NOSUB);
    if (error != 0)
    {
        changes_fatal("invalid pattern", pattern);
    }
    return regex;
}

// Whether any of the lines matches the regex.
static bool changes_any_matches(const regex_t* regex, const TextList* lines)
{
    bool found = false;
    for (uint32_t i = 0; i < lines->count && !found; i += 1)
    {
        found = regexec(regex, lines->items[i].data, 0, NULL, 0) == 0;
    }
    return found;
}

static bool changes_files_match(const char* prefix, const char* body, const char* suffix, const TextList* lines)
{
    regex_t regex = changes_regex(prefix, body, suffix);
    bool found = changes_any_matches(&regex, lines);
    regfree(&regex);
    return found;
}

// --- The workflow's steps ---

typedef struct ChangesStep ChangesStep;
struct ChangesStep
{
    // The step's name, each run of characters other than letters and digits as one '-'.
    Text name;
    // Its lines, each with its newline, from its `- name:` line to the next step or job; the lines of the steps of
    // one name, one after another.
    Text body;
};

typedef struct ChangesSteps ChangesSteps;
struct ChangesSteps
{
    ChangesStep* items;
    uint32_t count;
};

static Text changes_step_name(Text line)
{
    const size_t prefix = strlen("      - name: ");
    char* name = arena_push(line.length + 1);
    size_t length = 0;
    bool run = false;
    for (size_t i = prefix; i < line.length; i += 1)
    {
        char c = line.data[i];
        bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (word)
        {
            name[length] = c;
            length += 1;
        }
        else if (!run)
        {
            name[length] = '-';
            length += 1;
        }
        run = !word;
    }
    name[length] = 0;
    Text text = {
        .data = name,
        .length = length,
    };
    return text;
}

// Adds the lines from start to end, the step's, to the step of its name: a slice of the workflow, but for a name
// that repeats, whose steps' lines go one after the other, and a last line without a newline, which awk prints with
// one.
static void changes_add_step(ChangesSteps* steps, Text workflow, Text name, size_t start, size_t end)
{
    Text body = {
        .data = workflow.data + start,
        .length = end - start,
    };
    if (body.length != 0 && body.data[body.length - 1] != '\n')
    {
        body = text_concat(body, text_c("\n"));
    }
    ChangesStep* step = NULL;
    for (uint32_t i = 0; i < steps->count && step == NULL; i += 1)
    {
        step = text_equal(steps->items[i].name, name) ? &steps->items[i] : NULL;
    }
    if (step == NULL)
    {
        step = &steps->items[steps->count];
        step->name = name;
        step->body = body;
        steps->count += 1;
    }
    else
    {
        step->body = text_concat(step->body, body);
    }
}

// The workflow's named steps, as awk split them before: a step starts at a line `      - name: NAME`, and ends at the
// next line that starts a job's key (two spaces, then not a space) or another step (`      - `).
static ChangesSteps changes_split_steps(Text workflow)
{
    uint32_t capacity = 0;
    size_t offset = 0;
    Text line;
    while (text_next_line(workflow, &offset, &line))
    {
        capacity += text_starts_with(line, "      - name: ") ? 1 : 0;
    }
    ChangesSteps steps = {
        .items = arena_push(sizeof(ChangesStep) * (capacity + 1)),
        .count = 0,
    };
    bool open = false;
    Text name = { 0 };
    size_t start = 0;
    offset = 0;
    size_t line_start = 0;
    while (text_next_line(workflow, &offset, &line))
    {
        bool job_key = line.length >= 3 && line.data[0] == ' ' && line.data[1] == ' ' && line.data[2] != ' ';
        if (open && (job_key || text_starts_with(line, "      - ")))
        {
            changes_add_step(&steps, workflow, name, start, line_start);
            open = false;
        }
        if (text_starts_with(line, "      - name: "))
        {
            name = changes_step_name(line);
            start = line_start;
            open = true;
        }
        line_start = offset;
    }
    if (open)
    {
        changes_add_step(&steps, workflow, name, start, workflow.length);
    }
    return steps;
}

static const ChangesStep* changes_find_step(const ChangesSteps* steps, Text name)
{
    const ChangesStep* found = NULL;
    for (uint32_t i = 0; i < steps->count && found == NULL; i += 1)
    {
        found = text_equal(steps->items[i].name, name) ? &steps->items[i] : NULL;
    }
    return found;
}

// Each NAME of PREFIX NAME in the text that the suffix follows (any, when it is empty): NAME the longest run of
// lowercase letters, digits and '-' (with dashes, as benchmarks' names) or '_' (without, as outputs' names).
static void changes_scan_names(Text text, const char* prefix, bool dashes, const char* suffix, TextList* names)
{
    size_t prefix_length = strlen(prefix);
    size_t suffix_length = strlen(suffix);
    for (size_t i = 0; i + prefix_length <= text.length; i += 1)
    {
        if (memcmp(text.data + i, prefix, prefix_length) == 0)
        {
            size_t start = i + prefix_length;
            size_t end = start;
            bool more = true;
            while (end < text.length && more)
            {
                char c = text.data[end];
                more = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == (dashes ? '-' : '_');
                end += more ? 1 : 0;
            }
            bool followed = text.length - end >= suffix_length && memcmp(text.data + end, suffix, suffix_length) == 0;
            if (end > start && followed)
            {
                list_append(names, (Text){ .data = text.data + start, .length = end - start });
            }
        }
    }
}

// The rest of the line past the prefix and the spaces after it, or the line itself without the prefix.
static Text changes_skip(Text line, const char* prefix)
{
    bool matched = text_starts_with(line, prefix);
    size_t skip = matched ? strlen(prefix) : 0;
    while (matched && skip < line.length && line.data[skip] == ' ')
    {
        skip += 1;
    }
    Text rest = {
        .data = line.data + skip,
        .length = line.length - skip,
    };
    return rest;
}

// The count of spaces the line starts with.
static size_t changes_indent(Text line)
{
    size_t indent = 0;
    while (indent < line.length && line.data[indent] == ' ')
    {
        indent += 1;
    }
    return indent;
}

// The words that end the here-documents the line starts, in order: each `<<WORD`, `<<-WORD`, `<<'WORD'` or
// `<<"WORD"`, but not a here-string's `<<<`, `<<-`'s as `-WORD`. A `<<` in a string or a comment counts too, which can
// only leave a command out of the step's.
static void changes_heredocs(Text line, TextList* words)
{
    size_t i = 0;
    while (i + 2 <= line.length)
    {
        bool starts = line.data[i] == '<' && line.data[i + 1] == '<' && (i + 2 == line.length || line.data[i + 2] != '<');
        bool string = line.data[i] == '<' && line.data[i + 1] == '<' && !starts;
        if (starts)
        {
            size_t at = i + 2;
            bool tabs = at < line.length && line.data[at] == '-';
            at += tabs ? 1 : 0;
            while (at < line.length && line.data[at] == ' ')
            {
                at += 1;
            }
            at += at < line.length && (line.data[at] == '\'' || line.data[at] == '"') ? 1 : 0;
            size_t start = at;
            bool more = true;
            while (at < line.length && more)
            {
                char c = line.data[at];
                more = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
                at += more ? 1 : 0;
            }
            if (at > start)
            {
                Text word = {
                    .data = line.data + start,
                    .length = at - start,
                };
                list_append(words, tabs ? text_concat(text_c("-"), word) : word);
            }
            i = at;
        }
        else
        {
            i += string ? 3 : 1;
        }
    }
}

// The benchmark the line runs, if it runs one: `./build/compiler benchmark-NAME` or `measure-NAME` after the line's
// indentation, a `run:` and a `taskset -c CPUS`, with NAME ending the line or followed by a space.
static void changes_step_line(Text line, TextList* commands)
{
    Text rest = changes_skip(changes_skip(line, ""), "run:");
    if (text_starts_with(rest, "taskset -c "))
    {
        rest = changes_skip(rest, "taskset -c ");
        size_t cpus = 0;
        while (cpus < rest.length && rest.data[cpus] != ' ')
        {
            cpus += 1;
        }
        rest = changes_skip((Text){ .data = rest.data + cpus, .length = rest.length - cpus }, " ");
    }
    if (text_starts_with(rest, "./build/wf_bench") && (rest.length == strlen("./build/wf_bench") || rest.data[strlen("./build/wf_bench")] == ' '))
    {
        list_append(commands, text_c("wavefront"));
    }
    const char* prefix = text_starts_with(rest, "./build/compiler benchmark-") ? "./build/compiler benchmark-" : "./build/compiler measure-";
    if (text_starts_with(rest, prefix))
    {
        TextList names = { 0 };
        changes_scan_names(rest, prefix, true, "", &names);
        size_t end = strlen(prefix) + (names.count != 0 ? names.items[0].length : 0);
        if (names.count != 0 && (end == rest.length || rest.data[end] == ' '))
        {
            list_append(commands, names.items[0]);
        }
    }
}

// Whether the line ends the here-document of the word: as the shell reads it, after the YAML block's indentation,
// the word alone, after tabs for `<<-`'s. Spaces the shell would see before it, or after it, make it the body's.
static bool changes_heredoc_ends(Text line, Text word, size_t block)
{
    bool tabs = word.length != 0 && word.data[0] == '-';
    Text bare = {
        .data = word.data + (tabs ? 1 : 0),
        .length = word.length - (tabs ? 1 : 0),
    };
    bool indented = block != SIZE_MAX && line.length >= block && changes_indent(line) >= block;
    size_t at = indented ? block : 0;
    while (indented && tabs && at < line.length && line.data[at] == '\t')
    {
        at += 1;
    }
    Text rest = {
        .data = line.data + at,
        .length = line.length - at,
    };
    return indented && text_equal(rest, bare);
}

// Where a line of a script leaves the shell's quoting: outside quotes (0), in single quotes (1), double quotes (2),
// ANSI-C quotes (3) or backquotes (4), from where the line before left it; the parentheses open outside quotes, its
// `(`s less its `)`s added to *depth, which stays below 0 once a `)` closes none (a `case` pattern's, whose matching
// isn't read: a later `(` mustn't seem to close it, so the script's lines after it count nothing); and whether the
// line ends in a backslash outside quotes, which joins the next line to its command. A comment, from a `#` that starts
// a word outside quotes, is read no further.
static uint32_t changes_shell_line(Text line, uint32_t quote, int64_t* depth, bool* continued)
{
    bool comment = false;
    *continued = false;
    size_t i = 0;
    while (i < line.length && !comment)
    {
        char c = line.data[i];
        char before = i != 0 ? line.data[i - 1] : ' ';
        bool escape = c == '\\' && quote != 1;
        *continued = escape && quote == 0 && i + 1 == line.length;
        bool word = before == ' ' || before == '\t' || before == ';' || before == '&' || before == '|' || before == '(' || before == ')';
        comment = quote == 0 && c == '#' && word;
        uint32_t opened = c == '\'' ? 1 : c == '"' ? 2 : c == '`' ? 4 : 0;
        opened = c == '$' && i + 1 < line.length && line.data[i + 1] == '\'' ? 3 : opened;
        bool closes = (quote == 1 && c == '\'') || (quote == 2 && c == '"') || (quote == 3 && c == '\'') || (quote == 4 && c == '`');
        bool bare = quote == 0 && !escape && !comment;
        int64_t step = bare && c == '(' ? 1 : bare && c == ')' ? -1 : 0;
        *depth = *depth < 0 ? *depth : *depth + step;
        uint32_t next = bare ? opened : quote;
        next = quote != 0 && !escape && closes ? 0 : next;
        i += escape || (quote == 0 && opened == 3) ? 2 : 1;
        quote = next;
    }
    return quote;
}

// The benchmarks a step's commands run, read from its `run:` key alone (at the step's keys' indentation, two past its
// `- name:` line's): the key's own line when it holds a plain scalar, whose continuation lines YAML folds into it, and
// each line of a `run: |` block, to the next line no more indented than the keys. A folded block (`run: >`) and other
// keys' values (`env:`, `with:`) run nothing here. A line runs `./build/compiler benchmark-NAME` or `measure-NAME`
// itself, after its indentation, a `run:` and a `taskset -c CPUS`, with NAME ending the line or followed by a space.
// The text of a comment, a string, another command's arguments or a here-document's body runs nothing: a line counts
// only where the shell starts a command there, outside quotes that lines before it opened, outside parentheses they
// left open, and not joined to the line before by a backslash (changes_shell_line); and the lines after one that
// starts here-documents are their bodies, up to the line of each one's word as the shell reads it, the indentation of
// the block's first line removed, and the block's rest when one never ends. Lines inside parentheses are an array's
// elements, but also a subshell's or a command substitution's commands, which count no more: a benchmark goes on a
// line of its own, and not after a `case` pattern's unmatched `)`, past which nothing counts. The shell's control flow
// isn't read: a command in a function never called, or after `if false`,
// counts as run. So the commands of the tests' list, which `parallel` reads from one, aren't the step's: a benchmark a
// MEASURE name gates runs in a step of its own, pinned.
static void changes_step_commands(Text body, TextList* commands)
{
    size_t offset = 0;
    Text line;
    TextList heredocs = { 0 };
    uint32_t ended = 0;
    size_t block = SIZE_MAX;
    size_t keys = SIZE_MAX;
    bool literal = false;
    uint32_t quote = 0;
    int64_t depth = 0;
    bool continued = false;
    while (text_next_line(body, &offset, &line))
    {
        size_t indent = changes_indent(line);
        bool blank = indent == line.length;
        keys = keys == SIZE_MAX && !blank ? indent + 2 : keys;
        bool key = !blank && indent <= keys;
        literal = literal && !key;
        block = literal && !blank && block == SIZE_MAX ? indent : block;
        Text value = changes_skip(changes_skip(line, ""), "run:");
        bool run = key && indent == keys && text_starts_with(changes_skip(line, ""), "run:");
        if (literal && ended < heredocs.count)
        {
            ended += changes_heredoc_ends(line, heredocs.items[ended], block) ? 1 : 0;
        }
        else if (literal)
        {
            bool starts = quote == 0 && depth == 0 && !continued;
            changes_heredocs(line, &heredocs);
            if (starts)
            {
                changes_step_line(line, commands);
            }
            quote = changes_shell_line(line, quote, &depth, &continued);
        }
        else if (run)
        {
            literal = text_equal_c(value, "|") || text_equal_c(value, "|-") || text_equal_c(value, "|+");
            block = SIZE_MAX;
            heredocs = (TextList){ 0 };
            ended = 0;
            quote = 0;
            depth = 0;
            continued = false;
            bool plain = value.length != 0 && value.data[0] != '|' && value.data[0] != '>';
            if (plain)
            {
                changes_step_line(line, commands);
            }
        }
    }
}

// The outputs a step is gated on, by `needs.changes.outputs.NAME != 'false'`.
static void changes_step_gates(Text body, TextList* gates)
{
    changes_scan_names(body, "needs.changes.outputs.", false, " != 'false'", gates);
}

// --- A unit's include closure ---

// The repository's files that the translation unit at `unit` (under the root) includes, by `#include <buster/...>`
// under src/, transitively, itself among them; paths as the root's, as the merge's list names them.
static TextList changes_includes(const char* root, Text unit)
{
    TextList seen = { 0 };
    TextList queue = { 0 };
    list_append(&queue, unit);
    for (uint32_t next = 0; next < queue.count; next += 1)
    {
        Text file = queue.items[next];
        const char* path = path_join(root, file);
        Text source;
        if (!list_contains(&seen, file) && regular_file(path) && read_file(path, &source))
        {
            list_append(&seen, file);
            size_t offset = 0;
            Text line;
            while (text_next_line(source, &offset, &line))
            {
                // ^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]((buster|tests)/[^>"\n]*)[>"]
                size_t i = 0;
                while (i < line.length && strchr(" \t\v\f\r", line.data[i]) != NULL)
                {
                    i += 1;
                }
                bool hash = i < line.length && line.data[i] == '#';
                i += hash ? 1 : 0;
                while (hash && i < line.length && strchr(" \t\v\f\r", line.data[i]) != NULL)
                {
                    i += 1;
                }
                Text rest = {
                    .data = line.data + i,
                    .length = line.length - i,
                };
                bool include = hash && text_starts_with(rest, "include");
                i += include ? strlen("include") : 0;
                while (include && i < line.length && strchr(" \t\v\f\r", line.data[i]) != NULL)
                {
                    i += 1;
                }
                rest = (Text){ .data = line.data + i, .length = line.length - i };
                if (include && rest.length > 1 && (rest.data[0] == '"' || rest.data[0] == '<'))
                {
                    const char terminator = rest.data[0] == '"' ? '"' : '>';
                    const Text path_text = { .data = rest.data + 1, .length = rest.length - 1 };
                    if (text_starts_with(path_text, "buster/") || text_starts_with(path_text, "tests/"))
                    {
                        const char* name = path_text.data;
                        const char* close = memchr(name, terminator, path_text.length);
                        if (close != NULL)
                        {
                            Text included = {
                                .data = name,
                                .length = (size_t)(close - name),
                            };
                            list_append(&queue, text_concat(text_c("src/"), included));
                        }
                    }
                }
            }
        }
    }
    return seen;
}

// The closures of each benchmark's own file and of the program that it starts, read once per root: a self-test decides a hundred merges over the same sources.
#define BUSTER_CHANGES_PROGRAMS 2u
static const char* changes_closure_root;
static bool changes_closure_read[BUSTER_CHANGES_BENCHMARK_COUNT][BUSTER_CHANGES_PROGRAMS];
static TextList changes_closures[BUSTER_CHANGES_BENCHMARK_COUNT][BUSTER_CHANGES_PROGRAMS];

static const TextList* changes_unit_closure(const char* root, uint32_t benchmark, uint32_t program)
{
    if (changes_closure_root == NULL || strcmp(changes_closure_root, root) != 0)
    {
        changes_closure_root = root;
        memset(changes_closure_read, 0, sizeof(changes_closure_read));
    }
    if (!changes_closure_read[benchmark][program])
    {
        const char* const unit = program == 0 ? changes_benchmarks[benchmark].unit : changes_benchmarks[benchmark].started;
        const TextList none = { 0 };
        changes_closures[benchmark][program] = unit != NULL ? changes_includes(root, text_concat(text_c(BUSTER_CHANGES_UNITS), text_c(unit))) : none;
        changes_closure_read[benchmark][program] = true;
    }
    return &changes_closures[benchmark][program];
}

// --- The decision ---

typedef struct ChangesInput ChangesInput;
struct ChangesInput
{
    bool push;
    // A push decided on its first-parent change (`files`), as the nightly mode's pushes are.
    bool targeted;
    // A merge-queue candidate (#1430): the full integration contract, whatever it changes.
    bool merge_group;
    // The merge's changed paths, each NUL-terminated.
    TextList files;
    Text base_workflow;
    Text head_workflow;
    const char* root;
};

typedef struct ChangesResult ChangesResult;
struct ChangesResult
{
    bool code;
    bool fixed[CHANGES_FIXED_COUNT];
    bool all;
    bool benchmarks[BUSTER_CHANGES_BENCHMARK_COUNT];
    // A merge-queue candidate's auxiliary workflows that apply, by changes_auxiliary's order (changes_auxiliary_decide).
    bool auxiliary[BUSTER_CHANGES_AUXILIARY_COUNT];
    // The candidate's CMake files whose change is to comments alone, which call no auxiliary workflow
    // (changes_comment_only).
    TextList comment_only;
    // The steps the merge changes or adds, by name.
    TextList changed_steps;
};

static void changes_set_gate(ChangesResult* result, Text gate)
{
    for (uint32_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        result->fixed[i] = result->fixed[i] || text_equal_c(gate, changes_fixed_names[i]);
    }
}

static Text changes_campaign_job(Text workflow, const char* name);

static ChangesResult changes_decide(const ChangesInput* input)
{
    ChangesResult result = { 0 };
    if (input->merge_group)
    {
        // The queue's candidate is the only per-merge correctness run (#1430): every hosted row whatever it changes,
        // the CI glue fixtures and the performance readers' job. All hardware gates stay false (its evidence skips
        // the 9700X).
        result.code = true;
        result.all = true;
        result.fixed[CHANGES_GLUE] = true;
        result.fixed[CHANGES_PERFORMANCE] = true;
    }
    else if (input->push && !input->targeted)
    {
        // Every main push tests, including documentation alone; measurement selection is separate (#1271).
        result.code = true;
        result.all = true;
    }
    else
    {
        const TextList* files = &input->files;
        // docs/performance is an input of the performance readers' qualification (its manifest schema), which runs
        // in `test`: it counts as code.
        regex_t documentation = changes_regex("", "docs/.*|.*\\.md", "");
        for (uint32_t i = 0; i < files->count && !result.code; i += 1)
        {
            bool document = regexec(&documentation, files->items[i].data, 0, NULL, 0) == 0;
            result.code = !document || text_starts_with(files->items[i], "docs/performance/");
        }
        regfree(&documentation);
        result.fixed[CHANGES_BASELINES] = changes_files_match("src/buster/", "(tools/dev/((link|floors)_benchmark|floors_input)|unity/benchmark-(link|floors))\\.c|linker/runtime_paths\\.h", "", files);
        result.fixed[CHANGES_FOREIGN] = changes_files_match("src/buster/", "tools/dev/resolve_benchmark|unity/benchmark-foreign", "\\.c", files);
        result.fixed[CHANGES_GLUE] = changes_files_match("", BUSTER_CHANGES_GLUE_PATHS, "", files);
        // The qualification's inputs: the readers and tools with the base's modules in them, the schema, and the pages the publisher reads at the
        // pull request's commit (src/buster/tools/dev/performance/publish.c); and its steps and harnesses' pin, which
        // are the workflow's `performance` job (#5464): any change to that job runs it.
        Text base_performance = changes_campaign_job(input->base_workflow, "performance");
        Text head_performance = changes_campaign_job(input->head_workflow, "performance");
        result.fixed[CHANGES_PERFORMANCE] = changes_files_match("", "src/buster/tools/dev/performance|docs/performance|web/perf", "/.*", files) ||
                                            changes_files_match("src/buster/", "string|sha256|file|json|os|os_calls|base", "\\.(c|h)", files) ||
                                            !text_equal(base_performance, head_performance);
        // The steps of the workflow that the merge changes or adds, and the commands they run. A changed step gated on
        // an output runs, so that its own pull request runs what it changed.
        ChangesSteps base = changes_split_steps(input->base_workflow);
        ChangesSteps head = changes_split_steps(input->head_workflow);
        TextList commands = { 0 };
        for (uint32_t i = 0; i < head.count; i += 1)
        {
            const ChangesStep* step = &head.items[i];
            const ChangesStep* before = changes_find_step(&base, step->name);
            if (before == NULL || !text_equal(before->body, step->body))
            {
                list_append(&result.changed_steps, step->name);
                changes_step_commands(step->body, &commands);
                TextList gates = { 0 };
                changes_step_gates(step->body, &gates);
                for (uint32_t j = 0; j < gates.count; j += 1)
                {
                    changes_set_gate(&result, gates.items[j]);
                }
            }
        }
        // In byte order, as the steps' files were listed.
        for (uint32_t i = 1; i < result.changed_steps.count; i += 1)
        {
            Text step = result.changed_steps.items[i];
            uint32_t j = i;
            while (j > 0 && strcmp(result.changed_steps.items[j - 1].data, step.data) > 0)
            {
                result.changed_steps.items[j] = result.changed_steps.items[j - 1];
                j -= 1;
            }
            result.changed_steps.items[j] = step;
        }
        // Global compilation inputs affect every plain benchmark: the build's description (build.sh, CMakeLists.txt
        // and cmake/, whose flags, link and post-link step make the executable) and the host ISA header. The scalar
        // intrinsic headers are not global inputs here: the full-vector 9700X build does not include them.
        result.all = list_contains(files, text_c("build.sh")) || list_contains(files, text_c("CMakeLists.txt")) ||
                     list_contains(files, text_c("src/buster/isa.h"));
        for (uint32_t i = 0; i < files->count && !result.all; i += 1)
        {
            result.all = text_starts_with(files->items[i], "cmake/");
        }
        for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT && !result.all; i += 1)
        {
            const ChangesBenchmark* benchmark = &changes_benchmarks[i];
            bool changed = false;
            if (benchmark->unit != NULL)
            {
                for (uint32_t program = 0; program < BUSTER_CHANGES_PROGRAMS && !changed; program += 1)
                {
                    const TextList* closure = changes_unit_closure(input->root, i, program);
                    for (uint32_t j = 0; j < closure->count && !changed; j += 1)
                    {
                        changed = list_contains(files, closure->items[j]);
                    }
                }
            }
            else
            {
                changed = changes_files_match("src/buster/compiler/", benchmark->sources, "\\.c", files);
            }
            if (benchmark->paths != NULL)
            {
                changed = changed || changes_files_match("", benchmark->paths, "", files);
            }
            result.benchmarks[i] = changed || list_contains(&commands, text_c(benchmark->name));
        }
        // A targeted push tests regardless: its tree, not its head's change alone, is what main has now.
        result.code = result.code || input->push;
    }
    return result;
}

// --- Output ---

// A value in the message: the rest of the one line that begins with KEY. COUNT is how many lines do.
static Text changes_trailer(Text message, const char* key, uint32_t* count)
{
    Text value = { 0 };
    size_t offset = 0;
    Text line;
    *count = 0;
    while (text_next_line(message, &offset, &line))
    {
        if (text_starts_with(line, key))
        {
            size_t start = strlen(key);
            size_t end = line.length;
            while (start < end && line.data[start] == ' ')
            {
                start += 1;
            }
            while (end > start && (line.data[end - 1] == ' ' || line.data[end - 1] == '\r'))
            {
                end -= 1;
            }
            value = (Text){ .data = line.data + start, .length = end - start };
            *count += 1;
        }
    }
    return value;
}

// Whether a text is a commit of buster-performance and the name of a record there.
static bool changes_is_receipt(Text receipt)
{
    static const char directory[] = " docs/measurements/";
    const size_t name = 40 + sizeof(directory) - 1;
    bool good = receipt.length > name && memcmp(receipt.data + 40, directory, sizeof(directory) - 1) == 0 && receipt.data[name] != '.';
    for (size_t i = 0; i < receipt.length && good; i += 1)
    {
        const char c = receipt.data[i];
        const bool digit = c >= '0' && c <= '9';
        good = i < 40 ? digit || (c >= 'a' && c <= 'f') : i < name || digit || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.';
    }
    return good;
}

// What is wrong with a candidate that needs a receipt (moves.h), or null: it has to start from the commit and to have the tree that the evidence in its pull
// request is about, and that evidence has a receipt. MESSAGE names each once. RECEIPT gets where the receipt is, or stays empty if none is needed.
static const char* changes_unmeasured(bool needs, Text message, Text base, Text tree, Text* receipt)
{
    const char* wrong = NULL;
    if (needs)
    {
        uint32_t bases = 0;
        uint32_t trees = 0;
        const Text measured_base = changes_trailer(message, "Measured-Base:", &bases);
        const Text measured_tree = changes_trailer(message, "Measured-Tree:", &trees);
        uint32_t receipts = 0;
        *receipt = changes_trailer(message, "Measured-Receipt:", &receipts);
        wrong = bases != 1 ? "the pull request's last commit doesn't have one line Measured-Base" : trees != 1 ? "the pull request's last commit doesn't have one line Measured-Tree"
              : base.length != 40 || tree.length != 40 ? "the candidate's base or tree isn't a whole hash"
              : !text_equal(measured_base, base) ? "it was measured from another commit than the one that this candidate starts from"
              : !text_equal(measured_tree, tree) ? "it was measured with another tree than this candidate has"
              : receipts != 1 || !changes_is_receipt(*receipt) ? "the pull request's last commit doesn't have one line Measured-Receipt with a commit of buster-performance and docs/measurements/RECORD" : NULL;
    }
    return wrong;
}

static const char* changes_bool(bool value)
{
    return value ? "true" : "false";
}

// The `measure` output: `all`, or `,NAME,NAME,` in the table's order.
static const char* changes_measure(const ChangesResult* result)
{
    size_t bytes = 2;
    for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        bytes += strlen(changes_benchmarks[i].name) + 1;
    }
    char* measure = arena_push(bytes + 4);
    if (result->all)
    {
        strcpy(measure, "all");
    }
    else
    {
        strcpy(measure, ",");
        for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
        {
            if (result->benchmarks[i])
            {
                strcat(measure, changes_benchmarks[i].name);
                strcat(measure, ",");
            }
        }
    }
    return measure;
}

// The auxiliary workflows that apply, `,NAME,NAME,` by changes_auxiliary's names, or `,` for none: a job calls NAME
// where `contains(needs.changes.outputs.auxiliary, ',NAME,')`.
static const char* changes_auxiliary_list(const ChangesResult* result)
{
    size_t bytes = 2;
    for (uint32_t i = 0; i < BUSTER_CHANGES_AUXILIARY_COUNT; i += 1)
    {
        bytes += strlen(changes_auxiliary[i]) + 1;
    }
    char* list = arena_push(bytes);
    strcpy(list, ",");
    for (uint32_t i = 0; i < BUSTER_CHANGES_AUXILIARY_COUNT; i += 1)
    {
        if (result->auxiliary[i])
        {
            strcat(list, changes_auxiliary[i]);
            strcat(list, ",");
        }
    }
    return list;
}

static void changes_write_outputs(FILE* output, const ChangesResult* result)
{
    fprintf(output, "code=%s\n", changes_bool(result->code));
    for (uint32_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        fprintf(output, "%s=%s\n", changes_fixed_names[i], changes_bool(result->fixed[i]));
    }
    fprintf(output, "measure=%s\n", changes_measure(result));
    fprintf(output, "auxiliary=%s\n", changes_auxiliary_list(result));
}

static void changes_print(FILE* output, const ChangesResult* result)
{
    for (uint32_t i = 0; i < result->changed_steps.count; i += 1)
    {
        Text name = result->changed_steps.items[i];
        fprintf(output, "Changes the step %.*s\n", (int)name.length, name.data);
    }
    fprintf(output, "Changes code: %s\n", changes_bool(result->code));
    fprintf(output, "Changes the baselines' harnesses: %s\n", changes_bool(result->fixed[CHANGES_BASELINES]));
    fprintf(output, "Changes the foreign inputs' benchmark: %s\n", changes_bool(result->fixed[CHANGES_FOREIGN]));
    fprintf(output, "Changes the CI glue or its fixtures' inputs: %s\n", changes_bool(result->fixed[CHANGES_GLUE]));
    fprintf(output, "Changes the performance readers, their harnesses' pin or their qualification's steps: %s\n", changes_bool(result->fixed[CHANGES_PERFORMANCE]));
    fprintf(output, "Runs the plain benchmarks: %s\n", changes_measure(result));
    fprintf(output, "Calls the auxiliary workflows: %s\n", changes_auxiliary_list(result));
    for (uint32_t i = 0; i < result->comment_only.count; i += 1)
    {
        Text path = result->comment_only.items[i];
        fprintf(output, "Changes only comments of %.*s, which calls no auxiliary workflow\n", (int)path.length, path.data);
    }
}

// --- A merge-queue candidate's auxiliary workflows (#1430) ---

// GitHub's path filter patterns as the auxiliary workflows' triggers write them: `**` matches any characters, `/`
// included; `*` any but `/`; `?` one but `/`; each matches none as well. Any other syntax (a negation, a class, a
// brace) is refused by changes_glob_supported, so that the self-test fails a list this matcher would misread.
static bool changes_glob(const char* pattern, const char* path)
{
    bool matched = false;
    if (pattern[0] == 0)
    {
        matched = path[0] == 0;
    }
    else if (pattern[0] == '*')
    {
        const bool across = pattern[1] == '*';
        const char* rest = pattern + (across ? 2 : 1);
        bool more = true;
        for (size_t i = 0; more && !matched; i += 1)
        {
            matched = changes_glob(rest, path + i);
            more = path[i] != 0 && (across || path[i] != '/');
        }
    }
    else if (pattern[0] == '?')
    {
        matched = path[0] != 0 && path[0] != '/' && changes_glob(pattern + 1, path + 1);
    }
    else
    {
        matched = pattern[0] == path[0] && changes_glob(pattern + 1, path + 1);
    }
    return matched;
}

static bool changes_glob_supported(Text pattern)
{
    bool supported = pattern.length != 0 && pattern.data[0] != '!';
    for (size_t i = 0; i < pattern.length && supported; i += 1)
    {
        supported = strchr("[]{}+\\ '\"#", pattern.data[i]) == NULL;
    }
    return supported;
}

// One item of a paths list, plain or in single or double quotes, without the spaces around it.
static bool changes_path_item(Text item, TextList* patterns)
{
    while (item.length != 0 && item.data[0] == ' ')
    {
        item.data += 1;
        item.length -= 1;
    }
    while (item.length != 0 && item.data[item.length - 1] == ' ')
    {
        item.length -= 1;
    }
    const bool quoted = item.length >= 2 && (item.data[0] == '\'' || item.data[0] == '"') && item.data[item.length - 1] == item.data[0];
    if (quoted)
    {
        item.data += 1;
        item.length -= 2;
    }
    const bool valid = changes_glob_supported(item);
    if (valid)
    {
        list_append(patterns, text_c(text_terminated(item)));
    }
    return valid;
}

// The `paths` list of a workflow's `pull_request` trigger, as the repository's workflows spell it: a flow list on its
// line (`    paths: [a, 'b/**']`) or a block list after it (`      - a`, a line each). False where the trigger or the
// list is missing or empty, an item has syntax the matcher refuses, or the trigger also has `paths-ignore`.
static bool changes_trigger_paths(Text workflow, TextList* patterns)
{
    // 0: before `on:`; 1: in it; 2: in its pull_request trigger; 3: in that trigger's block list; 4: past the list.
    uint32_t state = 0;
    bool valid = true;
    size_t offset = 0;
    Text line;
    while (valid && state < 4 && text_next_line(workflow, &offset, &line))
    {
        size_t indent = 0;
        while (indent < line.length && line.data[indent] == ' ')
        {
            indent += 1;
        }
        const bool blank = indent == line.length || line.data[indent] == '#';
        // Blank lines and comments keep the state.
        if (state == 0)
        {
            state = text_equal_c(line, "on:") ? 1 : 0;
        }
        else if (!blank && state == 1)
        {
            valid = indent != 0;
            state = text_equal_c(line, "  pull_request:") ? 2 : 1;
        }
        else if (!blank && state == 2 && text_starts_with(line, "    paths: [") && line.data[line.length - 1] == ']')
        {
            Text items = {
                .data = line.data + 12,
                .length = line.length - 13,
            };
            size_t start = 0;
            for (size_t i = 0; i <= items.length && valid; i += 1)
            {
                if (i == items.length || items.data[i] == ',')
                {
                    Text item = {
                        .data = items.data + start,
                        .length = i - start,
                    };
                    valid = changes_path_item(item, patterns);
                    start = i + 1;
                }
            }
            state = 4;
        }
        else if (!blank && state == 2)
        {
            valid = indent >= 4 && !text_starts_with(line, "    paths-ignore:");
            state = text_equal_c(line, "    paths:") ? 3 : 2;
        }
        else if (!blank && indent == 6 && text_starts_with(line, "      - "))
        {
            Text item = {
                .data = line.data + 8,
                .length = line.length - 8,
            };
            valid = changes_path_item(item, patterns);
        }
        else if (!blank)
        {
            state = 4;
        }
    }
    return valid && state >= 3 && patterns->count != 0;
}

// --- Comment-only CMake changes ---

// A file in CMake's language: CMakeLists.txt or *.cmake, in any directory. Others under cmake/ (BusterLdStartOrder.txt)
// are data that build steps read whole, comments included.
static bool changes_cmake_file(Text path)
{
    const char* slash = memrchr(path.data, '/', path.length);
    Text name = {
        .data = slash != NULL ? slash + 1 : path.data,
        .length = slash != NULL ? path.length - (size_t)(slash + 1 - path.data) : path.length,
    };
    const bool lists = text_equal_c(name, "CMakeLists.txt");
    const bool module = name.length > 6 && memcmp(name.data + name.length - 6, ".cmake", 6) == 0;
    return lists || module;
}

// The length of a bracket's opening at text[i], `[`, then any number of `=`, then `[`, and its level (the `=` count)
// in *level; 0 where none opens there.
static size_t changes_cmake_bracket_open(Text text, size_t i, size_t* level)
{
    size_t length = 0;
    if (i < text.length && text.data[i] == '[')
    {
        size_t j = i + 1;
        while (j < text.length && text.data[j] == '=')
        {
            j += 1;
        }
        if (j < text.length && text.data[j] == '[')
        {
            *level = j - i - 1;
            length = j + 1 - i;
        }
    }
    return length;
}

// The offset past the close of a bracket of `level` whose content starts at text[i]: the first `]`, `level` `=`, `]`,
// where CMake's lexer reads each `]` and the `=` after it as a possible end. 0 where nothing closes it.
static size_t changes_cmake_bracket_close(Text text, size_t i, size_t level)
{
    size_t end = 0;
    for (size_t j = i; end == 0 && j < text.length; j += 1)
    {
        if (text.data[j] == ']')
        {
            size_t k = j + 1;
            while (k < text.length && text.data[k] == '=')
            {
                k += 1;
            }
            end = k < text.length && text.data[k] == ']' && k - j - 1 == level ? k + 1 : 0;
        }
    }
    return end;
}

// Appends content to the code, after the separator owed before it, if any content precedes it: a space within a
// command's parentheses (`depth` deep), where a line end separates arguments as a space does.
static void changes_cmake_emit(char* code, size_t* length, char* separator, size_t depth, const char* data, size_t count)
{
    if (*length != 0 && *separator != 0)
    {
        code[*length] = depth != 0 ? ' ' : *separator;
        *length += 1;
    }
    *separator = 0;
    memcpy(code + *length, data, count);
    *length += count;
}

// The file's CMake code without its comments, as cmake-language(7) and CMake's lexer (cmListFileLexer.in.l) read them:
// a `#` that starts a token begins a line comment, to the end of its line, or a bracket comment where `[`, `=`s and `[`
// follow it, to the matching `]`, `=`s and `]`. Within a quoted argument, a bracket argument or an escape it is text,
// and in an unquoted argument it ends the argument first. Each run of spaces, line ends and comments between two pieces
// of code becomes one separator: a line end where the run has one (a bracket comment's own included) between commands,
// and a space otherwise and within a command's parentheses, where CMake reads a line end as it reads a space; none at
// either end of the file. Every byte of code is kept. Two files whose code is the same differ in
// comments and in white space between arguments alone, which CMake discards as it reads them.
// False, refusing the file, where this reading can't be sure of CMake's: an unterminated quoted argument or bracket, an
// escaped line end outside quotes, a NUL, a make variable `$(NAME)` (part of an unquoted argument in CMake's legacy
// reading, whose parentheses aren't the command's), or a bracket's opening right after a quoted part's closing quote,
// which CMake reads as a new bracket argument or as more of a legacy argument depending on that argument's characters.
static bool changes_cmake_code(Text source, Text* code)
{
    char* out = arena_push(source.length + 1);
    size_t length = 0;
    char separator = 0;
    bool valid = memchr(source.data, 0, source.length) == NULL;
    // Within an unquoted argument (CMake's token), where `[[` is text; and right after a quoted part's closing quote.
    bool token = false;
    bool quoted = false;
    // Within a command's arguments, `depth` parentheses deep (CMake's parser nests them).
    size_t depth = 0;
    size_t i = 0;
    while (valid && i < source.length)
    {
        const char c = source.data[i];
        size_t level = 0;
        const bool ends = c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '(' || c == ')' || c == '#';
        const size_t bracket = token ? 0 : changes_cmake_bracket_open(source, i, &level);
        if (token && ends)
        {
            token = false;
            quoted = false;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        {
            separator = c == '\n' || separator == '\n' ? '\n' : ' ';
            i += 1;
        }
        else if (c == '#')
        {
            const size_t open = changes_cmake_bracket_open(source, i + 1, &level);
            size_t end = i + 1;
            if (open != 0)
            {
                end = changes_cmake_bracket_close(source, i + 1 + open, level);
                valid = end != 0;
            }
            else
            {
                while (end < source.length && source.data[end] != '\n')
                {
                    end += 1;
                }
            }
            const bool line = valid && memchr(source.data + i, '\n', end - i) != NULL;
            separator = line || separator == '\n' ? '\n' : ' ';
            i = valid ? end : i;
        }
        else if (bracket != 0)
        {
            const size_t end = changes_cmake_bracket_close(source, i + bracket, level);
            valid = end != 0;
            if (valid)
            {
                changes_cmake_emit(out, &length, &separator, depth, source.data + i, end - i);
                i = end;
            }
        }
        else if (c == '(' || c == ')')
        {
            changes_cmake_emit(out, &length, &separator, depth, source.data + i, 1);
            depth = c == '(' ? depth + 1 : depth - (depth != 0 ? 1 : 0);
            i += 1;
        }
        else if (c == '"')
        {
            size_t end = i + 1;
            while (end < source.length && source.data[end] != '"')
            {
                end += source.data[end] == '\\' ? 2 : 1;
            }
            valid = end < source.length;
            if (valid)
            {
                changes_cmake_emit(out, &length, &separator, depth, source.data + i, end + 1 - i);
                i = end + 1;
                token = true;
                quoted = true;
            }
        }
        else if (c == '\\')
        {
            valid = i + 1 < source.length && source.data[i + 1] != '\n';
            if (valid)
            {
                changes_cmake_emit(out, &length, &separator, depth, source.data + i, 2);
                i += 2;
                token = true;
                quoted = false;
            }
        }
        else
        {
            const bool make_variable = c == '$' && i + 1 < source.length && source.data[i + 1] == '(';
            const bool ambiguous = quoted && changes_cmake_bracket_open(source, i, &level) != 0;
            valid = !make_variable && !ambiguous;
            if (valid)
            {
                changes_cmake_emit(out, &length, &separator, depth, source.data + i, 1);
                i += 1;
                token = true;
                quoted = false;
            }
        }
    }
    out[length] = 0;
    code->data = out;
    code->length = length;
    return valid;
}

// Whether a changed path's change is to CMake's comments alone: a CMake file (changes_cmake_file) that the candidate
// and its base (under BASE_ROOT, at the same path) both have, whose code is the same (changes_cmake_code). Such a change
// can't change what CMake does, so it calls no auxiliary workflow by matching that workflow's paths.
static bool changes_comment_only(const char* root, const char* base_root, Text path)
{
    Text head = { 0 };
    Text base = { 0 };
    Text head_code = { 0 };
    Text base_code = { 0 };
    const bool readable = base_root != NULL && changes_cmake_file(path) && read_file(path_join(root, path), &head) && read_file(path_join(base_root, path), &base);
    const bool read = readable && changes_cmake_code(head, &head_code) && changes_cmake_code(base, &base_code);
    return read && text_equal(head_code, base_code);
}

// Which auxiliary workflows apply to a merge-queue candidate: those whose `pull_request` paths match a file of its own
// change (its merge against its base, HEAD^1..HEAD), as they would have matched its pull request's, except a CMake
// file whose change is to comments alone (changes_comment_only), where BASE_ROOT holds the base's changed files; each
// such file is listed in result->comment_only. Each workflow is read at ROOT/.github/workflows/NAME.yml; false when
// one can't be read or its list can't (changes_trigger_paths).
static bool changes_auxiliary_decide(const TextList* files, const char* root, const char* base_root, ChangesResult* result)
{
    TextList counted = { 0 };
    for (uint32_t j = 0; j < files->count; j += 1)
    {
        const bool comment_only = changes_comment_only(root, base_root, files->items[j]);
        list_append(comment_only ? &result->comment_only : &counted, files->items[j]);
    }
    bool valid = true;
    for (uint32_t i = 0; i < BUSTER_CHANGES_AUXILIARY_COUNT && valid; i += 1)
    {
        char path[BUSTER_CHANGES_PATH_BYTES];
        snprintf(path, sizeof(path), "%s/.github/workflows/%s.yml", root, changes_auxiliary[i]);
        Text workflow = { 0 };
        TextList patterns = { 0 };
        valid = read_file(path, &workflow) && changes_trigger_paths(workflow, &patterns);
        bool applies = false;
        for (uint32_t j = 0; j < counted.count && valid; j += 1)
        {
            for (uint32_t k = 0; k < patterns.count; k += 1)
            {
                applies = applies || changes_glob(patterns.items[k].data, counted.items[j].data);
            }
        }
        result->auxiliary[i] = valid && applies;
    }
    return valid;
}

// --- The self-test ---

typedef struct ChangesTest ChangesTest;
struct ChangesTest
{
    uint32_t checks;
    uint32_t failures;
    bool quiet;
};

static void changes_expect(ChangesTest* test, bool condition, const char* what, Text detail)
{
    test->checks += 1;
    if (!condition)
    {
        test->failures += 1;
        if (!test->quiet)
        {
            fprintf(stderr, "FAIL: %s%s%.*s\n", what, detail.length != 0 ? ": " : "", (int)detail.length, detail.length != 0 ? detail.data : "");
        }
    }
}

static int64_t changes_fixed_index(Text name)
{
    int64_t index = -1;
    for (uint32_t i = 0; i < CHANGES_FIXED_COUNT && index < 0; i += 1)
    {
        index = text_equal_c(name, changes_fixed_names[i]) ? (int64_t)i : -1;
    }
    return index;
}

static int64_t changes_benchmark_index(Text name)
{
    int64_t index = -1;
    for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT && index < 0; i += 1)
    {
        index = text_equal_c(name, changes_benchmarks[i].name) ? (int64_t)i : -1;
    }
    return index;
}

// The output's value by name: code or a fixed one's.
static bool changes_output(const ChangesResult* result, const char* name)
{
    Text text = text_c(name);
    int64_t fixed = changes_fixed_index(text);
    bool value = result->code;
    if (fixed >= 0)
    {
        value = result->fixed[fixed];
    }
    else if (!text_equal_c(text, "code"))
    {
        changes_fatal("no such output", name);
    }
    return value;
}

static bool changes_measures(const ChangesResult* result, const char* name)
{
    int64_t index = changes_benchmark_index(text_c(name));
    if (index < 0)
    {
        changes_fatal("no such benchmark", name);
    }
    return result->all || result->benchmarks[index];
}

// Whether any output but code and glue (the hosted glue job's selection, which no step reads) is true.
static bool changes_any_gate(const ChangesResult* result)
{
    bool any = false;
    for (uint32_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        any = any || (i != CHANGES_GLUE && result->fixed[i]);
    }
    return any;
}

// How many benchmarks the result measures by name (not by `all`).
static uint32_t changes_measured_count(const ChangesResult* result)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        count += result->benchmarks[i] ? 1 : 0;
    }
    return count;
}

typedef struct ChangesFixture ChangesFixture;
struct ChangesFixture
{
    const char* name;
    // Changed paths, separated by spaces.
    const char* files;
    // Outputs that must be true, and outputs that must be false, separated by spaces ("" for none).
    const char* outputs_true;
    const char* outputs_false;
    // Benchmarks that must be measured, and benchmarks that must not be.
    const char* measured;
    const char* unmeasured;
};

// Pull requests that change files alone, with the outputs and benchmarks each must set. The workflow is unchanged.
static const ChangesFixture changes_fixtures[] = {
    {
        .name = "documentation alone",
        .files = "docs/ci.md AGENTS.md docs/notes.txt",
        .outputs_false = "code performance baselines foreign",
        .unmeasured = "link lanes wavefront",
    },
    {
        // #2053: samples and their catalogs are never Markdown, which counts as documentation.
        .name = "samples and their catalogs are code",
        .files = "src/samples/linker/catalog.tsv src/samples/linker/0001.c src/samples/tools/0001.c",
        .outputs_true = "code",
    },
    {
        .name = "a Markdown file among the samples is documentation, so no sample or catalog is one",
        .files = "src/samples/linker/README.md",
        .outputs_false = "code",
    },
    {
        .name = "docs/performance alone counts as code, for the qualification",
        .files = "docs/performance/buster-manifest-v1.schema.json",
        .outputs_true = "code performance",
        .outputs_false = "baselines",
    },
    {
        .name = "web/perf's pages are the publisher's inputs",
        .files = "web/perf/style.css",
        .outputs_true = "code performance",
        .outputs_false = "foreign",
    },
    {
        .name = "src/buster/tools/dev/performance",
        .files = "src/buster/tools/dev/performance/schema.c",
        .outputs_true = "code performance",
        .outputs_false = "baselines",
    },
    {
        .name = "the readers' JSON",
        .files = "src/buster/json.c",
        .outputs_true = "code performance",
        .outputs_false = "baselines glue",
    },
    {
        .name = "what the readers and CI's tools include of the base",
        .files = "src/buster/sha256.h",
        .outputs_true = "code performance glue",
        .outputs_false = "baselines",
    },
    {
        // #5464: the readers' qualification is 9700x.yml's job `performance`, not the row's shard 1.
        .name = "the hosted row workflow is CI glue, not the readers' qualification",
        .files = BUSTER_CHANGES_ROW_WORKFLOW,
        .outputs_true = "code glue",
        .outputs_false = "performance baselines foreign",
    },
    {
        .name = "CI tools and their fixtures run the glue fixtures",
        .files = "src/buster/tools/ci/nightly.c src/tests/tools/ci/nightly-fixtures.c",
        .outputs_true = "code glue",
        .outputs_false = "performance baselines foreign",
    },
    {
        .name = "the hook of Git runs the glue fixtures",
        .files = ".githooks/commit-msg",
        .outputs_true = "code glue",
        .outputs_false = "performance baselines foreign",
    },
    {
        .name = "a hook of a session runs the glue fixtures",
        .files = ".claude/hooks/join-tailnet.sh",
        .outputs_true = "glue",
        .outputs_false = "performance baselines foreign",
    },
    {
        .name = "a script of a skill, which the hooks' fixtures read, runs the glue fixtures",
        .files = ".agents/skills/agy-github-ops/scripts/api-post.sh",
        .outputs_true = "glue",
        .outputs_false = "performance baselines foreign",
    },
    {
        .name = "the paired reader is glue and a performance reader",
        .files = "src/buster/tools/dev/performance/paired.c",
        .outputs_true = "code glue performance",
    },
    {
        .name = "the build's description runs the glue fixtures",
        .files = "build.sh CMakeLists.txt CMakePresets.json cmake/BusterSettings.cmake",
        .outputs_true = "code glue",
    },
    {
        .name = "the compiler sources the glue fixtures copy",
        .files = "src/buster/tools/dev/profile.c",
        .outputs_true = "code glue",
    },
    {
        .name = "compiler sources the glue fixtures don't read skip them",
        .files = "src/buster/linker/literals.c src/buster/compiler/unit.c src/samples/linker/0001.c",
        .outputs_true = "code",
        .outputs_false = "glue performance",
        .measured = "link wavefront",
        .unmeasured = "lanes",
    },
    {
        .name = "a Wavefront source change selects the Wavefront benchmark alone",
        .files = "src/buster/compiler/lex.c",
        .outputs_true = "code",
        .outputs_false = "glue performance baselines foreign",
        .measured = "wavefront",
        .unmeasured = "executable foreign import lanes link",
    },
    {
        .name = "a change to the Wavefront drivers' flags selects their benchmark",
        .files = "src/buster/app/drivers.flags",
        .outputs_true = "code",
        .outputs_false = "glue performance baselines foreign",
        .measured = "wavefront",
        .unmeasured = "link lanes",
    },
    {
        .name = "the reader of the Wavefront drivers' flags is glue too",
        .files = "src/buster/tools/dev/driver_flags.h",
        .outputs_true = "code glue",
        .measured = "wavefront",
        .unmeasured = "link lanes",
    },
    {
        .name = "a Wavefront driver change selects the Wavefront benchmark",
        .files = "src/buster/tools/dev/bench.c",
        .outputs_true = "code",
        .outputs_false = "performance baselines foreign",
        .measured = "wavefront",
        .unmeasured = "link lanes",
    },
    {
        .name = "documentation skips the glue fixtures",
        .files = "docs/ci.md docs/commands/ci.md",
        .outputs_false = "code glue",
    },
    {
        .name = "the test programs, and the units that include them",
        .files = "src/tests/linker/link_program.c",
        .outputs_true = "code",
        .outputs_false = "baselines foreign",
        .measured = "foreign",
    },
    {
        .name = "the executable implementation keeps writer and transitive consumer measurements",
        .files = "src/buster/linker/write_impl.c",
        .outputs_true = "code",
        .measured = "executable",
        .unmeasured = "lanes",
    },
    {
        .name = "the linkers' harnesses",
        .files = "src/buster/tools/dev/link_benchmark.c src/buster/tools/dev/floors_benchmark.c",
        .outputs_true = "baselines",
        .outputs_false = "foreign",
        .measured = "link",
        .unmeasured = "wavefront",
    },
    {
        .name = "the one file of the floors' benchmark, which says what it is made of",
        .files = "src/buster/unity/benchmark-floors.c",
        .outputs_true = "code baselines",
        .outputs_false = "foreign",
        .unmeasured = "executable foreign import lanes link wavefront",
    },
    {
        .name = "the one file of the links' benchmark",
        .files = "src/buster/unity/benchmark-link.c",
        .outputs_true = "code baselines",
        .outputs_false = "foreign",
        .measured = "link",
        .unmeasured = "executable foreign import lanes wavefront",
    },
    {
        .name = "buster-ld's one file, which the links' benchmark starts",
        .files = "src/buster/unity/buster-ld.c",
        .outputs_true = "code",
        .outputs_false = "baselines foreign",
        .measured = "link",
        .unmeasured = "executable foreign import lanes wavefront",
    },
    {
        .name = "buster-ld's entry",
        .files = "src/buster/app/ld.c",
        .outputs_false = "baselines foreign",
        .measured = "link",
        .unmeasured = "executable foreign import lanes wavefront",
    },
    {
        .name = "a header that only buster-ld has",
        .files = "src/buster/linker/relink.h",
        .outputs_false = "baselines foreign",
        .measured = "link",
        .unmeasured = "executable foreign import lanes wavefront",
    },
    {
        .name = "another benchmark's one file measures that one alone",
        .files = "src/buster/unity/benchmark-lanes.c",
        .outputs_false = "baselines foreign",
        .measured = "lanes",
        .unmeasured = "executable foreign import link wavefront",
    },
    {
        .name = "the floors' shared-libc discovery",
        .files = "src/buster/tools/dev/floors_input.c",
        .outputs_true = "baselines",
    },
    {
        .name = "the installed runtime search paths",
        .files = "src/buster/linker/runtime_paths.h",
        .outputs_true = "baselines",
    },
    {
        .name = "the foreign linkers' harness",
        .files = "src/buster/tools/dev/resolve_benchmark.c",
        .outputs_true = "foreign",
        .outputs_false = "baselines",
        .measured = "foreign",
        .unmeasured = "wavefront",
    },
    {
        .name = "zlib, which foreign debug sections are read through",
        .files = "src/buster/linker/inflate.c",
        .measured = "link",
        .unmeasured = "lanes",
    },
    {
        .name = "zstd, which foreign debug sections are read through",
        .files = "src/buster/linker/zstd.c",
        .measured = "link",
        .unmeasured = "lanes",
    },
};

// The names the text's tokens (separated by spaces) give.
static TextList changes_words(const char* words)
{
    TextList list = { 0 };
    Text text = text_c(words != NULL ? words : "");
    size_t i = 0;
    while (i < text.length)
    {
        size_t start = i;
        while (i < text.length && text.data[i] != ' ')
        {
            i += 1;
        }
        if (i > start)
        {
            list_append(&list, text_c(text_terminated((Text){ .data = text.data + start, .length = i - start })));
        }
        i += 1;
    }
    return list;
}

// The workflow with a line added to the step of this name: a pull request that changes that step alone.
static Text changes_edit_step(Text workflow, Text name)
{
    size_t offset = 0;
    size_t after = workflow.length;
    Text line;
    while (after == workflow.length && text_next_line(workflow, &offset, &line))
    {
        after = text_starts_with(line, "      - name: ") && text_equal(changes_step_name(line), name) ? offset : after;
    }
    Text before = {
        .data = workflow.data,
        .length = after,
    };
    Text rest = {
        .data = workflow.data + after,
        .length = workflow.length - after,
    };
    return text_concat(text_concat(before, text_c("        # edited\n")), rest);
}

static void changes_test_fixtures(ChangesTest* test, Text workflow, const char* root)
{
    for (uint32_t i = 0; i < sizeof(changes_fixtures) / sizeof(changes_fixtures[0]); i += 1)
    {
        const ChangesFixture* fixture = &changes_fixtures[i];
        ChangesInput input = {
            .files = changes_words(fixture->files),
            .base_workflow = workflow,
            .head_workflow = workflow,
            .root = root,
        };
        ChangesResult result = changes_decide(&input);
        Text name = text_c(fixture->name);
        changes_expect(test, result.changed_steps.count == 0, "an unchanged workflow changes no step", name);
        TextList outputs = changes_words(fixture->outputs_true);
        for (uint32_t j = 0; j < outputs.count; j += 1)
        {
            changes_expect(test, changes_output(&result, outputs.items[j].data), outputs.items[j].data, name);
        }
        outputs = changes_words(fixture->outputs_false);
        for (uint32_t j = 0; j < outputs.count; j += 1)
        {
            changes_expect(test, !changes_output(&result, outputs.items[j].data), text_concat(text_c("not "), outputs.items[j]).data, name);
        }
        TextList benchmarks = changes_words(fixture->measured);
        for (uint32_t j = 0; j < benchmarks.count; j += 1)
        {
            changes_expect(test, changes_measures(&result, benchmarks.items[j].data), text_concat(text_c("measures "), benchmarks.items[j]).data, name);
        }
        benchmarks = changes_words(fixture->unmeasured);
        for (uint32_t j = 0; j < benchmarks.count; j += 1)
        {
            changes_expect(test, !changes_measures(&result, benchmarks.items[j].data), text_concat(text_c("doesn't measure "), benchmarks.items[j]).data, name);
        }
    }
}

// Pushes, documentation, the build's description, nothing at all, and a workflow the base doesn't have.
static void changes_test_events(ChangesTest* test, Text workflow, const char* root)
{
    ChangesInput push = {
        .push = true,
        .head_workflow = workflow,
        .root = root,
    };
    ChangesResult result = changes_decide(&push);
    changes_expect(test, result.code && result.all && !changes_any_gate(&result), "a push: code, every plain benchmark, no gate", (Text){ 0 });
    changes_expect(test, strcmp(changes_measure(&result), "all") == 0, "a push measures all", (Text){ 0 });

    // A targeted push (the nightly mode's) decides on its first-parent change as a pull request would, but always tests.
    ChangesInput targeted_documentation = {
        .push = true,
        .targeted = true,
        .files = changes_words("docs/ci.md"),
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&targeted_documentation);
    changes_expect(test, result.code && !result.all && !changes_any_gate(&result) && changes_measured_count(&result) == 0, "a targeted push of documentation tests and measures nothing", (Text){ 0 });
    ChangesInput targeted_strings = {
        .push = true,
        .targeted = true,
        .files = changes_words("src/buster/linker/literals.c"),
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    ChangesInput pull_strings = targeted_strings;
    pull_strings.push = false;
    pull_strings.targeted = false;
    result = changes_decide(&targeted_strings);
    ChangesResult pull = changes_decide(&pull_strings);
    changes_expect(test, result.code && changes_measures(&result, "link") && !result.all, "a targeted push measures its change's benchmarks", (Text){ 0 });
    changes_expect(test, strcmp(changes_measure(&result), changes_measure(&pull)) == 0 && memcmp(result.fixed, pull.fixed, sizeof(result.fixed)) == 0, "a targeted push selects what its pull request would", (Text){ 0 });

    // Both measurement modes must test every main revision, including empty and documentation-only changes (#1271).
    const char* pushed_files[] = {
        "",
        "README.md AGENTS.md",
        "docs/ci.md docs/notes.txt",
        "src/buster/linker/literals.c",
        "src/tests/linker/link.c",
        "build.sh CMakeLists.txt cmake/BusterSettings.cmake",
        ".github/workflows/9700x.yml",
        "src/buster/tools/ci/qualification.c",
    };
    for (uint32_t i = 0; i < sizeof(pushed_files) / sizeof(pushed_files[0]); i += 1)
    {
        for (uint32_t targeted = 0; targeted < 2; targeted += 1)
        {
            ChangesInput revision = {
                .push = true,
                .targeted = targeted != 0,
                .files = changes_words(pushed_files[i]),
                .base_workflow = workflow,
                .head_workflow = workflow,
                .root = root,
            };
            ChangesResult selected = changes_decide(&revision);
            changes_expect(test, selected.code, "every main push tests in either measurement mode", text_c(pushed_files[i]));
        }
    }

    // A merge-queue candidate (#1430) runs the full integration contract whatever it changes, documentation alone and
    // nothing at all included: code, every plain benchmark, the CI glue fixtures and the performance readers' job,
    // and no gate of the 9700X job's steps, which a candidate never runs.
    const char* candidate_files[] = { "", "README.md docs/ci.md", "src/buster/linker/literals.c", "src/buster/tools/ci/qualification.c" };
    for (uint32_t i = 0; i < sizeof(candidate_files) / sizeof(candidate_files[0]); i += 1)
    {
        ChangesInput candidate = {
            .merge_group = true,
            .files = changes_words(candidate_files[i]),
            .base_workflow = workflow,
            .head_workflow = workflow,
            .root = root,
        };
        ChangesResult full = changes_decide(&candidate);
        changes_expect(test, full.code && full.all && changes_output(&full, "performance") && changes_output(&full, "glue"), "a merge-queue candidate runs the full contract", text_c(candidate_files[i]));
        changes_expect(test, strcmp(changes_measure(&full), "all") == 0, "a merge-queue candidate's measure is all", text_c(candidate_files[i]));
        full.fixed[CHANGES_PERFORMANCE] = false;
        changes_expect(test, !changes_any_gate(&full), "a merge-queue candidate opens no 9700X gate", text_c(candidate_files[i]));
    }

    // The readers' job (#5464): a change to its steps or its harnesses' pin runs it, a change to another job's doesn't.
    Text performance_job = changes_campaign_job(workflow, "performance");
    changes_expect(test, performance_job.length != 0, "the workflow has the performance readers' job", (Text){ 0 });
    Text performance_edited = changes_edit_step(workflow, text_c("Test-first-party-performance-readers-and-frozen-imports-on-Ubuntu-26-04"));
    ChangesInput performance_change = {
        .files = changes_words(BUSTER_CHANGES_WORKFLOW),
        .base_workflow = workflow,
        .head_workflow = performance_edited,
        .root = root,
    };
    result = changes_decide(&performance_change);
    changes_expect(test, !text_equal(performance_edited, workflow) && changes_output(&result, "performance") && changes_output(&result, "glue"), "a change to the readers' job runs it", (Text){ 0 });
    Text glue_edited = changes_edit_step(workflow, text_c("Test-the-nightly-glue-and-the-9700X-s-caches-against-fixtures"));
    ChangesInput glue_change = {
        .files = changes_words(BUSTER_CHANGES_WORKFLOW),
        .base_workflow = workflow,
        .head_workflow = glue_edited,
        .root = root,
    };
    result = changes_decide(&glue_change);
    changes_expect(test, !text_equal(glue_edited, workflow) && !changes_output(&result, "performance") && changes_output(&result, "glue"), "a change to another job doesn't run the readers", (Text){ 0 });

    ChangesInput nothing = {
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&nothing);
    changes_expect(test, !result.code && !result.all && !changes_any_gate(&result) && changes_measured_count(&result) == 0, "a merge of nothing", (Text){ 0 });
    changes_expect(test, strcmp(changes_measure(&result), ",") == 0, "a merge of nothing measures ','", (Text){ 0 });

    ChangesInput build = {
        .files = changes_words("build.sh"),
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&build);
    changes_expect(test, result.code && result.all && !changes_any_gate(&result), "build.sh runs every plain benchmark", (Text){ 0 });

    ChangesInput description = {
        .files = changes_words("CMakeLists.txt"),
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&description);
    changes_expect(test, result.code && result.all && !changes_any_gate(&result), "CMakeLists.txt runs every plain benchmark", (Text){ 0 });

    ChangesInput settings = {
        .files = changes_words("cmake/BusterSettings.cmake"),
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&settings);
    changes_expect(test, result.code && result.all && !changes_any_gate(&result), "cmake/'s files run every plain benchmark", (Text){ 0 });
    changes_expect(test, strcmp(changes_measure(&result), "all") == 0, "cmake/'s files measure all", (Text){ 0 });

    ChangesInput host = {
        .files = changes_words("src/buster/isa.h"),
        .base_workflow = workflow,
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&host);
    changes_expect(test, result.code && result.all && !changes_any_gate(&result), "the host ISA header runs every plain benchmark", (Text){ 0 });
    changes_expect(test, strcmp(changes_measure(&result), "all") == 0, "the host ISA header measures all", (Text){ 0 });

    ChangesInput added = {
        .files = changes_words(BUSTER_CHANGES_WORKFLOW " " BUSTER_CHANGES_ROW_WORKFLOW),
        .base_workflow = { .data = "", .length = 0 },
        .head_workflow = workflow,
        .root = root,
    };
    result = changes_decide(&added);
    ChangesSteps steps = changes_split_steps(workflow);
    changes_expect(test, result.changed_steps.count == steps.count, "a new workflow changes every step", (Text){ 0 });
    changes_expect(test, result.code && changes_output(&result, "baselines") && changes_output(&result, "performance"), "a new workflow runs its gated steps", (Text){ 0 });
}

// The workflow and the tables must agree, and each step gated on an output must run on the pull request that changes it
// alone, with the plain benchmarks it runs.
// A merge-queue candidate's auxiliary workflows (#1430): the matcher, the paths reader, the real workflows' lists and
// their calls from 9700x.yml, and the decision on the real lists.
static void changes_test_auxiliary(ChangesTest* test, Text workflow, const char* root)
{
    static const struct
    {
        const char* pattern;
        const char* path;
        bool matched;
    } globs[] = {
        { "build.sh", "build.sh", true },
        { "build.sh", "tools/build.sh", false },
        { "build.sh", "build.shx", false },
        { "cmake/**", "cmake/BusterSettings.cmake", true },
        { "cmake/**", "cmake/a/b/c.cmake", true },
        { "cmake/**", "cmakefile", false },
        { "tests/foreign-corpus/**", "tests/foreign-corpus/test.c", true },
        { "src/buster/linker/convert*.c", "src/buster/linker/convert.c", true },
        { "src/buster/linker/convert*.c", "src/buster/linker/convert_lanes.c", true },
        { "src/buster/linker/convert*.c", "src/buster/linker/convert/x.c", false },
        { "src/buster/linker/convert*.c", "src/buster/linker/convert.h", false },
        { "a?c", "abc", true },
        { "a?c", "a/c", false },
        { "**", "any/path/at/all", true },
        { "*", "top", true },
        { "*", "a/b", false },
    };
    for (uint32_t i = 0; i < sizeof(globs) / sizeof(globs[0]); i += 1)
    {
        changes_expect(test, changes_glob(globs[i].pattern, globs[i].path) == globs[i].matched, "a path pattern matches as GitHub's filter does", text_concat(text_c(globs[i].pattern), text_concat(text_c(" against "), text_c(globs[i].path))));
    }
    static const char* const refused[] = { "!docs/**", "src/[ab].c", "src/{a,b}.c", "a+.c", "" };
    for (uint32_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i += 1)
    {
        changes_expect(test, !changes_glob_supported(text_c(refused[i])), "a pattern the matcher can't read is refused", text_c(refused[i]));
    }

    static const struct
    {
        const char* workflow;
        const char* patterns;
        bool valid;
        const char* what;
    } lists[] = {
        { "on:\n  pull_request:\n    paths:\n      - build.sh\n      # a comment\n      - 'cmake/**'\n      - \"tools/x.sh\"\n  push:\n    branches: [main]\n", "build.sh cmake/** tools/x.sh", true, "a block list, plain and quoted" },
        { "on:\n  pull_request:\n    paths: [build.sh, 'cmake/**', \"a.c\"]\n  workflow_dispatch:\n", "build.sh cmake/** a.c", true, "a flow list" },
        { "on:\n  pull_request:\n    types: [opened]\n    paths:\n      - a.c\njobs:\n", "a.c", true, "a list after another filter, at the end of `on:`" },
        { "on:\n  push:\n    paths:\n      - a.c\n", "", false, "no pull_request trigger" },
        { "on:\n  pull_request:\n  push:\n    paths:\n      - a.c\n", "", false, "a pull_request trigger without paths" },
        { "on:\n  pull_request:\n    paths-ignore:\n      - docs/**\n", "", false, "paths-ignore" },
        { "on:\n  pull_request:\n    paths:\n  push:\n", "", false, "an empty list" },
        { "on:\n  pull_request:\n    paths:\n      - '!docs/**'\n", "", false, "a negation" },
    };
    for (uint32_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i += 1)
    {
        TextList patterns = { 0 };
        const bool valid = changes_trigger_paths(text_c(lists[i].workflow), &patterns);
        TextList expected = changes_words(lists[i].patterns);
        bool same = valid == lists[i].valid && (!valid || patterns.count == expected.count);
        for (uint32_t j = 0; same && valid && j < expected.count; j += 1)
        {
            same = text_equal(patterns.items[j], expected.items[j]);
        }
        changes_expect(test, same, "a pull_request paths list reads as written", text_c(lists[i].what));
    }

    // Each real workflow's list reads, it can be called, and 9700x.yml calls it for candidates it applies to, and its
    // aggregate waits for the call.
    for (uint32_t i = 0; i < BUSTER_CHANGES_AUXILIARY_COUNT; i += 1)
    {
        const char* name = changes_auxiliary[i];
        char path[BUSTER_CHANGES_PATH_BYTES];
        snprintf(path, sizeof(path), "%s/.github/workflows/%s.yml", root, name);
        Text auxiliary = { 0 };
        TextList patterns = { 0 };
        const bool readable = read_file(path, &auxiliary);
        changes_expect(test, readable && changes_trigger_paths(auxiliary, &patterns), "an auxiliary workflow's pull_request paths read", text_c(name));
        changes_expect(test, readable && strstr(auxiliary.data, "\n  workflow_call:\n") != NULL, "an auxiliary workflow can be called", text_c(name));
        char line[BUSTER_CHANGES_PATH_BYTES];
        snprintf(line, sizeof(line), "\n  auxiliary-%s:\n", name);
        const char* job = strstr(workflow.data, line);
        snprintf(line, sizeof(line), "\n    uses: ./.github/workflows/%s.yml\n", name);
        const char* uses = job != NULL ? strstr(job, line) : NULL;
        snprintf(line, sizeof(line), "contains(needs.changes.outputs.auxiliary, ',%s,')", name);
        const char* condition = job != NULL ? strstr(job, line) : NULL;
        const char* next = job != NULL ? strstr(job + 1, "\n  ") : NULL;
        while (next != NULL && next[3] == ' ')
        {
            next = strstr(next + 1, "\n  ");
        }
        const bool called = uses != NULL && condition != NULL && (next == NULL || (uses < next && condition < next));
        changes_expect(test, called, "9700x.yml calls the auxiliary workflow where it applies", text_c(name));
        snprintf(line, sizeof(line), ", auxiliary-%s", name);
        const char* qualification = strstr(workflow.data, "\n  qualification:\n");
        const char* needs = qualification != NULL ? strstr(qualification, "\n    needs: [") : NULL;
        const char* end = needs != NULL ? strchr(needs + 1, '\n') : NULL;
        const char* waits = needs != NULL ? strstr(needs, line) : NULL;
        changes_expect(test, waits != NULL && end != NULL && waits < end, "the required aggregate waits for the auxiliary workflow", text_c(name));
    }

    static const struct
    {
        const char* files;
        const char* auxiliary;
    } candidates[] = {
        { "docs/ci.md", "," },
        { "src/buster/lane.c", "," },
        { "build.sh", ",build," },
        { "cmake/BusterSettings.cmake", ",build," },
        { "src/buster/tools/ci/build_regression.c", ",build," },
        { "src/buster/isa.h", "," },
        { ".github/workflows/drawn.yml", ",build," },
        { ".github/actions/download-artifact-retry/action.yml", ",build," },
        { "docs/ci.md src/buster/lane.c src/buster/tools/ci/build_regression.c", ",build," },
    };
    for (uint32_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i += 1)
    {
        TextList files = changes_words(candidates[i].files);
        TextList terminated = { 0 };
        for (uint32_t j = 0; j < files.count; j += 1)
        {
            list_append(&terminated, text_c(text_terminated(files.items[j])));
        }
        ChangesResult result = { 0 };
        const bool decided = changes_auxiliary_decide(&terminated, root, NULL, &result);
        changes_expect(test, decided && strcmp(changes_auxiliary_list(&result), candidates[i].auxiliary) == 0, "a candidate calls the auxiliary workflows its change touches", text_c(candidates[i].files));
    }
    ChangesResult missing = { 0 };
    TextList none = { 0 };
    changes_expect(test, !changes_auxiliary_decide(&none, "/nonexistent", NULL, &missing), "an unreadable auxiliary workflow fails the decision", (Text){ 0 });
}

// A CMake file's change to comments alone (changes_comment_only): which files are CMake's, the reading of comments
// against arguments that hold a `#`, what it refuses, every CMake file of the repository read, and the decision.
static void changes_test_comment_only(ChangesTest* test, const char* root)
{
    static const struct
    {
        const char* path;
        bool cmake;
    } names[] = {
        { "CMakeLists.txt", true },
        { "src/samples/tools/codegen/CMakeLists.txt", true },
        { "cmake/BusterSettings.cmake", true },
        { "cmake/BusterLdStartOrder.txt", false },
        { "CMakePresets.json", false },
        { "build.sh", false },
        { "cmake/notes.cmake.in", false },
    };
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        changes_expect(test, changes_cmake_file(text_c(names[i].path)) == names[i].cmake, "a CMake file is CMakeLists.txt or *.cmake", text_c(names[i].path));
    }

    static const struct
    {
        const char* base;
        const char* head;
        bool same;
        const char* what;
    } pairs[] = {
        { "set(A 1)\n", "# A note.\nset(A 1)\n", true, "a line comment added" },
        { "set(A 1) # one\n", "set(A 1) # two\n", true, "a trailing comment changed" },
        { "set(A 1)\n", "set(A 1) #[[ a bracket\ncomment ]]\n", true, "a bracket comment added" },
        { "#[==[ ]] ]=] ]==]\nset(A 1)\n", "set(A 1)\n", true, "a bracket comment closed at its own level" },
        { "set(A 1)\n\n\nset(B 2)\n", "set(A 1)   \nset(B 2)", true, "blank lines and spaces" },
        { "set(A a b)\n", "set(A a # first\n  b) # second\n", true, "a comment between arguments" },
        { "set(A ab#one\n)\n", "set(A ab#two\n)\n", true, "a comment that ends an unquoted argument" },
        { "set(A a[[b # one]]\n)\n", "set(A a[[b # two]]\n)\n", true, "an unquoted argument's `[[`, which opens no bracket" },
        { "set(A 1)\n", "set(A 2)\n", false, "an argument" },
        { "set(A 1)\nset(B 2)\n", "set(A 1) set(B 2)\n", false, "two commands joined on a line" },
        { "set(A \"x # one\")\n", "set(A \"x # two\")\n", false, "a quoted argument's `#`" },
        { "set(A \"x\\\" # one\")\n", "set(A \"x\\\" # two\")\n", false, "a `#` after an escaped quote" },
        { "set(A \"x\\\n# one\")\n", "set(A \"x\\\n# two\")\n", false, "a `#` after a quoted line continuation" },
        { "set(A [[x # one]])\n", "set(A [[x # two]])\n", false, "a bracket argument's `#`" },
        { "set(A [=[ ]] # one ]=])\n", "set(A [=[ ]] # two ]=])\n", false, "a `#` past a lower level's close" },
        { "set(A a\\#one)\n", "set(A a\\#two)\n", false, "an escaped `#`" },
        { "set(A -Da=\"b # one\")\n", "set(A -Da=\"b # two\")\n", false, "a legacy argument's quoted `#`" },
    };
    for (uint32_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i += 1)
    {
        Text base = { 0 };
        Text head = { 0 };
        const bool read = changes_cmake_code(text_c(pairs[i].base), &base) && changes_cmake_code(text_c(pairs[i].head), &head);
        changes_expect(test, read && text_equal(base, head) == pairs[i].same, "a change to CMake's comments alone, as CMake reads them", text_c(pairs[i].what));
    }

    static const struct
    {
        const char* text;
        const char* what;
    } refused[] = {
        { "set(A \"x)\n", "an unterminated quoted argument" },
        { "set(A [=[x]])\n", "an unterminated bracket argument" },
        { "#[[ x\nset(A 1)\n", "an unterminated bracket comment" },
        { "set(A a\\\nb)\n", "an escaped line end outside quotes" },
        { "set(A $(B))\n", "a make variable" },
        { "set(A \"x\"[[y # z]])\n", "a bracket right after a quoted part" },
    };
    for (uint32_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i += 1)
    {
        Text code = { 0 };
        changes_expect(test, !changes_cmake_code(text_c(refused[i].text), &code), "a construct CMake may read otherwise is refused", text_c(refused[i].what));
    }
    Text nul = { 0 };
    changes_expect(test, !changes_cmake_code((Text){ .data = "set(A\0)\n", .length = 8 }, &nul), "a construct CMake may read otherwise is refused", text_c("a NUL"));

    // Every CMake file of the repository reads, so that a comment's change to it calls no auxiliary workflow.
    TextList files = changes_words("CMakeLists.txt src/samples/tools/codegen/CMakeLists.txt");
    DIR* directory = opendir(path_join(root, text_c("cmake")));
    changes_expect(test, directory != NULL, "the CMake modules' directory", text_c("cmake"));
    struct dirent* entry = directory != NULL ? readdir(directory) : NULL;
    while (entry != NULL)
    {
        Text path = text_concat(text_c("cmake/"), text_c(entry->d_name));
        if (changes_cmake_file(path))
        {
            list_append(&files, path);
        }
        entry = readdir(directory);
    }
    if (directory != NULL)
    {
        closedir(directory);
    }
    changes_expect(test, files.count > 5, "the repository's CMake files", (Text){ 0 });
    for (uint32_t i = 0; i < files.count; i += 1)
    {
        Text source = { 0 };
        Text code = { 0 };
        const bool read = read_file(path_join(root, files.items[i]), &source) && changes_cmake_code(source, &code);
        changes_expect(test, read, "a CMake file of the repository reads (changes_cmake_code)", files.items[i]);
        changes_expect(test, changes_comment_only(root, root, text_c(text_terminated(files.items[i]))), "a CMake file is its own base's comments", files.items[i]);
    }

    // The decision: a base identical to the candidate stands for any change to comments alone.
    static const struct
    {
        const char* files;
        const char* base_root;
        const char* auxiliary;
    } candidates[] = {
        { "cmake/BusterSettings.cmake", NULL, ",build," },
        { "cmake/BusterSettings.cmake", ".", "," },
        { "CMakeLists.txt src/samples/tools/codegen/CMakeLists.txt", ".", "," },
        { "cmake/BusterSettings.cmake docs/ci.md", ".", "," },
        { "cmake/BusterSettings.cmake build.sh", ".", ",build," },
        { "cmake/BusterLdStartOrder.txt", ".", ",build," },
        { "cmake/BusterSettings.cmake", "/nonexistent", ",build," },
    };
    for (uint32_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i += 1)
    {
        TextList words = changes_words(candidates[i].files);
        TextList terminated = { 0 };
        for (uint32_t j = 0; j < words.count; j += 1)
        {
            list_append(&terminated, text_c(text_terminated(words.items[j])));
        }
        const char* base_root = candidates[i].base_root;
        const bool same_root = base_root != NULL && strcmp(base_root, ".") == 0;
        ChangesResult result = { 0 };
        const bool decided = changes_auxiliary_decide(&terminated, root, same_root ? root : base_root, &result);
        Text detail = text_concat(text_c(candidates[i].files), text_concat(text_c(" from "), text_c(base_root != NULL ? base_root : "no base")));
        changes_expect(test, decided && strcmp(changes_auxiliary_list(&result), candidates[i].auxiliary) == 0, "a candidate's comments alone call no auxiliary workflow", detail);
    }
}

static void changes_test_workflow(ChangesTest* test, Text workflow, const char* root)
{
    for (uint32_t i = 1; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        changes_expect(test, strcmp(changes_benchmarks[i - 1].name, changes_benchmarks[i].name) < 0, "benchmarks in strcmp's order", text_c(changes_benchmarks[i].name));
    }
    // Every output the workflow reads must be one the selector writes, and the `changes` job must declare each.
    TextList read = { 0 };
    changes_scan_names(workflow, "needs.changes.outputs.", false, "", &read);
    for (uint32_t i = 0; i < read.count; i += 1)
    {
        Text name = read.items[i];
        bool known = text_equal_c(name, "code") || text_equal_c(name, "measure") || text_equal_c(name, "auxiliary") || changes_fixed_index(name) >= 0;
        changes_expect(test, known, "the workflow reads an output the selector writes", name);
    }
    TextList declared = { 0 };
    changes_scan_names(workflow, "${{ steps.files.outputs.", false, " }}", &declared);
    TextList written = changes_words("code measure auxiliary");
    for (uint32_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        list_append(&written, text_c(changes_fixed_names[i]));
    }
    for (uint32_t i = 0; i < written.count; i += 1)
    {
        changes_expect(test, list_contains(&declared, written.items[i]), "the changes job declares the output", written.items[i]);
    }
    changes_expect(test, declared.count == written.count, "the changes job declares the selector's outputs alone", (Text){ 0 });
    // Every MEASURE name a step reads must be a benchmark, and every benchmark a name a step reads.
    TextList measured = { 0 };
    changes_scan_names(workflow, "contains(env.MEASURE, ',", true, ",')", &measured);
    for (uint32_t i = 0; i < measured.count; i += 1)
    {
        changes_expect(test, changes_benchmark_index(measured.items[i]) >= 0, "a step's MEASURE name is a benchmark", measured.items[i]);
    }
    for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        changes_expect(test, list_contains(&measured, text_c(changes_benchmarks[i].name)), "a step runs the benchmark by MEASURE", text_c(changes_benchmarks[i].name));
    }
    // Each step changed alone: it alone changes, it runs where its gates are, and the benchmarks it runs are measured.
    ChangesSteps steps = changes_split_steps(workflow);
    uint32_t gated = 0;
    for (uint32_t i = 0; i < steps.count; i += 1)
    {
        const ChangesStep* step = &steps.items[i];
        ChangesInput input = {
            .files = changes_words(BUSTER_CHANGES_WORKFLOW),
            .base_workflow = workflow,
            .head_workflow = changes_edit_step(workflow, step->name),
            .root = root,
        };
        ChangesResult result = changes_decide(&input);
        changes_expect(test, result.changed_steps.count == 1 && text_equal(result.changed_steps.items[0], step->name), "the edited step alone changes", step->name);
        changes_expect(test, result.code, "a workflow's change is code", step->name);
        TextList gates = { 0 };
        changes_step_gates(step->body, &gates);
        TextList all_gates = { 0 };
        changes_scan_names(step->body, "needs.changes.outputs.", false, "", &all_gates);
        for (uint32_t j = 0; j < gates.count; j += 1)
        {
            changes_expect(test, changes_output(&result, text_terminated(gates.items[j])), text_concat(text_concat(text_c("the edited step runs: "), gates.items[j]), text_c(" in ")).data, step->name);
            gated += 1;
        }
        // A gate the matcher doesn't read (another comparison than != 'false') must not be one that skips the step.
        for (uint32_t j = 0; j < all_gates.count; j += 1)
        {
            bool code_or_measure = text_equal_c(all_gates.items[j], "code") || text_equal_c(all_gates.items[j], "measure");
            // The auxiliary list the aggregate's coverage step checks is data, not a condition that skips the step.
            bool auxiliary_data = text_equal_c(all_gates.items[j], "auxiliary") &&
                                  strstr(text_terminated(step->body), "AUXILIARY: ${{ needs.changes.outputs.auxiliary }}") != NULL;
            // So are the selections the qualification predicate reads beside a job's result (NAME_SELECTED, #5464).
            Text selection = text_concat(text_concat(text_c("_SELECTED: ${{ needs.changes.outputs."), all_gates.items[j]), text_c(" }}"));
            bool selection_data = strstr(text_terminated(step->body), selection.data) != NULL;
            changes_expect(test, code_or_measure || auxiliary_data || selection_data || list_contains(&gates, all_gates.items[j]) || strstr(text_terminated(step->body), text_concat(text_concat(text_c("needs.changes.outputs."), all_gates.items[j]), text_c(" == 'false'")).data) != NULL, "a gate the matcher reads", step->name);
        }
        TextList names = { 0 };
        size_t line_offset = 0;
        Text line;
        while (text_next_line(step->body, &line_offset, &line))
        {
            // What the campaign's preparation asks of each case is data: changes_campaign_policy holds it to the condition of the case's step.
            if (!text_starts_with(line, "          BUSTER_CAMPAIGN_CASE_c"))
            {
                changes_scan_names(line, "contains(env.MEASURE, ',", true, ",')", &names);
            }
        }
        TextList commands = { 0 };
        changes_step_commands(step->body, &commands);
        // A step finds its benchmarks by their command lines alone (changes_step_commands): one it ran through a
        // wrapper, split over lines, or only spelled in a comment or a string wouldn't run when changed.
        for (uint32_t j = 0; j < names.count; j += 1)
        {
            changes_expect(test, list_contains(&commands, names.items[j]), text_concat(text_concat(text_c("the step runs ./build/compiler benchmark- or measure-"), names.items[j]), text_c(" as a command")).data, step->name);
            changes_expect(test, changes_measures(&result, text_terminated(names.items[j])), "the edited step's benchmark runs", step->name);
        }
    }
    changes_expect(test, gated >= 3, "the workflow has its gated steps", (Text){ 0 });
}

// The workflow with each line that runs the command replaced by the template's lines, at its indentation, each `%`
// the command.
static Text changes_replace_command(Text workflow, const char* command, const char* template, uint32_t* count)
{
    Text result = {
        .data = "",
        .length = 0,
    };
    size_t offset = 0;
    size_t start = 0;
    Text line;
    *count = 0;
    while (text_next_line(workflow, &offset, &line))
    {
        Text rest = changes_skip(changes_skip(line, ""), "taskset -c \"$cpu\"");
        size_t length = strlen(command);
        bool runs = text_starts_with(rest, command) && (rest.length == length || rest.data[length] == ' ');
        if (runs)
        {
            size_t indent = (size_t)(rest.data - line.data);
            Text head = {
                .data = workflow.data + start,
                .length = (size_t)(line.data - (workflow.data + start)) + indent,
            };
            result = text_concat(result, head);
            for (const char* c = template; *c != 0; c += 1)
            {
                Text piece = *c == '%' ? rest : (Text){ .data = c, .length = 1 };
                result = text_concat(result, piece);
                result = *c == '\n' ? text_concat(result, (Text){ .data = line.data, .length = indent }) : result;
            }
            start = (size_t)(line.data + line.length - workflow.data);
            *count += 1;
        }
    }
    return text_concat(result, (Text){ .data = workflow.data + start, .length = workflow.length - start });
}

// The workflow with the step of this name's text from its `run:` key to the end of the command's line replaced, or
// nothing when the step, the key or the command isn't there.
static Text changes_replace_run(Text workflow, const char* name, const char* command, const char* replacement)
{
    const char* text = text_terminated(workflow);
    const char* step = strstr(text, name);
    const char* run = step != NULL ? strstr(step, "        run: |\n") : NULL;
    const char* found = run != NULL ? strstr(run, command) : NULL;
    const char* end = found != NULL ? strchr(found, '\n') : NULL;
    Text result = { 0 };
    if (end != NULL)
    {
        Text before = {
            .data = text,
            .length = (size_t)(run - text),
        };
        Text after = {
            .data = end + 1,
            .length = workflow.length - (size_t)(end + 1 - text),
        };
        result = text_concat(text_concat(before, text_c(replacement)), after);
    }
    return result;
}

// A benchmark's command made text that runs nothing (commented out and echoed, or a here-document's body) must fail
// the workflow's checks: the step would no longer run it.
static void changes_test_mutation(ChangesTest* test, Text workflow, const char* root)
{
    const char* templates[] = {
        "# %\necho \"%\"",
        "cat <<'EOF'\n%\nEOF",
        "cat <<'EOF'\n  EOF\n%\nEOF",
        "echo \"\n%\n\"",
        "args=(\n  %\n)\necho \"${args[@]}\"",
        "case yes in\n  yes)\n    args=(\n      %\n    )\n    echo \"${args[@]}\"\n    ;;\nesac",
    };
    for (uint32_t i = 0; i < sizeof(templates) / sizeof(templates[0]); i += 1)
    {
        uint32_t count = 0;
        Text mutant = changes_replace_command(workflow, "./build/compiler benchmark-import", templates[i], &count);
        changes_expect(test, count == 1 && strstr(text_terminated(mutant), "./build/compiler benchmark-import\n") != NULL, "the mutation replaces benchmark-import' command", text_c(templates[i]));
        ChangesTest mutated = {
            .quiet = true,
        };
        changes_test_workflow(&mutated, mutant, root);
        changes_expect(test, mutated.failures != 0, "the workflow's checks refuse a benchmark's command that runs nothing", text_c(templates[i]));
        ChangesSteps steps = changes_split_steps(mutant);
        const ChangesStep* step = changes_find_step(&steps, text_c("Benchmark-the-import-path"));
        TextList commands = { 0 };
        if (step != NULL)
        {
            changes_step_commands(step->body, &commands);
        }
        changes_expect(test, step != NULL && !list_contains(&commands, text_c("import")), "the mutated step runs no benchmark-import", text_c(templates[i]));
    }
    // And the step's script replaced: the command in an `env:` value, or folded into an `echo`'s arguments.
    const char* scripts[] = {
        "        env:\n          NOTE: |\n            ./build/compiler benchmark-import\n        run: echo \"benchmark disabled\"\n",
        "        run: >-\n          echo benchmark-disabled\n          ./build/compiler benchmark-import\n",
    };
    for (uint32_t i = 0; i < sizeof(scripts) / sizeof(scripts[0]); i += 1)
    {
        Text mutant = changes_replace_run(workflow, "      - name: Benchmark the import path\n", "./build/compiler benchmark-import", scripts[i]);
        changes_expect(test, mutant.length != 0, "the mutation replaces benchmark-import' step's script", text_c(scripts[i]));
        ChangesTest mutated = {
            .quiet = true,
        };
        changes_test_workflow(&mutated, mutant.length != 0 ? mutant : workflow, root);
        changes_expect(test, mutant.length != 0 && mutated.failures != 0, "the workflow's checks refuse a benchmark that only a YAML value spells", text_c(scripts[i]));
    }
}

// Each benchmark's alternatives must name a source that exists, and each unit must be a file: a pattern that names
// nothing selects nothing.
static void changes_test_sources(ChangesTest* test, const char* root)
{
    const char* directory = path_join(root, text_c("src/buster/compiler"));
    DIR* listing = opendir(directory);
    TextList sources = { 0 };
    if (listing != NULL)
    {
        struct dirent* entry = readdir(listing);
        while (entry != NULL)
        {
            Text name = text_c(entry->d_name);
            if (name.length > 2 && memcmp(name.data + name.length - 2, ".c", 2) == 0)
            {
                list_append(&sources, text_c(text_terminated(text_concat(text_c("src/buster/compiler/"), name))));
            }
            entry = readdir(listing);
        }
        closedir(listing);
    }
    changes_expect(test, sources.count > 10, "the sources", text_c(directory));
    for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        const char* name = changes_benchmarks[i].name;
        const char* unit = changes_benchmarks[i].unit;
        const char* patterns = changes_benchmarks[i].sources;
        if (unit != NULL)
        {
            const char* started = changes_benchmarks[i].started;
            changes_expect(test, regular_file(path_join(root, text_concat(text_c(BUSTER_CHANGES_UNITS), text_c(unit)))), "a benchmark's unit", text_c(unit));
            changes_expect(test, started == NULL || regular_file(path_join(root, text_concat(text_c(BUSTER_CHANGES_UNITS), text_c(started != NULL ? started : "")))), "the program that a benchmark starts",
                           text_c(started != NULL ? started : ""));
        }
        else
        {
            const char* start = patterns;
            while (*start != 0)
            {
                const char* end = strchr(start, '|');
                size_t length = end != NULL ? (size_t)(end - start) : strlen(start);
                Text alternative = {
                    .data = start,
                    .length = length,
                };
                bool found = changes_files_match("src/buster/compiler/", text_terminated(alternative), "\\.c", &sources);
                changes_expect(test, found, text_concat(text_c(name), text_c(": an alternative names a source")).data, alternative);
                start += length + (end != NULL ? 1 : 0);
            }
        }
    }
}

// The steps' split, names, commands and gates on a workflow written for them.
static void changes_test_split(ChangesTest* test)
{
    const char* workflow =
        "jobs:\n"
        "  test:\n"
        "    steps:\n"
        "      - name: Benchmark the C++ encoder's (fast) path\n"
        "        if: needs.changes.outputs.x86_64 != 'false' || needs.changes.outputs.code == 'false'\n"
        "        run: |\n"
        "          taskset -c 2 ./build/compiler benchmark-x86-encoder --only vector\n"
        "          ./build/compiler measure-x86-encoder\n"
        "      - uses: actions/checkout@v6\n"
        "        with:\n"
        "          path: x\n"
        "      - name: Benchmark the C++ encoder's (fast) path\n"
        "        run: echo again\n"
        "  # a comment at the jobs' level ends the step\n"
        "        trailing: not a step's\n";
    ChangesSteps steps = changes_split_steps(text_c(workflow));
    changes_expect(test, steps.count == 1, "one name, one step", (Text){ 0 });
    changes_expect(test, steps.count == 1 && text_equal_c(steps.items[0].name, "Benchmark-the-C-encoder-s-fast-path"), "a step's name as awk's gsub writes it", steps.count == 1 ? steps.items[0].name : (Text){ 0 });
    const char* body =
        "      - name: Benchmark the C++ encoder's (fast) path\n"
        "        if: needs.changes.outputs.x86_64 != 'false' || needs.changes.outputs.code == 'false'\n"
        "        run: |\n"
        "          taskset -c 2 ./build/compiler benchmark-x86-encoder --only vector\n"
        "          ./build/compiler measure-x86-encoder\n"
        "      - name: Benchmark the C++ encoder's (fast) path\n"
        "        run: echo again\n";
    changes_expect(test, steps.count == 1 && text_equal_c(steps.items[0].body, body), "a step's lines, both of its name's, to the next step or job", (Text){ 0 });
    TextList gates = { 0 };
    TextList commands = { 0 };
    if (steps.count == 1)
    {
        changes_step_gates(steps.items[0].body, &gates);
        changes_step_commands(steps.items[0].body, &commands);
    }
    changes_expect(test, gates.count == 1 && text_equal_c(gates.items[0], "x86_64"), "a gate's name with a digit, and not an == gate", (Text){ 0 });
    changes_expect(test, commands.count == 2 && text_equal_c(commands.items[0], "x86-encoder") && text_equal_c(commands.items[1], "x86-encoder"), "a step's commands", (Text){ 0 });
    // Commands at a line's start, after `run:` and `taskset -c`, and nothing that only spells one: a here-document's
    // body ends at its word alone after the block's indentation (and tabs, for `<<-`), not at one indented further.
    const char* lines =
        "      - name: Fixture\n"
        "        run: ./build/compiler benchmark-lanes\n"
        "        run: taskset -c \"$cpu\" ./build/compiler benchmark-import --seed 1\n"
        "        run: |\n"
        "          ./build/compiler measure-x86-encoder \\\n"
        "          # ./build/compiler benchmark-debug\n"
        "          echo \"./build/compiler benchmark-link\"\n"
        "          run_it ./build/compiler benchmark-floors\n"
        "          \"$compiler\" benchmark-bind\n"
        "          ./build/compiler benchmark-assembler-x\n"
        "          ./build/compiler benchmark-executable;\n"
        "          ./build/compiler benchmark-\n"
        "          cat <<'EOF'\n"
        "          ./build/compiler benchmark-debug\n"
        "          EOF\n"
        "          test \"$(tr ',' '\\n' <<< \"$cpus\" | wc -l)\" -ge 8\n"
        "          ./build/compiler measure-x86-model\n"
        "          cat <<'EOF'\n"
        "            EOF\n"
        "          ./build/compiler benchmark-import\n"
        "          EOF \n"
        "          ./build/compiler benchmark-import\n"
        "          EOF\n"
        "          ./build/compiler parallel <<-TESTS && cat << \"MORE\"\n"
        "          \t./build/compiler benchmark-link\n"
        "          \tTESTS\n"
        "          ./build/compiler benchmark-floors\n"
        "           MORE\n"
        "          \tMORE\n"
        "          ./build/compiler benchmark-debug\n"
        "          MORE\n"
        "\n"
        "          ./build/compiler benchmark-bind <<EOF\n"
        "          ./build/compiler benchmark-object-writer\n";
    TextList spelled = { 0 };
    changes_step_commands(text_c(lines), &spelled);
    const char* expected[] = { "lanes", "import", "x86-encoder", "assembler-x", "x86-model", "bind" };
    bool same = spelled.count == sizeof(expected) / sizeof(expected[0]);
    for (uint32_t i = 0; i < spelled.count && same; i += 1)
    {
        same = text_equal_c(spelled.items[i], expected[i]);
    }
    changes_expect(test, same, "the commands lines run, not those comments, strings, arguments and here-documents spell", (Text){ 0 });
    // A here-document outside a `run: |` block, whose lines the shell reads joined, never ends.
    const char* plain =
        "      - name: Fixture\n"
        "        run: cat <<EOF\n"
        "          EOF\n"
        "          ./build/compiler benchmark-debug\n";
    TextList unended = { 0 };
    changes_step_commands(text_c(plain), &unended);
    changes_expect(test, unended.count == 0, "a here-document outside a block runs to the step's end", (Text){ 0 });
    // Only the `run:` key's script runs: not another key's value, a nested `run:`, or the lines a folded block joins.
    const char* values =
        "      - name: Fixture\n"
        "        env:\n"
        "          NOTE: |\n"
        "            ./build/compiler benchmark-import\n"
        "          run: ./build/compiler benchmark-debug\n"
        "        with:\n"
        "          run: |\n"
        "            ./build/compiler benchmark-link\n"
        "        run: >-\n"
        "          echo benchmark-disabled\n"
        "          ./build/compiler benchmark-import\n"
        "        run: |2\n"
        "          ./build/compiler benchmark-bind\n"
        "        run: |\n"
        "\n"
        "          ./build/compiler benchmark-lanes\n"
        "        env:\n"
        "          NOTE: |\n"
        "            ./build/compiler benchmark-floors\n";
    // Lines in quotes that lines before them opened, or joined to the line before, are arguments, not commands.
    const char* quoted =
        "      - name: Fixture\n"
        "        run: |\n"
        "          echo \"\n"
        "          ./build/compiler benchmark-import\n"
        "          \"\n"
        "          echo 'it'\"'\"'s\n"
        "          ./build/compiler benchmark-debug\n"
        "          '\n"
        "          echo $'a\\'\n"
        "          ./build/compiler benchmark-link\n"
        "          '\n"
        "          x=`\n"
        "          ./build/compiler benchmark-floors\n"
        "          `\n"
        "          echo done \\\n"
        "          ./build/compiler benchmark-bind\n"
        "          echo \"a \\\" # b\"; echo it\\'s # don't\n"
        "          ./build/compiler benchmark-lanes\n"
        "          echo 'a\\\n"
        "          ./build/compiler benchmark-assembler\n"
        "          '\n"
        "          args=(\n"
        "            ./build/compiler benchmark-link\n"
        "          )\n"
        "          x=$( (\n"
        "          ./build/compiler benchmark-floors\n"
        "          ) )\n"
        "          f() { echo \"(\"; }; y=$((1 + (2)))\n"
        "          ./build/compiler benchmark-import\n";
    // A `case` pattern's `)` closes no parenthesis: the array after it must not seem to close it, so nothing after it
    // counts (#471's review).
    const char* patterns =
        "      - name: Fixture\n"
        "        run: |\n"
        "          ./build/compiler benchmark-lanes\n"
        "          case yes in\n"
        "            yes)\n"
        "              args=(\n"
        "                ./build/compiler benchmark-import\n"
        "              )\n"
        "              printf '%s\\n' \"${args[@]}\"\n"
        "              ;;\n"
        "          esac\n"
        "          ./build/compiler benchmark-debug\n";
    TextList cases = { 0 };
    changes_step_commands(text_c(patterns), &cases);
    changes_expect(test, cases.count == 1 && text_equal_c(cases.items[0], "lanes"), "nothing after a case pattern's unmatched parenthesis", (Text){ 0 });
    TextList arguments = { 0 };
    changes_step_commands(text_c(quoted), &arguments);
    changes_expect(test, arguments.count == 2 && text_equal_c(arguments.items[0], "lanes") && text_equal_c(arguments.items[1], "import"), "the lines the shell starts commands on, not quoted or joined ones", (Text){ 0 });
    TextList scripts = { 0 };
    changes_step_commands(text_c(values), &scripts);
    changes_expect(test, scripts.count == 1 && text_equal_c(scripts.items[0], "lanes"), "the run key's script alone, to the next key", (Text){ 0 });
    ChangesSteps none = changes_split_steps((Text){ .data = "", .length = 0 });
    changes_expect(test, none.count == 0, "an empty workflow has no steps", (Text){ 0 });
}

// The 9700X job runs only behind independent correctness on both hosted variants of this revision.
// Pull requests run the hosted plain builds alone; pushes to main and the periodic/manual runs add the sanitizer rows
// and the fuzz campaigns. The `evidence` job (src/buster/tools/ci/nightly.c) must succeed and admit the 9700X job; a
// nightly
// dispatch may skip its hosted rows only where that job found its commit's own earlier run had passed them (`reused`);
// and skip fuzzing only in the plain scope, as a pull request does. A pull request's 9700X job skips the native
// correctness step (#1272); every other run's runs it before the measurements. The hosted rows are the row
// workflow's jobs (`row`), which the test job calls for each row: its draws (every row's, #2924) check out
// the triggering revision, in every checkout of this repository there
// (a `ref` that doesn't follow a `repository`), such as the shards' sparse checkout of the vector draw's script and runtime (#2309).
// Changes to this policy must update its counterexamples below too.
static bool changes_hosted_policy(Text workflow, Text row)
{
    uint32_t job = 0;
    bool hosted_variants = false;
    bool hosted_vector = false;
    bool hosted_calls = false;
    bool shard_revision = false;
    bool other_revision = false;
    bool after_repository = false;
    bool native_needs = false;
    bool native_success = false;
    bool native_revision = false;
    // The native correctness step skips pull requests alone (#1272): its `if` comes right after its id.
    bool native_step = false;
    bool after_native_id = false;
    size_t offset = 0;
    Text line;
    while (text_next_line(workflow, &offset, &line))
    {
        if (text_equal_c(line, "  test:"))
        {
            job = 1;
        }
        else if (text_equal_c(line, "  benchmark-prepare:"))
        {
            job = 2;
        }
        else if (line.length > 2 && line.data[0] == ' ' && line.data[1] == ' ' && line.data[2] != ' ' && line.data[2] != '#')
        {
            job = 0;
        }
        hosted_variants |= job == 1 && text_equal_c(line, BUSTER_CHANGES_HOST_ARCHES);
        hosted_vector |= job == 1 && text_equal_c(line, BUSTER_CHANGES_VECTOR_ROWS);
        hosted_calls |= job == 1 && text_equal_c(line, "    uses: " BUSTER_CHANGES_ROW_WORKFLOW_USES);
        native_needs |= job == 2 && text_equal_c(line, "    needs: [changes, evidence, test, fuzz, prepare-zen5]");
        native_success |= job == 2 && text_equal_c(line, "    if: ${{ !cancelled() && github.repository_id == '1421805693' && (github.event_name != 'pull_request' || github.event.pull_request.draft == false) && needs.evidence.result == 'success' && needs.evidence.outputs.hardware == 'admit' && (needs.evidence.outputs.bundle == 'host' || needs.prepare-zen5.result == 'success') && ((needs.test.result == 'success' && (needs.fuzz.result == 'success' || ((github.event_name == 'pull_request' || (github.event_name == 'workflow_dispatch' && needs.evidence.outputs.scope == 'plain')) && needs.fuzz.result == 'skipped'))) || (github.event_name == 'workflow_dispatch' && needs.evidence.outputs.hosted == 'reused' && needs.test.result == 'skipped' && needs.fuzz.result == 'skipped')) }}");
        native_revision |= job == 2 && text_equal_c(line, "          ref: ${{ github.sha }}");
        const bool comment = line.length > 8 && memcmp(line.data, "        #", 9) == 0;
        native_step |= job == 2 && after_native_id && text_equal_c(line, "        if: steps.campaign_tree.outputs.prepare != 'false' && (github.event_name != 'pull_request')");
        after_native_id = job == 2 && (text_equal_c(line, "        id: native") || (after_native_id && comment));
    }
    offset = 0;
    job = 0;
    while (text_next_line(row, &offset, &line))
    {
        if (line.length > 2 && line.data[0] == ' ' && line.data[1] == ' ' && line.data[2] != ' ' && line.data[2] != '#')
        {
            job = text_equal_c(line, "  draw-1:") ? 2 : 0;
        }
        else if (line.length > 0 && line.data[0] != ' ' && line.data[0] != '#')
        {
            job = 0;
        }
        shard_revision |= job == 2 && text_equal_c(line, "          ref: ${{ github.sha }}");
        other_revision |= job != 0 && !after_repository && text_starts_with(line, "          ref: ") && !text_equal_c(line, "          ref: ${{ github.sha }}");
        after_repository = text_starts_with(line, "          repository: ");
    }
    return hosted_variants && hosted_vector && hosted_calls && shard_revision && !other_revision && native_needs && native_success && native_revision && native_step;
}

// The text with its first `before` from `from` on replaced by `after`, and whether there was one: a mutant for the
// policies' counterexamples.
static Text changes_mutant(Text text, const char* from, const char* before, const char* after, bool* found)
{
    const char* original = text_terminated(text);
    const char* section = from != NULL ? strstr(original, from) : original;
    const char* at = section != NULL ? strstr(section, before) : NULL;
    Text changed = text;
    *found = at != NULL;
    if (at != NULL)
    {
        const size_t prefix = (size_t)(at - original);
        const size_t suffix = prefix + strlen(before);
        changed = text_concat(text_concat((Text){ .data = text.data, .length = prefix }, text_c(after)),
                              (Text){ .data = text.data + suffix, .length = text.length - suffix });
    }
    return changed;
}

static void changes_test_hosted_policy(ChangesTest* test, Text workflow, Text row)
{
    changes_expect(test, changes_hosted_policy(workflow, row), "hosted policy: independent hosted checks gate the native job", (Text){ 0 });
    const char* source = text_terminated(workflow);
    changes_expect(test, strstr(source, "    types: [opened, reopened, synchronize, ready_for_review, converted_to_draft]") != NULL, "draft transitions trigger a fresh current-revision run", (Text){ 0 });
    changes_expect(test, strstr(source, "src/buster/tools/ci/qualification.c") != NULL && strstr(source, "PR_DRAFT: ${{ github.event_name == 'pull_request' && github.event.pull_request.draft == true }}") != NULL, "aggregate qualification uses the tested draft-aware policy", (Text){ 0 });
    static const struct
    {
        const char* before;
        const char* after;
    } row_mutants[] = {
        { "\n  draw-1:\n", "\n  tests:\n" },
    };
    for (uint32_t i = 0; i < sizeof(row_mutants) / sizeof(row_mutants[0]); i += 1)
    {
        bool found = false;
        Text changed = changes_mutant(row, NULL, row_mutants[i].before, row_mutants[i].after, &found);
        changes_expect(test, found && !changes_hosted_policy(workflow, changed), "hosted policy rejects a weakened hosted row", text_c(row_mutants[i].before));
    }
    static const struct
    {
        const char* before;
        const char* after;
    } mutants[] = {
        { "    uses: " BUSTER_CHANGES_ROW_WORKFLOW_USES, "    uses: ./.github/workflows/absent.yml" },
        { "        host_arch: [vector]", "        host_arch: [native]" },
        { "        host_arch: [vector]", "        host_arch: [native, vector]" },
        { "(github.event_name == 'pull_request' || needs.evidence.outputs.scope == 'plain') && '[\"none\"]'", "true && '[\"none\"]'" },
        { "(github.event_name == 'pull_request' || needs.evidence.outputs.scope == 'plain') && '[\"none\"]'", "(github.event_name != 'merge_group') && '[\"none\"]'" },
        { "|| '[\"none address thread memory\"]') }}", "|| '[\"none\"]') }}" },
        { "|| '[\"none address thread memory\"]') }}", "|| '[\"none address memory\"]') }}" },
        { "    needs: [changes, evidence, test, fuzz, prepare-zen5]", "    needs: changes" },
        { "    needs: [changes, evidence, test, fuzz, prepare-zen5]", "    needs: [changes, evidence, test]" },
        { "    needs: [changes, evidence, test, fuzz, prepare-zen5]", "    needs: [changes, test, fuzz]" },
        // The evidence job must succeed and admit; hosted rows are skipped only by its evidenced reuse, on a dispatch.
        { " && needs.evidence.result == 'success' && needs.evidence.outputs.hardware == 'admit'", " && needs.evidence.outputs.hardware == 'admit'" },
        { "needs.evidence.outputs.hardware == 'admit' &&", "needs.evidence.outputs.hardware != 'skip' &&" },
        { "github.event_name == 'workflow_dispatch' && needs.evidence.outputs.hosted == 'reused' && ", "" },
        { "needs.evidence.outputs.hosted == 'reused' && needs.test.result == 'skipped'", "needs.test.result == 'skipped'" },
        { "(github.event_name == 'workflow_dispatch' && needs.evidence.outputs.scope == 'plain')", "needs.evidence.outputs.scope == 'plain'" },
        { "needs.test.result == 'success'", "needs.test.result != 'failure'" },
        { " && (needs.fuzz.result == 'success' || ((github.event_name == 'pull_request' || (github.event_name == 'workflow_dispatch' && needs.evidence.outputs.scope == 'plain')) && needs.fuzz.result == 'skipped'))", "" },
        { "needs.fuzz.result == 'success'", "needs.fuzz.result != 'failure'" },
        { " && (github.event_name != 'pull_request' || github.event.pull_request.draft == false)", "" },
        { "github.event.pull_request.draft == false", "github.event.pull_request.draft != true" },
        // Pull requests and plain-scope dispatches skip the fuzz campaigns; nothing else may.
        { "(github.event_name == 'pull_request' || (github.event_name == 'workflow_dispatch' && needs.evidence.outputs.scope == 'plain')) && needs.fuzz.result == 'skipped'", "needs.fuzz.result == 'skipped'" },
        // A new campaign runs native correctness; only sealed preparation may reuse it.
        { "        if: steps.campaign_tree.outputs.prepare != 'false' && (github.event_name != 'pull_request')", "        if: github.event_name == 'push'" },
        { "        if: steps.campaign_tree.outputs.prepare != 'false' && (github.event_name != 'pull_request')", "        if: false" },
    };
    const char* original = text_terminated(workflow);
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        const char* found = strstr(original, mutants[i].before);
        Text changed = workflow;
        if (found != NULL)
        {
            const size_t prefix = (size_t)(found - original);
            const size_t suffix = prefix + strlen(mutants[i].before);
            changed = text_concat(text_concat((Text){ .data = workflow.data, .length = prefix }, text_c(mutants[i].after)),
                                  (Text){ .data = workflow.data + suffix, .length = workflow.length - suffix });
        }
        changes_expect(test, found != NULL && !changes_hosted_policy(changed, row), "hosted policy rejects a weakened gate", text_c(mutants[i].before));
    }
    // Each job's first checkout, until the next job: the row's shards, and the 9700X job; and the shards' own
    // checkout after the one-file checkout of the vector draw's script.
    static const struct
    {
        bool row;
        const char* job;
    } jobs[] = {
        { true, "\n  draw-1:\n" },
        { true, "\n      - name: Check out triggering commit\n        if: env.BUSTER_SHARD != ''\n" },
        { false, "\n  benchmark-prepare:\n" },
    };
    for (uint32_t i = 0; i < sizeof(jobs) / sizeof(jobs[0]); i += 1)
    {
        bool found = false;
        Text changed = changes_mutant(jobs[i].row ? row : workflow, jobs[i].job, "          ref: ${{ github.sha }}", "          ref: main", &found);
        const bool valid = jobs[i].row ? changes_hosted_policy(workflow, changed) : changes_hosted_policy(changed, row);
        changes_expect(test, found && !valid, "hosted policy rejects a different tested revision", text_c(jobs[i].job));
    }
}

// A job's complete source, without its following job. These policy checks use the repository's YAML spelling,
// as the hosted/merge-queue checks do; they never evaluate arbitrary workflow expressions.
static Text changes_campaign_job(Text workflow, const char* name)
{
    Text result = { 0 };
    Text key = text_concat(text_concat(text_c("  "), text_c(name)), text_c(":"));
    size_t offset = 0;
    size_t begin = 0;
    size_t line_start = 0;
    bool inside = false;
    Text line;
    while (text_next_line(workflow, &offset, &line))
    {
        const bool job = line.length > 2 && line.data[0] == ' ' && line.data[1] == ' ' && line.data[2] != ' ' && line.data[2] != '#';
        if (inside && job)
        {
            result = (Text){ .data = workflow.data + begin, .length = line_start - begin };
            inside = false;
        }
        if (text_equal(line, key))
        {
            begin = line_start;
            inside = true;
        }
        line_start = offset;
    }
    if (inside)
    {
        result = (Text){ .data = workflow.data + begin, .length = workflow.length - begin };
    }
    return result;
}

// Whether each job's `name:` line is another one. The nightly's reader, which also reads each candidate's run in the merge queue, takes no run in
// which two jobs have one name, and two skipped jobs have it by the same line (#6964 fell out of the queue over that).
static bool changes_job_names_differ(Text workflow)
{
    TextList names = { 0 };
    bool differ = true;
    size_t offset = 0;
    Text line;
    while (text_next_line(workflow, &offset, &line))
    {
        if (text_starts_with(line, "    name: "))
        {
            differ = differ && !list_contains(&names, line);
            list_append(&names, line);
        }
    }
    return differ && names.count != 0;
}

static bool changes_campaign_policy(Text workflow, Text inventory)
{
    const Text prepare = changes_campaign_job(workflow, "benchmark-prepare");
    const Text blocks = changes_campaign_job(workflow, "benchmark-blocks");
    const Text sealed = changes_campaign_job(workflow, "idle-blocks");
    const Text aggregate = changes_campaign_job(workflow, "benchmarks");
    const char* preparation = text_terminated(prepare);
    const char* execution = text_terminated(blocks);
    const char* idle = text_terminated(sealed);
    const char* coverage = text_terminated(aggregate);
    bool valid = prepare.length != 0 && blocks.length != 0 && sealed.length != 0 && aggregate.length != 0;
    valid = valid && strstr(preparation, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-worker.c -o \"$RUNNER_TEMP/campaign-worker\"\n") != NULL;
    valid = valid && strstr(preparation, "          \"$RUNNER_TEMP/campaign-worker\" prepare-tree\n") != NULL && strstr(preparation, "          \"$RUNNER_TEMP/campaign-worker\" save\n") != NULL;
    valid = valid && strstr(preparation, "          mkdir -p \"$RUNNER_TEMP/campaign-step-bin\"\n") != NULL &&
            strstr(preparation, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-step.c -o \"$RUNNER_TEMP/campaign-step-bin/campaign-step\"\n") != NULL &&
            strstr(preparation, "          printf '%s\\n' \"$RUNNER_TEMP/campaign-step-bin\" >> \"$GITHUB_PATH\"\n") != NULL;
    valid = valid && strstr(preparation, "      BUSTER_CAMPAIGN_REQUEST: ${{ inputs.campaign_request }}\n") != NULL;
    valid = valid && strstr(preparation, "      BUSTER_NIGHTLY_REQUEST: ${{ inputs.request }}\n") != NULL;
    valid = valid && strstr(preparation, "      BUSTER_CAMPAIGN_NATIVE_MODE: ${{ needs.evidence.outputs.native == 'run' && 'full' || needs.evidence.outputs.native }}\n") != NULL;
    valid = valid && strstr(preparation, "          if [ -n \"${BUSTER_BUNDLE_RUNTIME_DIGEST:-}\" ]; then\n              export BUSTER_PRODUCT=\"$BUSTER_BENCHMARK_BUILDS\"\n          fi\n") != NULL;
    valid = valid && strstr(execution, "    needs: [changes, evidence, benchmark-prepare]\n") != NULL;
    valid = valid && strstr(execution, "    if: ${{ !cancelled() && needs.benchmark-prepare.result == 'success' && needs.benchmark-prepare.outputs.matrix != '' }}\n") != NULL;
    // A skipped matrix job has its unexpanded name, which mustn't begin as a block's does: the nightly takes such a job for one that failed.
    valid = valid && strstr(execution, "    name: ${{ matrix.name }}\n") != NULL && strstr(idle, "    name: ${{ matrix.idle_name }}\n") != NULL;
    valid = valid && changes_job_names_differ(workflow);
    // A block with nothing to measure: sealed by the preparation, handed on by a hosted job, and required by the collector as any other.
    valid = valid && strstr(preparation, "      matrix: ${{ steps.campaign_save.outputs.matrix }}\n      idle: ${{ steps.campaign_save.outputs.idle }}\n") != NULL;
    valid = valid && strstr(preparation, "        if: steps.campaign_save.outputs.idle != ''\n") != NULL;
    valid = valid && strstr(idle, "    runs-on: ubuntu-26.04\n") != NULL;
    valid = valid && strstr(idle, "    if: ${{ !cancelled() && needs.benchmark-prepare.result == 'success' && needs.benchmark-prepare.outputs.idle != '' }}\n") != NULL;
    valid = valid && strstr(idle, "      matrix: ${{ fromJSON(needs.benchmark-prepare.outputs.idle) }}\n") != NULL;
    valid = valid && strstr(idle, "        run: test -s \"$RUNNER_TEMP/campaign-idle/$BLOCK/state/blocks/$BLOCK/complete.json\"\n") != NULL;
    valid = valid && strstr(idle, "          name: campaign-block-${{ matrix.block }}-${{ github.run_attempt }}\n          path: ${{ runner.temp }}/campaign-idle/${{ matrix.block }}/\n") != NULL;
    valid = valid && strstr(idle, "continue-on-error:") == NULL;
    valid = valid && strstr(execution, "      max-parallel: 1\n") != NULL && strstr(execution, "      fail-fast: false\n") != NULL;
    valid = valid && strstr(execution, "      matrix: ${{ fromJSON(needs.benchmark-prepare.outputs.matrix) }}\n") != NULL;
    valid = valid && strstr(execution, "    timeout-minutes: ${{ matrix.minutes }}\n") != NULL;
    valid = valid && strstr(execution, "          JOB_MINUTES: ${{ matrix.minutes }}\n") != NULL;
    valid = valid && strstr(execution, "          BOUND=$((JOB_MINUTES + 5))\n") != NULL;
    valid = valid && strstr(execution, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-worker.c -o \"$RUNNER_TEMP/campaign-worker\"\n") != NULL;
    valid = valid && strstr(execution, "          \"$RUNNER_TEMP/campaign-worker\" begin \"$BUSTER_CAMPAIGN_BLOCK\"\n") != NULL;
    valid = valid && strstr(execution, "          mkdir -p \"$RUNNER_TEMP/campaign-step-bin\"\n") != NULL &&
            strstr(execution, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-step.c -o \"$RUNNER_TEMP/campaign-step-bin/campaign-step\"\n") != NULL &&
            strstr(execution, "          printf '%s\\n' \"$RUNNER_TEMP/campaign-step-bin\" >> \"$GITHUB_PATH\"\n") != NULL;
    valid = valid && strstr(execution, "        id: campaign_finish\n        if: always()\n") != NULL;
    valid = valid && strstr(execution, "              \"$RUNNER_TEMP/campaign-worker\" finish \"$BUSTER_CAMPAIGN_BLOCK\" \"$BUSTER_CAMPAIGN_OUTCOMES\"\n") != NULL;
    valid = valid && strstr(execution, "          if [ \"$BUSTER_CAMPAIGN_CHECKOUT\" = success ]; then\n") != NULL;
    valid = valid && strstr(coverage, "    runs-on: ubuntu-26.04\n") != NULL;
    valid = valid && strstr(coverage, "    needs: [changes, evidence, benchmark-prepare, benchmark-blocks, idle-blocks]\n") != NULL;
    valid = valid && strstr(coverage, "      BUSTER_CAMPAIGN_BLOCKS_RESULT: ${{ needs.benchmark-blocks.result == 'skipped' && needs.benchmark-prepare.outputs.matrix == '' && 'success' || needs.benchmark-blocks.result }}\n") != NULL;
    valid = valid && strstr(coverage, "      BUSTER_CAMPAIGN_IDLE_RESULT: ${{ needs.idle-blocks.result == 'skipped' && needs.benchmark-prepare.outputs.idle == '' && 'success' || needs.idle-blocks.result }}\n") != NULL;
    valid = valid && strstr(coverage, "          pattern: campaign-*\n") != NULL;
    valid = valid && strstr(coverage, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-worker.c -o \"$RUNNER_TEMP/campaign-worker\"\n") != NULL;
    valid = valid && strstr(coverage, "          \"$RUNNER_TEMP/campaign-worker\" collect \"$RUNNER_TEMP/campaign-evidence\"\n") != NULL;
    valid = valid && strstr(text_terminated(workflow), "          RECORD_HARDWARE_PROTOCOL: campaign\n") != NULL;
    // Qualification compares the persisted campaign's binaries even when preparation is reused. Its artifacts
    // stay in this job's temporary directory, outside the scratch directory campaign-step gives the command.
    const ChangesSteps preparation_steps = changes_split_steps(prepare);
    const ChangesStep* download = changes_find_step(&preparation_steps, text_c("Download-the-successfully-prepared-measurement-bundle"));
    const ChangesStep* install = changes_find_step(&preparation_steps, text_c("Verify-the-bundle-before-executing-any-of-its-programs"));
    const ChangesStep* capture = changes_find_step(&preparation_steps, text_c("Capture-hosted-and-host-built-compiler-behavior-under-the-existing-lock"));
    const ChangesStep* upload = changes_find_step(&preparation_steps, text_c("Preserve-complete-or-interrupted-bundle-qualification-evidence"));
    const ChangesStep* cleanup = changes_find_step(&preparation_steps, text_c("Remove-this-job-s-installed-measurement-bundle"));
    const char* download_body = download != NULL ? text_terminated(download->body) : "";
    const char* install_body = install != NULL ? text_terminated(install->body) : "";
    const char* capture_body = capture != NULL ? text_terminated(capture->body) : "";
    const char* upload_body = upload != NULL ? text_terminated(upload->body) : "";
    const char* cleanup_body = cleanup != NULL ? text_terminated(cleanup->body) : "";
    const char* bundle_report = text_terminated(changes_campaign_job(workflow, "zen5-bundle-report"));
    valid = valid && strstr(preparation, "      bundle_capture_digest: ${{ steps.zen5_capture.outputs.capture_digest }}\n") != NULL;
    valid = valid && strstr(download_body, "        if: needs.evidence.outputs.bundle == 'qualify' || (env.BUSTER_CAMPAIGN_BUNDLE == 'yes' && steps.campaign_tree.outputs.prepare != 'false')\n        timeout-minutes: 4\n") != NULL;
    valid = valid && strstr(download_body, "          ARTIFACT: ${{ needs.prepare-zen5.outputs.artifact }}\n") != NULL;
    valid = valid && strstr(download_body, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/zen5-bundle.c -o \"$RUNNER_TEMP/zen5-bundle\"\n") != NULL;
    valid = valid && strstr(download_body, "          \"$RUNNER_TEMP/zen5-bundle\" download \"$ARTIFACT\" \"$RUNNER_TEMP/zen5-download\"\n") != NULL;
    valid = valid && strstr(download_body, "continue-on-error:") == NULL;
    valid = valid && download != NULL && install != NULL && download < install;
    valid = valid && strstr(install_body, "          DIGEST: ${{ needs.prepare-zen5.outputs.digest }}\n          IDENTITY_DIGEST: ${{ needs.prepare-zen5.outputs.identity_digest }}\n") != NULL;
    valid = valid && strstr(install_body, "          BUSTER_BUNDLE_ATTEMPT: ${{ needs.prepare-zen5.outputs.producer_attempt }}\n") != NULL;
    valid = valid && strstr(install_body, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/zen5-bundle.c -o \"$RUNNER_TEMP/zen5-bundle\"\n") != NULL;
    valid = valid && strstr(install_body, "              \"$RUNNER_TEMP/zen5-bundle\" install-runtime \"${arguments[@]}\" \"$BUSTER_CAMPAIGN_TREE\" \"$BUSTER_CAMPAIGN_DIRECTORY/bundle-runtime\"\n") != NULL;
    valid = valid && strstr(install_body, "              \"$RUNNER_TEMP/zen5-bundle\" install \"${arguments[@]}\"\n") != NULL;
    valid = valid && strstr(install_body, "continue-on-error:") == NULL;
    valid = valid && strstr(install_body, "campaign-step") == NULL;
    valid = valid && strstr(capture_body, "        if: needs.evidence.outputs.bundle == 'qualify'\n") != NULL;
    valid = valid && strstr(capture_body, "        shell: campaign-step {0}\n") != NULL;
    valid = valid && strstr(capture_body, "          BUNDLE: ${{ steps.zen5_install.outputs.installed }}\n") != NULL;
    valid = valid && strstr(capture_body, "          CAPTURE: ${{ runner.temp }}/zen5-qualification-record\n") != NULL;
    valid = valid && strstr(capture_body, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/zen5-qualify.c -o \"$RUNNER_TEMP/zen5-qualify\"\n") != NULL;
    valid = valid && strstr(capture_body, "          \"$RUNNER_TEMP/zen5-qualify\" capture \"$BUNDLE\" \"$CAPTURE\"\n") != NULL;
    valid = valid && strstr(upload_body, "          path: ${{ runner.temp }}/zen5-qualification-record/\n") != NULL;
    valid = valid && strstr(cleanup_body, "        if: ${{ always() && needs.evidence.outputs.bundle != 'host' }}\n") != NULL;
    valid = valid && strstr(cleanup_body, "        run: rm -rf -- \"$RUNNER_TEMP/zen5-installed\" \"$RUNNER_TEMP/zen5-download\"\n") != NULL;
    valid = valid && strstr(bundle_report, "    needs: [benchmark-prepare, prepare-zen5]\n") != NULL;
    valid = valid && strstr(bundle_report, "          BUSTER_QUALIFICATION_DIGEST: ${{ needs.benchmark-prepare.outputs.bundle_capture_digest }}\n") != NULL;
    const Text policy_job = changes_campaign_job(workflow, "policy");
    const char* smoke = text_terminated(policy_job);
    valid = valid && policy_job.length != 0 &&
            strstr(smoke, "      - name: Build the campaign step supervisor for PATH resolution\n") != NULL &&
            strstr(smoke, "          mkdir -p \"$RUNNER_TEMP/campaign-step-bin\"\n") != NULL &&
            strstr(smoke, "          cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-step.c -o \"$RUNNER_TEMP/campaign-step-bin/campaign-step\"\n") != NULL &&
            strstr(smoke, "          printf '%s\\n' \"$RUNNER_TEMP/campaign-step-bin\" >> \"$GITHUB_PATH\"\n") != NULL &&
            strstr(smoke, "      - name: Exercise the campaign step supervisor through a workflow shell\n") != NULL &&
            strstr(smoke, "        shell: campaign-step {0}\n") != NULL &&
            strstr(smoke, "          BUSTER_CAMPAIGN_TREE: ${{ github.workspace }}\n") != NULL &&
            strstr(smoke, "          BUSTER_CAMPAIGN_DIRECTORY: ${{ runner.temp }}/campaign-step-smoke\n") != NULL;
    valid = valid && strstr(text_terminated(workflow), "shell: ./src/buster/tools/ci/campaign-step") == NULL;
    TextList early = { 0 };
    changes_step_commands(prepare, &early);
    valid = valid && early.count == 0;

    const ChangesSteps steps = changes_split_steps(blocks);
    size_t offset = 0;
    uint32_t cases = 0;
    uint32_t previous_case = 0;
    TextList groups = { 0 };
    Text line;
    while (valid && text_next_line(inventory, &offset, &line))
    {
        if (line.length != 0 && line.data[0] != '#')
        {
            Text fields[4] = { 0 };
            uint32_t fields_count = 0;
            size_t start = 0;
            for (size_t i = 0; i <= line.length && fields_count < 4; i += 1)
            {
                if (i == line.length || line.data[i] == '\t')
                {
                    fields[fields_count] = (Text){ .data = line.data + start, .length = i - start };
                    fields_count += 1;
                    start = i + 1;
                }
            }
            cases += 1;
            const bool id_format = fields[2].length == 4 && fields[2].data[0] == 'c' && fields[2].data[1] >= '0' && fields[2].data[1] <= '9' &&
                                   fields[2].data[2] >= '0' && fields[2].data[2] <= '9' && fields[2].data[3] >= '0' && fields[2].data[3] <= '9';
            const uint32_t case_number = id_format ? (uint32_t)(fields[2].data[1] - '0') * 100u + (uint32_t)(fields[2].data[2] - '0') * 10u + (uint32_t)(fields[2].data[3] - '0') : 0;
            valid = fields_count == 4 && start == line.length + 1 && id_format && case_number > previous_case && fields[0].length != 0 && fields[1].length != 0 && fields[3].length != 0;
            previous_case = case_number;
            if (!list_contains(&groups, fields[0]))
            {
                list_append(&groups, fields[0]);
            }
            const Text step_name = changes_step_name(text_concat(text_c("      - name: "), fields[3]));
            const ChangesStep* step = changes_find_step(&steps, step_name);
            const char* body = step != NULL ? text_terminated(step->body) : "";
            const char* identity = text_concat(text_concat(text_c("          BUSTER_CAMPAIGN_CASE: "), fields[2]), text_c("\n")).data;
            const char* id = text_concat(text_concat(text_c("        id: "), fields[2]), text_c("\n")).data;
            const char* guard = text_concat(text_concat(text_c("        if: ${{ steps.campaign_begin.outputs.run == 'true' && matrix.block == '"), fields[0]), text_c("' && (")).data;
            const char* case_at = strstr(body, identity);
            valid = valid && step != NULL && case_at != NULL && strstr(case_at + strlen(identity), identity) == NULL;
            valid = valid && strstr(body, id) != NULL && strstr(body, guard) != NULL;
            valid = valid && strstr(body, "        shell: campaign-step {0}\n") != NULL;
            valid = valid && strstr(body, "        continue-on-error:") == NULL;
            // The preparation asks whether the case has something to measure by the very condition of its step.
            const char* const guard_at = strstr(body, guard);
            const char* const condition = guard_at != NULL ? guard_at + strlen(guard) : "";
            const char* const condition_end = strstr(condition, ") }}\n");
            const Text asked = { .data = condition, .length = condition_end != NULL ? (size_t)(condition_end - condition) : 0 };
            const Text question = text_concat(text_concat(text_c("          BUSTER_CAMPAIGN_CASE_"), fields[2]), text_c(": ${{ "));
            valid = valid && asked.length != 0 && strstr(preparation, text_terminated(text_concat(text_concat(question, asked), text_c(" }}\n")))) != NULL;
        }
    }
    uint32_t assigned = 0;
    for (uint32_t i = 0; i < steps.count; i += 1)
    {
        assigned += strstr(text_terminated(steps.items[i].body), "          BUSTER_CAMPAIGN_CASE:") != NULL ? 1 : 0;
    }
    // The generated programs (#5638) run in the snapshot's wavefront block alone, after its evidence is kept.
    const char* const generated = strstr(execution, "      - name: Compare generated programs with clang and gcc\n");
    const char* const retained = strstr(execution, "      - name: Retain the block attempt and raw observations\n");
    valid = valid && generated != NULL && retained != NULL && retained < generated;
    valid = valid && strstr(generated, "        if: ${{ !cancelled() && inputs.purpose == 'snapshot' && matrix.block == 'wavefront' && steps.campaign_begin.outcome == 'success' && steps.campaign_finish.outcome == 'success' }}\n") != NULL;
    valid = valid && strstr(generated, "        shell: campaign-step {0}\n        run: ./build/wf_gates --only gen\n") != NULL && strstr(generated, "continue-on-error:") == NULL;
    // The full inventory is deliberately explicit: adding or removing a case updates this contract and its review.
    valid = valid && cases == 9 && assigned == cases && groups.count == 4;
    return valid;
}

static void changes_test_campaign_policy(ChangesTest* test, Text workflow, const char* root)
{
    Text inventory = { 0 };
    const bool readable = read_file(path_join(root, text_c("src/buster/tools/ci/campaign-inventory.tsv")), &inventory);
    changes_expect(test, readable && changes_campaign_policy(workflow, inventory), "campaign policy: every declared case in one bounded job, hosted complete-set verification", (Text){ 0 });
    static const struct
    {
        const char* before;
        const char* after;
    } mutants[] = {
        { "      BUSTER_CAMPAIGN_NATIVE_MODE: ${{ needs.evidence.outputs.native == 'run' && 'full' || needs.evidence.outputs.native }}\n", "      BUSTER_CAMPAIGN_NATIVE_MODE: smoke\n" },
        { "          if [ -n \"${BUSTER_BUNDLE_RUNTIME_DIGEST:-}\" ]; then\n              export BUSTER_PRODUCT=", "          if true; then\n              export BUSTER_PRODUCT=" },
        { "      max-parallel: 1\n", "      max-parallel: 10\n" },
        { "      fail-fast: false\n", "      fail-fast: true\n" },
        { "    timeout-minutes: ${{ matrix.minutes }}\n", "    timeout-minutes: 25\n" },
        { "          BOUND=$((JOB_MINUTES + 5))\n", "          BOUND=1\n" },
        { "    if: ${{ !cancelled() && needs.benchmark-prepare.result == 'success' && needs.benchmark-prepare.outputs.matrix != '' }}\n", "    if: always()\n" },
        { "    if: ${{ !cancelled() && needs.benchmark-prepare.result == 'success' && needs.benchmark-prepare.outputs.idle != '' }}\n", "    if: always()\n" },
        { "    name: ${{ matrix.name }}\n    needs: [changes", "    name: Native measurement block (${{ matrix.block }})\n    needs: [changes" },
        { "    name: ${{ matrix.idle_name }}\n    needs: [benchmark-prepare]\n", "    name: Native measurement block (${{ matrix.block }})\n    needs: [benchmark-prepare]\n" },
        { "    name: ${{ matrix.idle_name }}\n    needs: [benchmark-prepare]\n", "    name: ${{ matrix.name }}\n    needs: [benchmark-prepare]\n" },
        { "    name: Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\n", "    name: ${{ matrix.name }}\n" },
        { "          BUSTER_CAMPAIGN_CASE_c020: ${{ env.MEASURE == 'all' || contains(env.MEASURE, ',import,') }}\n", "" },
        { "          BUSTER_CAMPAIGN_CASE_c030: ${{ env.MEASURE == 'all' || contains(env.MEASURE, ',wavefront,') }}\n", "          BUSTER_CAMPAIGN_CASE_c030: ${{ contains(env.MEASURE, ',wavefront,') }}\n" },
        { "matrix.block == 'object' && (needs.changes.outputs.foreign != 'false') }}\n", "matrix.block == 'object' && (env.MEASURE == 'all') }}\n" },
        { "        run: test -s \"$RUNNER_TEMP/campaign-idle/$BLOCK/state/blocks/$BLOCK/complete.json\"\n", "        run: true\n" },
        { "needs.idle-blocks.result == 'skipped' && needs.benchmark-prepare.outputs.idle == '' && 'success'", "needs.idle-blocks.result == 'skipped' && 'success'" },
        { "needs.benchmark-blocks.result == 'skipped' && needs.benchmark-prepare.outputs.matrix == '' && 'success'", "needs.benchmark-blocks.result == 'skipped' && 'success'" },
        { "steps.campaign_begin.outputs.run == 'true' && matrix.block == 'machine'", "matrix.block == 'machine'" },
        { "          BUSTER_CAMPAIGN_CASE: c013\n", "          BUSTER_CAMPAIGN_CASE: c020\n" },
        { "        id: c013\n", "        id: c013\n        continue-on-error: true\n" },
        { "        shell: campaign-step {0}\n        run: |\n          cpu=\"$(awk", "        shell: bash\n        run: |\n          cpu=\"$(awk" },
        { "        run: ./build/wf_gates --only gen\n", "        run: true\n" },
        { " && steps.campaign_begin.outcome == 'success' && steps.campaign_finish", " && steps.campaign_finish" },
        { "inputs.purpose == 'snapshot' && matrix.block == 'wavefront' && steps", "false && steps" },
        { "        timeout-minutes: 3\n        shell: campaign-step {0}\n        run: ./build/wf_gates --only gen\n", "        continue-on-error: true\n        shell: campaign-step {0}\n        run: ./build/wf_gates --only gen\n" },
        { "        id: campaign_finish\n        if: always()\n", "        id: campaign_finish\n        if: success()\n" },
        { "          if [ \"$BUSTER_CAMPAIGN_CHECKOUT\" = success ]; then\n", "          if true; then\n" },
        { "    needs: [changes, evidence, benchmark-prepare, benchmark-blocks, idle-blocks]\n", "    needs: [changes, evidence, benchmark-prepare, benchmark-blocks]\n" },
        { "          pattern: campaign-*\n", "          pattern: campaign-*-${{ github.run_attempt }}\n" },
        { "          \"$RUNNER_TEMP/campaign-worker\" collect \"$RUNNER_TEMP/campaign-evidence\"\n", "          true\n" },
        { "          RECORD_HARDWARE_PROTOCOL: campaign\n", "          RECORD_HARDWARE_PROTOCOL: single\n" },
        { "      bundle_capture_digest: ${{ steps.zen5_capture.outputs.capture_digest }}\n", "" },
        { "      - name: Download the successfully prepared measurement bundle\n        if: needs.evidence.outputs.bundle == 'qualify' || (env.BUSTER_CAMPAIGN_BUNDLE == 'yes' && steps.campaign_tree.outputs.prepare != 'false')\n        timeout-minutes: 4\n", "      - name: Download the successfully prepared measurement bundle\n        if: needs.evidence.outputs.bundle == 'qualify' || (env.BUSTER_CAMPAIGN_BUNDLE == 'yes' && steps.campaign_tree.outputs.prepare != 'false')\n" },
        { "          ARTIFACT: ${{ needs.prepare-zen5.outputs.artifact }}\n", "          ARTIFACT: other-run\n" },
        { "          IDENTITY_DIGEST: ${{ needs.prepare-zen5.outputs.identity_digest }}\n", "          IDENTITY_DIGEST: other-run\n" },
        { "              \"$RUNNER_TEMP/zen5-bundle\" install-runtime", "              \"$RUNNER_TEMP/zen5-bundle\" install" },
        { "              \"$RUNNER_TEMP/zen5-bundle\" install-runtime", "        shell: campaign-step {0}\n              \"$RUNNER_TEMP/zen5-bundle\" install-runtime" },
        { "      - name: Capture hosted and host-built compiler behavior under the existing lock\n        if: needs.evidence.outputs.bundle == 'qualify'\n", "      - name: Capture hosted and host-built compiler behavior under the existing lock\n        if: needs.evidence.outputs.bundle == 'qualify' && steps.campaign_tree.outputs.prepare != 'false'\n" },
        { "        shell: campaign-step {0}\n        run: |\n          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/zen5-qualify.c", "        shell: bash\n        run: |\n          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/zen5-qualify.c" },
        { "          CAPTURE: ${{ runner.temp }}/zen5-qualification-record\n", "          CAPTURE: ${{ runner.temp }}/campaign-capture\n" },
        { "          \"$RUNNER_TEMP/zen5-qualify\" capture \"$BUNDLE\" \"$CAPTURE\"\n", "          \"$RUNNER_TEMP/zen5-qualify\" capture \"$BUNDLE\" \"$RUNNER_TEMP/zen5-qualification-record\"\n" },
        { "          path: ${{ runner.temp }}/zen5-qualification-record/\n", "          path: ${{ runner.temp }}/campaign-capture/\n" },
        { "      - name: Remove this job's installed measurement bundle\n", "      - name: Removed bundle cleanup\n" },
        { "    needs: [benchmark-prepare, prepare-zen5]\n", "    needs: [benchmarks, prepare-zen5]\n" },
        { "          BUSTER_QUALIFICATION_DIGEST: ${{ needs.benchmark-prepare.outputs.bundle_capture_digest }}\n", "          BUSTER_QUALIFICATION_DIGEST: ${{ needs.benchmarks.outputs.bundle_capture_digest }}\n" },
        { "          printf '%s\\n' \"$RUNNER_TEMP/campaign-step-bin\" >> \"$GITHUB_PATH\"\n", "          true\n" },
        { "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-step.c -o \"$RUNNER_TEMP/campaign-step-bin/campaign-step\"\n", "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/campaign-step.c -o src/buster/tools/ci/campaign-step\n" },
    };
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        const Text changed = changes_mutant(workflow, "\n  benchmark-prepare:\n", mutants[i].before, mutants[i].after, &found);
        changes_expect(test, found && !changes_campaign_policy(changed, inventory), "campaign policy rejects incomplete, unbounded or unverified execution", text_c(mutants[i].before));
    }
    static const struct
    {
        const char* before;
        const char* after;
    } smoke_mutants[] = {
        { "        shell: campaign-step {0}\n", "        shell: bash\n" },
        { "          printf '%s\\n' \"$RUNNER_TEMP/campaign-step-bin\" >> \"$GITHUB_PATH\"\n", "          true\n" },
    };
    for (uint32_t i = 0; i < sizeof(smoke_mutants) / sizeof(smoke_mutants[0]); i += 1)
    {
        bool found = false;
        const Text changed = changes_mutant(workflow, "\n  policy:\n", smoke_mutants[i].before, smoke_mutants[i].after, &found);
        changes_expect(test, found && !changes_campaign_policy(changed, inventory), "campaign policy rejects an unexercised campaign shell smoke", text_c(smoke_mutants[i].before));
    }
}

// Every main revision is tested before it lands, by the merge queue (#1430), and a push to main runs nothing: the owner's
// decision of 10 November, which replaces #1271's run of every push. So the workflow has no push trigger. Every
// merge-queue candidate, documentation alone included, runs the full contract: its trigger is `checks_requested` for
// main with no path filter, its concurrency group its own run's (the queue builds several at once), its selector the
// merge-group profile with its auxiliary workflows' calls, and the required aggregate waits for them and reads its
// coverage step, which checks the candidate's jobs one by one. The workflow must consume a full scope without reducing
// the matrix or suppressing fuzzing.
// This pins the repository's YAML spelling, as the hosted policy does; it is not a general YAML evaluator.
static bool changes_main_policy(Text workflow)
{
    static const struct
    {
        uint32_t job;
        const char* line;
    } required[] = {
        { 0, "  group: buster-fast-9700x-${{ github.event.pull_request.number || (github.event_name == 'merge_group' && format('queue-{0}', github.run_id)) || (github.event_name == 'workflow_dispatch' && format('campaign-{0}', github.run_id)) || (github.event_name == 'schedule' && 'schedule') || github.ref }}" },
        { 0, "  cancel-in-progress: ${{ github.event_name == 'pull_request' }}" },
        { 5, "    if: github.event_name == 'pull_request' || github.event_name == 'push' || github.event_name == 'merge_group' || (github.event_name == 'workflow_dispatch' && inputs.purpose == 'backlog')" },
        { 5, "          if [ \"$GITHUB_EVENT_NAME\" = merge_group ]; then" },
        { 5, "              \"$RUNNER_TEMP/changes\" --event merge_group --files \"$RUNNER_TEMP/files\" --base-root \"$RUNNER_TEMP/base\" --workflow \"$workflow\" --output \"$GITHUB_OUTPUT\"" },
        { 5, "              git log -1 --format=%B \"$(git rev-parse --quiet --verify HEAD^2 || git rev-parse HEAD)\" > \"$RUNNER_TEMP/message\"" },
        { 5, "              \"$RUNNER_TEMP/changes\" --measured \"$RUNNER_TEMP/message\" --files \"$RUNNER_TEMP/files\" --base-commit \"$(git rev-parse HEAD^1)\" --tree \"$(git rev-parse 'HEAD^{tree}')\" --receipt \"$RUNNER_TEMP/record\"" },
        { 5, "              if [ -s \"$RUNNER_TEMP/record\" ]; then" },
        { 5, "                  git -C \"$RUNNER_TEMP/performance\" merge-base --is-ancestor \"$record\" origin/main" },
        { 5, "                  \"$RUNNER_TEMP/receipt\" check \"$RUNNER_TEMP/performance/$path\" --base-commit \"$(git rev-parse HEAD^1)\" --base-tree \"$(git rev-parse 'HEAD^1^{tree}')\" --tree \"$(git rev-parse 'HEAD^{tree}')\"" },
        { 6, "        if: ${{ github.event_name == 'merge_group' }}" },
        { 6, "          \"$RUNNER_TEMP/receipt\" queue \"$RUNNER_TEMP/steps.tsv\" --files \"$RUNNER_TEMP/files\" --base-commit \"$(git rev-parse HEAD^1)\"" },
        { 5, "      auxiliary: ${{ steps.files.outputs.auxiliary }}" },
        { 6, "    if: ${{ always() && needs.evidence.outputs.retired != 'true' && !(github.event_name == 'workflow_dispatch' && (inputs.purpose == 'backlog' || inputs.purpose == 'snapshot')) && !(github.event_name == 'push' && needs.evidence.outputs.hardware_reason == 'deferred') && !(github.event_name == 'pull_request' && contains(github.event.pull_request.labels.*.name, 'hotfix')) }}" },
        { 6, "    name: Integration qualification" },
        { 6, "      actions: read" },
        { 6, "        if: github.event_name == 'merge_group'" },
        { 6, "          sparse-checkout: ${{ github.event_name != 'merge_group' && '/src/buster/tools/ci/qualification.c' || '' }}" },
        { 6, "          cc -std=c17 -O0 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly-worker.c -o \"$RUNNER_TEMP/nightly-worker\"" },
        { 6, "          \"$RUNNER_TEMP/nightly-worker\" coverage \"$RUNNER_TEMP/coverage\"" },
        { 6, "          COVERAGE_RESULT: ${{ steps.coverage.outcome }}" },
        { 6, "          AUXILIARY: ${{ needs.changes.outputs.auxiliary }}" },
        { 6, "    needs: [changes, evidence, glue, analyze, performance, policy, test, wavefront, hosts, fuzz, benchmarks, auxiliary-build]" },
        { 6, "          WAVEFRONT_RESULT: ${{ needs.wavefront.result }}" },
        { 6, "          HOSTS_RESULT: ${{ needs.hosts.result }}" },
        { 6, "          GLUE_RESULT: ${{ needs.glue.result }}" },
        { 6, "          GLUE_SELECTED: ${{ needs.changes.outputs.glue }}" },
        { 6, "          ANALYZER_RESULT: ${{ needs.analyze.result }}" },
        { 6, "          PERFORMANCE_RESULT: ${{ needs.performance.result }}" },
        { 6, "          PERFORMANCE_SELECTED: ${{ needs.changes.outputs.performance }}" },
        { 11, "    name: Clang Static Analyzer" },
        { 11, "    if: github.event_name == 'pull_request' || github.event_name == 'merge_group'" },
        { 11, "    runs-on: ubuntu-26.04" },
        { 11, "          ref: ${{ github.sha }}" },
        // The CI glue's fixtures run on candidates, and on pull requests that change their inputs (#5464), beside the
        // rows, which don't wait for them (#2658); the aggregate requires them where the selector names them
        // (src/buster/tools/ci/qualification.c's qualification_evidence).
        { 3, "    name: CI glue fixtures" },
        { 3, "    if: ${{ !cancelled() && ((github.event_name == 'pull_request' && needs.changes.outputs.glue != 'false') || github.event_name == 'merge_group') }}" },
        { 5, "      glue: ${{ steps.files.outputs.glue }}" },
        // The performance readers' one job (#5464), where the selector names it or no selector ran (every run but a
        // pull request's and a backlog dispatch's); the aggregate and a candidate's coverage require it.
        { 12, "    name: First-party performance readers" },
        { 12, "    needs: [changes]" },
        { 12, "    if: ${{ !cancelled() && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.performance != 'false')) }}" },
        { 12, "          ref: ${{ github.sha }}" },
        // The auxiliary workflow by its job (7 build), whose job draws AVX-512 runners (drawn.yml, #2924) and grants
        // the draws' job reads.
        { 7, "    uses: ./.github/workflows/build.yml" },
        { 7, "    if: ${{ !cancelled() && github.event_name == 'merge_group' && needs.policy.result == 'success' && needs.changes.result == 'success' && contains(needs.changes.outputs.auxiliary, ',build,') }}" },
        { 7, "    needs: [changes, policy]" },
        { 7, "      actions: read" },
        { 15, "    name: prepare-hosted-tools # the inventory's and the rerun's name for it" },
        { 15, "    if: github.repository_id == '1421805693' && (github.event_name == 'pull_request' || github.event_name == 'merge_group')" },
        { 15, "    uses: ./.github/workflows/prepare-hosted-tools.yml" },
        { 4, "    needs: [changes, evidence]" },
        { 4, "    if: ${{ !cancelled() && github.event_name != 'pull_request' && github.event_name != 'merge_group' && github.repository_id == '1421805693' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) }}" },
        { 4, "    uses: ./.github/workflows/prepare-hosted-tools.yml" },
        { 1, "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]" },
        { 1, "    uses: " BUSTER_CHANGES_ROW_WORKFLOW_USES },
        { 1, "      hosted-tools: ${{ needs.prepare-early.outputs.artifact-name || needs.prepare-hosted-tools.outputs.artifact-name }}" },
        { 1, "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) && ((github.event_name != 'pull_request' && github.event_name != 'merge_group') || needs.policy.result == 'success') }}" },
        { 1, "      fail-fast: ${{ github.event_name == 'pull_request' || github.event_name == 'merge_group' }}" },
        { 1, BUSTER_CHANGES_HOST_ARCHES },
        { 1, BUSTER_CHANGES_VECTOR_ROWS },
        { 1, "        optimization: [3]" },
        // The fuzz items draw AVX-512 runners (#2924): drawn.yml's `fuzz` row, whose two items fl1 and fw1 run the
        // linker and Wavefront fuzzers (changes_drawn_policy keeps them, and their fail-fast, in that file; #4616, #5468).
        { 2, "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]" },
        { 2, "      hosted-tools: ${{ needs.prepare-early.outputs.artifact-name || needs.prepare-hosted-tools.outputs.artifact-name }}" },
        { 2, "    uses: ./.github/workflows/drawn.yml" },
        { 2, "      row: fuzz" },
        { 2, "      actions: read" },

        { 2, "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && (github.event_name != 'merge_group' || needs.policy.result == 'success') && github.event_name != 'pull_request' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && needs.evidence.outputs.scope == 'full' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) }}" },
        // The wavefront gates draw an AVX-512 runner too (#5466): drawn.yml's `wavefront` row, wherever the hosted rows
        // run (the test job's condition), with the preparation's wavefront bundle, which it asks for.
        { 13, "    name: Wavefront gates" },
        { 13, "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]" },
        { 13, "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) && ((github.event_name != 'pull_request' && github.event_name != 'merge_group') || needs.policy.result == 'success') }}" },
        { 13, "    uses: ./.github/workflows/drawn.yml" },
        { 13, "      row: wavefront" },
        { 13, "      actions: read" },
        { 13, "      hosted-tools: ${{ needs.prepare-early.outputs.artifact-name || needs.prepare-hosted-tools.outputs.artifact-name }}" },
        { 13, "      wavefront-inputs: ${{ needs.prepare-early.outputs.wavefront-artifact-name || needs.prepare-hosted-tools.outputs.wavefront-artifact-name }}" },
        // Its MSan and TSan items (#5467) wherever the test job runs the sanitizer configurations: the same condition.
        { 13, "      configurations: ${{ (github.event_name == 'pull_request' || needs.evidence.outputs.scope == 'plain') && 'wavefront' || 'wavefront memory thread' }}" },
        // Other hosts (#6270, #5672): hosts.yml runs the AVX2 (v3) wavefront gates on any ubuntu-26.04 runner without
        // drawing an AVX-512 machine, wherever the hosted rows and wavefront gates run but on pull requests: the merge
        // queue's candidate is the first to run them.
        { 14, "    name: Other hosts" },
        { 14, "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]" },
        { 14, "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && github.event_name != 'pull_request' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) && (github.event_name != 'merge_group' || needs.policy.result == 'success') }}" },
        { 14, "    uses: ./.github/workflows/hosts.yml" },
        { 14, "      hosted-tools: ${{ needs.prepare-early.outputs.artifact-name || needs.prepare-hosted-tools.outputs.artifact-name }}" },
        { 14, "      wavefront-inputs: ${{ needs.prepare-early.outputs.wavefront-artifact-name || needs.prepare-hosted-tools.outputs.wavefront-artifact-name }}" },
        // The gates of m1 and t1 and the campaign of fw1 for AVX2, under the wavefront job's condition for m1 and t1.
        { 14, "      items: ${{ needs.evidence.outputs.scope == 'plain' && '[\"v3-1\", \"v3-2\", \"v3-6\"]' || '[\"v3-1\", \"v3-2\", \"v3-3\", \"v3-4\", \"v3-5\", \"v3-6\"]' }}" },
        { 4, "      wavefront: true" },
    };
    bool seen[sizeof(required) / sizeof(required[0])] = { false };
    bool valid = true;
    bool push = false;
    bool queue = false;
    uint32_t pushes = 0;
    uint32_t queues = 0;
    uint32_t queue_types = 0;
    uint32_t queue_branches = 0;
    uint32_t section = 0;
    uint32_t job = 3;
    size_t offset = 0;
    Text line;
    while (text_next_line(workflow, &offset, &line))
    {
        size_t indent = 0;
        while (indent < line.length && line.data[indent] == ' ')
        {
            indent += 1;
        }
        if (indent != line.length && line.data[indent] != '#')
        {
            if (indent == 0)
            {
                section = text_equal_c(line, "on:") ? 1 : text_equal_c(line, "concurrency:") ? 2 : text_equal_c(line, "jobs:") ? 3 : 0;
                push = false;
                queue = false;
                job = 3;
            }
            else if (section == 1 && indent == 2)
            {
                push = text_equal_c(line, "  push:");
                pushes += push;
                queue = text_equal_c(line, "  merge_group:");
                queues += queue;
            }
            else if (section == 1 && queue)
            {
                // A merge-queue candidate for main: the one event type, and no path or other filter.
                const bool types = text_equal_c(line, "    types: [checks_requested]");
                const bool branch = text_equal_c(line, "    branches: [main]");
                queue_types += types;
                queue_branches += branch;
                valid = valid && (types || branch);
            }
            else if (section == 3 && indent == 2)
            {
                job = text_equal_c(line, "  test:") ? 1 : text_equal_c(line, "  fuzz:") ? 2 : text_equal_c(line, "  prepare-hosted-tools:") ? 4 : text_equal_c(line, "  changes:") ? 5 : text_equal_c(line, "  qualification:") ? 6 : text_equal_c(line, "  auxiliary-build:") ? 7 : text_equal_c(line, "  analyze:") ? 11 : text_equal_c(line, "  performance:") ? 12 : 3;
                job = text_equal_c(line, "  wavefront:") ? 13 : text_equal_c(line, "  hosts:") ? 14 : text_equal_c(line, "  prepare-early:") ? 15 : job;
            }
            const uint32_t current = section == 2 ? 0 : section == 3 ? job : 3;
            // A pull request's and a candidate's preparation starts with the run: every gate waits for it, so a job in front of it is time
            // that all of them take. The others' waits until the evidence job says that anything is needed.
            valid = valid && !(current == 15 && text_starts_with(line, "    needs:"));
            for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
            {
                seen[i] |= current == required[i].job && text_equal_c(line, required[i].line);
            }
        }
    }
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && seen[i];
    }
    return valid && pushes == 0 && queues == 1 && queue_types == 1 && queue_branches == 1;
}

// The hotfix entry (.github/workflows/hotfix.yml, #1430): a pull request labeled `hotfix` gets the required aggregate's
// context reported as passed, so that it can enter the merge queue without waiting for its own rows. It must run for that
// label on a pull request alone: never for a merge-queue candidate, a push or another event, whose aggregate is the
// gate, and never under the context's name for another label (a skipped job's check run keeps its expression's name, or
// evaluates it to the other one). This pins the file's spelling, as the main policy does.
#define BUSTER_CHANGES_HOTFIX_WORKFLOW ".github/workflows/hotfix.yml"
static bool changes_hotfix_policy(Text hotfix)
{
    static const char* const required[] = {
        "permissions: {}",
        "    name: ${{ github.event.label.name == 'hotfix' && 'Integration qualification' || 'Hotfix entry (another label)' }}",
        "    if: github.event.label.name == 'hotfix'",
    };
    bool seen[sizeof(required) / sizeof(required[0])] = { false };
    bool valid = true;
    uint32_t section = 0;
    uint32_t triggers = 0;
    uint32_t types = 0;
    uint32_t jobs = 0;
    size_t offset = 0;
    Text line;
    while (text_next_line(hotfix, &offset, &line))
    {
        size_t indent = 0;
        while (indent < line.length && line.data[indent] == ' ')
        {
            indent += 1;
        }
        if (indent != line.length && line.data[indent] != '#')
        {
            if (indent == 0)
            {
                section = text_equal_c(line, "on:") ? 1 : text_equal_c(line, "jobs:") ? 2 : 0;
            }
            else if (section == 1 && indent == 2)
            {
                // One trigger: a pull request's label.
                triggers += 1;
                valid = valid && text_equal_c(line, "  pull_request:");
            }
            else if (section == 1)
            {
                types += 1;
                valid = valid && text_equal_c(line, "    types: [labeled]");
            }
            else if (section == 2 && indent == 2)
            {
                jobs += 1;
            }
            for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
            {
                seen[i] |= text_equal_c(line, required[i]);
            }
        }
    }
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && seen[i];
    }
    return valid && triggers == 1 && types == 1 && jobs == 1;
}

static void changes_test_hotfix_policy(ChangesTest* test, Text hotfix)
{
    changes_expect(test, changes_hotfix_policy(hotfix), "hotfix policy: a pull request's hotfix label alone reports the aggregate's context", (Text){ 0 });
    static const struct
    {
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { "  pull_request:\n", "  merge_group:\n    types: [checks_requested]\n  pull_request:\n", "a hotfix context for a merge-queue candidate" },
        { "  pull_request:\n", "  push:\n    branches: [main]\n  pull_request:\n", "a hotfix context for a push" },
        { "    types: [labeled]", "    types: [labeled, synchronize]", "a hotfix context on every push to a pull request" },
        { "    types: [labeled]\n", "", "a hotfix context on every pull request event" },
        { "    if: github.event.label.name == 'hotfix'\n", "", "a hotfix context for any label" },
        { "    if: github.event.label.name == 'hotfix'", "    if: github.event.label.name != ''", "a hotfix context for another label" },
        { "    name: ${{ github.event.label.name == 'hotfix' && 'Integration qualification' || 'Hotfix entry (another label)' }}", "    name: Integration qualification", "the context's name for a skipped job" },
        { "permissions: {}", "permissions: write-all", "a hotfix entry with write access" },
        { "jobs:\n", "jobs:\n  other:\n    runs-on: ubuntu-26.04\n    steps:\n      - run: true\n", "a second job in the hotfix entry" },
    };
    const char* original = text_terminated(hotfix);
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        const char* found = strstr(original, mutants[i].before);
        Text changed = { 0 };
        if (found != NULL)
        {
            const size_t start = (size_t)(found - original);
            changed = text_concat(text_concat((Text){ .data = original, .length = start }, text_c(mutants[i].after)), text_c(found + strlen(mutants[i].before)));
        }
        changes_expect(test, found != NULL && !changes_hotfix_policy(changed), "hotfix policy rejects a wider hotfix entry", text_c(mutants[i].name));
    }
}

// The queue's check of what was measured, with each fault planted once.
static void changes_test_measured(ChangesTest* test)
{
#define BUSTER_CHANGES_BASE "0123456789abcdef0123456789abcdef01234567"
#define BUSTER_CHANGES_TREE "89abcdef0123456789abcdef0123456789abcdef"
#define BUSTER_CHANGES_PAIR "Move the files\n\nMeasured-Base: " BUSTER_CHANGES_BASE "\nMeasured-Tree: " BUSTER_CHANGES_TREE "\n"
#define BUSTER_CHANGES_RECORD BUSTER_CHANGES_TREE " docs/measurements/move-6269_2026.1"
#define BUSTER_CHANGES_BOTH BUSTER_CHANGES_PAIR "Measured-Receipt: " BUSTER_CHANGES_RECORD "\n"
    static const char other[] = "76543210fedcba9876543210fedcba9876543210";
    static const struct
    {
        bool needs;
        const char* message;
        const char* base;
        const char* tree;
        bool passes;
        const char* name;
    } cases[] = {
        { true, BUSTER_CHANGES_BOTH, BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, true, "the candidate that was measured" },
        { true, BUSTER_CHANGES_BOTH, BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, true, "one that only renames, with its lines" },
        { true, BUSTER_CHANGES_BOTH, other, BUSTER_CHANGES_TREE, false, "another base, with the same tree" },
        { true, BUSTER_CHANGES_BOTH, BUSTER_CHANGES_BASE, other, false, "another tree" },
        { true, BUSTER_CHANGES_BOTH, BUSTER_CHANGES_TREE, BUSTER_CHANGES_BASE, false, "base and tree swapped" },
        { true, "Rename functions\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a change that only renames, without the lines" },
        { true, "", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "an empty message" },
        { true, "Measured-Tree: " BUSTER_CHANGES_TREE "\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "no base" },
        { true, "Measured-Base: " BUSTER_CHANGES_BASE "\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "no tree" },
        { true, BUSTER_CHANGES_BOTH "Measured-Base: " BUSTER_CHANGES_BASE "\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "two bases" },
        { true, BUSTER_CHANGES_BOTH "Measured-Tree: 76543210fedcba9876543210fedcba9876543210\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "two trees" },
        { true, "Measured-Base: 0123456789ab\nMeasured-Tree: " BUSTER_CHANGES_TREE "\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a base that is cut short" },
        { true, "Measured-Base: " BUSTER_CHANGES_BASE "\nMeasured-Tree:\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a tree without a value" },
        { true, " Measured-Base: " BUSTER_CHANGES_BASE "\nMeasured-Tree: " BUSTER_CHANGES_TREE "\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a line that is quoted" },
        { true, "Measured-Base: 0123\nMeasured-Tree: 89ab\n", "0123", "89ab", false, "hashes that are cut short on both sides" },
        { true, BUSTER_CHANGES_PAIR, BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "no receipt" },
        { true, BUSTER_CHANGES_BOTH "Measured-Receipt: " BUSTER_CHANGES_RECORD "\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "two receipts" },
        { true, BUSTER_CHANGES_PAIR "Measured-Receipt: main docs/measurements/move\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a receipt of a branch, which can change" },
        { true, BUSTER_CHANGES_PAIR "Measured-Receipt: " BUSTER_CHANGES_TREE " docs/measurements/\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a receipt without a record" },
        { true, BUSTER_CHANGES_PAIR "Measured-Receipt: " BUSTER_CHANGES_TREE " docs/measurements/../x\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a receipt outside of the records" },
        { true, BUSTER_CHANGES_PAIR "Measured-Receipt: " BUSTER_CHANGES_TREE " docs/measurements/a;b\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, false, "a record whose name a shell reads" },
        { false, "Fix a bug\n", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, true, "a candidate that moves nothing" },
        { false, "", BUSTER_CHANGES_BASE, BUSTER_CHANGES_TREE, true, "one without a message" },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        Text receipt = { 0 };
        const bool passes = changes_unmeasured(cases[i].needs, text_c(cases[i].message), text_c(cases[i].base), text_c(cases[i].tree), &receipt) == NULL;
        changes_expect(test, passes == cases[i].passes && (!passes || text_equal(receipt, text_c(cases[i].needs ? BUSTER_CHANGES_RECORD : ""))), "the queue's candidate against what was measured", text_c(cases[i].name));
    }
    // Which candidates need a receipt. Without its lines each of these is refused, and with them it passes.
    const char* const repository = moves_test_repository();
    changes_expect(test, repository != NULL, "a repository for the cases of moves.h", (Text){ 0 });
    changes_expect(test, moves_test_staged(), "where a list's line `staged` counts", (Text){ 0 });
    for (uint32_t i = 0; i < BUSTER_MOVES_CASES && repository != NULL; i += 1)
    {
        const char* const files = moves_test_files(repository, &moves_cases[i]);
        bool one = false;
        const char* const need = files != NULL ? moves_test_need(repository, files, &one) : "its files can't be made";
        Text receipt = { 0 };
        const bool refused = changes_unmeasured(need != NULL, text_c("Move it\n"), text_c(BUSTER_CHANGES_BASE), text_c(BUSTER_CHANGES_TREE), &receipt) != NULL;
        const bool passes = changes_unmeasured(need != NULL, text_c(BUSTER_CHANGES_BOTH), text_c(BUSTER_CHANGES_BASE), text_c(BUSTER_CHANGES_TREE), &receipt) == NULL;
        changes_expect(test, moves_test_answer(&moves_cases[i], need) && one && refused == (moves_cases[i].need != NULL) && passes, "whether a candidate needs a receipt", text_c(moves_cases[i].what));
    }
    if (repository != NULL)
    {
        const char* const nowhere = moves_need(repository, "nowhere", NULL, "");
        changes_expect(test, nowhere != NULL && strstr(nowhere, "the base's lists") != NULL, "a base that isn't there asks for a receipt", (Text){ 0 });
        changes_expect(test, system(moves_text("rm -rf '%s'", repository)) == 0, "the repository of moves.h's cases goes", (Text){ 0 });
    }
}

static void changes_test_main_policy(ChangesTest* test, Text workflow)
{
    changes_expect(test, changes_main_policy(workflow), "main policy: no push checks, unfiltered candidates, independent runs and full hosted coverage", (Text){ 0 });
    static const struct
    {
        const char* section;
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { "on:", "  pull_request:\n", "  push:\n    branches: [main]\n  pull_request:\n", "a main push trigger restored: a second run of every merge" },
        { "on:", "  pull_request:\n", "  push:\n  pull_request:\n", "an unfiltered push trigger" },
        { "  merge_group:", "    branches: [main]", "    branches: [main]\n    paths-ignore:\n      - 'docs/**'", "merge-queue documentation exclusion" },
        { "  merge_group:", "    branches: [main]", "    branches: [main]\n    paths:\n      - 'src/**'", "merge-queue source-only inclusion" },
        { "  merge_group:", "    branches: [main]", "    branches: [release]", "merge queue of another branch" },
        { "  merge_group:", "    types: [checks_requested]", "    types: [destroyed]", "merge queue without its checks" },
        { "  merge_group:", "  merge_group:\n    types: [checks_requested]\n    branches: [main]\n", "", "missing merge-queue trigger" },
        { "concurrency:", "  group: buster-fast-9700x-${{ github.event.pull_request.number || (github.event_name == 'merge_group' && format('queue-{0}', github.run_id)) || (github.event_name == 'workflow_dispatch' && format('campaign-{0}', github.run_id)) || (github.event_name == 'schedule' && 'schedule') || github.ref }}", "  group: buster-fast-9700x-${{ github.event.pull_request.number || (github.event_name == 'schedule' && 'schedule') || github.ref }}", "shared candidate pending slot" },
        { "concurrency:", " || (github.event_name == 'merge_group' && format('queue-{0}', github.run_id))", "", "candidates share one pending slot" },
        { "concurrency:", " || (github.event_name == 'workflow_dispatch' && format('campaign-{0}', github.run_id))", "", "distinct campaign requests share one replaceable pending slot" },
        { "  changes:", " || github.event_name == 'merge_group' || ", " || ", "a candidate skips the selector and its self-tests" },
        { "  changes:", "          if [ \"$GITHUB_EVENT_NAME\" = merge_group ]; then", "          if false; then", "a candidate decided by its change alone" },
        { "  changes:", "--event merge_group --files", "--event push --files", "a candidate decided as a push" },
        { "  changes:", "      auxiliary: ${{ steps.files.outputs.auxiliary }}\n", "", "a candidate's auxiliary list dropped" },
        { "  changes:", "--receipt \"$RUNNER_TEMP/record\"", "--receipt \"$RUNNER_TEMP/record\" || true", "a candidate that wasn't measured passes" },
        { "  changes:", "if [ -s \"$RUNNER_TEMP/record\" ]; then", "if false; then", "a candidate whose receipt nobody reads" },
        { "  changes:", "merge-base --is-ancestor \"$record\" origin/main", "merge-base --is-ancestor \"$record\" origin/main || true", "a receipt that isn't on main" },
        { "  changes:", "--base-tree \"$(git rev-parse 'HEAD^1^{tree}')\"", "--base-tree \"$(git rev-parse 'HEAD^2^{tree}')\"", "a receipt of another base" },
        { "  qualification:", "        if: ${{ github.event_name == 'merge_group' }}\n", "        if: false\n", "a candidate's steps unchecked" },
        { "  qualification:", "queue \"$RUNNER_TEMP/steps.tsv\" --files \"$RUNNER_TEMP/files\" --base-commit \"$(git rev-parse HEAD^1)\"", "queue \"$RUNNER_TEMP/steps.tsv\" --files \"$RUNNER_TEMP/files\" --base-commit \"$(git rev-parse HEAD^1)\" || true", "a candidate that skipped a step passes" },
        { "  qualification:", "--files \"$RUNNER_TEMP/files\" --base-commit \"$(git rev-parse HEAD^1)\"", "--files \"$RUNNER_TEMP/files\" --base-commit \"$(git rev-parse HEAD)\"", "a candidate whose lists of names are compared with its own" },
        { "  changes:", "--base-commit \"$(git rev-parse HEAD^1)\"", "--base-commit \"$(git rev-parse HEAD^2^1)\"", "a measured base that isn't the candidate's" },
        { "  changes:", "--quiet --verify HEAD^2 || git rev-parse HEAD)", "--quiet --verify HEAD^1 || git rev-parse HEAD)", "the message of another commit" },
        { "  auxiliary-build:", "contains(needs.changes.outputs.auxiliary, ',build,')", "false", "an auxiliary workflow never called" },
        { "  auxiliary-build:", "    uses: ./.github/workflows/build.yml", "    uses: ./.github/workflows/drawn.yml", "an auxiliary workflow called for another" },
        { "  auxiliary-build:", "github.event_name == 'merge_group' && ", "", "an auxiliary workflow called on every event" },
        { "  qualification:", ", benchmarks, auxiliary-build]", ", benchmarks]", "the aggregate doesn't wait for an auxiliary workflow" },
        { "  qualification:", "          AUXILIARY: ${{ needs.changes.outputs.auxiliary }}\n", "", "a candidate's auxiliary workflows unchecked" },
        { "  qualification:", ", glue, ", ", ", "the aggregate doesn't wait for the CI glue's fixtures" },
        { "  qualification:", "          GLUE_RESULT: ${{ needs.glue.result }}\n", "", "the aggregate ignores the CI glue's fixtures" },
        { "  qualification:", "          ANALYZER_RESULT: ${{ needs.analyze.result }}\n", "", "the aggregate ignores analysis" },
        { "  qualification:", "glue, analyze, performance, policy", "glue, performance, policy", "the aggregate does not await analysis" },
        { "  qualification:", "glue, analyze, performance, policy", "glue, analyze, policy", "the aggregate does not await the performance readers" },
        { "  qualification:", "          PERFORMANCE_RESULT: ${{ needs.performance.result }}\n", "", "the aggregate ignores the performance readers" },
        { "  qualification:", "          PERFORMANCE_SELECTED: ${{ needs.changes.outputs.performance }}\n", "", "the aggregate can't tell whether the readers were selected" },
        { "  qualification:", "          GLUE_SELECTED: ${{ needs.changes.outputs.glue }}\n", "", "the aggregate can't tell whether the glue was selected" },
        { "  glue:", " || github.event_name == 'merge_group') }}", ") }}", "a candidate skips the CI glue's fixtures" },
        { "  glue:", "(github.event_name == 'pull_request' && needs.changes.outputs.glue != 'false')", "github.event_name == 'push'", "a pull request skips the CI glue's fixtures whatever it changes" },
        { "  changes:", "      glue: ${{ steps.files.outputs.glue }}\n", "", "the glue selection dropped" },
        { "\n  performance:\n", "needs.changes.result == 'skipped' || ", "", "a run without the selector skips the performance readers" },
        { "\n  performance:\n", "needs.changes.outputs.performance != 'false'", "needs.changes.outputs.performance == 'true' && false", "the performance readers never run" },
        { "\n  performance:\n", "    needs: [changes]", "    needs: [changes, test]", "the performance readers wait for the rows" },
        { "  qualification:", " && !(github.event_name == 'pull_request' && contains(github.event.pull_request.labels.*.name, 'hotfix')) }}", " && !(github.event_name == 'pull_request' && contains(github.event.pull_request.labels.*.name, 'hotfix')) && github.event_name != 'merge_group' }}", "a candidate without the required aggregate" },
        { "  qualification:", " && !(github.event_name == 'pull_request' && contains(github.event.pull_request.labels.*.name, 'hotfix')) }}", " && !contains(github.event.pull_request.labels.*.name, 'hotfix') }}", "a hotfix label that could skip more than a pull request's aggregate" },
        { "  qualification:", "        if: github.event_name == 'merge_group'\n", "        if: false\n", "a candidate's coverage unchecked" },
        { "  qualification:", "          COVERAGE_RESULT: ${{ steps.coverage.outcome }}\n", "", "the aggregate ignores the candidate's coverage" },
        { "  qualification:", "      actions: read\n", "", "the coverage step can't read the run's jobs" },
        { "  qualification:", "github.event_name != 'merge_group' && '/src/buster/tools/ci/qualification.c' || ''", "'/src/buster/tools/ci/qualification.c'", "a candidate's checks without the sources that they build" },
        { "concurrency:", "  cancel-in-progress: ${{ github.event_name == 'pull_request' }}", "  cancel-in-progress: true", "main cancellation" },
        { "concurrency:", "  cancel-in-progress: ${{ github.event_name == 'pull_request' }}", "  cancel-in-progress: false", "lost PR cancellation" },
        { "  test:", "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) && ((github.event_name != 'pull_request' && github.event_name != 'merge_group') || needs.policy.result == 'success') }}", "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && needs.evidence.result == 'success' && needs.evidence.outputs.hardware == 'admit' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) && ((github.event_name != 'pull_request' && github.event_name != 'merge_group') || needs.policy.result == 'success') }}", "native reuse suppresses hosted tests" },
        { "  prepare-hosted-tools:", "needs.evidence.outputs.hosted == 'run'", "needs.evidence.outputs.hosted == 'reused'", "preparation excludes required hosted work" },
        { "  prepare-hosted-tools:", " && needs.evidence.outputs.hosted == 'run'", "", "a run that reuses its rows prepares, and its native bundle waits for that" },
        { "  prepare-early:", "    if: github.repository_id == '1421805693' && (github.event_name == 'pull_request' || github.event_name == 'merge_group')", "    if: github.repository_id == '1421805693'", "an early preparation on every run" },
        { "  prepare-early:", "(github.event_name == 'pull_request' || github.event_name == 'merge_group')", "github.event_name == 'pull_request'", "a candidate without its preparation" },
        { "  prepare-early:", "    if: github.repository_id", "    needs: [changes]\n    if: github.repository_id", "every gate waits for the preparation behind the selector" },
        { "  prepare-early:", "    name: prepare-hosted-tools #", "    name: prepare-early #", "the preparation under a name that the inventory doesn't know" },
        { "  prepare-hosted-tools:", "    uses: ./.github/workflows/prepare-hosted-tools.yml", "    uses: ./.github/workflows/absent.yml", "missing preparation implementation" },
        { "  test:", "(needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && ", "", "tests bypass preparation failure" },
        { "  test:", "(needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success')", "needs.prepare-hosted-tools.result != 'failure'", "tests accept skipped preparation" },
        { "  test:", "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]", "    needs: [changes, evidence, policy]", "tests omit preparation dependency" },
        { "  test:", "      fail-fast: ${{ github.event_name == 'pull_request' || github.event_name == 'merge_group' }}", "      fail-fast: true", "main matrix fail-fast" },
        { "  test:", " || github.event_name == 'merge_group' }}", " }}", "a candidate's rows don't fail fast" },
        { "  test:", "((github.event_name != 'pull_request' && github.event_name != 'merge_group') || needs.policy.result == 'success')", "(github.event_name != 'pull_request' || needs.policy.result == 'success')", "a candidate's tests don't wait for the policy job" },
        { "  fuzz:", " && (github.event_name != 'merge_group' || needs.policy.result == 'success')", "", "a candidate's fuzzing doesn't wait for the policy job" },
        { "  test:", "        host_arch: [vector]", "        host_arch: [native]", "the vector row replaced by the native one" },
        { "  test:", "|| '[\"none address thread memory\"]') }}", "|| '[\"none\"]') }}", "the vector sanitizer configurations dropped" },
        { "  test:", "|| '[\"none address thread memory\"]') }}", "|| '[\"none address thread\"]') }}", "the vector memory configuration dropped" },
        { "  test:", " || needs.evidence.outputs.scope == 'plain') && '[\"none\"]'", " || true) && '[\"none\"]'", "the vector sanitizer configurations never run" },
        { "  test:", "|| '[\"none address thread memory\"]') }}", "|| '[\"none thread memory\"]') }}", "missing address sanitizer" },
        { "  test:", "|| '[\"none address thread memory\"]') }}", "|| '[\"none address memory\"]') }}", "missing thread sanitizer" },
        { "  test:", "&& '[\"none\"]' ||", "&& '[\"address\"]' ||", "a pull request's row missing plain none" },
        { "  test:", "fromJSON((github.event_name == 'pull_request' || needs.evidence.outputs.scope == 'plain') && '[\"none\"]'", "fromJSON((github.event_name != 'schedule' || needs.evidence.outputs.scope == 'plain') && '[\"none\"]'", "push gets plain matrix" },
        { "  test:", "        optimization: [3]", "        optimization: [1]", "missing O3 optimization" },
        { "  test:", "    uses: " BUSTER_CHANGES_ROW_WORKFLOW_USES, "    uses: ./.github/workflows/absent.yml", "missing hosted row workflow" },
        { "  test:", "      hosted-tools: ${{ needs.prepare-early.outputs.artifact-name || needs.prepare-hosted-tools.outputs.artifact-name }}", "      hosted-tools: ''", "rows without the verified preparation" },
        { "  fuzz:", "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && (github.event_name != 'merge_group' || needs.policy.result == 'success') && github.event_name != 'pull_request' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && needs.evidence.outputs.scope == 'full' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) }}", "    if: ${{ !cancelled() && (needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && github.repository_id == '1421805693' && (github.event_name != 'merge_group' || needs.policy.result == 'success') && github.event_name != 'pull_request' && needs.evidence.result == 'success' && needs.evidence.outputs.hosted == 'run' && needs.evidence.outputs.hardware == 'admit' && (needs.changes.result == 'skipped' || (needs.changes.result == 'success' && needs.changes.outputs.code != 'false')) }}", "native reuse suppresses fuzzing" },
        { "  fuzz:", "(needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && ", "", "fuzzing bypasses preparation failure" },
        { "  fuzz:", "(needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success')", "needs.prepare-hosted-tools.result != 'failure'", "fuzzing accepts skipped preparation" },
        { "  fuzz:", "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]", "    needs: [changes, evidence, policy]", "fuzzing omits preparation dependency" },
        { "  fuzz:", "      row: fuzz", "      row: regressions", "the fuzz campaigns replaced by another drawn job" },
        { "  fuzz:", "    uses: ./.github/workflows/drawn.yml", "    uses: ./.github/workflows/absent.yml", "missing fuzz workflow" },
        { "  fuzz:", "      hosted-tools: ${{ needs.prepare-early.outputs.artifact-name || needs.prepare-hosted-tools.outputs.artifact-name }}", "      hosted-tools: ''", "fuzzing without the verified preparation" },
        { "  fuzz:", "      actions: read\n", "", "fuzz draws that can't read the run's jobs" },
        { "  auxiliary-build:", "      actions: read\n", "", "the build's regressions' draws that can't read the run's jobs" },
        { "\n  wavefront:\n", "      row: wavefront", "      row: fuzz", "the wavefront gates replaced by another drawn job" },
        { "\n  wavefront:\n", "    uses: ./.github/workflows/drawn.yml", "    uses: ./.github/workflows/absent.yml", "missing wavefront workflow" },
        { "\n  wavefront:\n", "(needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && ", "", "the wavefront gates bypass preparation failure" },
        { "\n  wavefront:\n", "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]", "    needs: [changes, evidence, policy]", "the wavefront gates omit the preparation dependency" },
        { "\n  wavefront:\n", " && ((github.event_name != 'pull_request' && github.event_name != 'merge_group') || needs.policy.result == 'success') }}", " && github.event_name != 'pull_request' }}", "a pull request skips the wavefront gates" },
        { "\n  wavefront:\n", "      wavefront-inputs: ${{ needs.prepare-early.outputs.wavefront-artifact-name || needs.prepare-hosted-tools.outputs.wavefront-artifact-name }}", "      wavefront-inputs: ''", "the wavefront gates without their bundle" },
        { "\n  wavefront:\n", "      actions: read\n", "", "wavefront draws that can't read the run's jobs" },
        { "\n  wavefront:\n", "&& 'wavefront' || 'wavefront memory thread' }}", "&& 'wavefront' || 'wavefront' }}", "a merge-queue candidate without the wavefront sanitizer items" },
        { "  prepare-hosted-tools:", "      wavefront: true", "      wavefront: false", "the preparation without the wavefront bundle" },
        { "  qualification:", "test, wavefront, hosts, fuzz", "test, hosts, fuzz", "the aggregate does not await the wavefront gates" },
        { "  qualification:", "          WAVEFRONT_RESULT: ${{ needs.wavefront.result }}\n", "", "the aggregate ignores the wavefront gates" },
        { "\n  hosts:\n", "    uses: ./.github/workflows/hosts.yml", "    uses: ./.github/workflows/absent.yml", "missing other hosts workflow" },
        { "\n  hosts:\n", "(needs.prepare-early.result == 'success' || needs.prepare-hosted-tools.result == 'success') && ", "", "other hosts bypass preparation failure" },
        { "\n  hosts:\n", "    needs: [changes, evidence, policy, prepare-early, prepare-hosted-tools]", "    needs: [changes, evidence, policy]", "other hosts omit the preparation dependency" },
        { "\n  hosts:\n", " && github.event_name != 'pull_request' && ", " && ", "a pull request waits for other hosts" },
        { "\n  hosts:\n", " && github.event_name != 'pull_request' && ", " && github.event_name != 'merge_group' && ", "a merge-queue candidate skips other hosts" },
        { "\n  hosts:\n", " && (github.event_name != 'merge_group' || needs.policy.result == 'success') }}", " }}", "a merge-queue candidate's other hosts bypass the policy" },
        { "\n  hosts:\n", "      wavefront-inputs: ${{ needs.prepare-early.outputs.wavefront-artifact-name || needs.prepare-hosted-tools.outputs.wavefront-artifact-name }}", "      wavefront-inputs: ''", "other hosts without their bundle" },
        { "\n  hosts:\n", ", \"v3-3\", \"v3-4\", \"v3-5\", \"v3-6\"]' }}", ", \"v3-6\"]' }}", "a merge-queue candidate without the AVX2 sanitizer items" },
        { "\n  hosts:\n", ", \"v3-5\", \"v3-6\"]' }}", ", \"v3-6\"]' }}", "a merge-queue candidate without the AVX2 fuzzer" },
        { "\n  hosts:\n", "needs.evidence.outputs.scope == 'plain' && '[\"v3-1\"", "true && '[\"v3-1\"", "the AVX2 sanitizer items never run" },
        { "  qualification:", "test, wavefront, hosts, fuzz", "test, wavefront, fuzz", "the aggregate does not await other hosts" },
        { "  qualification:", "          HOSTS_RESULT: ${{ needs.hosts.result }}\n", "", "the aggregate ignores other hosts" },
    };
    const char* original = text_terminated(workflow);
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        const char* section = strstr(original, mutants[i].section);
        const char* found = section != NULL ? strstr(section, mutants[i].before) : NULL;
        Text changed = workflow;
        if (found != NULL)
        {
            const size_t prefix = (size_t)(found - original);
            const size_t suffix = prefix + strlen(mutants[i].before);
            changed = text_concat(text_concat((Text){ .data = workflow.data, .length = prefix }, text_c(mutants[i].after)),
                                  (Text){ .data = workflow.data + suffix, .length = workflow.length - suffix });
        }
        changes_expect(test, found != NULL && !changes_main_policy(changed), "main policy rejects lost or reduced post-merge coverage", text_c(mutants[i].name));
    }
}

static const char changes_vector_product_wait[] =
    "\n      - name: Wait for the vector configuration's product\n        id: product\n        if: env.BUSTER_SHARD != '' && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER != '1'\n        uses: ./.github/actions/vector-runtime\n";

static const char changes_vector_product_download[] =
    "\n      - name: Download the vector configuration's product\n        if: env.BUSTER_SHARD != '' && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER != '1'\n        uses: ./.github/actions/download-artifact-retry\n";

// The hosted rows' workflow, which the test job calls for each row (#2032; docs/ci.md, "Shared row products"). Both its
// jobs take the row's settings from the workflow's environment and check out the triggering commit with the verified
// hosted inputs. A native row's shards build their own compiler (the x86-64 rows, whose portable compiler one job built
// for their shards, are gone with the scalar host, #2924). A vector configuration's item 1 builds,
// checks ownership, packs and publishes its product under a name with the attempt and the SHA-256, and its other items
// wait for it (`vector-draw.c product`), download it by name and verify its SHA-256 before installation
// (#2033). Nothing comes from a cache or another run. This pins the repository's YAML spelling, as the other policies
// do; it is not a general YAML evaluator.
static bool changes_row_policy(Text row)
{
    static const struct
    {
        uint32_t job;
        const char* line;
    } required[] = {
        { 0, "  workflow_call:" },
        { 0, "  BUSTER_HOST_ARCH: ${{ inputs.host_arch }}" },
        { 0, "  BUSTER_SANITIZER: ${{ inputs.sanitizer }}" },
        { 0, "  BUSTER_SANITIZER_OPTIMIZATION: ${{ inputs.optimization }}" },
        { 2, "    if: ${{ !cancelled() }}" },
        { 2, "      fail-fast: ${{ github.event_name == 'pull_request' || github.event_name == 'merge_group' }}" },
        { 2, "          ref: ${{ github.sha }}" },
        { 2, "          artifact-name: ${{ inputs.hosted-tools }}" },
        { 2, "        if: env.BUSTER_SHARD != '' && (inputs.host_arch == 'native' || env.BUSTER_VECTOR_BUILDER == '1')" },
        { 2, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/feedback.c -o \"$RUNNER_TEMP/feedback\"" },
        { 2, "          \"$RUNNER_TEMP/feedback\" build \"$RUNNER_TEMP/feedback-build\"" },
        { 2, "        if: env.BUSTER_SHARD != '' && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER != '1'" },
        { 2, "            cc -std=c17 -O0 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/vector-draw.c -o \"$RUNNER_TEMP/vector-draw-bin\"" },
        { 2, "            \"$RUNNER_TEMP/vector-draw-bin\" product \"$BUSTER_SANITIZER\"" },
        { 2, "          name: ${{ steps.product.outputs.name }}" },
        { 2, "          DIGEST: ${{ steps.product.outputs.digest }}" },
        { 2, "          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/hosted-product.c -o \"$RUNNER_TEMP/hosted-product\"" },
        { 2, "          \"$RUNNER_TEMP/hosted-product\" install \"$RUNNER_TEMP/vector-product-download\" \"$DIGEST\"" },
        { 2, "        if: env.BUSTER_SHARD != '' && env.BUSTER_VECTOR_BUILDER == '1'" },
        { 2, "          \"$RUNNER_TEMP/hosted-product\" ownership" },
        { 2, "          \"$RUNNER_TEMP/hosted-product\" pack \"$RUNNER_TEMP/vector-product\"" },
        { 2, "          name: ${{ steps.probe.outputs.product }}-${{ env.BUSTER_SANITIZER }}-${{ steps.pack.outputs.digest }}" },
    };
    bool seen[sizeof(required) / sizeof(required[0])] = { false };
    // 0 outside `jobs:`; in it, 2 the first draw, which holds every row's steps (#2924), 3 any other.
    bool jobs = false;
    uint32_t job = 0;
    size_t offset = 0;
    Text line;
    while (text_next_line(row, &offset, &line))
    {
        if (line.length > 0 && line.data[0] != ' ' && line.data[0] != '#')
        {
            jobs = text_equal_c(line, "jobs:");
            job = 0;
        }
        else if (jobs && line.length > 2 && line.data[0] == ' ' && line.data[1] == ' ' && line.data[2] != ' ' && line.data[2] != '#')
        {
            job = text_equal_c(line, "  draw-1:") ? 2 : 3;
        }
        for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
        {
            seen[i] |= job == required[i].job && text_equal_c(line, required[i].line);
        }
    }
    bool valid = true;
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && seen[i];
    }
    // Products stay in their run: no cache, and no download of another run's artifacts.
    const char* text = text_terminated(row);
    return valid && strstr(text, changes_vector_product_wait) != NULL && strstr(text, changes_vector_product_download) != NULL && strstr(text, "actions/cache") == NULL && strstr(text, "run-id:") == NULL && strstr(text, "github-token:") == NULL;
}

static void changes_test_row_policy(ChangesTest* test, Text row)
{
    changes_expect(test, changes_row_policy(row), "row policy: native rows build their own, a vector configuration's product built once and verified by its items, from this run alone", (Text){ 0 });
    static const struct
    {
        const char* section;
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { "  draw-1:", "    if: ${{ !cancelled() }}", "    if: ${{ always() }}", "draws after a cancellation" },
        { "  draw-1:", "        if: env.BUSTER_SHARD != '' && (inputs.host_arch == 'native' || env.BUSTER_VECTOR_BUILDER == '1')", "        if: false", "native rows unbuilt" },
        { "  draw-1:", "        if: env.BUSTER_SHARD != '' && (inputs.host_arch == 'native' || env.BUSTER_VECTOR_BUILDER == '1')", "        if: env.BUSTER_SHARD != '' && inputs.host_arch != 'x86-64'", "every vector item builds its own" },
        { "  draw-1:", "          script: |\n            cc -std=c17 -O0 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/vector-draw.c -o \"$RUNNER_TEMP/vector-draw-bin\"\n            \"$RUNNER_TEMP/vector-draw-bin\" product \"$BUSTER_SANITIZER\"\n", "          script: |\n            true\n", "a vector item that doesn't wait for its product" },
        { "  draw-1:", "        uses: ./.github/actions/vector-runtime\n        env:\n          GH_TOKEN:", "        uses: ./unrelated-action\n        env:\n          GH_TOKEN:", "a vector product wait without the artifact runtime" },
        { "  draw-1:", "      - name: Download the vector configuration's product\n        if: env.BUSTER_SHARD != '' && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER != '1'\n        uses: ./.github/actions/download-artifact-retry\n", "      - name: Download the vector configuration's product\n        if: env.BUSTER_SHARD != '' && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER != '1'\n        uses: actions/download-artifact@9000827ccba6bdab643e8b6fd33ac0654aef8333 # v8.0.2\n", "an unretried vector product download" },
        { "  draw-1:", "          DIGEST: ${{ steps.product.outputs.digest }}", "          DIGEST: ''", "an unchecked vector digest" },
        { "  draw-1:", "          name: ${{ steps.product.outputs.name }}", "          name: ${{ steps.product.outputs.name }}\n          run-id: 1", "another run's vector product" },
        { "  draw-1:", "          name: ${{ steps.probe.outputs.product }}-${{ env.BUSTER_SANITIZER }}-${{ steps.pack.outputs.digest }}", "          name: ${{ steps.probe.outputs.product }}-${{ env.BUSTER_SANITIZER }}", "a vector product named without its SHA-256" },
        { "  draw-1:", "          \"$RUNNER_TEMP/hosted-product\" pack \"$RUNNER_TEMP/vector-product\"", "          true", "an unpacked vector product" },
        { "  draw-1:", "          \"$RUNNER_TEMP/hosted-product\" ownership", "          true", "no ownership check on the vector build's tree" },
        { "env:", "  BUSTER_SANITIZER: ${{ inputs.sanitizer }}", "  BUSTER_SANITIZER: none", "a row's settings not the workflow's" },
        { "jobs:", "  draw-1:", "  draw-1:\n    steps:\n      - uses: actions/cache/restore@0057852bfaa89a56745cba8c7296529d2fc39830 # v4", "a cached product" },
    };
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        Text changed = changes_mutant(row, mutants[i].section, mutants[i].before, mutants[i].after, &found);
        changes_expect(test, found && !changes_row_policy(changed), "row policy rejects a weakened shared product", text_c(mutants[i].name));
    }
}

// The drawn rows' items (BUSTER_VECTOR_ITEMS, #2033): each configuration's (none, address, thread and memory, by their
// initials) shards 1 to N, each once, N at most `elements`; the first draw starts 3 candidates per item: a single
// configuration's row, `none` alone (a pull request's vector row, the native row), 3 per plain item, and the four
// configurations' pool 3 per item, in the candidates' list and in its collector's count alike.
static bool changes_vector_items(const char* text, uint32_t elements)
{
    static const char items[] = "\n  BUSTER_VECTOR_ITEMS: '";
    static const char initials[] = "natm";
    const char* found = strstr(text, items);
    // seen[configuration][shard], and each configuration's count.
    bool seen[4][64] = { { false } };
    uint32_t counts[4] = { 0 };
    uint32_t largest[4] = { 0 };
    bool valid = found != NULL && elements < 64;
    const char* at = valid ? found + sizeof(items) - 1 : NULL;
    // Each item a configuration's initial and a shard from 1, once, separated by single spaces and closed by "'".
    while (valid && *at != '\'')
    {
        const char* initial = *at != 0 ? strchr(initials, *at) : NULL;
        const uint32_t configuration = initial != NULL ? (uint32_t)(initial - initials) : 0;
        char* end = NULL;
        const unsigned long value = initial != NULL && at[1] >= '1' && at[1] <= '9' ? strtoul(at + 1, &end, 10) : 0;
        valid = value >= 1 && value <= elements && !seen[configuration][value] && end != NULL && (*end == '\'' || (end[0] == ' ' && end[1] != '\''));
        if (valid)
        {
            seen[configuration][value] = true;
            counts[configuration] += 1;
            largest[configuration] = value > largest[configuration] ? (uint32_t)value : largest[configuration];
            at = *end == '\'' ? end : end + 1;
        }
    }
    valid = valid && at[1] == '\n';
    // 1 to N each: as many items, each once, as the largest shard.
    uint32_t total = 0;
    for (uint32_t configuration = 0; valid && configuration < 4; configuration += 1)
    {
        valid = counts[configuration] >= 1 && largest[configuration] == counts[configuration];
        total += counts[configuration];
    }
    // The first draw's candidates: 1 to 3 times the plain items for `none`, else 1 to 3 times all of them.
    char plain[1024] = "";
    char pool[1024] = "";
    size_t plain_length = 0;
    size_t pool_length = 0;
    for (uint32_t candidate = 1; valid && candidate <= 3 * total && pool_length < sizeof(pool) - 16; candidate += 1)
    {
        if (candidate <= 3 * counts[0])
        {
            plain_length += (size_t)snprintf(plain + plain_length, sizeof(plain) - plain_length, candidate == 1 ? "%u" : ", %u", candidate);
        }
        pool_length += (size_t)snprintf(pool + pool_length, sizeof(pool) - pool_length, candidate == 1 ? "%u" : ", %u", candidate);
    }
    char list[2560];
    snprintf(list, sizeof(list), "\n        candidate: ${{ fromJSON(inputs.sanitizer == 'none' && '[%s]' || '[%s]') }}\n", plain, pool);
    char count[256];
    snprintf(count, sizeof(count), "\n      BUSTER_DRAW_CANDIDATES: ${{ inputs.sanitizer == 'none' && '%u' || '%u' }}\n", 3 * counts[0], 3 * total);
    const char* draw = strstr(text, "\n  draw-1:\n");
    const char* collector = draw != NULL ? strstr(draw + 1, "\n  collect-1:\n") : NULL;
    const char* next = collector != NULL ? strstr(collector + 1, "\n  draw-2:\n") : NULL;
    const char* candidates = draw != NULL ? strstr(draw, list) : NULL;
    const char* counted = collector != NULL ? strstr(collector, count) : NULL;
    return valid && candidates != NULL && collector != NULL && candidates < collector && counted != NULL && next != NULL && counted < next;
}

// The hosted rows' shards (docs/ci.md, #2031): every row is drawn since #2924, and a row's shards are its configuration's
// items, BUSTER_VECTOR_ITEMS', each configuration's 1 to its count (changes_vector_items, at most 8). The run step, which
// every draw shares, deals the inventory by `--shard "$BUSTER_SHARD/$shards"`, its shard the item the draw's collector
// assigned and its N the item's configuration's count (`shards=$BUSTER_VECTOR_SHARDS`, which the take sets). Neither the
// row workflow nor its caller may bring back a `shards` count of their own: `parallel --shard K/N` deals the inventory
// to N shards, so a second N that disagreed would leave commands unrun (or run some twice) with every job green.
static bool changes_shard_policy(Text workflow, Text row)
{
    const char* text = text_terminated(row);
    const char* caller = strstr(text_terminated(workflow), "\n    uses: ./.github/workflows/hosted-correctness.yml\n    with:\n");
    const char* with_end = caller != NULL ? strstr(caller + 1, "\n\n") : NULL;
    const char* passed = caller != NULL ? strstr(caller, "\n      shards: ") : NULL;
    bool valid = caller != NULL && (passed == NULL || (with_end != NULL && passed > with_end));
    valid = valid && strstr(text, "\n      shards:\n        description: ") == NULL && strstr(text, "inputs.shards") == NULL && strstr(text, "matrix.shard") == NULL;
    valid = valid && strstr(text, "\n          shards=$BUSTER_VECTOR_SHARDS\n") != NULL && strstr(text, "--shard \"$BUSTER_SHARD/$shards\"") != NULL;
    return valid && changes_vector_items(text, 8);
}

static void changes_test_shard_policy(ChangesTest* test, Text workflow, Text row)
{
    changes_expect(test, changes_shard_policy(workflow, row), "shard policy: every row's N its configuration's items, the run step's N the take's", (Text){ 0 });
    static const struct
    {
        bool caller;
        const char* before;
        const char* after;
    } mutants[] = {
        { false, "--shard \"$BUSTER_SHARD/$shards\"", "--shard \"$BUSTER_SHARD/4\"" },
        { false, "          shards=$BUSTER_VECTOR_SHARDS\n", "          shards=4\n" },
        { false, "      hosted-tools:\n", "      shards:\n        description: How many shards\n        type: number\n        required: true\n      hosted-tools:\n" },
        { false, " a1 n1'", " a1 n2'" },
        { false, " a1 n1'", " a1 n1 n1'" },
        { false, " a1 n1'", " a1 n1 n2'" },
        { false, " a1 n1'", " a1 n0'" },
        { false, " a1 n1'", " a1 n1 x1'" },
        { false, " a1 n1'", " a1 n1 '" },
        { false, "'m1 ", "'m1 m2 m3 m4 m5 m6 m7 m8 m9 " },
        { false, " a1 n1'", " n1'" },
        { false, "'[1, 2, 3]'", "'[1, 2]'" },
        { false, ", 10, 11, 12]'", ", 10, 11]'" },
        { false, "      BUSTER_DRAW_CANDIDATES: ${{ inputs.sanitizer == 'none' && '3' || '12' }}", "      BUSTER_DRAW_CANDIDATES: ${{ inputs.sanitizer == 'none' && '3' || '9' }}" },
        { false, "      BUSTER_DRAW_CANDIDATES: ${{ inputs.sanitizer == 'none' && '3' || '12' }}", "      BUSTER_DRAW_CANDIDATES: '3'" },
        { true, "    with:\n      host_arch: ${{ matrix.host_arch }}\n", "    with:\n      shards: ${{ 4 }}\n      host_arch: ${{ matrix.host_arch }}\n" },
    };
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        const Text changed = changes_mutant(mutants[i].caller ? workflow : row, NULL, mutants[i].before, mutants[i].after, &found);
        const bool rejected = mutants[i].caller ? !changes_shard_policy(changed, row) : !changes_shard_policy(workflow, changed);
        changes_expect(test, found && rejected, "shard policy rejects a row's N, items or a caller's count that disagree", text_c(mutants[i].after));
    }
}

// The `defined(MACRO)` names of the first `#if` whose line starts with `prefix`, through its continuation lines (a
// trailing backslash), in order: isa.h's predicate, and the vector row's probe's copy of it.
static TextList changes_predicate_macros(Text text, const char* prefix)
{
    TextList macros = { 0 };
    size_t offset = 0;
    bool inside = false;
    bool done = false;
    Text line;
    while (!done && text_next_line(text, &offset, &line))
    {
        inside = inside || text_starts_with(line, prefix);
        if (inside)
        {
            const char* at = line.data;
            const char* end = line.data + line.length;
            bool more = true;
            while (more)
            {
                const char* found = memmem(at, (size_t)(end - at), "defined(", 8);
                const char* close = found != NULL ? memchr(found + 8, ')', (size_t)(end - found - 8)) : NULL;
                more = close != NULL;
                if (more)
                {
                    list_append(&macros, (Text){ .data = found + 8, .length = (size_t)(close - found - 8) });
                    at = close;
                }
            }
            done = line.length == 0 || line.data[line.length - 1] != '\\';
        }
    }
    return macros;
}

// The name __builtin_cpu_supports gives a predicate macro's feature: the macro without its underscores around it,
// lowercase, with `.` for its inner `_` (__SSE4_1__ is sse4.1); an empty text for a macro not so spelled.
static Text changes_feature_name(Text macro)
{
    Text name = { 0 };
    const bool spelled = macro.length > 4 && memcmp(macro.data, "__", 2) == 0 && memcmp(macro.data + macro.length - 2, "__", 2) == 0;
    if (spelled)
    {
        char* data = arena_push(macro.length - 4 + 1);
        for (size_t i = 0; i < macro.length - 4; i += 1)
        {
            const char c = macro.data[i + 2];
            data[i] = c == '_' ? '.' : (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        }
        data[macro.length - 4] = 0;
        name = (Text){ .data = data, .length = macro.length - 4 };
    }
    return name;
}

// How many times `needle` occurs in `text`.
static uint32_t changes_count(const char* text, const char* needle)
{
    uint32_t count = 0;
    for (const char* at = strstr(text, needle); at != NULL; at = strstr(at + 1, needle))
    {
        count += 1;
    }
    return count;
}

// A drawn workflow's draws (src/buster/tools/ci/vector-draw.c; docs/ci.md, "The vector row"): the hosted correctness
// rows' (hosted-correctness.yml) and the AVX-512 jobs' (drawn.yml, #2924) alike. Its candidates fetch the draw's script
// and probe from this commit first, then probe (`vector-draw.c probe`), publish the verdict, take only what their
// draw's collector assigns, which one job publishes once; the draws' records are this run attempt's and never overwrite
// one another; the first draw holds the candidates' steps (ANCHOR), the other three reuse them, and each of the 4 draws
// has its collector, whose steps the first's are; the verdict waits for every draw and collector, even after a failure,
// and reads every attempt's records (PATTERN), once the run's listing names the ledgers it requires (`vector-draw.c
// settle`, before its download). Polling steps run inside the runtime action (#2309), and every candidate and
// collector publishes its REST ledger (named by LEDGER, this attempt's) even after a failure; artifact polling never
// falls back to the repository REST API.
static bool changes_draw_scaffold(const char* text, const char* anchor, const char* ledger, const char* pattern)
{
    static const char* const required[] = {
        "\n      - name: Fetch the vector draw's script from this commit\n        uses: actions/checkout@",
        "\n      - name: Probe this runner's CPU for the explicit vector target\n        id: probe\n        run: |\n          cc -std=c17 -O0 -Wall -Wextra -Werror -fno-strict-aliasing .vector-draw-script/src/buster/tools/ci/vector-draw.c -o \"$RUNNER_TEMP/vector-draw-bin\"\n          \"$RUNNER_TEMP/vector-draw-bin\" probe \"$BUSTER_DRAW_LEVEL\" \"$BUSTER_DRAW_CANDIDATE\"\n",
        "\n          name: ${{ steps.probe.outputs.prefix }}-probe-${{ env.BUSTER_DRAW_LEVEL }}-${{ env.BUSTER_DRAW_CANDIDATE }}-${{ steps.probe.outputs.verdict == 'qualified' && format('yes{0}', steps.probe.outputs.speed) || 'no' }}\n",
        "\n      - name: Take the vector item the draw assigns, or end as a redraw\n        uses: ./.vector-draw-script/.github/actions/vector-runtime\n",
        "\n            \"$RUNNER_TEMP/vector-draw-bin\" take \"$BUSTER_DRAW_LEVEL\" \"$BUSTER_DRAW_CANDIDATE\" \"$VERDICT\" \"$RUNNER_TEMP/vector-draw/record\"\n",
        "\n      - name: Assign the draw's vector items to its qualifying candidates by rank\n        id: assign\n        uses: ./.vector-draw-script/.github/actions/vector-runtime\n",
        "\n            \"$RUNNER_TEMP/vector-draw-bin\" assign \"$BUSTER_DRAW_LEVEL\" \"$BUSTER_DRAW_CANDIDATES\" \"$BUSTER_DRAW_NEXT\"\n",
        "\n          name: ${{ steps.assign.outputs.name }}\n          path: ${{ runner.temp }}/vector-assignment\n          overwrite: false\n",
        "\n      - name: Record the vector candidate's REST requests\n        if: ${{ always() }}\n",
        "\n      - name: Record the vector collector's REST requests\n        if: always()\n",
        "\n          \"$RUNNER_TEMP/vector-draw-bin\" verdict \"$RUNNER_TEMP/vector-records\"\n",
        "\n    steps: &collect-steps\n",
        "\n    needs: [draw-1, collect-1, draw-2, collect-2, draw-3, collect-3, draw-4, collect-4]\n    if: ${{ !cancelled() }}\n",
        "\n      BUSTER_DRAW_NEXT: '0'\n    steps: *collect-steps\n",
        "\n      - name: Wait until the run's listing names the request ledgers the verdict requires\n        uses: ./.vector-draw-script/.github/actions/vector-runtime\n        with:\n          script: |\n            cc -std=c17 -O0 -Wall -Wextra -Werror -fno-strict-aliasing .vector-draw-script/src/buster/tools/ci/vector-draw.c -o \"$RUNNER_TEMP/vector-draw-bin\"\n            \"$RUNNER_TEMP/vector-draw-bin\" settle\n",
    };
    bool valid = true;
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && strstr(text, required[i]) != NULL;
    }
    char line[512];
    snprintf(line, sizeof(line), "\n          name: %s-${{ github.run_attempt }}-rest-draw-${{ env.BUSTER_DRAW_LEVEL }}-${{ env.BUSTER_DRAW_CANDIDATE }}\n          path: ${{ runner.temp }}/vector-rest/*.tsv\n          overwrite: false\n          if-no-files-found: ignore\n", ledger);
    valid = valid && strstr(text, line) != NULL;
    snprintf(line, sizeof(line), "\n          name: %s-${{ github.run_attempt }}-rest-collect-${{ env.BUSTER_DRAW_LEVEL }}\n          path: ${{ runner.temp }}/vector-rest/*.tsv\n          overwrite: false\n          if-no-files-found: ignore\n", ledger);
    valid = valid && strstr(text, line) != NULL;
    snprintf(line, sizeof(line), "\n          pattern: %s\n", pattern);
    valid = valid && strstr(text, line) != NULL;
    // The candidates' checkout holds the probe, the collectors' and the verdict's don't need it, and the helper stays for
    // the whole polling step; no workflow may restore REST artifact polls.
    valid = valid && changes_count(text, "\n          sparse-checkout: |\n            src/buster/tools/ci/vector-draw.c\n            src/buster/tools/ci/vector-probe.c\n            .github/actions/vector-runtime\n") == 1;
    valid = valid && changes_count(text, "\n          sparse-checkout: |\n            src/buster/tools/ci/vector-draw.c\n            .github/actions/vector-runtime\n          sparse-checkout-cone-mode: false\n") == 1;
    valid = valid && strstr(text, "/artifacts?") == NULL && strstr(text, "application/vnd.github.raw") == NULL;
    valid = valid && strstr(text, "\n            rm -rf -- \"$GITHUB_WORKSPACE/.vector-draw-script\"") == NULL;
    // The probe before the verdict's publication, which is before the take.
    const char* fetch = strstr(text, "\n      - name: Fetch the vector draw's script from this commit\n");
    const char* probe = strstr(text, "\n      - name: Probe this runner's CPU for the explicit vector target\n");
    const char* publish = strstr(text, "\n      - name: Publish the probe's verdict\n");
    const char* take = strstr(text, "\n      - name: Take the vector item the draw assigns, or end as a redraw\n");
    valid = valid && fetch != NULL && probe != NULL && publish != NULL && take != NULL && fetch < probe && probe < publish && publish < take;
    // The verdict's wait for the listing before its download, which is before the verdict; the verdict's checkout holds
    // both the runtime the wait runs in and the bounded download retry action.
    const char* verdict_job = strstr(text, "\n  verdict:\n");
    const char* settle = verdict_job != NULL ? strstr(verdict_job, "\n      - name: Wait until the run's listing names the request ledgers the verdict requires\n") : NULL;
    const char* download = verdict_job != NULL ? strstr(verdict_job, "\n      - name: Download the vector row's draws, assignments and evidence\n        uses: ./.vector-draw-script/.github/actions/download-artifact-retry\n") : NULL;
    const char* verdict = verdict_job != NULL ? strstr(verdict_job, "\n          \"$RUNNER_TEMP/vector-draw-bin\" verdict \"$RUNNER_TEMP/vector-records\"\n") : NULL;
    const char* runtime = verdict_job != NULL ? strstr(verdict_job, "\n          sparse-checkout: |\n            src/buster/tools/ci/vector-draw.c\n            .github/actions/vector-runtime\n            .github/actions/download-artifact-retry\n          sparse-checkout-cone-mode: false\n") : NULL;
    valid = valid && settle != NULL && download != NULL && verdict != NULL && runtime != NULL && runtime < settle && settle < download && download < verdict;
    snprintf(line, sizeof(line), "\n    steps: &%s\n", anchor);
    const uint32_t first = changes_count(text, line);
    snprintf(line, sizeof(line), "\n    steps: *%s\n", anchor);
    const uint32_t draws = first + changes_count(text, line);
    const uint32_t collectors = changes_count(text, "\n    steps: *collect-steps\n");
    uint32_t records = 0;
    for (const char* record = strstr(text, "outputs.prefix }}-"); valid && record != NULL; record = strstr(record + 1, "outputs.prefix }}-"))
    {
        const char* next = strstr(record, "\n      - ");
        const char* overwrite = strstr(record, "\n          overwrite: false\n");
        valid = overwrite != NULL && (next == NULL || overwrite < next);
        records += 1;
    }
    return valid && first == 1 && draws == 4 && collectors == 3 && records >= 3;
}

// The vector row (#2033; docs/ci.md, "The vector row"). Its probe (src/buster/tools/ci/vector-probe.c) and the build's
// explicit
// vector target must be isa.h's predicate: the probe's #if names the predicate's macros, in its order; it asks
// __builtin_cpu_supports for x86-64-v4 and then each macro's feature, in that order, each on a line that prints the name
// it asks for; and the draw's script (src/buster/tools/ci/vector-draw.c) builds it with the flags that
// cmake/BusterSettings.cmake
// gives BUSTER_HOST_ARCH=vector and znver5, character for character but their tuning, and names its records by the row and this run attempt. A
// feature added to the predicate without the probe, or flags changed in one place alone, fail here, before a runner
// could pass a CPU the build's code doesn't run on. The row's draws are changes_draw_scaffold's; an item's configuration
// is checked after the take set it; builders publish their terminal marker after the product step.
// This pins the repository's spelling, as the other policies do; src/tests/tools/ci/vector-draw.c tests the script.
static bool changes_vector_policy(Text row, Text host_isa, Text settings, Text probe_source, Text script)
{
    const TextList predicate = changes_predicate_macros(host_isa, "#if ");
    const TextList probe = changes_predicate_macros(probe_source, "#if !(");
    bool valid = predicate.count != 0 && predicate.count == probe.count;
    // Each draw's job limit and its commands' are the short ones on the same events (#5963).
    const char* limits_text = text_terminated(row);
    static const char job_limit[] = "\n    timeout-minutes: ${{ (github.event_name == 'pull_request' || github.event_name == 'merge_group') && 15 || (inputs.sanitizer == 'none' && 120 || 360) }}\n";
    static const char command_limit[] = "\n          case $GITHUB_EVENT_NAME in\n              pull_request | merge_group) ;;\n"
                                        "              *) if [ \"$BUSTER_SANITIZER\" != none ]; then timeout=7200; fi ;;\n          esac\n";
    valid = valid && changes_count(limits_text, job_limit) == 4 && changes_count(limits_text, command_limit) == 1;
    for (uint32_t i = 0; valid && i < predicate.count; i += 1)
    {
        valid = text_equal(predicate.items[i], probe.items[i]);
    }
    // The probe's questions, in order: x86-64-v4, then the predicate's features.
    const char* probe_text = text_terminated(probe_source);
    static const char ask[] = "__builtin_cpu_supports(\"";
    const char* at = strstr(probe_text, ask);
    uint32_t asked = 0;
    while (valid && at != NULL)
    {
        const char* name = at + sizeof(ask) - 1;
        const char* close = strchr(name, '"');
        const Text feature = close != NULL ? (Text){ .data = name, .length = (size_t)(close - name) } : (Text){ 0 };
        const Text expected = asked == 0 ? text_c("x86-64-v4") : asked <= predicate.count ? changes_feature_name(predicate.items[asked - 1]) : (Text){ 0 };
        char line[256];
        snprintf(line, sizeof(line), "\n    qualified &= probe_feature(\"%.*s\", __builtin_cpu_supports(\"%.*s\"));\n",
                 (int)feature.length, feature.data, (int)feature.length, feature.data);
        valid = close != NULL && expected.length != 0 && text_equal(feature, expected) && strstr(probe_text, line) != NULL;
        asked += 1;
        at = strstr(name, ask);
    }
    valid = valid && asked == predicate.count + 1;
    // The Zen 5 version's flags, on the line after the test for its names, and the probe's build with the same but the
    // tuning at their end: the image's cc may be a GCC that doesn't know it, and it adds no feature (#5827).
    const char* script_text = text_terminated(script);
    static const char test[] = "\n    if(arch STREQUAL \"vector\" OR arch STREQUAL \"znver5\")\n        set(host_flags ";
    static const char tuning[] = " -mtune=znver5";
    const char* settings_text = text_terminated(settings);
    const char* flags = strstr(settings_text, test);
    const char* end = flags != NULL ? strstr(flags + sizeof(test) - 1, ")\n") : NULL;
    const char* newline = flags != NULL ? strchr(flags + sizeof(test) - 1, '\n') : NULL;
    valid = valid && end != NULL && end < newline && strncmp(flags + sizeof(test) - 1, "-march=x86-64-v4 ", 17) == 0 &&
            strncmp(end - (sizeof(tuning) - 1), tuning, sizeof(tuning) - 1) == 0;
    end = valid ? end - (sizeof(tuning) - 1) : end;
    if (valid)
    {
        char build[2048];
        int offset = snprintf(build, sizeof(build), "\n        \"cc\", \"-std=c17\", \"-O2\", \"-Wall\", \"-Wextra\", \"-Werror\",");
        const char* token = flags + sizeof(test) - 1;
        while (valid && token < end)
        {
            while (token < end && *token == ' ')
            {
                token += 1;
            }
            const char* token_end = token;
            while (token_end < end && *token_end != ' ')
            {
                token_end += 1;
            }
            if (token_end > token)
            {
                offset += snprintf(build + offset, sizeof(build) - (size_t)offset, " \"%.*s\",", (int)(token_end - token), token);
                valid = offset > 0 && (size_t)offset < sizeof(build);
                token = token_end;
            }
        }
        if (valid)
        {
            snprintf(build + offset, sizeof(build) - (size_t)offset, " source, \"-o\", probe_path, NULL\n");
            valid = changes_count(script_text, build) == 1 && changes_count(script_text, "\n    char* compile_arguments[] = {\n") == 1;
        }
    }
    // The tool's records: the row's or the job's, and this attempt's.
    static const char* const named[] = {
        "\n        format_text(prefix_text, sizeof(prefix_text), \"%s-O%s\", row_arch, optimization_text);\n",
        "\n        format_text(prefix_text, sizeof(prefix_text), \"%s\", draw_row);\n",
        "\n    char* output_text = format_alloc(\"verdict=%s\\nspeed=%s\\nprefix=%s-%s\\nproduct=%s-%s\\n\",\n",
    };
    for (uint32_t i = 0; i < sizeof(named) / sizeof(named[0]); i += 1)
    {
        valid = valid && strstr(script_text, named[i]) != NULL;
    }
    const char* text = text_terminated(row);
    static const char* const required[] = {
        "\n          case \" $BUSTER_VECTOR_CONFIGURATIONS \" in\n              *\" $BUSTER_SANITIZER \"*) ;;\n",
        "\n          test \"${BUSTER_VECTOR_ITEM:0:1}\" = \"${BUSTER_SANITIZER:0:1}\"\n          test \"${BUSTER_VECTOR_ITEM:1}\" = \"$BUSTER_SHARD\"\n",
        changes_vector_product_wait,
        "\n          script: |\n            cc -std=c17 -O0 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/vector-draw.c -o \"$RUNNER_TEMP/vector-draw-bin\"\n            \"$RUNNER_TEMP/vector-draw-bin\" product \"$BUSTER_SANITIZER\"\n",
        "\n      - name: Record that the vector builder has finished publishing\n        if: ${{ always() && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER == '1' && env.BUSTER_VECTOR_SHARDS != '1' }}\n",
        "\n          name: ${{ steps.probe.outputs.prefix }}-builder-${{ env.BUSTER_SANITIZER }}-ended\n          path: ${{ runner.temp }}/vector-draw/record\n          overwrite: false\n",
        "\n          if [ \"$path\" != vector ]; then\n",
        "\n        run: clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/vector-kernels.c -o \"$RUNNER_TEMP/vector-kernels\" && \"$RUNNER_TEMP/vector-kernels\" \"$RUNNER_TEMP/vector-draw\"\n",
        "\n        if: inputs.host_arch == 'vector' && env.BUSTER_VECTOR_ITEM == 'n1'\n        run: |\n          clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/vector-seeds.c -o \"$RUNNER_TEMP/vector-seeds\"\n          \"$RUNNER_TEMP/vector-seeds\"\n",
    };
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && strstr(text, required[i]) != NULL;
    }
    valid = valid && changes_draw_scaffold(text, "row-steps", "${{ inputs.host_arch }}-O${{ inputs.optimization }}", "${{ inputs.host_arch }}-O${{ inputs.optimization }}-*");
    const char* builder_marker = strstr(text, "\n      - name: Record that the vector builder has finished publishing\n");
    const char* product_upload = strstr(text, "\n      - name: Publish the product to the configuration's other items\n");
    const char* kernels = strstr(text, "\n      - name: Confirm the vector kernels run on this CPU\n");
    valid = valid && product_upload != NULL && builder_marker != NULL && kernels != NULL && product_upload < builder_marker && builder_marker < kernels;
    // The first draw holds every row's steps (#2924: no row has shards).
    valid = valid && strstr(text, "\n  draw-1:\n") != NULL && strstr(text, "\n  shards:\n") == NULL;
    uint32_t products = 0;
    for (const char* product = strstr(text, "outputs.product }}-"); valid && product != NULL; product = strstr(product + 1, "outputs.product }}-"))
    {
        const char* next = strstr(product, "\n      - ");
        const char* overwrite = strstr(product, "\n          overwrite: false\n");
        valid = overwrite != NULL && (next == NULL || overwrite < next);
        products += 1;
    }
    return valid && products == 1;
}

// The tools that build the Zen 5 version without asking build.sh for its flags (#5827) name cmake/BusterSettings.cmake's,
// character for character: wf_gates' and wf_memtrace's defaults as one string, /bench's worker's as one argument
// each. None names -march=znver5 for the host build, whose instructions the start check (cpu.h) doesn't ask for.
static const char* const changes_zen5_tools[] = {
    "src/tests/compiler/gates.c",
    "src/buster/tools/dev/memtrace.c",
    "src/buster/tools/ci/bench-run-worker.c",
};

static bool changes_zen5_flags_policy(Text settings, Text tool, bool arguments)
{
    static const char set[] = "\n        set(host_flags -march=x86-64-v4 ";
    const char* settings_text = text_terminated(settings);
    const char* flags = strstr(settings_text, set);
    const char* end = flags != NULL ? strstr(flags, ")\n") : NULL;
    bool valid = end != NULL;
    char expected[1024];
    size_t length = 0;
    if (valid)
    {
        expected[length++] = '"';
        for (const char* at = flags + sizeof("\n        set(host_flags ") - 1; at < end && length + 8 < sizeof(expected); at += 1)
        {
            if (*at == ' ' && arguments)
            {
                memcpy(expected + length, "\", \"", 4);
                length += 4;
            }
            else
            {
                expected[length++] = *at;
            }
        }
        expected[length++] = '"';
        expected[length] = 0;
        valid = changes_count(text_terminated(tool), expected) == 1;
    }
    return valid;
}

static void changes_test_zen5_flags_policy(ChangesTest* test, Text settings, const char* root)
{
    for (uint32_t i = 0; i < sizeof(changes_zen5_tools) / sizeof(changes_zen5_tools[0]); i += 1)
    {
        const Text path = text_c(changes_zen5_tools[i]);
        const bool arguments = i >= 2;
        Text tool = { 0 };
        const bool readable = read_file(path_join(root, path), &tool);
        changes_expect(test, readable && changes_zen5_flags_policy(settings, tool, arguments), "Zen 5 version's flags: the tool's are the build's", path);
        bool found = false;
        const Text changed = readable ? changes_mutant(settings, NULL, " -mtune=znver5)", " -mavx512ifma -mtune=znver5)", &found) : settings;
        changes_expect(test, found && !changes_zen5_flags_policy(changed, tool, arguments), "Zen 5 version's flags: a build's flag the tool lacks is rejected", path);
    }
}

// The wavefront drivers' flags are src/buster/app/drivers.flags' (#5964, #5965), which wf_gates, wf_bench --sweep,
// same-code, build-benchmarks and the workflow's analyze job read. The guide's three build lines repeat them for a
// person to copy, so each must be the lists' line.
static bool changes_driver_flags_policy(Text flags, Text guide, Text workflow)
{
    static const struct
    {
        const char* compile;
        const char* link;
        const char* line;
    } drivers[] = {
        { "\nbuster-wf compile ", "\nbuster-wf link ", "\nclang -g \"${zen5[@]}\" %.*s -Isrc src/tests/compiler/driver.c -o build/buster-wf %.*s\n" },
        { "\nbuster-cc compile ", "\nbuster-cc link ", "\nclang \"${zen5[@]}\" %.*s -Isrc src/buster/app/cc.c -o build/buster-cc %.*s\n" },
        { "\nbuster-opt compile ", "\nbuster-opt link ", "\nclang \"${zen5[@]}\" %.*s -Isrc src/buster/app/opt.c -o build/buster-opt %.*s\n" },
    };
    const char* flags_text = text_terminated(flags);
    // The workflow reads the lists and has no option of theirs written out.
    bool valid = changes_count(text_terminated(workflow), "-mllvm") == 0;
    for (uint32_t i = 0; valid && i < sizeof(drivers) / sizeof(drivers[0]); i += 1)
    {
        valid = changes_count(flags_text, drivers[i].compile) == 1 && changes_count(flags_text, drivers[i].link) == 1;
        if (valid)
        {
            const char* compile = strstr(flags_text, drivers[i].compile) + strlen(drivers[i].compile);
            const char* link = strstr(flags_text, drivers[i].link) + strlen(drivers[i].link);
            char expected[4096];
            const int length = snprintf(expected, sizeof(expected), drivers[i].line, (int)strcspn(compile, "\n"), compile, (int)strcspn(link, "\n"), link);
            valid = length > 0 && (size_t)length < sizeof(expected) && changes_count(text_terminated(guide), expected) == 1;
        }
    }
    return valid;
}

static void changes_test_driver_flags_policy(ChangesTest* test, Text workflow, const char* root)
{
    Text files[3] = { { 0 }, { 0 }, workflow };
    const bool readable = read_file(path_join(root, text_c("src/buster/app/drivers.flags")), &files[0]) &&
                          read_file(path_join(root, text_c("docs/commands/wavefront.md")), &files[1]);
    changes_expect(test, readable && changes_driver_flags_policy(files[0], files[1], files[2]), "driver flags: the wavefront guide's build lines are src/buster/app/drivers.flags'", (Text){ 0 });
    static const struct
    {
        uint32_t file;
        const char* from;
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { 0, "\nbuster-wf compile ", "-inline-threshold=100", "-inline-threshold=50", "a buster-wf flag the guide lacks" },
        { 0, "\nbuster-cc compile ", "-inline-threshold=100", "-inline-threshold=50", "a buster-cc flag the guide lacks" },
        { 0, "\nbuster-opt compile ", "-fno-pie", "-mllvm -enable-ipra -fno-pie", "a buster-opt flag the guide lacks" },
        { 0, "\nbuster-cc link ", " -Wl,-e,wf_cc_start", "", "a link flag only the guide has" },
        { 0, NULL, "\nbuster-cc link ", "\nbuster-wf-ld link ", "a driver without its link's list" },
        { 1, "\nclang -g ", " -enable-ipra", " -enable-ipra -funroll-loops", "a buster-wf flag only the guide has" },
        { 1, "\nclang \"${zen5[@]}\"", " -fno-pie", "", "a buster-cc flag the guide dropped" },
        { 1, "\nclang \"${zen5[@]}\" -O3 -fno-strict-aliasing -fsigned-char -ffp-contract=off -Wall -Wextra -Werror -fno-pie -Isrc src/buster/app/opt.c", " -fno-pie", "", "a buster-opt flag the guide dropped" },
        { 2, NULL, "./build.sh print-host-flags | ", "wf_compile=(-O3 -mllvm -enable-ipra); ./build.sh print-host-flags | ", "a workflow with flags of its own" },
    };
    for (uint32_t i = 0; readable && i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        Text changed[3] = { files[0], files[1], files[2] };
        changed[mutants[i].file] = changes_mutant(files[mutants[i].file], mutants[i].from, mutants[i].before, mutants[i].after, &found);
        changes_expect(test, found && !changes_driver_flags_policy(changed[0], changed[1], changed[2]), "driver flags: a difference is rejected", text_c(mutants[i].name));
    }
}

static void changes_test_vector_policy(ChangesTest* test, Text row, Text host_isa, Text settings, Text probe, Text script)
{
    changes_expect(test, changes_vector_policy(row, host_isa, settings, probe, script), "vector policy: the probe and the build's vector target are isa.h's predicate; items assigned per attempt", (Text){ 0 });
    static const struct
    {
        uint32_t file;
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { 0, " || github.event_name == 'merge_group') && 15 || (inputs", ") && 15 || (inputs", "a candidate's job with the daily limit" },
        { 0, "              pull_request | merge_group) ;;\n", "              merge_group) ;;\n", "a command limit on other events than its job's" },
        { 1, "defined(__AVX512VNNI__) && ", "defined(__AVX512VNNI__) && defined(__AVX512IFMA__) && ", "a predicate feature the probe lacks" },
        { 1, "defined(__XSAVE__)", "defined(__XSAVE__) && defined(__SHA__)", "a predicate feature at the end the probe lacks" },
        { 3, "defined(__GFNI__) && ", "", "a probe #if without a predicate feature" },
        { 3, "    qualified &= probe_feature(\"gfni\", __builtin_cpu_supports(\"gfni\"));\n", "", "a probe that doesn't ask for a feature" },
        { 3, "    qualified &= probe_feature(\"x86-64-v4\", __builtin_cpu_supports(\"x86-64-v4\"));\n", "", "a probe that doesn't ask for x86-64-v4" },
        { 3, "probe_feature(\"vaes\", __builtin_cpu_supports(\"vaes\"))", "probe_feature(\"vaes\", __builtin_cpu_supports(\"aes\"))", "a probe that asks for another feature than it prints" },
        { 3, "probe_feature(\"sse4.1\", __builtin_cpu_supports(\"sse4.1\"))", "probe_feature(\"sse4.2\", __builtin_cpu_supports(\"sse4.2\"))", "a probe that asks for a feature the predicate doesn't name" },
        { 2, "-mavx512bitalg -mavx512vnni -mtune=znver5)", "-mavx512bitalg -mavx512vnni -mavx512ifma -mtune=znver5)", "build flags the probe isn't built with" },
        { 4, "\"-mavx512bitalg\", \"-mavx512vnni\", source", "\"-mavx512bitalg\", source", "a probe built without a flag of the build's" },
        { 4, "        \"cc\", \"-std=c17\", \"-O2\", \"-Wall\", \"-Wextra\", \"-Werror\", \"-march=x86-64-v4\",", "        \"cc\", \"-std=c17\", \"-O2\", \"-Wall\", \"-Wextra\", \"-Werror\", \"-march=x86-64-v4\", \"-mno-avx512f\",", "a probe built with flags beside the build's" },
        { 2, "set(host_flags -march=x86-64-v4 ", "set(host_flags -march=znver5 ", "a vector target of one CPU model" },
        { 2, " -mtune=znver5)", ")", "a vector target without the shipped version's tuning" },
        { 2, "arch STREQUAL \"vector\" OR arch STREQUAL \"znver5\"", "arch STREQUAL \"vector\"", "a znver5 target of its own" },
        { 4, "prefix=%s-%s\\nproduct=%s-%s\\n", "prefix=%s-1\\nproduct=%s-%s\\n", "records shared between attempts" },
        { 4, "        format_text(prefix_text, sizeof(prefix_text), \"%s-O%s\", row_arch, optimization_text);\n", "        format_text(prefix_text, sizeof(prefix_text), \"%s-O%s\", \"vector\", optimization_text);\n", "rows sharing their records" },
        { 4, "        format_text(prefix_text, sizeof(prefix_text), \"%s\", draw_row);\n", "        format_text(prefix_text, sizeof(prefix_text), \"%s\", \"vector-O3\");\n", "jobs sharing a row's records" },
        { 4, "prefix=%s-%s\\nproduct=%s-%s\\n", "prefix=%s-%s\\nproduct=%s-1\\n", "products shared between attempts" },
        { 0, "-${{ steps.pack.outputs.digest }}\n          path: ${{ runner.temp }}/vector-product/product.tar.zst\n          compression-level: 0\n          overwrite: false", "-${{ steps.pack.outputs.digest }}\n          path: ${{ runner.temp }}/vector-product/product.tar.zst\n          compression-level: 0\n          overwrite: true", "a product that overwrites another" },
        { 0, "          test \"${BUSTER_VECTOR_ITEM:1}\" = \"$BUSTER_SHARD\"\n", "", "an item's shard unchecked" },
        { 0, "      BUSTER_DRAW_NEXT: '0'\n    steps: *collect-steps\n", "      BUSTER_DRAW_NEXT: '0'\n    steps: []\n", "a last draw without its collector" },
        { 0, "-${{ steps.probe.outputs.verdict == 'qualified' && format('yes{0}', steps.probe.outputs.speed) || 'no' }}", "-yes", "a verdict published as qualified whatever the probe found" },
        { 0, "          \"$RUNNER_TEMP/vector-draw-bin\" probe \"$BUSTER_DRAW_LEVEL\" \"$BUSTER_DRAW_CANDIDATE\"\n", "          echo 'verdict=qualified' >> \"$GITHUB_OUTPUT\"\n", "a candidate that doesn't probe" },
        { 0, "            src/buster/tools/ci/vector-draw.c\n            src/buster/tools/ci/vector-probe.c\n", "            src/buster/tools/ci/vector-draw.c\n", "a candidate's checkout without the probe" },
        { 0, "            \"$RUNNER_TEMP/vector-draw-bin\" take ", "            true ", "candidates that take an item without an assignment" },
        { 0, "        uses: ./.vector-draw-script/.github/actions/vector-runtime", "        uses: ./unrelated-action", "a candidate without runtime artifact polling" },
        { 0, "        id: assign\n        uses: ./.vector-draw-script/.github/actions/vector-runtime", "        id: assign\n        uses: ./unrelated-action", "a collector without runtime artifact polling" },
        { 0, "        uses: ./.github/actions/vector-runtime\n        env:\n          GH_TOKEN:", "        uses: ./unrelated-action\n        env:\n          GH_TOKEN:", "a product wait without runtime artifact polling" },
        { 0, "            .github/actions/vector-runtime\n", "", "a sparse checkout without the artifact runtime" },
        { 0, "            \"$RUNNER_TEMP/vector-draw-bin\" take ", "            rm -rf -- \"$GITHUB_WORKSPACE/.vector-draw-script\"\n            \"$RUNNER_TEMP/vector-draw-bin\" take ", "a polling step that removes its runtime helper" },
        { 0, "            cat \"$RUNNER_TEMP/vector-assignment\"", "            gh api repos/owner/repo/actions/runs/1/artifacts?per_page=100\n            cat \"$RUNNER_TEMP/vector-assignment\"", "REST artifact polling restored in the collector" },
        { 0, "        if: ${{ always() && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER == '1' && env.BUSTER_VECTOR_SHARDS != '1' }}", "        if: env.BUSTER_VECTOR_BUILDER == '1' && env.BUSTER_VECTOR_SHARDS != '1'", "a builder failure without its terminal marker" },
        { 0, "        if: ${{ always() && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER == '1' && env.BUSTER_VECTOR_SHARDS != '1' }}", "        if: ${{ always() && inputs.host_arch == 'vector' && env.BUSTER_VECTOR_BUILDER == '1' && env.BUSTER_VECTOR_SHARDS == '0' }}", "a configuration of several items without its terminal marker" },
        { 0, "-builder-${{ env.BUSTER_SANITIZER }}-ended", "-builder-ended", "a terminal marker without its configuration" },
        { 0, "      - name: Record the vector candidate's REST requests\n        if: ${{ always() }}", "      - name: Record the vector candidate's REST requests\n        if: success()", "a failed candidate's REST requests unreported" },
        { 0, "      - name: Record the vector collector's REST requests\n        if: always()", "      - name: Record the vector collector's REST requests\n        if: success()", "a failed collector's REST requests unreported" },
        { 0, "-rest-draw-${{ env.BUSTER_DRAW_LEVEL }}-${{ env.BUSTER_DRAW_CANDIDATE }}", "-rest-draw-${{ env.BUSTER_DRAW_LEVEL }}", "candidate REST ledgers with colliding names" },
        { 0, "-rest-collect-${{ env.BUSTER_DRAW_LEVEL }}", "-rest-collect", "collector REST ledgers with colliding names" },
        { 0, "-rest-collect-${{ env.BUSTER_DRAW_LEVEL }}\n          path: ${{ runner.temp }}/vector-rest/*.tsv\n          overwrite: false", "-rest-collect-${{ env.BUSTER_DRAW_LEVEL }}\n          path: ${{ runner.temp }}/vector-rest/*.tsv\n          overwrite: true", "a collector that overwrites request evidence" },
        { 0, "          name: ${{ steps.assign.outputs.name }}\n          path: ${{ runner.temp }}/vector-assignment\n          overwrite: false", "          name: ${{ steps.assign.outputs.name }}\n          path: ${{ runner.temp }}/vector-assignment\n          overwrite: true", "an assignment that overwrites another" },
        { 0, "-evidence-${{ env.BUSTER_VECTOR_ITEM }}\n          path: ${{ runner.temp }}/vector-draw/record\n          overwrite: false", "-evidence-${{ env.BUSTER_VECTOR_ITEM }}\n          path: ${{ runner.temp }}/vector-draw/record\n          overwrite: true", "evidence that overwrites another" },
        { 0, "      BUSTER_DRAW_LEVEL: '4'\n      BUSTER_DRAW_CANDIDATE: ${{ matrix.candidate }}\n    steps: *row-steps\n", "      BUSTER_DRAW_LEVEL: '4'\n      BUSTER_DRAW_CANDIDATE: ${{ matrix.candidate }}\n    steps: []\n", "a draw without the shards' steps" },
        { 0, "      BUSTER_DRAW_NEXT: '5'\n    steps: *collect-steps\n", "      BUSTER_DRAW_NEXT: '5'\n    steps: []\n", "a collector without the first's steps" },
        { 0, "    needs: [draw-1, collect-1, draw-2, collect-2, draw-3, collect-3, draw-4, collect-4]", "    needs: [draw-1, collect-1, draw-2, collect-2, draw-3, collect-3, draw-4]", "a verdict before the last draw's assignment" },
        { 0, "    if: ${{ !cancelled() }}\n    runs-on: ubuntu-26.04\n    timeout-minutes: 10", "    if: success()\n    runs-on: ubuntu-26.04\n    timeout-minutes: 10", "a verdict skipped after a failure" },
        { 0, "          pattern: ${{ inputs.host_arch }}-O${{ inputs.optimization }}-*", "          pattern: ${{ inputs.host_arch }}-O${{ inputs.optimization }}-${{ github.run_attempt }}-*", "a verdict blind to the attempt a rerun keeps" },
        { 0, "          if [ \"$path\" != vector ]; then", "          if false; then", "a drawn row on the scalar path" },
        { 0, "            \"$RUNNER_TEMP/vector-draw-bin\" settle\n", "            true\n", "a verdict that downloads before the listing names its ledgers" },
        { 0, "            .github/actions/vector-runtime\n            .github/actions/download-artifact-retry\n          sparse-checkout-cone-mode: false\n\n      # This job starts", "            .github/actions/download-artifact-retry\n          sparse-checkout-cone-mode: false\n\n      # This job starts", "a verdict's checkout without the runtime its wait runs in" },
        { 0, "            .github/actions/vector-runtime\n            .github/actions/download-artifact-retry\n          sparse-checkout-cone-mode: false\n\n      # This job starts", "            .github/actions/vector-runtime\n          sparse-checkout-cone-mode: false\n\n      # This job starts", "a verdict's checkout without the download retry action" },
        { 0, "      - name: Download the vector row's draws, assignments and evidence\n        uses: ./.vector-draw-script/.github/actions/download-artifact-retry\n", "      - name: Download the vector row's draws, assignments and evidence\n        uses: actions/download-artifact@9000827ccba6bdab643e8b6fd33ac0654aef8333 # v8.0.2\n", "a verdict without download retries" },
    };
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        const Text files[] = { row, host_isa, settings, probe, script };
        const Text changed = changes_mutant(files[mutants[i].file], NULL, mutants[i].before, mutants[i].after, &found);
        const bool valid = changes_vector_policy(mutants[i].file == 0 ? changed : row, mutants[i].file == 1 ? changed : host_isa, mutants[i].file == 2 ? changed : settings,
                                                 mutants[i].file == 3 ? changed : probe, mutants[i].file == 4 ? changed : script);
        changes_expect(test, found && !valid, "vector policy rejects a probe, target or assignment out of step", text_c(mutants[i].name));
    }
}

// The step named NAME in TEXT, at or after AFTER, whose lines up to the next step hold every one of the NULL-terminated
// NEEDLES and none of AVOID (NULL for none): the step's start, or NULL.
static const char* changes_step_holding(const char* after, const char* name, const char* const* needles, const char* avoid)
{
    char line[256];
    snprintf(line, sizeof(line), "\n      - name: %s\n", name);
    const char* step = after != NULL ? strstr(after, line) : NULL;
    const char* next = step != NULL ? strstr(step + 1, "\n      - ") : NULL;
    const size_t length = step == NULL ? 0 : next != NULL ? (size_t)(next - step) : strlen(step);
    bool valid = step != NULL;
    for (uint32_t i = 0; valid && needles[i] != NULL; i += 1)
    {
        const char* at = strstr(step, needles[i]);
        valid = at != NULL && (size_t)(at - step) < length;
    }
    const char* avoided = valid && avoid != NULL ? strstr(step, avoid) : NULL;
    valid = valid && (avoided == NULL || (size_t)(avoided - step) >= length);
    return valid ? step : NULL;
}

// The AVX-512 jobs' draws (.github/workflows/drawn.yml, #2924): its draws are changes_draw_scaffold's; its first draw
// has 3 candidates per item, which src/buster/tools/ci/vector-draw.c's table names: the fuzz row's two items fl1
// and fw1 (#5468), the wavefront row's w1 to w3 (#5966), and the build's regressions' three, each running its shard of build_regression.c's checks by the
// take's count (#4618); and every draw and collector of a job fails fast where its job's workflow did; each job's own
// steps, between the draw's record and the item's evidence, run only for a candidate that took an item; and its
// ledgers and verdict are the job's row's. The fuzz row's fl1 item runs the expanded linker fuzzer in one tree for the
// explicit vector target, between the sanitizers' fatal policy with its detectors' proofs and the audit of every
// report: the default entry (fuzz.c), its override (tests/fuzz_entry_override.c) and the crash-replay proof
// (tests/fuzz_entry_probe.c). Each build must run an ordinary command. Later builds compile only the selected entry.
// The check covers the input limit (100,000 on a schedule or dispatch), seeds, planted abort and exact replay.
// On a scheduled run, once the tree builds, later campaigns must run even if an earlier one fails. The fw1 item builds
// src/tests/compiler/fuzz.c with clang for the same target, seeds it from src/samples/compiler, fuzzes it and proves
// its planted crash preservation and exact replay. Every run keeps the campaigns' records, a failed one alone the
// executables.
// The wavefront row's items (#5466, #5966) run wf_gates' every gate between them, w1 all that w2 and w3 don't name, for the
// explicit vector target, without LLVM's static
// libraries, from its corpora in the row's own offline bundle, and a failed run keeps its working directory.
#define BUSTER_CHANGES_DRAWN_WORKFLOW ".github/workflows/drawn.yml"
static bool changes_drawn_policy(Text drawn, Text script)
{
    const char* text = text_terminated(drawn);
    static const char* const required[] = {
        "\n        candidate: ${{ fromJSON(inputs.configurations == 'wavefront memory thread' && '[1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]' || ((inputs.row == 'regressions' || inputs.row == 'wavefront') && '[1, 2, 3, 4, 5, 6, 7, 8, 9]' || '[1, 2, 3, 4, 5, 6]')) }}\n",
        "\n      BUSTER_DRAW_CANDIDATES: ${{ inputs.configurations == 'wavefront memory thread' && '15' || ((inputs.row == 'regressions' || inputs.row == 'wavefront') && '9' || '6') }}\n",
        "\n  BUSTER_DRAW_CONFIGURATIONS: ${{ inputs.configurations }}\n",
        "\n          TMPDIR=\"$RUNNER_TEMP\" \"$RUNNER_TEMP/build-regression\" --shard \"$BUSTER_SHARD/$BUSTER_VECTOR_SHARDS\"\n",
        "\n                  settings=(BUSTER_HOST_ARCH=vector BUSTER_SANITIZER=address BUSTER_SANITIZER_OPTIMIZATION=3 BUSTER_FUZZ_AVAILABLE=1 BUSTER_LINKER=lld)\n",
        "\n  BUSTER_DRAW_ROW: ${{ inputs.row }}\n",
        "\n          ref: ${{ github.sha }}\n          persist-credentials: false\n",
    };
    bool valid = changes_draw_scaffold(text, "job-steps", "${{ inputs.row }}", "${{ inputs.row }}-*");
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && strstr(text, required[i]) != NULL;
    }
    valid = valid && changes_count(text, "\n      fail-fast: ${{ github.event_name == 'pull_request' || github.event_name == 'merge_group' }}\n") == 4;
    valid = valid && changes_count(text, "\n    timeout-minutes: ${{ (github.event_name == 'pull_request' || github.event_name == 'merge_group') && 15 || fromJSON('{\"regressions\":50,\"fuzz\":50,\"wavefront\":30}')[inputs.row] }}\n") == 4;
    const char* script_text = text_terminated(script);
    static const char fuzz_table[] =
        "\n        else if (strcmp(draw_row, \"fuzz\") == 0)\n"
        "        {\n"
        "            configurations[0] = format_alloc(\"%s\", \"fuzz\");\n"
        "            configuration_count = 1;\n"
        "            every_items[0] = format_alloc(\"%s\", \"fl1\");\n"
        "            every_items[1] = format_alloc(\"%s\", \"fw1\");\n"
        "            every_count = 2;\n"
        "        }\n";
    static const char regressions_table[] =
        "\n        if (strcmp(draw_row, \"regressions\") == 0)\n"
        "        {\n"
        "            configurations[0] = format_alloc(\"%s\", \"regressions\");\n"
        "            configuration_count = 1;\n"
        "            every_items[0] = format_alloc(\"%s\", \"r1\");\n"
        "            every_items[1] = format_alloc(\"%s\", \"r2\");\n"
        "            every_items[2] = format_alloc(\"%s\", \"r3\");\n"
        "            every_count = 3;\n"
        "        }\n";
    // The wavefront row's items: w1 to w3 (#5966) alone, or with the MSan and TSan items m1 and t1, as its caller asks
    // (#5467).
    static const char wavefront_table[] =
        "\n        else if (strcmp(draw_row, \"wavefront\") == 0)\n"
        "        {\n"
        "            const char* draw_configurations = getenv(\"BUSTER_DRAW_CONFIGURATIONS\");\n"
        "            if (draw_configurations == NULL || draw_configurations[0] == 0 || strcmp(draw_configurations, \"wavefront\") == 0)\n"
        "            {\n"
        "                configurations[0] = format_alloc(\"%s\", \"wavefront\");\n"
        "                configuration_count = 1;\n"
        "            }\n"
        "            else if (strcmp(draw_configurations, \"wavefront memory thread\") == 0)\n"
        "            {\n"
        "                configurations[0] = format_alloc(\"%s\", \"wavefront\");\n"
        "                configurations[1] = format_alloc(\"%s\", \"memory\");\n"
        "                configurations[2] = format_alloc(\"%s\", \"thread\");\n"
        "                configuration_count = 3;\n"
        "            }\n"
        "            else\n"
        "            {\n"
        "                fprintf(stderr, \"vector-draw: the wavefront row has no configurations %s\\n\", draw_configurations);\n"
        "                exit(1);\n"
        "            }\n"
        "            // The first ones get the faster runners. On a merge-queue candidate w1 takes longest and then w3.\n"
        "            every_items[0] = format_alloc(\"%s\", \"w1\");\n"
        "            every_items[1] = format_alloc(\"%s\", \"w3\");\n"
        "            every_items[2] = format_alloc(\"%s\", \"w2\");\n"
        "            every_items[3] = format_alloc(\"%s\", \"m1\");\n"
        "            every_items[4] = format_alloc(\"%s\", \"t1\");\n"
        "            every_count = 5;\n"
        "        }\n";
    valid = valid && strstr(script_text, fuzz_table) != NULL && strstr(script_text, regressions_table) != NULL &&
            strstr(script_text, wavefront_table) != NULL;
    // The wavefront gates (#5466): the explicit vector target without LLVM's static libraries, the row's own offline
    // bundle, its corpora read from it, every gate run for the vector target, and a failed run's directory kept.
    static const char* const wavefront_required[] = {
        "\n                  settings=(BUSTER_HOST_ARCH=vector BUSTER_HOSTED_LLVM_LIBRARIES=0)\n",
        "\n          wavefront-inputs: ${{ inputs.row == 'wavefront' && inputs.wavefront-inputs || '' }}\n",
    };
    for (uint32_t i = 0; i < sizeof(wavefront_required) / sizeof(wavefront_required[0]); i += 1)
    {
        valid = valid && strstr(text, wavefront_required[i]) != NULL;
    }
    static const char* const wavefront_read[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront'\n",
        "\n          \"$RUNNER_TEMP/fetch-pinned\" wavefront \"$RUNNER_TEMP/wavefront-inputs\"\n",
        NULL,
    };
    static const char* const wavefront_run[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION == 'wavefront'\n",
        "\n              w1) gates=(--except self,san,calls --keep-tmp) ;;\n              w2) gates=(--only build,san) ;;\n              w3)\n                  gates=(--only build,self,calls)\n"
        "                  if [ \"$GITHUB_EVENT_NAME\" = pull_request ]; then gates=(--only build,self); fi\n                  ;;\n              *) ",
        "\n          \"$RUNNER_TEMP/wf_gates\" \"${gates[@]}\" --arch vector --inputs \"$RUNNER_TEMP/wavefront-inputs\" --clang \"$(command -v clang)\" \\\n",
        "\n            --tmp /dev/shm/wf_gates --require-qemu 2>&1 | tee \"$RUNNER_TEMP/wf_gates.log\"\n",
        NULL,
    };
    static const char* const wavefront_isa_test[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION == 'wavefront' && env.BUSTER_VECTOR_ITEM == 'w1'\n",
        "\n          \"$RUNNER_TEMP/wf_host_isa_test\" --repo . --require-avx512\n",
        NULL,
    };
    static const char* const wavefront_host_diff[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION == 'wavefront' && env.BUSTER_VECTOR_ITEM == 'w1' && github.event_name != 'pull_request'\n",
        "\n          \"$RUNNER_TEMP/wf_gates\" --only build,versions --arch v3 --linker clang --inputs \"$RUNNER_TEMP/wavefront-inputs\" --clang \"$(command -v clang)\" \\\n"
        "            --parent-cc /dev/shm/wf_gates/buster-cc --parent-opt /dev/shm/wf_gates/buster-opt \\\n",
        "\n            --tmp /dev/shm/wf_gates_v3 --keep-tmp --require-qemu 2>&1 | tee \"$RUNNER_TEMP/wf_gates_v3.log\"\n",
        NULL,
    };
    // The sanitizer items (#5467): a sanitizer item's settings name its sanitizer; the fatal policy and its detector's
    // proof, then its gate, MSan's with the comparison with clang's machine code beside it (#6249) or TSan's on the pipeline
    // with Csmith's programs (#5524), the integer code for floating constants (#6274) and the checker's own tests beside it, and the audit of every
    // report; a failed run keeps them.
    static const char* const wavefront_policy[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION != 'wavefront'\n",
        "\n          \"$RUNNER_TEMP/sanitizers\" configure \"$RUNNER_TEMP/sanitizer-reports\"\n",
        "\n          \"$RUNNER_TEMP/sanitizers\" probe \"$RUNNER_TEMP/sanitizer-probes\"\n",
        NULL,
    };
    static const char* const wavefront_msan[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION == 'memory'\n",
        "\n          \"$RUNNER_TEMP/wf_gates\" --only msan,equiv --arch vector --other-arch v3 --inputs \"$RUNNER_TEMP/wavefront-inputs\" --clang \"$(command -v clang)\" \\\n",
        NULL,
    };
    static const char* const wavefront_tsan[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION == 'thread'\n",
        "\n          \"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen,kernels --arch vector --inputs \"$RUNNER_TEMP/wavefront-inputs\" --clang \"$(command -v clang)\" \\\n",
        NULL,
    };
    static const char* const wavefront_audit[] = {
        "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION != 'wavefront' }}\n",
        "\n          \"$RUNNER_TEMP/sanitizers\" audit \"$RUNNER_TEMP/sanitizer-reports\"\n",
        NULL,
    };
    static const char* const wavefront_kept[] = {
        "\n        if: failure() && env.BUSTER_SHARD != '' && inputs.row == 'wavefront'\n",
        "\n            /dev/shm/wf_gates\n",
        "\n            ${{ runner.temp }}/sanitizer-reports\n",
        NULL,
    };
    valid = valid && strstr(text, "\n                  if [ \"$BUSTER_DRAW_CONFIGURATION\" != wavefront ]; then settings+=(\"BUSTER_SANITIZER=$BUSTER_DRAW_CONFIGURATION\"); fi\n") != NULL;
    const char* gates = changes_step_holding(text, "Read the wavefront corpora from the offline bundle", wavefront_read, NULL);
    gates = changes_step_holding(gates, "Check the AVX2 vector layer against AVX-512 instructions", wavefront_isa_test, NULL);
    gates = changes_step_holding(gates, "Run the wavefront gates", wavefront_run, NULL);
    gates = changes_step_holding(gates, "Compare Zen 5 and AVX2 objects, messages and C++ output", wavefront_host_diff, NULL);
    gates = changes_step_holding(gates, "Set fatal sanitizer policy and verify the wavefront item's detector", wavefront_policy, NULL);
    gates = changes_step_holding(gates, "Run the wavefront gates under MemorySanitizer", wavefront_msan, NULL);
    gates = changes_step_holding(gates, "Run the wavefront gates under ThreadSanitizer on the two-thread pipeline", wavefront_tsan, NULL);
    gates = changes_step_holding(gates, "Reject every unexpected sanitizer diagnostic of the wavefront gates", wavefront_audit, NULL);
    gates = changes_step_holding(gates, "Preserve the failed wavefront gates' logs and reproducers", wavefront_kept, NULL);
    valid = valid && gates != NULL;
    // The fuzz campaigns, in their order: each step holds what it must. Two items share the row: fl1 runs the
    // expanded linker fuzzer (default entry, override and planted crash-replay proof) in one tree for the explicit
    // vector target, and fw1 builds and fuzzes the Wavefront C17 target with the label check and its own planted
    // crash-replay proof; every campaign step is gated to its item.
    static const char* const policy[] = { "\n          \"$RUNNER_TEMP/sanitizers\" configure \"$RUNNER_TEMP/sanitizer-reports\"\n",
                                          "\n          \"$RUNNER_TEMP/sanitizers\" probe \"$RUNNER_TEMP/sanitizer-probes\"\n", NULL };
    static const char* const parent_objects[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fl1' && github.event_name == 'merge_group'\n",
        "\n          \"$RUNNER_TEMP/parent-objects-bin\" setup\n",
        NULL,
    };
    static const char* const import_build[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fl1'\n",
        "\n          BUSTER_FUZZ_CAMPAIGN: linker\n          BUSTER_FUZZ_ENTRY: src/tests/fuzz.c\n",
        "\n        run: &fuzz-build |\n",
        "\n          \"$compiler\" --help > \"$campaign/help.txt\"\n",
        "if [ \"$BUSTER_FUZZ_CAMPAIGN\" != linker ] && ! grep -Eq '^build\\.sh: Release: 1 files compiled, ' \"$campaign/build.log\"; then\n",
        NULL,
    };
    static const char* const import_run[] = {
        "\n          BUSTER_FUZZ_CAMPAIGN: linker\n",
        "\n        run: &fuzz-run |\n",
        "\n          clang -shared -fPIC \"$campaign/seeds/seed.c\" -o \"$campaign/corpus/shared.elf\"\n",
        "\n          clang -c -march=x86-64 \"$campaign/seeds/seed.c\" -o \"$campaign/corpus/object.elf\"\n",
        "\n          ar rcs \"$campaign/corpus/archive.a\" \"$campaign/seeds/seed-debug.o\"\n",
        "\n          objcopy --dump-section .debug_info=\"$campaign/seeds/debug.info\" \"$campaign/seeds/seed-debug.o\"\n",
        "\n          zstd -q -c -- \"$campaign/seeds/debug.info\" > \"$campaign/corpus/debug.zst\"\n",
        "\n          printf 'SECTIONS { .text : { *(.text*) } }\\n' > \"$campaign/corpus/script.ld\"\n",
        "\n          if [ \"$GITHUB_EVENT_NAME\" = schedule ] || [ \"$GITHUB_EVENT_NAME\" = workflow_dispatch ]; then runs=100000; fi\n",
        "\n          if [ \"$BUSTER_FUZZ_CAMPAIGN\" = linker-override ]; then runs=100; fi\n",
        "\n          \"$BUSTER_COMPILER\" --fuzz -seed=133 -runs=\"$runs\" -max_len=65536 -timeout=10 -rss_limit_mb=4096 \\\n",
        "\n            -artifact_prefix=\"$campaign/artifacts/\" \"$campaign/corpus\" 2>&1 | tee \"$campaign/fuzzer.log\"\n",
        "\n              grep -Fq 'Buster fuzz entry: ELF import' \"$campaign/fuzzer.log\"\n",
        NULL,
    };
    static const char* const override_build[] = {
        "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fl1' && steps.fuzz-build-linker.outcome == 'success' && (success() || (github.event_name != 'pull_request' && github.event_name != 'merge_group')) }}\n",
        "\n          BUSTER_FUZZ_CAMPAIGN: linker-override\n          BUSTER_FUZZ_ENTRY: src/tests/fuzz_entry_override.c\n",
        "\n        run: *fuzz-build\n",
        NULL,
    };
    static const char* const override_run[] = {
        "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fl1' && steps.fuzz-build-linker-override.outcome == 'success' }}\n",
        "\n          BUSTER_FUZZ_CAMPAIGN: linker-override\n",
        "\n        run: *fuzz-run\n",
        NULL,
    };
    static const char* const proof_build[] = {
        "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fl1' && steps.fuzz-build-linker.outcome == 'success' && (success() || (github.event_name != 'pull_request' && github.event_name != 'merge_group')) }}\n",
        "\n          BUSTER_FUZZ_CAMPAIGN: crash-replay-proof\n          BUSTER_FUZZ_ENTRY: src/tests/fuzz_entry_probe.c\n",
        "\n        run: *fuzz-build\n",
        NULL,
    };
    static const char* const proof[] = {
        "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fl1' && steps.fuzz-build-probe.outcome == 'success' }}\n",
        "\n          printf %s BUSTER_FUZZ_ENTRY_PROBE > \"$campaign/corpus/trigger\"\n",
        "\n          planted \"$BUSTER_COMPILER\" --fuzz -seed=133 -runs=2 -artifact_prefix=\"$campaign/artifacts/\" \\\n",
        "\n          test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/fuzzer.log\"\n",
        "\n          test \"${#artifacts[@]}\" -eq 1\n          cmp \"$campaign/corpus/trigger\" \"${artifacts[0]}\"\n",
        "\n          test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/fuzzer-replay.log\"\n",
        "\n          test \"${#reports[@]}\" -eq 2\n",
        "\n              grep -Fq 'in buster_fuzz_test_input' \"$report\"\n              grep -Fq 'src/tests/fuzz_entry_probe.c:' \"$report\"\n",
        NULL,
    };
    static const char* const fuzz_wavefront_build[] = {
        "\n        id: fuzz-build-wavefront\n        if: env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fw1'\n",
        "\n          mapfile -d '' -t host_flags < <(./build.sh print-host-flags)\n",
        "\n          clang -O0 -g \"${host_flags[@]}\" -fno-strict-aliasing -fsanitize=fuzzer,address,undefined \\\n",
        "\n            -fno-omit-frame-pointer -DBUSTER_WF_CHECK_LABELS=1 -Wall -Wextra -Werror -Isrc \\\n",
        "\n            src/tests/compiler/fuzz.c -o \"$campaign/wf_fuzz\" -lm 2>&1 | tee \"$campaign/build.log\"\n",
        "\n          \"$campaign/wf_fuzz\" -help=1 > \"$campaign/help.txt\" 2>&1\n",
        NULL,
    };
    static const char* const fuzz_wavefront_run[] = {
        "\n        if: env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fw1'\n",
        "\n          done < <(find src/samples/compiler -type f \\( -name '*.c' -o -name '*.h' \\) -print0 | sort -z)\n",
        "\n          if [ \"$GITHUB_EVENT_NAME\" = schedule ] || [ \"$GITHUB_EVENT_NAME\" = workflow_dispatch ]; then runs=100000; fi\n",
        "\n          \"$campaign/wf_fuzz\" -seed=133 -runs=\"$runs\" -max_len=8192 -timeout=5 -rss_limit_mb=4096 \\\n",
        "\n            -artifact_prefix=\"$campaign/artifacts/\" \"$campaign/corpus\" 2>&1 | tee \"$campaign/fuzzer.log\"\n",
        NULL,
    };
    static const char* const fuzz_wavefront_proof[] = {
        "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz' && env.BUSTER_VECTOR_ITEM == 'fw1' && steps.fuzz-build-wavefront.outcome == 'success' }}\n",
        "\n          planted() { env BUSTER_WF_FUZZ_PROBE=1 \\\n",
        "\n          printf %s BUSTER_FUZZ_ENTRY_PROBE > \"$campaign/proof/corpus/trigger\"\n",
        "\n          planted \"$campaign/wf_fuzz\" -seed=133 -runs=2 -artifact_prefix=\"$campaign/proof/artifacts/\" \\\n",
        "\n          test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/proof/fuzzer.log\"\n",
        "\n          test \"${#artifacts[@]}\" -eq 1\n          cmp \"$campaign/proof/corpus/trigger\" \"${artifacts[0]}\"\n",
        "\n          test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/proof/fuzzer-replay.log\"\n",
        "\n          test \"${#reports[@]}\" -eq 2\n",
        "\n              grep -Fq 'in LLVMFuzzerTestOneInput' \"$report\"\n              grep -Fq 'src/tests/compiler/fuzz.c:' \"$report\"\n",
        NULL,
    };
    static const char* const audit[] = { "\n        if: ${{ !cancelled() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz' }}\n",
                                         "\n          \"$RUNNER_TEMP/sanitizers\" audit \"$RUNNER_TEMP/sanitizer-reports\"\n", NULL };
    static const char* const records[] = { "\n        if: always() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz'\n",
                                           "\n          name: libfuzzer-${{ env.BUSTER_VECTOR_ITEM }}-${{ github.run_attempt }}\n",
                                           "\n            ${{ runner.temp }}/fuzz-linker\n",
                                           "\n            ${{ runner.temp }}/fuzz-linker-override\n",
                                           "\n            ${{ runner.temp }}/fuzz-crash-replay-proof\n",
                                           "\n            ${{ runner.temp }}/fuzz-wavefront\n",
                                           "\n            !${{ runner.temp }}/fuzz-*/compiler\n",
                                           "\n            !${{ runner.temp }}/fuzz-wavefront/wf_fuzz\n",
                                           "\n            ${{ runner.temp }}/sanitizer-reports\n",
                                           "\n            ${{ runner.temp }}/sanitizer-probes\n", NULL };
    static const char* const executables[] = { "\n        if: failure() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz'\n",
                                               "\n          name: libfuzzer-executables-${{ env.BUSTER_VECTOR_ITEM }}-${{ github.run_attempt }}\n",
                                               "\n            build/compiler\n",
                                               "\n            build/compile_commands.json\n",
                                               "\n            ${{ runner.temp }}/fuzz-*/compiler\n",
                                               "\n            ${{ runner.temp }}/fuzz-wavefront/wf_fuzz\n", NULL };
    const char* campaign = changes_step_holding(text, "Set fatal sanitizer policy and verify detectors", policy, NULL);
    campaign = changes_step_holding(campaign, "Set up verified first-parent compiler objects for the linker fuzzer", parent_objects, NULL);
    campaign = changes_step_holding(campaign, "Build the linker fuzzer's entry and check ordinary dispatch", import_build, NULL);
    campaign = changes_step_holding(campaign, "Fuzz the linker with retained seeds and deterministic mutation seed", import_run, NULL);
    campaign = changes_step_holding(campaign, "Build the linker override's entry and check ordinary dispatch", override_build, NULL);
    campaign = changes_step_holding(campaign, "Fuzz the linker override with retained seeds and deterministic mutation seed", override_run, NULL);
    campaign = changes_step_holding(campaign, "Build the crash-replay proof's planted entry and check ordinary dispatch", proof_build, NULL);
    campaign = changes_step_holding(campaign, "Prove entry override, crash preservation and exact-input replay", proof, NULL);
    campaign = changes_step_holding(campaign, "Build the Wavefront C17 fuzzer and check its options", fuzz_wavefront_build, NULL);
    campaign = changes_step_holding(campaign, "Seed and fuzz the Wavefront C17 compiler with deterministic mutation seed", fuzz_wavefront_run, NULL);
    campaign = changes_step_holding(campaign, "Prove Wavefront crash preservation and exact-input replay", fuzz_wavefront_proof, NULL);
    campaign = changes_step_holding(campaign, "Reject every unexpected sanitizer diagnostic", audit, NULL);
    campaign = changes_step_holding(campaign, "Preserve every campaign's corpus, crash inputs, logs and reports", records, "\n            build/");
    campaign = changes_step_holding(campaign, "Preserve the failed run's executables and compile commands", executables, NULL);
    valid = valid && campaign != NULL;
    // Each job's steps: every step after the draw's record, up to the item's evidence, runs only with an item.
    const char* first = strstr(text, "\n      - name: Record the draw\n");
    const char* last = strstr(text, "\n      - name: Write the vector item's evidence\n");
    valid = valid && first != NULL && last != NULL && first < last && first < campaign && campaign < last;
    uint32_t steps = 0;
    for (const char* step = first != NULL ? strstr(first + 1, "\n      - name: ") : NULL; valid && step != NULL && step < last; step = strstr(step + 1, "\n      - name: "))
    {
        const char* next = strstr(step + 1, "\n      - ");
        const char* gate = strstr(step, "\n        if: ");
        const char* gate_end = gate != NULL ? strchr(gate + 1, '\n') : NULL;
        const char* item = gate != NULL ? strstr(gate, "env.BUSTER_SHARD != ''") : NULL;
        valid = gate != NULL && gate_end != NULL && item != NULL && item < gate_end && (next == NULL || gate < next);
        steps += 1;
    }
    return valid && steps >= 18;
}

static void changes_test_drawn_policy(ChangesTest* test, Text drawn, Text script)
{
    changes_expect(test, changes_drawn_policy(drawn, script), "drawn policy: the AVX-512 jobs' draws, campaigns and gates", (Text){ 0 });
    static const struct
    {
        uint32_t file;
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { 0, "&& '[1, 2, 3, 4, 5, 6, 7, 8, 9]' || '[1, 2, 3, 4, 5, 6]')) }}\n", "&& '[1, 2, 3, 4, 5, 6, 7, 8, 9]' || '[1, 2, 3]')) }}\n", "a two-item row drawn with three candidates" },
        { 0, "&& '[1, 2, 3, 4, 5, 6, 7, 8, 9]'", "&& '[1, 2, 3, 4, 5, 6, 7, 8]'", "a draw of fewer than 3 candidates per regressions item" },
        { 0, "      BUSTER_DRAW_CANDIDATES: ${{ inputs.configurations == 'wavefront memory thread' && '15' || ((inputs.row == 'regressions' || inputs.row == 'wavefront') && '9' || '6') }}\n", "      BUSTER_DRAW_CANDIDATES: '3'\n", "a collector waiting for other candidates than the draw's" },
        { 0, "inputs.configurations == 'wavefront memory thread' && '15' || ((inputs.row == 'regressions' || inputs.row == 'wavefront') && '9' || '6')", "inputs.configurations == 'wavefront memory thread' && '15' || ((inputs.row == 'regressions' || inputs.row == 'wavefront') && '9' || '5')", "a job's collector waiting for fewer candidates than the draw's" },
        { 1, "            configurations[0] = format_alloc(\"%s\", \"fuzz\");\n            configuration_count = 1;\n            every_items[0] = format_alloc(\"%s\", \"fl1\");\n            every_items[1] = format_alloc(\"%s\", \"fw1\");\n            every_count = 2;\n", "            configurations[0] = format_alloc(\"%s\", \"fuzz\");\n            configuration_count = 1;\n            every_items[0] = format_alloc(\"%s\", \"fl1\");\n            every_count = 1;\n", "the fuzz campaigns drawn as one item again" },
        { 1, "            every_items[0] = format_alloc(\"%s\", \"r1\");\n            every_items[1] = format_alloc(\"%s\", \"r2\");\n            every_items[2] = format_alloc(\"%s\", \"r3\");\n", "            every_items[0] = format_alloc(\"%s\", \"r1\");\n", "the build's regressions drawn as one item again" },
        { 1, "            every_items[0] = format_alloc(\"%s\", \"w1\");\n            every_items[1] = format_alloc(\"%s\", \"w3\");\n            every_items[2] = format_alloc(\"%s\", \"w2\");\n            every_items[3] = format_alloc(\"%s\", \"m1\");\n            every_items[4] = format_alloc(\"%s\", \"t1\");\n            every_count = 5;\n", "            every_items[0] = format_alloc(\"%s\", \"w1\");\n            every_items[1] = format_alloc(\"%s\", \"w3\");\n            every_items[2] = format_alloc(\"%s\", \"w2\");\n            every_count = 3;\n", "the wavefront gates without their sanitizer items" },
        { 1, "            else if (strcmp(draw_configurations, \"wavefront memory thread\") == 0)\n            {\n                configurations[0] = format_alloc(\"%s\", \"wavefront\");\n                configurations[1] = format_alloc(\"%s\", \"memory\");\n                configurations[2] = format_alloc(\"%s\", \"thread\");\n                configuration_count = 3;\n            }\n", "            else if (strcmp(draw_configurations, \"wavefront memory thread\") == 0)\n            {\n                configurations[0] = format_alloc(\"%s\", \"wavefront\");\n                configuration_count = 1;\n            }\n", "the wavefront row's sanitizer configurations dropped" },
        { 0, "inputs.configurations == 'wavefront memory thread' && '[1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]'", "inputs.configurations == 'wavefront memory thread' && '[1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12]'", "a draw of fewer than 3 candidates per wavefront item" },
        { 0, "  BUSTER_DRAW_CONFIGURATIONS: ${{ inputs.configurations }}\n", "", "the wavefront row blind to its caller's configurations" },
        { 0, "if [ \"$BUSTER_DRAW_CONFIGURATION\" != wavefront ]; then settings+=(\"BUSTER_SANITIZER=$BUSTER_DRAW_CONFIGURATION\"); fi", "true", "a wavefront sanitizer item without its sanitizer's settings" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only msan,equiv --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only equiv --arch vector", "the MemorySanitizer item running no MSan gate" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only msan,equiv --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only msan --arch vector", "the drivers' machine code compared with clang's by no item" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen,kernels --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only msan,csmith,number,gen,kernels --arch vector", "the ThreadSanitizer item running no TSan gate" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen,kernels --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only tsan,number,gen,kernels --arch vector", "Csmith's programs run by no item" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen,kernels --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,gen,kernels --arch vector", "the integer code for floating constants run by no item" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen,kernels --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,kernels --arch vector", "wf_gen's programs run by no item" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen,kernels --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only tsan,csmith,number,gen --arch vector", "the checker of the machine code, the kernels and the vector layer tested by no item" },
        { 0, "            --parent-cc /dev/shm/wf_gates/buster-cc --parent-opt /dev/shm/wf_gates/buster-opt \\\n", "            --parent-cc /dev/shm/wf_gates_v3/buster-cc --parent-opt /dev/shm/wf_gates_v3/buster-opt \\\n", "the AVX2 drivers compared with themselves" },
        { 0, "env.BUSTER_DRAW_CONFIGURATION == 'thread'\n", "env.BUSTER_DRAW_CONFIGURATION == 'memory'\n", "the TSan gate on the MSan item" },
        { 0, "          \"$RUNNER_TEMP/sanitizers\" audit \"$RUNNER_TEMP/sanitizer-reports\"\n\n      # A failed run keeps", "          true\n\n      # A failed run keeps", "the wavefront sanitizer items without their reports' audit" },
        { 0, "          \"$RUNNER_TEMP/sanitizers\" probe \"$RUNNER_TEMP/sanitizer-probes\"\n\n      # MemorySanitizer", "\n      # MemorySanitizer", "the wavefront sanitizer items without their detectors' proofs" },
        { 0, "inputs.row == 'wavefront' && env.BUSTER_DRAW_CONFIGURATION == 'wavefront'\n", "inputs.row == 'wavefront'\n", "the wavefront gates on a sanitizer item too" },
        { 0, "settings=(BUSTER_HOST_ARCH=vector BUSTER_HOSTED_LLVM_LIBRARIES=0)", "settings=(BUSTER_HOST_ARCH=native BUSTER_HOSTED_LLVM_LIBRARIES=0)", "the wavefront gates on the native target" },
        { 0, "--arch vector --inputs", "--inputs", "the wavefront gates for the 9700X's znver5 target" },
        { 0, "\"$RUNNER_TEMP/wf_gates\" \"${gates[@]}\" --arch vector", "\"$RUNNER_TEMP/wf_gates\" --only build,self --arch vector", "the wavefront gates run in part" },
        { 0, "w1) gates=(--except self,san,calls --keep-tmp) ;;", "w1) gates=(--except self,san,calls,rad --keep-tmp) ;;", "a wavefront gate that no item runs" },
        { 0, "w1) gates=(--except self,san,calls --keep-tmp) ;;", "w1) gates=(--except self,opt,san,calls --keep-tmp) ;;", "the optimizing compiler's suites that no item runs" },
        { 0, "w2) gates=(--only build,san) ;;", "w2) gates=(--only build) ;;", "the sanitized drivers' gate that no item runs" },
        { 0, "                  gates=(--only build,self,calls)\n", "                  gates=(--only build,self)\n", "generated calls missing from every item" },
        { 0, "then gates=(--only build,self); fi", "then gates=(--only build); fi", "a pull request without the drivers' own fixtures" },
        { 0, "if [ \"$GITHUB_EVENT_NAME\" = pull_request ]; then gates=", "if [ \"$GITHUB_EVENT_NAME\" != schedule ]; then gates=", "a merge-queue candidate without the generated calls" },
        { 0, "env.BUSTER_VECTOR_ITEM == 'w1' && github.event_name != 'pull_request'\n", "env.BUSTER_VECTOR_ITEM == 'w1' && github.event_name != 'merge_group'\n", "a merge-queue candidate without the Zen 5 vs AVX2 output comparison" },
        { 0, "w1) gates=(--except self,san,calls --keep-tmp) ;;", "w1) gates=(--except self,san --keep-tmp) ;;", "generated calls repeated on the comparison runner" },
        { 0, "            --tmp /dev/shm/wf_gates --require-qemu 2>&1 | tee \"$RUNNER_TEMP/wf_gates.log\"\n", "            --tmp /dev/shm/wf_gates 2>&1 | tee \"$RUNNER_TEMP/wf_gates.log\"\n", "the hosted wavefront gates skip a missing QEMU's start check" },
        { 0, "          \"$RUNNER_TEMP/wf_host_isa_test\" --repo . --require-avx512\n", "          \"$RUNNER_TEMP/wf_host_isa_test\" --repo .\n", "the drawn AVX-512 vector-layer test without --require-avx512" },
        { 0, "      - name: Check the AVX2 vector layer against AVX-512 instructions\n", "      - name: Check nothing\n", "the AVX2 vector-layer comparison dropped" },
        { 0, "--only build,versions --arch v3", "--only build --arch v3", "the Zen 5 vs AVX2 output comparison dropped" },
        { 0, "--arch vector --other-arch v3", "--arch vector", "the AVX2 drivers' machine code judged by no item" },
        { 0, "      - name: Read the wavefront corpora from the offline bundle\n", "      - name: Read nothing\n", "the wavefront gates without their corpora" },
        { 0, "          wavefront-inputs: ${{ inputs.row == 'wavefront' && inputs.wavefront-inputs || '' }}\n", "", "the wavefront row without its offline bundle" },
        { 0, "            /dev/shm/wf_gates\n", "", "a failed wavefront run's reproducers dropped" },
        { 0, "\"$RUNNER_TEMP/build-regression\" --shard \"$BUSTER_SHARD/$BUSTER_VECTOR_SHARDS\"\n", "\"$RUNNER_TEMP/build-regression\"\n", "every regressions item running every check" },
        { 0, "--shard \"$BUSTER_SHARD/$BUSTER_VECTOR_SHARDS\"", "--shard \"$BUSTER_SHARD/3\"", "a regressions shard count of the step's own" },
        { 0, "settings=(BUSTER_HOST_ARCH=vector BUSTER_SANITIZER=address", "settings=(BUSTER_HOST_ARCH=native BUSTER_SANITIZER=address", "the fuzz campaigns on the native target" },
        { 0, "          BUSTER_FUZZ_CAMPAIGN: linker\n          BUSTER_FUZZ_ENTRY: src/tests/fuzz.c\n", "          BUSTER_FUZZ_CAMPAIGN: linker\n          BUSTER_FUZZ_ENTRY: src/tests/fuzz_entry_override.c\n", "the linker campaign on another entry" },
        { 0, "          BUSTER_FUZZ_ENTRY: src/tests/fuzz_entry_override.c\n", "          BUSTER_FUZZ_ENTRY: src/tests/fuzz.c\n", "the linker override's campaign on another entry" },
        { 0, "          BUSTER_FUZZ_ENTRY: src/tests/fuzz_entry_probe.c\n", "          BUSTER_FUZZ_ENTRY: src/tests/fuzz_entry_override.c\n", "the crash-replay proof on another entry" },
        { 0, "      - name: Fuzz the linker with retained seeds and deterministic mutation seed\n", "      - name: Fuzz nothing\n", "a missing linker campaign" },
        { 0, "          BUSTER_FUZZ_CAMPAIGN: linker-override\n        run: *fuzz-run\n", "          BUSTER_FUZZ_CAMPAIGN: linker-override\n        run: true\n", "a missing linker override's campaign" },
        { 0, "      - name: Prove entry override, crash preservation and exact-input replay\n", "      - name: Prove nothing\n", "a missing crash-replay proof" },
        { 0, "test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/fuzzer-replay.log\"", "grep -Fq 'libFuzzer: deadly signal' \"$campaign/fuzzer-replay.log\"", "a crash proof without its exact replay" },
        { 0, "--fuzz -seed=133 -runs=\"$runs\"", "--fuzz -runs=\"$runs\"", "a campaign without its mutation seed" },
        { 0, "then runs=100000; fi", "then runs=10000; fi", "the scheduled campaigns' inputs bounded as a candidate's" },
        { 0, "          clang -shared -fPIC \"$campaign/seeds/seed.c\" -o \"$campaign/corpus/shared.elf\"\n", "", "a campaign without its shared library seed" },
        { 0, "          \"$compiler\" --help > \"$campaign/help.txt\"\n", "", "a fuzz build that runs no ordinary command" },
        { 0, "! grep -Eq '^build\\.sh: Release: 1 files compiled, '", "! grep -Eq '^build\\.sh: Release: [0-9]* files compiled, '", "a later campaign that may build the whole tree again" },
        { 0, "Release: 1 files compiled, ", "Release: 1 units compiled, ", "a fuzz entry check looking for the old build summary" },
        { 0, "steps.fuzz-build-linker.outcome == 'success' && (success()", "steps.fuzz-build-linker.outcome == 'failure' && (success()", "a later campaign that doesn't follow the tree's build" },
        { 0, "(success() || (github.event_name != 'pull_request' && github.event_name != 'merge_group')) }}\n        env:\n          BUSTER_FUZZ_CAMPAIGN: crash-replay-proof", "(success() || github.event_name != 'schedule') }}\n        env:\n          BUSTER_FUZZ_CAMPAIGN: crash-replay-proof", "a merge-queue candidate's campaign after an earlier one's failure" },
        { 0, "steps.fuzz-build-linker.outcome == 'success' && (success() || (github.event_name != 'pull_request' && github.event_name != 'merge_group')) }}\n        env:\n          BUSTER_FUZZ_CAMPAIGN: linker-override", "steps.fuzz-build-linker.outcome == 'success' && success() }}\n        env:\n          BUSTER_FUZZ_CAMPAIGN: linker-override", "a scheduled run's later campaign skipped after an earlier one's failure" },
        { 0, "          \"$RUNNER_TEMP/sanitizers\" probe \"$RUNNER_TEMP/sanitizer-probes\"\n", "", "the campaigns without their detectors' proofs" },
        { 0, "          \"$RUNNER_TEMP/sanitizers\" audit \"$RUNNER_TEMP/sanitizer-reports\"\n", "          true\n", "the campaigns without their reports' audit" },
        { 0, "            ${{ runner.temp }}/sanitizer-probes\n            LICENSE\n", "            ${{ runner.temp }}/sanitizer-probes\n            build/compiler\n            LICENSE\n", "the executable uploaded by every run" },
        { 0, "        if: failure() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz'\n", "        if: always() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz'\n", "the executables uploaded by a passing run" },
        { 0, "            build/compiler\n            build/compile_commands.json\n", "            build/compile_commands.json\n", "a failed run's executable lost" },
        { 0, "      - name: Build the Wavefront C17 fuzzer and check its options\n", "      - name: Build nothing\n", "a missing Wavefront fuzzer build" },
        { 0, "-DBUSTER_WF_CHECK_LABELS=1 -Wall", "-DBUSTER_WF_CHECK_LABELS=0 -Wall", "a Wavefront fuzzer without the label check" },
        { 0, "          done < <(find src/samples/compiler -type f", "          done < <(find tests/other -type f", "a Wavefront fuzzer without its corpus" },
        { 0, "BUSTER_WF_FUZZ_PROBE=1 \\", "BUSTER_WF_FUZZ_PROBE=0 \\", "a Wavefront crash proof without its planted trigger" },
        { 0, "          ar rcs \"$campaign/corpus/archive.a\"", "          true \"$campaign/corpus/archive.a\"", "a linker campaign without its archive seed" },
        { 0, "          zstd -q -c --", "          true --", "a linker campaign without its zstd seed" },
        { 0, "          \"$RUNNER_TEMP/parent-objects-bin\" setup\n", "          true\n", "a linker fuzzer that never restores parent objects" },
        { 0, "then runs=100; fi", "then runs=10000; fi", "the override campaign as long as the default" },
        { 0, "    strategy:\n      fail-fast: ${{ github.event_name == 'pull_request' || github.event_name == 'merge_group' }}", "    strategy:\n      fail-fast: false", "a candidate's job that doesn't fail fast" },
        { 0, " || github.event_name == 'merge_group') && 15 || fromJSON", ") && 15 || fromJSON", "a candidate's drawn job with the daily limit" },
        { 0, "      - name: Check the build's regressions\n        if: env.BUSTER_SHARD != '' && inputs.row == 'regressions'", "      - name: Check the build's regressions\n        if: inputs.row == 'regressions'", "a job's step in every redraw" },
        { 0, "      - name: Preserve every campaign's corpus, crash inputs, logs and reports\n        if: always() && env.BUSTER_SHARD != '' && inputs.row == 'fuzz'", "      - name: Preserve every campaign's corpus, crash inputs, logs and reports\n        if: always() && inputs.row == 'fuzz'", "a job's upload in every redraw" },
        { 0, "      - name: Check out triggering commit\n        if: env.BUSTER_SHARD != ''\n", "      - name: Check out triggering commit\n", "a redraw's checkout" },
        { 0, "          ref: ${{ github.sha }}\n          persist-credentials: false\n", "          ref: main\n          persist-credentials: false\n", "a job on a moving revision" },
        { 0, "      BUSTER_DRAW_LEVEL: '4'\n      BUSTER_DRAW_CANDIDATE: ${{ matrix.candidate }}\n    steps: *job-steps\n", "      BUSTER_DRAW_LEVEL: '4'\n      BUSTER_DRAW_CANDIDATE: ${{ matrix.candidate }}\n    steps: []\n", "a draw without the job's steps" },
        { 0, "          name: ${{ inputs.row }}-${{ github.run_attempt }}-rest-draw-", "          name: vector-O3-${{ github.run_attempt }}-rest-draw-", "a job's ledgers in a row's records" },
        { 0, "          pattern: ${{ inputs.row }}-*", "          pattern: ${{ inputs.row }}-${{ github.run_attempt }}-*", "a job's verdict blind to the attempt a rerun keeps" },
        { 0, "          \"$RUNNER_TEMP/vector-draw-bin\" probe \"$BUSTER_DRAW_LEVEL\" \"$BUSTER_DRAW_CANDIDATE\"\n", "          echo 'verdict=qualified' >> \"$GITHUB_OUTPUT\"\n", "a job's candidate that doesn't probe" },
        { 0, "  BUSTER_DRAW_ROW: ${{ inputs.row }}\n", "  BUSTER_DRAW_ROW: fuzz\n", "every job drawn as the fuzz campaigns" },
        { 0, "            \"$RUNNER_TEMP/vector-draw-bin\" settle\n", "            true\n", "a job's verdict that downloads before the listing names its ledgers" },
        { 0, "            .github/actions/vector-runtime\n            .github/actions/download-artifact-retry\n          sparse-checkout-cone-mode: false\n\n      # This job starts", "            .github/actions/vector-runtime\n          sparse-checkout-cone-mode: false\n\n      # This job starts", "a job's verdict checkout without the download retry action" },
        { 0, "      - name: Download the vector row's draws, assignments and evidence\n        uses: ./.vector-draw-script/.github/actions/download-artifact-retry\n", "      - name: Download the vector row's draws, assignments and evidence\n        uses: actions/download-artifact@9000827ccba6bdab643e8b6fd33ac0654aef8333 # v8.0.2\n", "a job's verdict without download retries" },
    };
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        const Text changed = changes_mutant(mutants[i].file == 0 ? drawn : script, NULL, mutants[i].before, mutants[i].after, &found);
        const bool valid = changes_drawn_policy(mutants[i].file == 0 ? changed : drawn, mutants[i].file == 1 ? changed : script);
        changes_expect(test, found && !valid, "drawn policy rejects draws, campaigns or gates out of step", text_c(mutants[i].name));
    }
}

// The workflows whose jobs a pull request or a candidate waits for. In 19 of 228 runs in December 2026 a checkout took 30 to 508 s, because one
// connection of git's stalled. With these limits git ends such a fetch, and actions/checkout fetches again, up to three times.
static const char* const changes_waited_workflows[] = { "9700x", "build", "drawn", "hosted-correctness", "hosts", "prepare-hosted-tools" };

static bool changes_fetch_policy(Text workflow)
{
    const char* const text = workflow.data;
    const char* const start = strstr(text, "\nenv:\n");
    const char* const jobs = strstr(text, "\njobs:\n");
    const char* const limit = strstr(text, "\n  GIT_HTTP_LOW_SPEED_LIMIT: '200000'\n  GIT_HTTP_LOW_SPEED_TIME: '10'\n");
    // Both are there once: a job or step that sets one again would hide it.
    return start != NULL && jobs != NULL && limit != NULL && start < limit && limit < jobs && changes_count(text, "GIT_HTTP_LOW_SPEED_") == 2;
}

static void changes_test_fetch_policy(ChangesTest* test, const char* root)
{
    for (uint32_t i = 0; i < sizeof(changes_waited_workflows) / sizeof(changes_waited_workflows[0]); i += 1)
    {
        char path[128];
        snprintf(path, sizeof(path), ".github/workflows/%s.yml", changes_waited_workflows[i]);
        Text workflow;
        const bool readable = read_file(path_join(root, text_c(path)), &workflow);
        changes_expect(test, readable && changes_fetch_policy(workflow), "a stalled fetch ends and is repeated", text_c(path));
        bool found = false;
        const Text changed = readable ? changes_mutant(workflow, "\nenv:\n", "  GIT_HTTP_LOW_SPEED_TIME: '10'\n", "", &found) : (Text){ 0 };
        changes_expect(test, found && !changes_fetch_policy(changed), "the fetch policy rejects a workflow whose fetches can hang", text_c(path));
    }
}

// Other hosts (.github/workflows/hosts.yml, #6270, #5672): Linux x86-64 AVX2 (v3) wavefront gates on any ubuntu-26.04
// runner without drawing an AVX-512 machine. Three items (v3-1, v3-2 and v3-6) split wf_gates' fifteen gates between them,
// linked with clang until Host 2 brings buster-ld to v3, and v3-1 also runs wf_host_isa_test's audit, guard pages and
// AES agreement without requiring AVX-512. The caller adds v3-3 (msan and calls), v3-4 (tsan, csmith, number and gen) and v3-5,
// the campaign of drawn.yml's fw1, on merge-queue candidates and the full scope, and where it doesn't, v3-6 has calls; they run under the same sanitizer policy, probe and
// audit. equiv is drawn.yml's m1's, for both versions' drivers (#6507).
#define BUSTER_CHANGES_HOSTS_WORKFLOW ".github/workflows/hosts.yml"
static bool changes_hosts_policy(Text hosts)
{
    const char* text = text_terminated(hosts);
    static const char* const required[] = {
        "\n    name: Linux x86-64 AVX2 (${{ matrix.item }})\n",
        "\n    runs-on: ubuntu-26.04\n",
        "\n      fail-fast: ${{ github.event_name == 'pull_request' || github.event_name == 'merge_group' }}\n",
        "\n        item: ${{ fromJSON(inputs.items) }}\n",
        "\n      BUSTER_HOST_ARCH: v3\n",
        "\n      BUSTER_HOSTED_LLVM_LIBRARIES: '0'\n",
        "\n      BUSTER_SANITIZER: ${{ matrix.item == 'v3-3' && 'memory' || matrix.item == 'v3-4' && 'thread' || matrix.item == 'v3-5' && 'address' || 'none' }}\n",
        "\n          ref: ${{ github.sha }}\n          persist-credentials: false\n",
        "\n          wavefront-inputs: ${{ inputs.wavefront-inputs }}\n",
    };
    bool valid = strstr(text, "vector-draw") == NULL && strstr(text, "vector-probe") == NULL;
    for (uint32_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        valid = valid && strstr(text, required[i]) != NULL;
    }
    static const char* const read_step[] = {
        "\n          \"$RUNNER_TEMP/fetch-pinned\" wavefront \"$RUNNER_TEMP/wavefront-inputs\"\n",
        NULL,
    };
    static const char* const run_step[] = {
        "\n        if: matrix.item != 'v3-5'\n",
        "\n          BUSTER_ITEMS: ${{ inputs.items }}\n",
        "\n              v3-1) gates=(--except self,san,calls) ;;\n              v3-2) gates=(--only build,san) ;;\n"
        "              v3-3) gates=(--only msan,calls) ;;\n              v3-4) gates=(--only tsan,csmith,number,gen) ;;\n"
        "              v3-6)\n                  gates=(--only build,self)\n                  if [[ $BUSTER_ITEMS != *v3-3* ]]; then gates=(--only build,self,calls); fi\n                  ;;\n              *) ",
        "\n          \"$RUNNER_TEMP/wf_gates\" \"${gates[@]}\" --arch v3 --linker clang --inputs \"$RUNNER_TEMP/wavefront-inputs\" --clang \"$(command -v clang)\" \\\n",
        "\n            --tmp /dev/shm/wf_gates --require-qemu 2>&1 | tee \"$RUNNER_TEMP/wf_gates.log\"\n",
        NULL,
    };
    static const char* const policy_step[] = {
        "\n        if: contains(fromJSON('[\"v3-3\", \"v3-4\", \"v3-5\"]'), matrix.item)\n",
        "\n          \"$RUNNER_TEMP/sanitizers\" configure \"$RUNNER_TEMP/sanitizer-reports\"\n",
        "\n          \"$RUNNER_TEMP/sanitizers\" probe \"$RUNNER_TEMP/sanitizer-probes\"\n",
        NULL,
    };
    static const char* const fuzz_build[] = {
        "\n        id: fuzz-build-wavefront\n        if: matrix.item == 'v3-5'\n",
        "\n          mapfile -d '' -t host_flags < <(./build.sh print-host-flags)\n",
        "\n          clang -O1 -g \"${host_flags[@]}\" -fno-strict-aliasing -fsanitize=fuzzer,address,undefined \\\n",
        "\n            -fno-omit-frame-pointer -DBUSTER_WF_CHECK_LABELS=1 -Wall -Wextra -Werror -Isrc \\\n",
        "\n            src/tests/compiler/fuzz.c -o \"$campaign/wf_fuzz\" -lm 2>&1 | tee \"$campaign/build.log\"\n",
        "\n          \"$campaign/wf_fuzz\" -help=1 > \"$campaign/help.txt\" 2>&1\n",
        NULL,
    };
    static const char* const fuzz_run[] = {
        "\n        if: matrix.item == 'v3-5'\n",
        "\n          done < <(find src/samples/compiler -type f \\( -name '*.c' -o -name '*.h' \\) -print0 | sort -z)\n",
        "\n          runs=10000\n          if [ \"$GITHUB_EVENT_NAME\" = schedule ] || [ \"$GITHUB_EVENT_NAME\" = workflow_dispatch ]; then runs=100000; fi\n",
        "\n          \"$campaign/wf_fuzz\" -seed=133 -runs=\"$runs\" -max_len=8192 -timeout=5 -rss_limit_mb=4096 \\\n",
        "\n            -artifact_prefix=\"$campaign/artifacts/\" \"$campaign/corpus\" 2>&1 | tee \"$campaign/fuzzer.log\"\n",
        NULL,
    };
    static const char* const fuzz_proof[] = {
        "\n        if: ${{ !cancelled() && matrix.item == 'v3-5' && steps.fuzz-build-wavefront.outcome == 'success' }}\n",
        "\n          planted() { env BUSTER_WF_FUZZ_PROBE=1 \\\n",
        "\n          printf %s BUSTER_FUZZ_ENTRY_PROBE > \"$campaign/proof/corpus/trigger\"\n",
        "\n          planted \"$campaign/wf_fuzz\" -seed=133 -runs=2 -artifact_prefix=\"$campaign/proof/artifacts/\" \\\n",
        "\n          test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/proof/fuzzer.log\"\n",
        "\n          test \"${#artifacts[@]}\" -eq 1\n          cmp \"$campaign/proof/corpus/trigger\" \"${artifacts[0]}\"\n",
        "\n          test \"$status\" -eq 77\n          grep -Fq 'libFuzzer: deadly signal' \"$campaign/proof/fuzzer-replay.log\"\n",
        "\n          test \"${#reports[@]}\" -eq 2\n",
        "\n              grep -Fq 'in LLVMFuzzerTestOneInput' \"$report\"\n              grep -Fq 'src/tests/compiler/fuzz.c:' \"$report\"\n",
        "\n          planted \"$campaign/wf_fuzz\" -runs=1 -artifact_prefix=\"$campaign/proof/replay/\" \\\n            \"${artifacts[0]}\" > \"$campaign/proof/fuzzer-replay.log\" 2>&1 || status=$?\n",
        NULL,
    };
    static const char* const audit_step[] = {
        "\n        if: ${{ !cancelled() && contains(fromJSON('[\"v3-3\", \"v3-4\", \"v3-5\"]'), matrix.item) }}\n",
        "\n          \"$RUNNER_TEMP/sanitizers\" audit \"$RUNNER_TEMP/sanitizer-reports\"\n",
        NULL,
    };
    static const char* const isa_step[] = {
        "\n        if: matrix.item == 'v3-1'\n",
        "\n          \"$RUNNER_TEMP/wf_host_isa_test\" --repo .\n",
        NULL,
    };
    static const char* const fuzz_kept[] = {
        "\n        if: always() && matrix.item == 'v3-5'\n",
        "\n            ${{ runner.temp }}/fuzz-wavefront\n            !${{ runner.temp }}/fuzz-wavefront/wf_fuzz\n",
        "\n            ${{ runner.temp }}/sanitizer-reports\n            ${{ runner.temp }}/sanitizer-probes\n",
        "\n          if-no-files-found: error\n",
        NULL,
    };
    static const char* const fuzz_executable[] = {
        "\n        if: failure() && matrix.item == 'v3-5'\n",
        "\n            ${{ runner.temp }}/fuzz-wavefront/wf_fuzz\n",
        NULL,
    };
    static const char* const kept_step[] = {
        "\n        if: failure() && matrix.item != 'v3-5'\n",
        "\n            /dev/shm/wf_gates\n",
        "\n            ${{ runner.temp }}/sanitizer-reports\n",
        NULL,
    };
    const char* at = changes_step_holding(text, "Read the wavefront corpora from the offline bundle", read_step, NULL);
    at = changes_step_holding(at, "Set fatal sanitizer policy and verify the AVX2 item's detector", policy_step, NULL);
    at = changes_step_holding(at, "Run the AVX2 wavefront gates", run_step, NULL);
    at = changes_step_holding(at, "Build the AVX2 Wavefront C17 fuzzer and check its options", fuzz_build, NULL);
    at = changes_step_holding(at, "Seed and fuzz the AVX2 Wavefront C17 compiler with deterministic mutation seed", fuzz_run, NULL);
    at = changes_step_holding(at, "Prove the AVX2 fuzzer's crash preservation and exact-input replay", fuzz_proof, NULL);
    at = changes_step_holding(at, "Reject every unexpected sanitizer diagnostic of the AVX2 gates", audit_step, NULL);
    at = changes_step_holding(at, "Check the vector layer audit, guard pages and AES agreement", isa_step, "--require-avx512");
    at = changes_step_holding(at, "Preserve the AVX2 fuzz campaign's corpus, crash inputs, logs and reports", fuzz_kept, NULL);
    at = changes_step_holding(at, "Preserve the failed AVX2 fuzz campaign's executable", fuzz_executable, NULL);
    at = changes_step_holding(at, "Preserve the failed AVX2 wavefront gates' logs and reproducers", kept_step, NULL);
    return valid && at != NULL;
}

static void changes_test_hosts_policy(ChangesTest* test, Text hosts)
{
    changes_expect(test, changes_hosts_policy(hosts), "hosts policy: AVX2 wavefront gates on any ubuntu-26.04 runner", (Text){ 0 });
    static const struct
    {
        const char* before;
        const char* after;
        const char* name;
    } mutants[] = {
        { "        item: ${{ fromJSON(inputs.items) }}\n", "        item: [v3-1, v3-2, v3-6]\n", "hosts.yml blind to its caller's items" },
        { "matrix.item == 'v3-5' && 'address' || ", "", "the AVX2 fuzzer without its detector" },
        { "          runs=10000\n", "          runs=1\n", "the AVX2 fuzz campaign cut short" },
        { "-DBUSTER_WF_CHECK_LABELS=1 ", "", "the AVX2 fuzzer without the label check" },
        { "find src/samples/compiler -type f", "find tests/link -type f", "the AVX2 fuzzer without its seeds" },
        { "            \"${artifacts[0]}\" > \"$campaign/proof/fuzzer-replay.log\"", "            \"$campaign/corpus/seed-0\" > \"$campaign/proof/fuzzer-replay.log\"", "the AVX2 fuzzer replaying another input" },
        { "'libFuzzer: deadly signal' \"$campaign/proof/fuzzer-replay.log\"", "'' \"$campaign/proof/fuzzer-replay.log\"", "the AVX2 fuzzer's replay without its diagnostic" },
        { "        if: always() && matrix.item == 'v3-5'\n", "        if: failure() && matrix.item == 'v3-5'\n", "a passing AVX2 campaign without its evidence" },
        { "            ${{ runner.temp }}/fuzz-wavefront\n", "", "the AVX2 campaign's evidence without its corpus and logs" },
        { "planted() { env BUSTER_WF_FUZZ_PROBE=1 ", "planted() { env ", "the AVX2 fuzzer without its planted crash" },
        { "matrix.item == 'v3-3' && 'memory' || ", "", "the AVX2 MemorySanitizer item without its detector" },
        { "v3-3) gates=(--only msan,calls) ;;", "v3-3) gates=(--only calls) ;;", "the AVX2 MemorySanitizer gate dropped" },
        { "v3-4) gates=(--only tsan,csmith,number,gen) ;;", "v3-4) gates=(--only csmith,number,gen) ;;", "the AVX2 ThreadSanitizer gate dropped" },
        { "          \"$RUNNER_TEMP/sanitizers\" probe \"$RUNNER_TEMP/sanitizer-probes\"\n", "", "the AVX2 sanitizer items without their detector's proof" },
        { "          \"$RUNNER_TEMP/sanitizers\" audit \"$RUNNER_TEMP/sanitizer-reports\"\n", "", "the AVX2 sanitizer items without their audit" },
        { "      BUSTER_HOST_ARCH: v3\n", "      BUSTER_HOST_ARCH: vector\n", "other hosts built for vector instead of v3" },
        { "v3-1) gates=(--except self,san,calls) ;;", "v3-1) gates=(--except self,san,calls,rad) ;;", "an AVX2 wavefront gate that no item runs" },
        { "v3-1) gates=(--except self,san,calls) ;;", "v3-1) gates=(--except self,opt,san,calls) ;;", "the AVX2 optimizer gates dropped" },
        { "v3-2) gates=(--only build,san) ;;", "v3-2) gates=(--only build,san,cxx) ;;", "two AVX2 items run the C++ gate" },
        { "v3-1) gates=(--except self,san,calls) ;;", "v3-1) gates=(--except self,san,calls,cxx) ;;", "no AVX2 item runs the C++ gate" },
        { "v3-3) gates=(--only msan,calls) ;;", "v3-3) gates=(--only msan) ;;", "the AVX2 calls dropped" },
        { "                  gates=(--only build,self)\n", "                  gates=(--only build)\n", "the AVX2 drivers' own fixtures dropped" },
        { "if [[ $BUSTER_ITEMS != *v3-3* ]]; then", "if false; then", "no AVX2 calls in the plain scope" },
        { "          BUSTER_ITEMS: ${{ inputs.items }}\n", "          BUSTER_ITEMS: v3-3\n", "the AVX2 calls blind to the scope" },
        { "--arch v3 --linker clang --inputs", "--arch vector --linker clang --inputs", "hosts.yml running vector instead of v3" },
        { "--tmp /dev/shm/wf_gates --require-qemu", "--tmp /dev/shm/wf_gates", "hosts.yml skipping missing QEMU" },
        { "\"$RUNNER_TEMP/wf_host_isa_test\" --repo .\n", "\"$RUNNER_TEMP/wf_host_isa_test\" --repo . --require-avx512\n", "hosts.yml requiring AVX-512 on an arbitrary runner" },
        { "      - name: Check the vector layer audit, guard pages and AES agreement\n", "      - name: Check nothing\n", "hosts.yml dropping the vector layer check" },
        { "            /dev/shm/wf_gates\n", "", "hosts.yml dropping failed reproducers" },
        { "          ref: ${{ github.sha }}\n          persist-credentials: false\n", "          ref: main\n          persist-credentials: false\n", "hosts.yml on a moving revision" },
    };
    for (uint32_t i = 0; i < sizeof(mutants) / sizeof(mutants[0]); i += 1)
    {
        bool found = false;
        const Text changed = changes_mutant(hosts, NULL, mutants[i].before, mutants[i].after, &found);
        changes_expect(test, found && !changes_hosts_policy(changed), "hosts policy rejects AVX2 workflow out of step", text_c(mutants[i].name));
    }
}

static int changes_self_test(const char* root)
{
    ChangesTest test = { 0 };
    Text workflow;
    Text row;
    bool readable = read_file(path_join(root, text_c(BUSTER_CHANGES_WORKFLOW)), &workflow);
    changes_expect(&test, readable, "the workflow", text_c(BUSTER_CHANGES_WORKFLOW));
    bool row_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_ROW_WORKFLOW)), &row);
    changes_expect(&test, row_readable, "the hosted row workflow", text_c(BUSTER_CHANGES_ROW_WORKFLOW));
    Text host_isa;
    Text settings;
    bool isa_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_HOST_ISA)), &host_isa);
    changes_expect(&test, isa_readable, "the host predicate", text_c(BUSTER_CHANGES_HOST_ISA));
    bool settings_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_SETTINGS)), &settings);
    changes_expect(&test, settings_readable, "the build's settings", text_c(BUSTER_CHANGES_SETTINGS));
    Text hotfix;
    bool hotfix_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_HOTFIX_WORKFLOW)), &hotfix);
    changes_expect(&test, hotfix_readable, "the hotfix entry", text_c(BUSTER_CHANGES_HOTFIX_WORKFLOW));
    if (hotfix_readable)
    {
        changes_test_hotfix_policy(&test, hotfix);
    }
    Text hosts;
    bool hosts_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_HOSTS_WORKFLOW)), &hosts);
    changes_expect(&test, hosts_readable, "the other hosts workflow", text_c(BUSTER_CHANGES_HOSTS_WORKFLOW));
    if (hosts_readable)
    {
        changes_test_hosts_policy(&test, hosts);
    }
    changes_test_fetch_policy(&test, root);
    changes_test_split(&test);
    changes_test_measured(&test);
    if (readable && row_readable)
    {
        changes_test_fixtures(&test, workflow, root);
        changes_test_events(&test, workflow, root);
        changes_test_auxiliary(&test, workflow, root);
        changes_test_comment_only(&test, root);
        changes_test_workflow(&test, workflow, root);
        changes_test_mutation(&test, workflow, root);
        changes_test_sources(&test, root);
        changes_test_hosted_policy(&test, workflow, row);
        changes_test_campaign_policy(&test, workflow, root);
        changes_test_main_policy(&test, workflow);
        changes_test_row_policy(&test, row);
        changes_test_shard_policy(&test, workflow, row);
        changes_test_driver_flags_policy(&test, workflow, root);
    }
    Text probe;
    Text script;
    Text drawn;
    bool probe_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_PROBE)), &probe);
    changes_expect(&test, probe_readable, "the vector draws' probe", text_c(BUSTER_CHANGES_PROBE));
    bool script_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_DRAW_SCRIPT)), &script);
    changes_expect(&test, script_readable, "the vector draws' script", text_c(BUSTER_CHANGES_DRAW_SCRIPT));
    bool drawn_readable = read_file(path_join(root, text_c(BUSTER_CHANGES_DRAWN_WORKFLOW)), &drawn);
    changes_expect(&test, drawn_readable, "the AVX-512 jobs' draws", text_c(BUSTER_CHANGES_DRAWN_WORKFLOW));
    if (drawn_readable && script_readable)
    {
        changes_test_drawn_policy(&test, drawn, script);
    }
    if (settings_readable)
    {
        changes_test_zen5_flags_policy(&test, settings, root);
    }
    if (row_readable && isa_readable && settings_readable && probe_readable && script_readable)
    {
        changes_test_vector_policy(&test, row, host_isa, settings, probe, script);
    }
    printf("changes --self-test: %u checks, %u failures\n", test.checks, test.failures);
    return test.failures != 0 ? 1 : 0;
}

// --- main ---

static const char* changes_usage =
    "usage: changes --event pull_request --files LIST --base-workflow BASE.yml --workflow HEAD.yml [--root DIR] [--output FILE]\n"
    "       changes --event push --workflow HEAD.yml [--output FILE]\n"
    "       changes --event push --files LIST --base-workflow BASE.yml --workflow HEAD.yml [--root DIR] [--output FILE]\n"
    "       changes --event merge_group --files LIST --workflow HEAD.yml [--base-root BASE] [--root DIR] [--output FILE]\n"
    "       changes --measured MESSAGE --files LIST --base-commit COMMIT --tree TREE --receipt FILE [--root DIR]\n"
    "       changes --self-test [--root DIR]\n";

int main(int argc, char** argv)
{
    void* base = mmap(NULL, BUSTER_CHANGES_ARENA_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    changes_arena.base = base != MAP_FAILED ? base : NULL;
    changes_arena.capacity = base != MAP_FAILED ? BUSTER_CHANGES_ARENA_BYTES : 0;
    const char* event = NULL;
    const char* files = NULL;
    const char* base_workflow = NULL;
    const char* head_workflow = NULL;
    const char* root = ".";
    const char* base_root = NULL;
    const char* output = NULL;
    const char* measured = NULL;
    const char* base_commit = NULL;
    const char* tree = NULL;
    const char* receipt = NULL;
    bool self_test = false;
    bool valid = true;
    for (int i = 1; i < argc && valid; i += 1)
    {
        const char* value = i + 1 < argc ? argv[i + 1] : NULL;
        bool takes = true;
        if (strcmp(argv[i], "--self-test") == 0)
        {
            self_test = true;
            takes = false;
        }
        else if (strcmp(argv[i], "--event") == 0)
        {
            event = value;
        }
        else if (strcmp(argv[i], "--files") == 0)
        {
            files = value;
        }
        else if (strcmp(argv[i], "--base-workflow") == 0)
        {
            base_workflow = value;
        }
        else if (strcmp(argv[i], "--workflow") == 0)
        {
            head_workflow = value;
        }
        else if (strcmp(argv[i], "--root") == 0)
        {
            root = value;
        }
        else if (strcmp(argv[i], "--base-root") == 0)
        {
            base_root = value;
        }
        else if (strcmp(argv[i], "--output") == 0)
        {
            output = value;
        }
        else if (strcmp(argv[i], "--measured") == 0)
        {
            measured = value;
        }
        else if (strcmp(argv[i], "--receipt") == 0)
        {
            receipt = value;
        }
        else if (strcmp(argv[i], "--base-commit") == 0)
        {
            base_commit = value;
        }
        else if (strcmp(argv[i], "--tree") == 0)
        {
            tree = value;
        }
        else
        {
            valid = false;
        }
        valid = valid && (!takes || value != NULL);
        i += takes ? 1 : 0;
    }
    bool push = event != NULL && strcmp(event, "push") == 0;
    bool pull_request = event != NULL && strcmp(event, "pull_request") == 0;
    bool merge_group = event != NULL && strcmp(event, "merge_group") == 0;
    const bool targeted = push && files != NULL;
    const bool profile = merge_group && files != NULL && base_workflow == NULL;
    const bool measures = measured != NULL && base_commit != NULL && tree != NULL && receipt != NULL && files != NULL && event == NULL && !self_test && base_workflow == NULL && head_workflow == NULL && base_root == NULL;
    const bool decides = measured == NULL && base_commit == NULL && tree == NULL && receipt == NULL && root != NULL && (base_root == NULL || profile) && (self_test ? event == NULL : ((push && (files == NULL) == (base_workflow == NULL)) || (pull_request && files != NULL && base_workflow != NULL) || profile) && head_workflow != NULL);
    valid = valid && (measures || decides);
    int status = 2;
    if (!valid)
    {
        fputs(changes_usage, stderr);
    }
    else if (self_test)
    {
        status = changes_self_test(root);
    }
    else if (measures)
    {
        Text list;
        Text message;
        const bool read = read_file(files, &list) && read_file(measured, &message);
        Text record = { 0 };
        const char* const need = read ? moves_need(root, base_commit, NULL, text_terminated(list)) : NULL;
        const char* wrong = read ? changes_unmeasured(need != NULL, message, text_c(base_commit), text_c(tree), &record) : strerror(errno);
        FILE* const file = fopen(receipt, "w");
        const bool written = file != NULL && fprintf(file, "%.*s%s", (int)record.length, record.length != 0 ? record.data : "", record.length != 0 ? "\n" : "") >= 0;
        wrong = (file == NULL || fclose(file) != 0 || !written) && wrong == NULL ? "where its receipt is can't be written down" : wrong;
        if (wrong != NULL)
        {
            fprintf(stderr, "::error::changes: this candidate has to show that it only moves code, because %s. But %s (docs/commands/receipt.md). It starts from %s and has the tree %s.\n", need != NULL ? need : "of nothing that can be read", wrong, base_commit, tree);
        }
        status = wrong != NULL ? 1 : 0;
    }
    else
    {
        ChangesInput input = {
            .push = push,
            .targeted = targeted,
            .merge_group = merge_group,
            .root = root,
        };
        Text list = { .data = "", .length = 0 };
        bool read = read_file(head_workflow, &input.head_workflow);
        if (merge_group)
        {
            read = read && read_file(files, &list);
        }
        else if (!push || targeted)
        {
            read = read && read_file(files, &list) && read_file(base_workflow, &input.base_workflow);
        }
        ChangesResult result = { 0 };
        if (read)
        {
            input.files = text_lines(list);
            result = changes_decide(&input);
        }
        const bool auxiliary = !read || !merge_group || changes_auxiliary_decide(&input.files, root, base_root, &result);
        if (!read)
        {
            fprintf(stderr, "changes: can't read an input: %s\n", strerror(errno));
        }
        else if (!auxiliary)
        {
            fprintf(stderr, "changes: can't read an auxiliary workflow's pull_request paths under %s/.github/workflows\n", root);
        }
        else
        {
            FILE* destination = output != NULL ? fopen(output, "a") : stdout;
            if (destination == NULL)
            {
                fprintf(stderr, "changes: can't open %s: %s\n", output, strerror(errno));
            }
            else
            {
                changes_write_outputs(destination, &result);
                bool written = destination == stdout ? fflush(stdout) == 0 : fclose(destination) == 0;
                if (written)
                {
                    changes_print(stdout, &result);
                    status = 0;
                }
                else
                {
                    fprintf(stderr, "changes: can't write the outputs\n");
                }
            }
        }
    }
    return status;
}
