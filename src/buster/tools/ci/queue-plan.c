// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Which pull requests the merge queue's manager should admit next, in which order, and why each other one waits (#6978):
//
//   queue-plan plan [--now TIME] FACTS RECORD    a plan from what was observed (FACTS, `-` for standard input) and the owner's record
//   queue-plan record [--now TIME] RECORD        whether the record is one, and which of its lines apply
//   queue-plan --self-test [EXAMPLE]             from the repository's root with src/tests/tools/ci/queue-plan, as CI does: compares that
//                                                example, the guide and the limits of the timing tools, too
//
// Exit status: 0 a plan, also one that admits nobody; 2 a wrong command; 3 no plan, since the facts or the record can't be relied on.
//
// It reads two files and writes to standard output. It starts no program and opens no connection, so it queues nothing, takes nothing out and
// asks nobody. An admission is advice for the tail of the queue. It says that every requirement before the queue is shown for exactly this
// head, and the candidate's own run is still to come. Priority and the owner's directives order what qualifies, and never qualify anything.
//
// docs/commands/ci.md, "Which pull request goes next?", has both formats. Each fact is one line, and the same facts give the same plan in
// any order. What isn't said is missing: no default stands for evidence that nobody has.
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../sha256.c"

#define BUSTER_QP_COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define BUSTER_QP_REPOSITORY "buster14a/buster"
#define BUSTER_QP_OWNER "davidgmbb"
#define BUSTER_QP_WORKFLOW ".github/workflows/9700x.yml"
#define BUSTER_QP_FIELDS 12u
#define BUSTER_QP_BUILDS 8u // the ruleset's max_entries_to_build: one behind them only waits, and a more urgent one can't pass it there
#define BUSTER_QP_FRESH 900 // seconds after which an observation is too old to act on
#define BUSTER_QP_AGING 14400 // seconds of being ready that lift a pull request by one class, up to QP_FIRST
#define BUSTER_QP_LIMIT 1010000u // the gate of a 9700X comparison, in millionths
#define BUSTER_QP_LIMIT_NOISY 1020000u // that of a row in qp_noisy where their mean is in the same comparison, of a Lua script, and of nothing else
#define BUSTER_QP_APP "15368" // GitHub Actions, which the ruleset names for both checks

typedef enum QpStatus QpStatus;
enum QpStatus
{
    QP_PLANNED = 0,
    QP_USAGE = 2,
    QP_VOID = 3,
};

// --- The lines of both files ---

typedef enum QpFact QpFact;
enum QpFact
{
    QP_OBSERVED,
    QP_PR,
    QP_CHECK,
    QP_REVIEW,
    QP_RESOLVED,
    QP_CHANGED,
    QP_MEASURE,
    QP_COMPARISON,
    QP_RESULT,
    QP_SAME,
    QP_MERGE,
    QP_PAIR,
    QP_DEPENDS,
    QP_ALTERNATIVE,
    QP_CONTAINS,
    QP_MEASURED,
    QP_QUEUED,
    QP_REMOVED,
    QP_RETRY,
    QP_LANDED,
    QP_TASK,
    QP_END,
    QP_FACTS,
};

// What each field has to be: `number`, `count` (0 too), `@sha`, `hash` (64 digits), `id` (16 to 64), `@run` (RUN.ATTEMPT), `share` (DONE/ALL), `time`,
// `ratio`, `text`, or one of the words between the bars.
typedef struct QpShape QpShape;
struct QpShape
{
    const char* name;
    const char* fields[BUSTER_QP_FIELDS - 1u];
};

#define BUSTER_QP_CONTEXTS "Integration qualification|Measurement storage policy"
#define BUSTER_QP_CONCLUSIONS "success|failure|cancelled|skipped|timed_out|neutral|action_required|stale|startup_failure|pending"
#define BUSTER_QP_PROGRAMS "buster-cc|buster-opt|buster-cxx|buster-ld"
#define BUSTER_QP_TIMED BUSTER_QP_PROGRAMS "|builds|runtime"
#define BUSTER_QP_SOURCES "run|issue|record|review|stack|author"
#define BUSTER_QP_REASONS "MANUAL|MERGE|ALREADY_MERGED|CI_FAILURE|CI_TIMEOUT|MERGE_CONFLICT|QUEUE_CLEARED|ROLL_BACK|BRANCH_PROTECTIONS|GIT_TREE_INVALID|INVALID_MERGE_COMMIT|UNKNOWN_REMOVAL_REASON"

static const QpShape qp_facts[QP_FACTS] = {
    [QP_OBSERVED] = { "observed", { "1", "time", BUSTER_QP_REPOSITORY, "@sha", "complete|partial" } }, // main
    [QP_PR] = { "pr", { "number", "@sha", "@sha", "text", "open|draft|closed", "map|-|unknown", "text", "count" } }, // head, merge base, target, state, whether merging it into main needs a receipt (moves.h) or nobody can say as it has a conflict, author, how often it left the queue
    [QP_CHECK] = { "check", { "number", "@sha", BUSTER_QP_CONTEXTS, "text", "number", BUSTER_QP_CONCLUSIONS, "time", "@run", "number", "@sha", "@sha" } }, // workflow, app, conclusion, end, run, check, and both parents of the merge that it tested
    [QP_REVIEW] = { "review", { "number", "@sha", "CLEAR|BLOCKED|INCOMPLETE", "time", "text", "text" } }, // reviewer, comment
    [QP_RESOLVED] = { "resolved", { "number", "text", "text", "time", "text" } }, // the BLOCKED comment, who has seen it resolved, when, where
    [QP_CHANGED] = { "changed", { "number", "@sha", "text", "builds|-", "paths|same-code", "text" } }, // the timed programs whose code this head changes, with commas, or `-`; whether it changes the build or the files' structure; how that is known, and what shows it
    [QP_MEASURE] = { "measure", { "number", "@sha", BUSTER_QP_TIMED, "text", "text" } }, // the profile, and why a narrow one is enough, or `-`
    [QP_COMPARISON] = { "comparison", { "id", BUSTER_QP_TIMED, "@sha", "@sha", "finished|unfinished|void", "number", "number", "share", "text", "time", "text" } }, // head, base, state, placements, copies, retests, rows, end, where it's published
    [QP_RESULT] = { "result", { "id", "text", "within|over|slower|undecided|open|fault", "ratio" } }, // a row of a comparison. For a build the ratio is the upper end of the interval
    [QP_SAME] = { "same", { "number", "@sha", BUSTER_QP_PROGRAMS, "id", "hash", "hash", "hash", "hash" } }, // the comparison; base and head now, and those that it timed
    [QP_MERGE] = { "merge", { "number", "@sha", "@sha", "clean|conflict" } }, // with this main
    [QP_PAIR] = { "pair", { "number", "@sha", "number", "@sha", "clean|conflict" } },
    [QP_DEPENDS] = { "depends", { "number", "number", BUSTER_QP_SOURCES } },
    [QP_ALTERNATIVE] = { "alternative", { "number", "number", BUSTER_QP_SOURCES } },
    [QP_CONTAINS] = { "contains", { "number", "@sha", "@sha" } }, // the head has this commit
    [QP_MEASURED] = { "measured", { "number", "@sha", "@sha", "@sha", "@sha" } }, // Measured-Base, Measured-Tree, and the tree that merging into main gives
    [QP_QUEUED] = { "queued", { "number", "number", "@sha", "text", "time", "waiting|running|passed|failed" } }, // place, pull request, head, candidate
    [QP_REMOVED] = { "removed", { "number", "@sha|-", BUSTER_QP_REASONS, "text", "time", "text", "@sha|-", "@run|-" } }, // the head, actor, event, candidate, its run
    [QP_RETRY] = { "retry", { "number", "@sha", "text", "@run", "transient|elsewhere", "text", "time", "text" } }, // the event and the run that failed, what it was, its cause, who says so where
    [QP_LANDED] = { "landed", { "number", "@sha", "time" } },
    [QP_TASK] = { "task", { "number", "breakage|correctness|performance|compatibility", BUSTER_QP_SOURCES, "text" } }, // the run, issue, record or review that shows it
    [QP_END] = { "end", { "number" } }, // how many other facts there are, each counted once
};

typedef struct QpLine QpLine;
struct QpLine
{
    char* text;
    char* fields[BUSTER_QP_FIELDS];
    uint32_t count;
    uint32_t number;
    QpFact kind;
};

typedef struct QpLines QpLines;
struct QpLines
{
    QpLine* items;
    uint32_t count;
    char digest[65];
};

typedef enum QpAction QpAction;
enum QpAction
{
    QP_PRIORITIZE,
    QP_HOLD,
    QP_RESUME,
    QP_AFTER,
    QP_DRAIN,
    QP_EXCEPTION,
    QP_WITHDRAW,
    QP_ACTIONS,
};

static const char* const qp_actions[QP_ACTIONS] = { "prioritize", "hold", "resume", "after", "drain", "exception", "withdraw" };

// A line of the owner's record.
typedef struct QpDirective QpDirective;
struct QpDirective
{
    unsigned long id;
    int64_t given;
    QpAction action;
    const char* number; // the pull request, or `-`
    const char* argument;
    int64_t expires; // 0 never
    const char* reason;
    const char* over; // why it doesn't apply any more, or NULL
};

// --- A pull request, and what keeps it out ---

typedef enum QpState QpState;
enum QpState
{
    QP_REFUSED, // a requirement isn't shown for this head
    QP_HELD, // the owner, or somebody who took it out on purpose
    QP_WAIT, // for another pull request or for a place
};

static const char* const qp_states[] = { "refused", "held", "wait" };

typedef struct QpReason QpReason;
struct QpReason
{
    QpState state;
    const char* code;
    char* detail;
};

typedef enum QpClass QpClass;
enum QpClass
{
    QP_ASKED, // the owner's `prioritize`, in the order in which they were given
    QP_BREAKAGE, // main or CI is broken: nothing else lands before it's fixed
    QP_FIRST, // a correctness regression, what two or more others wait for, and whatever was ready for long enough
    QP_NEXT, // measured performance and confirmed compatibility
    QP_ORDINARY,
};

static const char* const qp_classes[] = { "owner", "breakage", "first", "next", "ordinary" };

typedef struct QpPull QpPull;
struct QpPull
{
    const char* number;
    const char* head;
    const char* base;
    const char* target;
    const char* state;
    const char* author;
    unsigned long id;
    uint32_t exits;
    bool map;
    bool unknown; // whether it needs a receipt
    bool queued;
    bool admitted;
    QpReason* reasons;
    uint32_t reason_count;
    int64_t ready; // when the last of its evidence came
    QpClass class;
    int64_t asked; // the order in QP_ASKED
    char* why; // the class's reason
    char* evidence;
};

typedef struct QpPlan QpPlan;
struct QpPlan
{
    int64_t now;
    QpLines facts;
    QpLines record;
    QpDirective* directives;
    uint32_t directive_count;
    const char* main;
    QpPull* pulls; // by number
    uint32_t pull_count;
    const QpLine** queue; // by place
    uint32_t queue_count;
    char* fault; // the first thing for which nothing of this can be relied on
};

// The rows of the linker comparison whose limit is 2%, and which have 1% together (linker_noisy in src/buster/tools/dev/bench_linker.c). The
// self-test compares the lists and the limits: a fact can't widen a gate, and neither does a change there alone.
static const char* const qp_noisy[] = {
    "sqlite_g-default",
    "synth_o-default",
    "synth_g-default",
    "buster_self-default",
    "synthcpp_o-default",
    "synthcpp_g-default",
    "text-synth_o",
    "text-buster_self",
    "text-synthcpp_g",
    "fde-synth_o",
    "fde-buster_self",
    "letter-synth_o",
    "letter-buster_self",
    "letter-synthcpp_g",
    "shared-synth_o",
    "shared-synthcpp_g",
    "grown-synth_o",
    "grown-synthcpp_g",
};

// What a program's comparison has to consist of: its rows, and for how many placements and copies of each build. The guides name these: a change
// that needs all of a program's rows has `full`, and a narrower profile is only for a change that its name fits, which has to be said.
#define BUSTER_QP_SMALL "sqlite3,shell"
#define BUSTER_QP_FIVE BUSTER_QP_SMALL ",lua33,musl1336,ctest220"
#define BUSTER_QP_EIGHT BUSTER_QP_FIVE ",raddbg,radbin,lnk"
#define BUSTER_QP_LINKS "hello_pie-default,hello_pie-one,hello_static-default,hello_static-one,sqlite_o-default,sqlite_o-one,sqlite_g-default,sqlite_g-one,synth_o-default,synth_o-one,synth_g-default,synth_g-one," \
                        "synthcpp_o-default,synthcpp_o-one,synthcpp_g-default,synthcpp_g-one,raddbg-default,raddbg-one,buster_self-default,buster_self-one"
#define BUSTER_QP_RELINKS "text-synth_o,text-buster_self,text-synthcpp_g,fde-synth_o,fde-buster_self,letter-synth_o,letter-buster_self,letter-synthcpp_g,shared-synth_o," \
                          "shared-buster_self,shared-synthcpp_g,constant-buster_self,grown-synth_o,grown-buster_self,grown-synthcpp_g"

// The seven builds of `wf_bench --build-times`, each by its wall time and its CPU time. The wall time of a clean build may stay open: its CPU time then decides.
#define BUSTER_QP_CLEAN "release-wall,develop-wall"
#define BUSTER_QP_TIMES "release-wall,release-cpu,develop-wall,develop-cpu,base-wall,base-cpu,system-wall,system-cpu,arena-wall,arena-cpu,import-wall,import-cpu,lower-wall,lower-cpu"

// How fast the programs are that buster-opt compiles (#5520): Lua's scripts have 2% each, since placement alone moves some by more than 1%.
#define BUSTER_QP_SCRIPTS "lua-arithmetic,lua-calls,lua-closures,lua-strings,lua-tables"

typedef struct QpProfile QpProfile;
struct QpProfile
{
    const char* program;
    const char* name;
    const char* rows;
    unsigned long placements;
    unsigned long copies;
};

static const QpProfile qp_profiles[] = {
    { "buster-cc", "default", BUSTER_QP_SMALL, 8, 4 },
    { "buster-cc", "text", BUSTER_QP_FIVE, 8, 4 }, // the lexer, the preprocessor, or a large change
    { "buster-cc", "full", BUSTER_QP_EIGHT, 8, 4 },
    { "buster-opt", "default", BUSTER_QP_SMALL, 8, 4 },
    { "buster-opt", "text", BUSTER_QP_FIVE, 8, 4 },
    { "buster-opt", "full", BUSTER_QP_EIGHT, 8, 4 },
    { "buster-cxx", "full", "headers", 8, 4 },
    { "buster-ld", "links", BUSTER_QP_LINKS, 4, 2 }, // one that can't touch the relinks
    { "buster-ld", "full", BUSTER_QP_LINKS "," BUSTER_QP_RELINKS ",together", 4, 2 },
    { "builds", "full", BUSTER_QP_TIMES, 1, 2 }, // a round builds each of the two trees twice
    { "runtime", "full", "speedtest1,radbin," BUSTER_QP_SCRIPTS, 3, 25 }, // 25 pairs at each placement
    { "runtime", "same-objects", NULL, 0, 0 }, // these programs are the same, so there is nothing to time
};

static void qp_die(const char* what) __attribute__((noreturn));

static void qp_die(const char* what)
{
    fprintf(stderr, "queue-plan: %s\n", what);
    exit(QP_VOID);
}

static void* qp_grow(void* items, size_t count, size_t size)
{
    void* grown = realloc(items, (count + 1u) * size);
    if (grown == NULL)
    {
        qp_die("out of memory");
    }
    memset((char*)grown + count * size, 0, size);
    return grown;
}

// The process ends right after its plan, so nothing of it is freed.
static char* qp_text(const char* format, ...) __attribute__((format(printf, 1, 2)));

static char* qp_text(const char* format, ...)
{
    char* text = NULL;
    va_list arguments;
    va_start(arguments, format);
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0)
    {
        qp_die("out of memory");
    }
    return text;
}

static bool qp_is(const char* left, const char* right)
{
    return strcmp(left, right) == 0;
}

static void qp_fault(QpPlan* plan, char* fault)
{
    plan->fault = plan->fault == NULL ? fault : plan->fault;
}

// --- Reading ---

// `2026-12-29T17:39:07Z`, as GitHub writes it, or -1.
static int64_t qp_time(const char* text)
{
    struct tm parts = { 0 };
    const char* const end = strlen(text) == 20u ? strptime(text, "%Y-%m-%dT%H:%M:%SZ", &parts) : NULL;
    const time_t seconds = end != NULL && *end == 0 ? timegm(&parts) : -1;
    char again[32] = "";
    struct tm back = { 0 };
    if (seconds > 0 && gmtime_r(&seconds, &back) != NULL)
    {
        strftime(again, sizeof(again), "%Y-%m-%dT%H:%M:%SZ", &back);
    }
    return qp_is(again, text) ? (int64_t)seconds : -1;
}

static char* qp_when(int64_t seconds)
{
    const time_t value = (time_t)seconds;
    struct tm parts = { 0 };
    char text[32] = "";
    if (gmtime_r(&value, &parts) != NULL)
    {
        strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
    }
    return qp_text("%s", text);
}

// `1.0094` in millionths, or 0.
static uint32_t qp_ratio(const char* text)
{
    const size_t digits = strlen(text) > 2u ? strspn(text + 2, "0123456789") : 0u;
    const bool right = text[0] >= '0' && text[0] <= '9' && text[1] == '.' && digits >= 1u && digits <= 6u && text[2u + digits] == 0;
    uint32_t value = right ? (uint32_t)(text[0] - '0') : 0u;
    for (size_t i = 0; right && i < 6u; i += 1)
    {
        value = value * 10u + (i < digits ? (uint32_t)(text[2u + i] - '0') : 0u);
    }
    return value;
}

static bool qp_number(const char* text)
{
    const size_t length = strlen(text);
    return length >= 1u && length <= 15u && text[0] != '0' && strspn(text, "0123456789") == length;
}

static bool qp_hex(const char* text, size_t length)
{
    return strlen(text) == length && strspn(text, "0123456789abcdef") == length;
}

// Two numbers with this between them: `52573453202.1`, `2/2`. The second one of a run isn't 0.
static bool qp_two(const char* text, char between, bool counts)
{
    const size_t first = strspn(text, "0123456789");
    const char* const second = text[first] == between ? text + first + 1u : "";
    const size_t length = strspn(second, "0123456789");
    const bool right = first >= 1u && first <= 15u && length >= 1u && length <= 6u && second[length] == 0;
    return right && (counts || (text[0] != '0' && second[0] != '0'));
}

// Whether the text is one of the words between the bars. `@sha` and `@run` among them stand for any commit and any run.
static bool qp_word(const char* text, const char* words)
{
    bool found = false;
    const size_t length = strlen(text);
    const char* at = words;
    while (!found && at != NULL)
    {
        const size_t size = strcspn(at, "|");
        if (at[0] == '@')
        {
            found = at[1] == 's' ? qp_hex(text, 40u) : qp_two(text, '.', false);
        }
        else
        {
            found = size == length && memcmp(at, text, size) == 0;
        }
        at = at[size] == '|' ? at + size + 1u : NULL;
    }
    return found;
}

static bool qp_field(const char* text, const char* shape)
{
    bool right = false;
    if (qp_is(shape, "number"))
    {
        right = qp_number(text);
    }
    else if (qp_is(shape, "count"))
    {
        right = qp_number(text) || qp_is(text, "0");
    }
    else if (qp_is(shape, "hash"))
    {
        right = qp_hex(text, 64u);
    }
    else if (qp_is(shape, "id"))
    {
        right = strlen(text) >= 16u && strlen(text) <= 64u && qp_hex(text, strlen(text));
    }
    else if (qp_is(shape, "share"))
    {
        right = qp_two(text, '/', true);
    }
    else if (qp_is(shape, "time"))
    {
        right = qp_time(text) > 0;
    }
    else if (qp_is(shape, "ratio"))
    {
        right = qp_ratio(text) != 0u;
    }
    else if (qp_is(shape, "text"))
    {
        right = text[0] != 0;
    }
    else
    {
        right = qp_word(text, shape);
    }
    return right;
}

static void qp_sort(void* items, uint32_t count, size_t size, int (*order)(const void*, const void*))
{
    if (count != 0u)
    {
        qsort(items, count, size, order);
    }
}

static int qp_by_text(const void* left, const void* right)
{
    return strcmp(((const QpLine*)left)->text, ((const QpLine*)right)->text);
}

// The lines of a file without its comments, each split at its tabs. A file that doesn't end with a line's end was cut short.
static QpLines qp_split(QpPlan* plan, const char* name, const char* bytes, size_t length)
{
    QpLines lines = { 0 };
    if (length == 0u || bytes[length - 1u] != '\n' || memchr(bytes, 0, length) != NULL || memchr(bytes, '\r', length) != NULL)
    {
        qp_fault(plan, qp_text("%s is empty, cut short or no text", name));
        length = 0u;
    }
    uint32_t number = 0u;
    for (size_t at = 0; at < length;)
    {
        const size_t size = (size_t)((const char*)memchr(bytes + at, '\n', length - at) - (bytes + at));
        number += 1u;
        if (size != 0u && bytes[at] != '#')
        {
            lines.items = qp_grow(lines.items, lines.count, sizeof(QpLine));
            lines.items[lines.count] = (QpLine){ .text = qp_text("%.*s", (int)size, bytes + at), .number = number };
            lines.count += 1u;
        }
        at += size + 1u;
    }
    return lines;
}

static void qp_fields(QpLine* line)
{
    char* rest = qp_text("%s", line->text);
    while (rest != NULL && line->count <= BUSTER_QP_FIELDS)
    {
        char* const field = strsep(&rest, "\t");
        if (line->count < BUSTER_QP_FIELDS)
        {
            line->fields[line->count] = field;
        }
        line->count += 1u;
    }
}

static void qp_digest(QpLines* lines)
{
    PerfSha256 hash = perf_sha256_start();
    for (uint32_t i = 0; i < lines->count; i += 1)
    {
        const char* const text = lines->items[i].text;
        (void)perf_sha256_add(&hash, (PerfBytes){ (const unsigned char*)text, strlen(text) });
        (void)perf_sha256_add(&hash, (PerfBytes){ (const unsigned char*)"\n", 1u });
    }
    perf_sha256_finish(&hash, lines->digest);
}

// The next fact of this kind behind the index, which starts at 0, about this pull request and head. NULL for any.
static const QpLine* qp_next(const QpPlan* plan, uint32_t* at, QpFact kind, const char* number, const char* head)
{
    const QpLine* found = NULL;
    while (found == NULL && *at < plan->facts.count)
    {
        const QpLine* const line = &plan->facts.items[*at];
        const bool right = line->kind == kind && (number == NULL || qp_is(line->fields[1], number)) && (head == NULL || qp_is(line->fields[2], head));
        found = right ? line : NULL;
        *at += 1u;
    }
    return found;
}

// Reads the facts: sorted, and each once. An event that was delivered twice is one fact, and the order in which they were collected changes
// nothing. A line that isn't one of the known kinds in its exact form voids all of it: a directive in here has no meaning, and what
// can't be read could have been a reason to wait. So could one that is missing: the facts end with their count.
static void qp_read_facts(QpPlan* plan, const char* bytes, size_t length)
{
    QpLines lines = qp_split(plan, "FACTS", bytes, length);
    qp_sort(lines.items, lines.count, sizeof(QpLine), qp_by_text);
    uint32_t kept = 0u;
    for (uint32_t i = 0; i < lines.count; i += 1)
    {
        if (kept == 0u || !qp_is(lines.items[kept - 1u].text, lines.items[i].text))
        {
            lines.items[kept] = lines.items[i];
            kept += 1u;
        }
    }
    lines.count = kept;
    for (uint32_t i = 0; i < kept; i += 1)
    {
        QpLine* const line = &lines.items[i];
        qp_fields(line);
        line->kind = QP_FACTS;
        for (uint32_t k = 0; k < QP_FACTS; k += 1)
        {
            line->kind = qp_is(line->fields[0], qp_facts[k].name) ? (QpFact)k : line->kind;
        }
        uint32_t wanted = 1u;
        bool right = line->kind != QP_FACTS;
        for (; right && wanted < BUSTER_QP_FIELDS && qp_facts[line->kind].fields[wanted - 1u] != NULL; wanted += 1)
        {
            const char* const shape = qp_facts[line->kind].fields[wanted - 1u];
            right = wanted < line->count && qp_field(line->fields[wanted], shape) && (!qp_is(shape, "time") || qp_time(line->fields[wanted]) <= plan->now);
        }
        if (!right || wanted != line->count)
        {
            qp_fault(plan, qp_text("line %u of FACTS isn't a fact, or is from the future: %.60s", line->number, line->text));
            line->kind = QP_FACTS;
        }
    }
    qp_digest(&lines);
    plan->facts = lines;
    uint32_t at = 0u;
    const QpLine* const end = qp_next(plan, &at, QP_END, NULL, NULL);
    if (end == NULL || qp_next(plan, &at, QP_END, NULL, NULL) != NULL || strtoul(end->fields[1], NULL, 10) != kept - 1u)
    {
        qp_fault(plan, qp_text("FACTS has %u facts and no end that counts them: some may be missing", kept));
    }
}

static const QpLine* qp_first(const QpPlan* plan, QpFact kind, const char* number, const char* head)
{
    uint32_t at = 0u;
    return qp_next(plan, &at, kind, number, head);
}

// --- The owner's record ---

// The argument of each action: `-`, a number, a head or `all`, or for an exception HEAD,COMPARISON,ROW,VERDICT,RATIO.
static bool qp_argument(QpAction action, const char* argument)
{
    bool right = false;
    if (action == QP_HOLD)
    {
        right = qp_word(argument, "all|@sha");
    }
    else if (action == QP_AFTER || action == QP_WITHDRAW)
    {
        right = qp_number(argument);
    }
    else if (action == QP_EXCEPTION)
    {
        char* rest = qp_text("%s", argument);
        const char* const head = strsep(&rest, ",");
        const char* const id = rest != NULL ? strsep(&rest, ",") : "";
        const char* const row = rest != NULL ? strsep(&rest, ",") : "";
        const char* const verdict = rest != NULL ? strsep(&rest, ",") : "";
        right = qp_hex(head, 40u) && qp_field(id, "id") && row[0] != 0 && qp_word(verdict, "over|slower|undecided") && rest != NULL && qp_ratio(rest) != 0u;
    }
    else
    {
        right = qp_is(argument, "-");
    }
    return right;
}

// Reads the record: its head, a line for each directive, numbered from 1 without a gap, and its end with their count. One that is wrong
// anywhere voids the plan, since a hold may be what can't be read.
static void qp_read_record(QpPlan* plan, const char* bytes, size_t length)
{
    QpLines lines = qp_split(plan, "RECORD", bytes, length);
    int64_t before = 0;
    for (uint32_t i = 0; i < lines.count; i += 1)
    {
        QpLine* const line = &lines.items[i];
        qp_fields(line);
        char** const f = line->fields;
        const char* wrong = NULL;
        if (i == 0u)
        {
            wrong = line->count == 4u && qp_is(f[0], "queue-record") && qp_is(f[1], "1") && qp_is(f[2], BUSTER_QP_REPOSITORY) && qp_is(f[3], BUSTER_QP_OWNER) ? NULL : "isn't the head of a record of this repository and its owner";
        }
        else if (i == lines.count - 1u)
        {
            wrong = line->count == 2u && qp_is(f[0], "end") && qp_is(f[1], qp_text("%u", lines.count - 2u)) ? NULL : "isn't the record's end with the count of its lines";
        }
        else if (line->count != 9u || !qp_is(f[0], qp_text("%u", i)))
        {
            wrong = "isn't directive number so many, in nine fields";
        }
        else
        {
            QpDirective directive = {
                .id = i,
                .given = qp_time(f[1]),
                .action = QP_ACTIONS,
                .number = f[5],
                .argument = f[6],
                .expires = qp_is(f[7], "-") ? 0 : qp_time(f[7]),
                .reason = f[8],
            };
            for (uint32_t k = 0; k < QP_ACTIONS; k += 1)
            {
                directive.action = qp_is(f[4], qp_actions[k]) ? (QpAction)k : directive.action;
            }
            const QpAction action = directive.action;
            const bool numbered = action != QP_WITHDRAW && (action != QP_DRAIN || !qp_is(f[5], "-"));
            const bool may_expire = action == QP_PRIORITIZE || action == QP_AFTER || action == QP_DRAIN || (action == QP_HOLD && !qp_is(f[6], "all"));
            if (directive.given < before || directive.given <= 0 || directive.given > plan->now)
            {
                wrong = "has no time, one before the line above it, or one to come";
            }
            else if (!qp_is(f[2], BUSTER_QP_OWNER))
            {
                wrong = "isn't the owner's";
            }
            else if (strncmp(f[3], "operator:", 9u) != 0 || f[3][9] == 0)
            {
                wrong = "wasn't given to the operator by the owner: a comment, a label or a pull request's text directs nothing";
            }
            else if (action == QP_ACTIONS)
            {
                wrong = "has no action that is known here";
            }
            else if (numbered ? !qp_number(f[5]) : !qp_is(f[5], "-"))
            {
                wrong = "has a wrong pull request";
            }
            else if (!qp_argument(action, f[6]) || (action == QP_AFTER && qp_is(f[5], f[6])))
            {
                wrong = "has a wrong argument";
            }
            else if (!qp_is(f[7], "-") && (!may_expire || directive.expires <= directive.given))
            {
                wrong = "can't expire, or not then";
            }
            else if (f[8][0] == 0)
            {
                wrong = "has no reason";
            }
            else if (action == QP_WITHDRAW)
            {
                const unsigned long id = strtoul(f[6], NULL, 10);
                const bool there = id < i && plan->directives[id - 1u].action != QP_HOLD && plan->directives[id - 1u].action != QP_RESUME && plan->directives[id - 1u].action != QP_WITHDRAW;
                wrong = there ? NULL : "withdraws no directive before it that can be: a hold ends by `resume`";
                if (there)
                {
                    plan->directives[id - 1u].over = "withdrawn";
                }
            }
            for (uint32_t k = 0; wrong == NULL && action == QP_RESUME && k < plan->directive_count; k += 1)
            {
                QpDirective* const hold = &plan->directives[k];
                hold->over = hold->action == QP_HOLD && qp_is(hold->number, directive.number) && hold->over == NULL ? "resumed" : hold->over;
            }
            before = directive.given;
            directive.over = directive.expires != 0 && directive.expires <= plan->now ? "expired" : NULL;
            plan->directives = qp_grow(plan->directives, plan->directive_count, sizeof(QpDirective));
            plan->directives[plan->directive_count] = directive;
            plan->directive_count += 1u;
        }
        if (wrong != NULL)
        {
            qp_fault(plan, qp_text("line %u of RECORD %s", line->number, wrong));
            i = lines.count;
        }
    }
    if (lines.count < 2u)
    {
        qp_fault(plan, qp_text("RECORD has no head and end: one without directives has both"));
    }
    qp_digest(&lines);
    plan->record = lines;
}

// The first directive that applies: this action for this pull request. NULL for any.
static const QpDirective* qp_directed(const QpPlan* plan, QpAction action, const char* number)
{
    const QpDirective* found = NULL;
    for (uint32_t i = 0; found == NULL && i < plan->directive_count; i += 1)
    {
        const QpDirective* const directive = &plan->directives[i];
        found = directive->action == action && directive->over == NULL && (number == NULL || qp_is(directive->number, number)) ? directive : NULL;
    }
    return found;
}

// A hold for every head, or for this one.
static const QpDirective* qp_hold(const QpPlan* plan, const char* number, const char* head)
{
    const QpDirective* found = NULL;
    for (uint32_t i = 0; found == NULL && i < plan->directive_count; i += 1)
    {
        const QpDirective* const hold = &plan->directives[i];
        found = hold->action == QP_HOLD && hold->over == NULL && qp_is(hold->number, number) && (qp_is(hold->argument, "all") || qp_is(hold->argument, head)) ? hold : NULL;
    }
    return found;
}

// --- What a pull request has to show before the queue ---

static void qp_because(QpPull* pull, QpState state, const char* code, char* detail)
{
    pull->reasons = qp_grow(pull->reasons, pull->reason_count, sizeof(QpReason));
    pull->reasons[pull->reason_count] = (QpReason){ .state = state, .code = code, .detail = detail };
    pull->reason_count += 1u;
}

static void qp_shown(QpPull* pull, int64_t when, char* evidence)
{
    pull->ready = when > pull->ready ? when : pull->ready;
    pull->evidence = pull->evidence == NULL ? evidence : qp_text("%s %s", pull->evidence, evidence);
}

// Whether A came after B. Of two at one time, the one that doesn't pass counts.
static bool qp_later(const QpLine* a, const QpLine* b, uint32_t time_field, uint32_t verdict_field, const char* pass)
{
    const int64_t difference = b != NULL ? qp_time(a->fields[time_field]) - qp_time(b->fields[time_field]) : 1;
    return difference > 0 || (difference == 0 && qp_is(b->fields[verdict_field], pass));
}

// Whether check A is newer than B: of a later run, a later attempt of one run, or the later end of one attempt. A run that began later counts also
// while an older one still ends.
static bool qp_newer(const QpLine* a, const QpLine* b)
{
    char* attempt = NULL;
    char* other_attempt = NULL;
    const uint64_t run = strtoull(a->fields[8], &attempt, 10);
    const uint64_t other = b != NULL ? strtoull(b->fields[8], &other_attempt, 10) : 0u;
    const uint64_t tried = strtoull(attempt + 1, NULL, 10);
    const uint64_t other_tried = b != NULL ? strtoull(other_attempt + 1, NULL, 10) : 0u;
    return run > other || (run == other && (tried > other_tried || (tried == other_tried && qp_later(a, b, 7u, 6u, "success"))));
}

// Both required checks as the ruleset names them: by GitHub Actions, of the workflow that runs the tests, for a merge of this very head.
// `hotfix.yml` reports one of them without a test, so that a person can queue at once; that is no evidence, and a plan doesn't take that way.
static void qp_ci(const QpPlan* plan, QpPull* pull)
{
    static const char* const contexts[] = { "Integration qualification", "Measurement storage policy" };
    for (uint32_t c = 0; c < BUSTER_QP_COUNT(contexts); c += 1)
    {
        const QpLine* last = NULL;
        uint32_t others = 0u;
        uint32_t at = 0u;
        for (const QpLine* line = qp_next(plan, &at, QP_CHECK, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_CHECK, pull->number, NULL))
        {
            const bool about = qp_is(line->fields[3], contexts[c]);
            const bool counts = qp_is(line->fields[2], pull->head) && qp_is(line->fields[4], BUSTER_QP_WORKFLOW) && qp_is(line->fields[5], BUSTER_QP_APP);
            others += about && !counts ? 1u : 0u;
            last = about && counts && qp_newer(line, last) ? line : last;
        }
        if (last == NULL)
        {
            qp_because(pull, QP_REFUSED, "ci", qp_text("%s: no run of the tests for this head (%u of other heads, workflows or apps)", contexts[c], others));
        }
        else if (!qp_is(last->fields[11], pull->head))
        {
            // The last run decides, also if it's unknown what it tested: an earlier success doesn't stand in for it.
            qp_because(pull, QP_REFUSED, "ci", qp_text("%s: run %s has tested no merge of this head", contexts[c], last->fields[8]));
        }
        else if (!qp_is(last->fields[6], "success"))
        {
            qp_because(pull, QP_REFUSED, "ci", qp_text("%s: %s in run %s", contexts[c], last->fields[6], last->fields[8]));
        }
        else
        {
            qp_shown(pull, qp_time(last->fields[7]), qp_text("%s=%s/%s@%.10s", c == 0u ? "ci" : "policy", last->fields[8], last->fields[9], last->fields[10]));
        }
    }
}

// Whether a BLOCKED has been taken back: its own reviewer has cleared the pull request since, or somebody else than the author has seen its findings
// resolved. A new head doesn't do that, and neither does another word of that reviewer or another reviewer's CLEAR. Gives when that was, or 0.
static int64_t qp_taken_back(const QpPlan* plan, const QpPull* pull, const QpLine* blocked)
{
    const int64_t when = qp_time(blocked->fields[4]);
    int64_t back = 0;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_REVIEW, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_REVIEW, pull->number, NULL))
    {
        const int64_t then = qp_time(line->fields[4]);
        back = qp_is(line->fields[3], "CLEAR") && qp_is(line->fields[5], blocked->fields[5]) && then > when && (back == 0 || then < back) ? then : back;
    }
    at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_RESOLVED, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_RESOLVED, pull->number, NULL))
    {
        const int64_t then = qp_time(line->fields[4]);
        back = qp_is(line->fields[2], blocked->fields[6]) && !qp_is(line->fields[3], pull->author) && then > when && (back == 0 || then < back) ? then : back;
    }
    return back;
}

// The last verdict on this head is CLEAR and somebody else's than the author's, and no BLOCKED on any head of it is open.
static void qp_review(const QpPlan* plan, QpPull* pull)
{
    const QpLine* last = NULL;
    const QpLine* blocked = NULL;
    const QpLine* since = NULL; // the first CLEAR behind the last other verdict
    int64_t settled = 0; // when the last BLOCKED was taken back
    uint32_t others = 0u;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_REVIEW, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_REVIEW, pull->number, NULL))
    {
        const bool counts = qp_is(line->fields[2], pull->head) && !qp_is(line->fields[5], pull->author);
        others += counts ? 0u : 1u;
        last = counts && qp_later(line, last, 4u, 3u, "CLEAR") ? line : last;
        if (qp_is(line->fields[3], "BLOCKED"))
        {
            const int64_t back = qp_taken_back(plan, pull, line);
            blocked = back == 0 ? line : blocked;
            settled = back > settled ? back : settled;
        }
    }
    if (last == NULL)
    {
        qp_because(pull, QP_REFUSED, "review", qp_text("no independent verdict on this head (%u on other heads or by its author)", others));
    }
    else if (!qp_is(last->fields[3], "CLEAR"))
    {
        qp_because(pull, QP_REFUSED, "review", qp_text("%s by %s in %s", last->fields[3], last->fields[5], last->fields[6]));
    }
    else if (blocked != NULL)
    {
        qp_because(pull, QP_REFUSED, "review", qp_text("%s has blocked it in %s, and hasn't cleared it since: that finding is open", blocked->fields[5], blocked->fields[6]));
    }
    else
    {
        at = 0u;
        for (const QpLine* line = qp_next(plan, &at, QP_REVIEW, pull->number, pull->head); line != NULL; line = qp_next(plan, &at, QP_REVIEW, pull->number, pull->head))
        {
            bool stands = qp_is(line->fields[3], "CLEAR") && !qp_is(line->fields[5], pull->author);
            uint32_t next = 0u;
            for (const QpLine* other = qp_next(plan, &next, QP_REVIEW, pull->number, pull->head); stands && other != NULL; other = qp_next(plan, &next, QP_REVIEW, pull->number, pull->head))
            {
                stands = qp_is(other->fields[3], "CLEAR") || qp_time(other->fields[4]) < qp_time(line->fields[4]);
            }
            since = stands && (since == NULL || qp_time(line->fields[4]) < qp_time(since->fields[4])) ? line : since;
        }
        const int64_t cleared = qp_time((since != NULL ? since : last)->fields[4]);
        qp_shown(pull, cleared > settled ? cleared : settled, qp_text("review=%s", last->fields[6]));
    }
}

static bool qp_listed(const char* list, const char* item)
{
    return strstr(qp_text(",%s,", list), qp_text(",%s,", item)) != NULL;
}

static bool qp_is_noisy(const char* program, const char* row)
{
    bool noisy = false;
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qp_noisy); i += 1)
    {
        noisy = noisy || (qp_is(program, "buster-ld") && qp_is(row, qp_noisy[i]));
    }
    return noisy;
}

// Whether a comparison has the mean of the linker's noisy rows, and each of them. Only then have they 2% each, since together they have 1%.
static bool qp_together(const QpLine* comparison)
{
    bool together = qp_listed(comparison->fields[9], "together");
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qp_noisy); i += 1)
    {
        together = together && qp_listed(comparison->fields[9], qp_noisy[i]);
    }
    return together;
}

// The largest profile of a program has all the rows that there are.
static const QpProfile* qp_named(const char* program, const char* name)
{
    const QpProfile* profile = NULL;
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qp_profiles); i += 1)
    {
        profile = qp_is(qp_profiles[i].program, program) && qp_is(qp_profiles[i].name, name) ? &qp_profiles[i] : profile;
    }
    return profile;
}

// Whether a comparison is about the head as it is: it timed this head against this merge base, or the very same two programs. The same buster-opt
// also compiles the same programs.
static bool qp_timed_this(const QpPlan* plan, const QpPull* pull, const QpLine* comparison)
{
    const char* const program = qp_is(comparison->fields[2], "runtime") ? "buster-opt" : comparison->fields[2];
    bool counts = qp_is(comparison->fields[3], pull->head) && qp_is(comparison->fields[4], pull->base);
    uint32_t at = 0u;
    for (const QpLine* same = qp_next(plan, &at, QP_SAME, pull->number, pull->head); !counts && same != NULL; same = qp_next(plan, &at, QP_SAME, pull->number, pull->head))
    {
        counts = qp_is(same->fields[3], program) && qp_is(same->fields[4], comparison->fields[1]) && qp_is(same->fields[5], same->fields[7]) && qp_is(same->fields[6], same->fields[8]);
    }
    return counts;
}

// What a comparison lacks to be the profile's, or NULL. It is one run with one manifest: finished, at all placements, with all copies, each cell that
// was over timed again, and one result for each of its rows and for nothing else, all of them rows that its program has. So rows of two unfinished
// ones never make a whole one.
static char* qp_lacks(const QpPlan* plan, const QpLine* comparison, const QpProfile* profile)
{
    char* const* const f = comparison->fields;
    char* lacks = NULL;
    uint32_t at = 0u;
    for (const QpLine* other = qp_next(plan, &at, QP_COMPARISON, NULL, NULL); other != NULL; other = qp_next(plan, &at, QP_COMPARISON, NULL, NULL))
    {
        lacks = other != comparison && qp_is(other->fields[1], f[1]) ? qp_text("is claimed for two heads, bases or states") : lacks;
    }
    const char* const retests = strchr(f[8], '/') + 1;
    if (lacks == NULL && !qp_is(f[5], "finished"))
    {
        lacks = qp_text("is %s", f[5]);
    }
    else if (lacks == NULL && (strtoul(f[6], NULL, 10) != profile->placements || strtoul(f[7], NULL, 10) != profile->copies))
    {
        lacks = qp_text("has %s placements and %s copies, not %lu and %lu", f[6], f[7], profile->placements, profile->copies);
    }
    else if (lacks == NULL && strtoul(f[8], NULL, 10) != strtoul(retests, NULL, 10))
    {
        lacks = qp_text("has only %s of its retests", f[8]);
    }
    uint32_t rows = 0u;
    char* rest = qp_text("%s", f[9]);
    while (rest != NULL)
    {
        const char* const row = strsep(&rest, ",");
        uint32_t results = 0u;
        at = 0u;
        for (const QpLine* result = qp_next(plan, &at, QP_RESULT, f[1], row); result != NULL; result = qp_next(plan, &at, QP_RESULT, f[1], row))
        {
            results += 1u;
        }
        lacks = lacks == NULL && results != 1u ? qp_text("has %u results for its row %s", results, row) : lacks;
        lacks = lacks == NULL && !qp_listed(qp_named(profile->program, "full")->rows, row) ? qp_text("has the row %s, which %s doesn't have", row, profile->program) : lacks;
        rows += 1u;
    }
    at = 0u;
    for (const QpLine* result = qp_next(plan, &at, QP_RESULT, f[1], NULL); result != NULL; result = qp_next(plan, &at, QP_RESULT, f[1], NULL))
    {
        rows -= 1u;
    }
    lacks = lacks == NULL && rows != 0u ? qp_text("has results for other rows than its own") : lacks;
    lacks = lacks == NULL && qp_listed(f[9], "together") && !qp_together(comparison) ? qp_text("has a mean of the noisy rows without all of them") : lacks;
    rest = qp_text("%s", profile->rows);
    while (rest != NULL)
    {
        const char* const row = strsep(&rest, ",");
        lacks = lacks == NULL && !qp_listed(f[9], row) ? qp_text("lacks %s", row) : lacks;
    }
    return lacks;
}

// The limit of a row: 1%, but for those that scatter more by their nature.
static uint32_t qp_limit(const QpLine* comparison, const char* row)
{
    const char* const program = comparison->fields[2];
    const bool loose = (qp_is_noisy(program, row) && qp_together(comparison)) || (qp_is(program, "runtime") && qp_listed(BUSTER_QP_SCRIPTS, row));
    return loose ? BUSTER_QP_LIMIT_NOISY : BUSTER_QP_LIMIT;
}

// The owner's exception is for one result as it is, and for one head: of this comparison, in this row, with this verdict and ratio. A later comparison
// needs its own, and so does a later head, also one whose programs are the same.
static const QpDirective* qp_excepted(const QpPlan* plan, const QpPull* pull, const QpLine* result)
{
    const QpDirective* found = NULL;
    const char* const argument = qp_text("%s,%s,%s,%s,%s", pull->head, result->fields[1], result->fields[2], result->fields[3], result->fields[4]);
    for (uint32_t i = 0; found == NULL && i < plan->directive_count; i += 1)
    {
        const QpDirective* const directive = &plan->directives[i];
        found = directive->action == QP_EXCEPTION && directive->over == NULL && qp_is(directive->number, pull->number) && qp_is(directive->argument, argument) ? directive : NULL;
    }
    return found;
}

// What a program that this head changes has to show: one whole comparison of its profile, and in none that is about this head a result over the gate that
// the owner hasn't accepted. So a second comparison doesn't hide a first one.
static void qp_profile(const QpPlan* plan, QpPull* pull, const QpLine* measure)
{
    const char* const program = measure->fields[3];
    const QpProfile* const profile = qp_named(program, measure->fields[4]);
    const QpLine* whole = NULL;
    char* lacks = NULL;
    char* over = NULL;
    char* accepted = qp_text("%s", "");
    uint32_t others = 0u;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_COMPARISON, NULL, NULL); profile != NULL && line != NULL; line = qp_next(plan, &at, QP_COMPARISON, NULL, NULL))
    {
        const bool about = qp_is(line->fields[2], program) && qp_timed_this(plan, pull, line);
        others += qp_is(line->fields[2], program) && !about ? 1u : 0u;
        uint32_t next = 0u;
        for (const QpLine* result = qp_next(plan, &next, QP_RESULT, line->fields[1], NULL); about && result != NULL; result = qp_next(plan, &next, QP_RESULT, line->fields[1], NULL))
        {
            char* const* const f = result->fields;
            const uint32_t limit = qp_limit(line, f[2]);
            const bool finished = qp_is(line->fields[5], "finished");
            const bool open = qp_is(f[3], "open") && qp_is(program, "builds") && qp_listed(BUSTER_QP_CLEAN, f[2]);
            const bool within = open || (qp_is(f[3], "within") && qp_ratio(f[4]) <= limit);
            const bool running = !finished && qp_word(f[3], "undecided|open");
            const QpDirective* const exception = within || running ? NULL : qp_excepted(plan, pull, result);
            if (exception != NULL)
            {
                accepted = qp_text("%s(%s %s with %s, accepted by the owner in directive %lu)", accepted, f[2], f[3], f[4], exception->id);
            }
            else if (!within && !running)
            {
                over = qp_text("%s %s is %s with %s in %s, and the limit is %u%%", program, f[2], f[3], f[4], f[1], (limit - 1000000u) / 10000u);
            }
        }
        if (about && profile->rows != NULL)
        {
            char* const missing = qp_lacks(plan, line, profile);
            whole = missing == NULL ? line : whole;
            lacks = missing != NULL ? qp_text("%s %s", line->fields[1], missing) : lacks;
        }
    }
    if (profile == NULL)
    {
        qp_because(pull, QP_REFUSED, "9700x", qp_text("%s has no profile %s", program, measure->fields[4]));
    }
    else if (!qp_is(profile->name, "full") && qp_is(measure->fields[5], "-"))
    {
        qp_because(pull, QP_REFUSED, "9700x", qp_text("%s: nobody has said why the narrow profile %s is enough", program, profile->name));
    }
    else if (over != NULL)
    {
        qp_because(pull, QP_REFUSED, "9700x", over);
    }
    else if (profile->rows == NULL)
    {
        qp_shown(pull, 0, qp_text("%s=none(%s: %s)", program, profile->name, measure->fields[5]));
    }
    else if (whole == NULL)
    {
        qp_because(pull, QP_REFUSED, "9700x", qp_text("%s %s: no whole comparison of this head and base%s (%s)", program, profile->name, qp_is(program, "builds") ? "" : ", or of the same programs", lacks != NULL ? lacks : qp_text("%u of others", others)));
    }
    else
    {
        qp_shown(pull, qp_time(whole->fields[10]), qp_text("%s/%s=%s%s", program, profile->name, whole->fields[1], accepted));
    }
}

// The comparisons on the 9700X: one for each program whose code this head changes, and one of the build times if it changes the build or the files'
// structure. The second doesn't follow from the first: a change of the structure can leave all programs as they are and make every build slower. One that
// changes buster-opt can also change how fast the programs are that it compiles, so that is always asked.
// That it changes none of them has to be said, too, and one that needs a receipt is one of the structure whatever is said.
static void qp_measurements(const QpPlan* plan, QpPull* pull)
{
    uint32_t at = 0u;
    const QpLine* const changed = qp_next(plan, &at, QP_CHANGED, pull->number, pull->head);
    const bool twice = qp_next(plan, &at, QP_CHANGED, pull->number, pull->head) != NULL;
    if (changed == NULL || twice)
    {
        qp_because(pull, QP_REFUSED, "9700x", changed == NULL ? qp_text("nobody has said which timed programs this head changes, and whether the build") : qp_text("it's said in two ways what this head changes"));
    }
    else
    {
        const bool programs = !qp_is(changed->fields[3], "-");
        const bool builds = qp_is(changed->fields[4], "builds");
        const char* const compiled = programs && qp_listed(changed->fields[3], "buster-opt") ? ",runtime" : "";
        char* const all = qp_text("%s%s%s%s", programs ? changed->fields[3] : "", compiled, programs && builds ? "," : "", builds ? "builds" : "");
        char* rest = programs || builds ? qp_text("%s", all) : NULL;
        while (rest != NULL)
        {
            const char* const timed = strsep(&rest, ",");
            const QpLine* measure = NULL;
            uint32_t profiles = 0u;
            at = 0u;
            for (const QpLine* line = qp_next(plan, &at, QP_MEASURE, pull->number, pull->head); line != NULL; line = qp_next(plan, &at, QP_MEASURE, pull->number, pull->head))
            {
                const bool this_one = qp_is(line->fields[3], timed);
                measure = this_one ? line : measure;
                profiles += this_one ? 1u : 0u;
            }
            if (profiles == 1u)
            {
                qp_profile(plan, pull, measure);
            }
            else
            {
                qp_because(pull, QP_REFUSED, "9700x", qp_text("%s: this head changes them, and %u profiles are named for the comparison", timed, profiles));
            }
        }
        at = 0u;
        for (const QpLine* line = qp_next(plan, &at, QP_MEASURE, pull->number, pull->head); line != NULL; line = qp_next(plan, &at, QP_MEASURE, pull->number, pull->head))
        {
            if (!qp_listed(all, line->fields[3]))
            {
                qp_because(pull, QP_REFUSED, "9700x", qp_text("%s: a profile is named, and nobody says that this head changes them", line->fields[3]));
            }
        }
        if (pull->map && !builds)
        {
            qp_because(pull, QP_REFUSED, "9700x", qp_text("builds: it moves code, so its build times have to be compared"));
        }
        if (!programs)
        {
            qp_shown(pull, 0, qp_text("programs=none(%s: %s)", changed->fields[5], changed->fields[6]));
        }
        if (!builds)
        {
            qp_shown(pull, 0, qp_text("builds=none"));
        }
    }
}

// It merges into main as main is now. What was measured for one base and tree starts from that main and gives that tree.
static void qp_merges(const QpPlan* plan, QpPull* pull)
{
    bool clean = false;
    bool conflict = false;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_MERGE, pull->number, pull->head); line != NULL; line = qp_next(plan, &at, QP_MERGE, pull->number, pull->head))
    {
        const bool now = qp_is(line->fields[3], plan->main);
        clean = clean || (now && qp_is(line->fields[4], "clean"));
        conflict = conflict || (now && qp_is(line->fields[4], "conflict"));
    }
    if (conflict || !clean)
    {
        qp_because(pull, QP_REFUSED, "main", conflict ? qp_text("conflicts with main") : qp_text("nobody has merged this head with main as it is now"));
    }
    else
    {
        qp_shown(pull, 0, qp_text("merge=%.10s", plan->main));
    }
    if (pull->unknown && clean)
    {
        qp_because(pull, QP_REFUSED, "measured-base", qp_text("merges into main, and nobody has said whether it moves code"));
    }
    const QpLine* const measured = qp_first(plan, QP_MEASURED, pull->number, pull->head);
    if (pull->map && measured == NULL)
    {
        qp_because(pull, QP_REFUSED, "measured-base", qp_text("moves code, and its Measured-Base and Measured-Tree aren't shown"));
    }
    else if (measured != NULL && !qp_is(measured->fields[3], plan->main))
    {
        qp_because(pull, QP_REFUSED, "measured-base", qp_text("everything was shown for main at %.10s: show it again", measured->fields[3]));
    }
    else if (measured != NULL && !qp_is(measured->fields[4], measured->fields[5]))
    {
        qp_because(pull, QP_REFUSED, "measured-base", qp_text("merging it gives another tree than the measured one"));
    }
    pull->map = pull->map || measured != NULL;
}

// A predecessor has to have landed, and the head to have it: then this head's evidence is for both together.
static void qp_behind(const QpPlan* plan, QpPull* pull, const char* before, const char* who)
{
    const QpLine* const landed = qp_first(plan, QP_LANDED, before, NULL);
    const QpLine* const other = qp_first(plan, QP_PR, before, NULL);
    bool has = false;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_CONTAINS, pull->number, pull->head); landed != NULL && line != NULL; line = qp_next(plan, &at, QP_CONTAINS, pull->number, pull->head))
    {
        has = has || qp_is(line->fields[3], landed->fields[2]);
    }
    if (landed == NULL)
    {
        const bool closed = other != NULL && qp_is(other->fields[5], "closed");
        qp_because(pull, QP_WAIT, "after", qp_text("#%s %s (%s)", before, closed ? "was closed without landing" : "hasn't landed", who));
    }
    else if (!has)
    {
        qp_because(pull, QP_WAIT, "after", qp_text("#%s landed as %.10s (%s), and this head doesn't have it: merge main, and show everything for the new head", before, landed->fields[2], who));
    }
}

static void qp_predecessors(const QpPlan* plan, QpPull* pull)
{
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_DEPENDS, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_DEPENDS, pull->number, NULL))
    {
        qp_behind(plan, pull, line->fields[2], line->fields[3]);
    }
    for (uint32_t i = 0; i < plan->directive_count; i += 1)
    {
        const QpDirective* const after = &plan->directives[i];
        if (after->action == QP_AFTER && after->over == NULL && qp_is(after->number, pull->number))
        {
            qp_behind(plan, pull, after->argument, "the owner");
        }
    }
}

// A claim counts for its own pull request's delay, but only what somebody else can see lifts one.
static bool qp_verified(const char* source)
{
    return !qp_is(source, "author");
}

// Whether both do the same thing. An author's word for it holds back the author's own alone.
static bool qp_alternative(const QpPlan* plan, const char* number, const char* other)
{
    bool found = false;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_ALTERNATIVE, NULL, NULL); !found && line != NULL; line = qp_next(plan, &at, QP_ALTERNATIVE, NULL, NULL))
    {
        found = (qp_is(line->fields[1], number) && qp_is(line->fields[2], other)) || (qp_verified(line->fields[3]) && qp_is(line->fields[1], other) && qp_is(line->fields[2], number));
    }
    return found;
}

// Another one that does the same and has landed: whether this is still wanted is for a person, and the review can take the fact back.
static void qp_done_already(const QpPlan* plan, QpPull* pull)
{
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_LANDED, NULL, NULL); line != NULL; line = qp_next(plan, &at, QP_LANDED, NULL, NULL))
    {
        if (qp_alternative(plan, pull->number, line->fields[1]))
        {
            qp_because(pull, QP_WAIT, "alternative", qp_text("#%s does the same and has landed: is this one still needed?", line->fields[1]));
        }
    }
}

// What a failed candidate of this head needs before the next one: a diagnosis of that very event and run, from after it. Every failure of the head needs
// its own, so what was retried stays known for as long as GitHub knows the events. Two failures that are called transient have different causes, or it's a loop.
static void qp_failed(const QpPlan* plan, QpPull* pull, const QpLine* failure)
{
    const QpLine* diagnosis = NULL;
    bool again = false;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_RETRY, pull->number, pull->head); line != NULL; line = qp_next(plan, &at, QP_RETRY, pull->number, pull->head))
    {
        const bool of_this = qp_is(line->fields[3], failure->fields[6]) && qp_is(line->fields[4], failure->fields[8]) && qp_time(line->fields[7]) >= qp_time(failure->fields[5]);
        diagnosis = of_this ? line : diagnosis;
    }
    at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_RETRY, pull->number, pull->head); diagnosis != NULL && line != NULL; line = qp_next(plan, &at, QP_RETRY, pull->number, pull->head))
    {
        again = again || (!qp_is(line->fields[3], failure->fields[6]) && qp_is(line->fields[5], "transient") && qp_is(diagnosis->fields[5], "transient") && qp_is(line->fields[6], diagnosis->fields[6]));
    }
    if (diagnosis == NULL)
    {
        qp_because(pull, QP_REFUSED, "candidate", qp_text("its candidate %s failed at %s (%s in run %s, event %s), and nobody has shown what that run failed over", failure->fields[7], failure->fields[5], failure->fields[3], failure->fields[8], failure->fields[6]));
    }
    else if (again)
    {
        qp_because(pull, QP_REFUSED, "candidate", qp_text("%s made two of its candidates fail: once more is a loop, so find out why", diagnosis->fields[6]));
    }
    else
    {
        qp_shown(pull, qp_time(diagnosis->fields[7]), qp_text("retry=%s(%s: %s)", diagnosis->fields[8], diagnosis->fields[5], diagnosis->fields[6]));
    }
}

// How this head left the queue. An older head's exit binds nothing: the new one has to show everything itself. One that doesn't say which head it
// was could be this one. All of its exits have to be here, by GitHub's own count.
static void qp_exits(const QpPlan* plan, QpPull* pull)
{
    const QpLine* last = NULL;
    uint32_t exits = 0u;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_REMOVED, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_REMOVED, pull->number, NULL))
    {
        const bool this_head = qp_is(line->fields[2], pull->head) || qp_is(line->fields[2], "-");
        exits += 1u;
        last = this_head && (last == NULL || qp_time(line->fields[5]) >= qp_time(last->fields[5])) ? line : last;
        if (this_head && qp_word(line->fields[3], "CI_FAILURE|CI_TIMEOUT"))
        {
            qp_failed(plan, pull, line);
        }
    }
    const int64_t left = last != NULL ? qp_time(last->fields[5]) : 0;
    int64_t resumed = 0;
    for (uint32_t i = 0; i < plan->directive_count; i += 1)
    {
        const QpDirective* const directive = &plan->directives[i];
        resumed = directive->action == QP_RESUME && qp_is(directive->number, pull->number) ? directive->given : resumed;
    }
    if (exits != pull->exits)
    {
        qp_because(pull, QP_REFUSED, "candidate", qp_text("it left the queue %u times, and the facts have %u of them", pull->exits, exits));
    }
    if (last != NULL && qp_word(last->fields[3], "MERGE|ALREADY_MERGED"))
    {
        qp_because(pull, QP_REFUSED, "landed", qp_text("left the queue by landing, at %s", last->fields[5]));
    }
    else if (last != NULL && !qp_word(last->fields[3], "MERGE_CONFLICT|CI_FAILURE|CI_TIMEOUT") && resumed < left)
    {
        const bool manual = qp_is(last->fields[3], "MANUAL");
        qp_because(pull, QP_HELD, "taken-out", qp_text("%s by %s at %s: only the owner's `resume` or a new head puts it back", manual ? "taken out on purpose" : last->fields[3], last->fields[4], last->fields[5]));
    }
    pull->ready = last != NULL && resumed >= left && resumed > pull->ready ? resumed : pull->ready;
}

static void qp_judge(const QpPlan* plan, QpPull* pull)
{
    const QpDirective* const hold = qp_hold(plan, pull->number, pull->head);
    if (!qp_is(pull->state, "open"))
    {
        qp_because(pull, QP_REFUSED, "state", qp_text("is %s", qp_is(pull->state, "draft") ? "a draft" : "closed"));
    }
    if (!qp_is(pull->target, "main"))
    {
        qp_because(pull, QP_REFUSED, "state", qp_text("goes into %s and not into main", pull->target));
    }
    if (hold != NULL)
    {
        qp_because(pull, QP_HELD, "hold", qp_text("by the owner's directive %lu, for %s: %s", hold->id, qp_is(hold->argument, "all") ? "every head" : "this head", hold->reason));
    }
    qp_ci(plan, pull);
    qp_review(plan, pull);
    qp_measurements(plan, pull);
    qp_merges(plan, pull);
    qp_predecessors(plan, pull);
    qp_done_already(plan, pull);
    qp_exits(plan, pull);
}

// --- The order ---

// Marks the open pull requests that wait for this one, also through others, and counts them.
static uint32_t qp_waiting_for(const QpPlan* plan, const char* number, bool* seen)
{
    uint32_t count = 0u;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_DEPENDS, NULL, NULL); line != NULL; line = qp_next(plan, &at, QP_DEPENDS, NULL, NULL))
    {
        for (uint32_t i = 0; i < plan->pull_count && qp_is(line->fields[2], number) && qp_verified(line->fields[3]); i += 1)
        {
            const QpPull* const pull = &plan->pulls[i];
            if (qp_is(pull->number, line->fields[1]) && qp_is(pull->state, "open") && !seen[i])
            {
                seen[i] = true;
                count += 1u + qp_waiting_for(plan, pull->number, seen);
            }
        }
    }
    return count;
}

// The class of a pull request that qualifies. What a task is has to be seen in a run, an issue, a record or a review. Its author's word, a
// predicted speedup and who wrote it count for nothing.
static void qp_classify(const QpPlan* plan, QpPull* pull)
{
    pull->class = QP_ORDINARY;
    pull->why = qp_text("oldest first");
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_TASK, pull->number, NULL); line != NULL; line = qp_next(plan, &at, QP_TASK, pull->number, NULL))
    {
        const char* const kind = line->fields[2];
        const char* const source = line->fields[3];
        QpClass class = QP_ORDINARY;
        if (qp_is(kind, "breakage"))
        {
            class = qp_is(source, "run") ? QP_BREAKAGE : qp_word(source, "issue|review") ? QP_FIRST : QP_ORDINARY;
        }
        else if (qp_is(kind, "correctness"))
        {
            class = qp_word(source, "run|issue|review") ? QP_FIRST : QP_ORDINARY;
        }
        else
        {
            class = qp_word(source, qp_is(kind, "performance") ? "record" : "issue|record|review") ? QP_NEXT : QP_ORDINARY;
        }
        if (class < pull->class)
        {
            pull->class = class;
            pull->why = qp_text("%s, by %s %s", kind, source, line->fields[4]);
        }
    }
    bool* seen = calloc(plan->pull_count + 1u, sizeof(bool));
    if (seen == NULL)
    {
        qp_die("out of memory");
    }
    seen[pull - plan->pulls] = true;
    const uint32_t waiting = qp_waiting_for(plan, pull->number, seen);
    free(seen);
    if (waiting >= 2u && pull->class > QP_FIRST)
    {
        pull->class = QP_FIRST;
        pull->why = qp_text("%u others wait for it", waiting);
    }
    const int64_t steps = (plan->now - pull->ready) / BUSTER_QP_AGING;
    if (steps > 0 && pull->class > QP_FIRST)
    {
        const int64_t lifted = (int64_t)pull->class - steps;
        pull->why = qp_text("%s, and ready for %lld h", pull->why, (long long)((plan->now - pull->ready) / 3600));
        pull->class = lifted > (int64_t)QP_FIRST ? (QpClass)lifted : QP_FIRST;
    }
    const QpDirective* const asked = qp_directed(plan, QP_PRIORITIZE, pull->number);
    const QpDirective* const drain = qp_directed(plan, QP_DRAIN, pull->number);
    if (asked != NULL || drain != NULL)
    {
        pull->class = QP_ASKED;
        pull->asked = drain != NULL ? 0 : (int64_t)asked->id;
        pull->why = qp_text("the owner's directive %lu: %s", (drain != NULL ? drain : asked)->id, (drain != NULL ? drain : asked)->reason);
    }
}

static int qp_order(const void* left, const void* right)
{
    const QpPull* const a = *(const QpPull* const*)left;
    const QpPull* const b = *(const QpPull* const*)right;
    int order = (a->class > b->class) - (a->class < b->class);
    order = order != 0 ? order : (a->asked > b->asked) - (a->asked < b->asked);
    order = order != 0 ? order : (a->ready > b->ready) - (a->ready < b->ready);
    return order != 0 ? order : (a->id > b->id) - (a->id < b->id);
}

// What Git says of two heads: 0 nobody has asked it, 1 they merge, 2 they conflict.
static uint32_t qp_pair(const QpPlan* plan, const char* number, const char* head, const char* other, const char* other_head)
{
    uint32_t answer = 0u;
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_PAIR, NULL, NULL); line != NULL; line = qp_next(plan, &at, QP_PAIR, NULL, NULL))
    {
        char* const* const f = line->fields;
        const bool forth = qp_is(f[1], number) && qp_is(f[2], head) && qp_is(f[3], other) && qp_is(f[4], other_head);
        const bool back = qp_is(f[1], other) && qp_is(f[2], other_head) && qp_is(f[3], number) && qp_is(f[4], head);
        const uint32_t says = qp_is(f[5], "conflict") ? 2u : 1u;
        answer = (forth || back) && says > answer ? says : answer;
    }
    return answer;
}

// Something that goes before a candidate for admission: an entry of the queue, one that this plan admits, or a better one that qualifies and waits.
typedef struct QpAhead QpAhead;
struct QpAhead
{
    const char* number;
    const char* head;
    bool placed; // in the queue once the plan is followed
};

static void qp_admit(const QpPlan* plan, QpPull** order, uint32_t count)
{
    QpAhead* ahead = NULL;
    uint32_t ahead_count = 0u;
    uint32_t placed = plan->queue_count;
    for (uint32_t i = 0; i < plan->queue_count; i += 1)
    {
        ahead = qp_grow(ahead, ahead_count, sizeof(QpAhead));
        ahead[ahead_count] = (QpAhead){ .number = plan->queue[i]->fields[2], .head = plan->queue[i]->fields[3], .placed = true };
        ahead_count += 1u;
    }
    const QpDirective* const drain = qp_directed(plan, QP_DRAIN, NULL);
    for (uint32_t i = 0; i < count; i += 1)
    {
        QpPull* const pull = order[i];
        for (uint32_t k = 0; k < ahead_count; k += 1)
        {
            const char* const where = k < plan->queue_count ? "is in the queue" : "goes first";
            const uint32_t says = qp_pair(plan, pull->number, pull->head, ahead[k].number, ahead[k].head);
            if (qp_alternative(plan, pull->number, ahead[k].number))
            {
                qp_because(pull, QP_WAIT, "alternative", qp_text("#%s does the same and %s", ahead[k].number, where));
            }
            else if (says == 2u)
            {
                qp_because(pull, QP_WAIT, "conflict", qp_text("with #%s, which %s", ahead[k].number, where));
            }
            else if (says == 0u && ahead[k].placed)
            {
                qp_because(pull, QP_WAIT, "unmerged", qp_text("nobody has merged this head with that of #%s, which %s", ahead[k].number, where));
            }
        }
        if (pull->map && placed != 0u)
        {
            qp_because(pull, QP_WAIT, "measured-base", qp_text("its candidate has to start from main, and %u go before it: the owner can `drain` the queue for it", placed));
        }
        if (drain != NULL && !(qp_is(drain->number, pull->number) && placed == 0u))
        {
            qp_because(pull, QP_WAIT, "drain", qp_text("the owner's directive %lu lets nobody in%s%s: %s", drain->id, qp_is(drain->number, "-") ? "" : " before #", qp_is(drain->number, "-") ? "" : drain->number, drain->reason));
        }
        if (pull->reason_count == 0u && placed >= BUSTER_QP_BUILDS)
        {
            qp_because(pull, QP_WAIT, "place", qp_text("the queue builds %u at once, and it's number %u of those that qualify", BUSTER_QP_BUILDS, i + 1u));
        }
        pull->admitted = pull->reason_count == 0u;
        placed += pull->admitted ? 1u : 0u;
        ahead = qp_grow(ahead, ahead_count, sizeof(QpAhead));
        ahead[ahead_count] = (QpAhead){ .number = pull->number, .head = pull->head, .placed = pull->admitted };
        ahead_count += 1u;
    }
    free(ahead);
}

// --- The plan ---

static int qp_by_number(const void* left, const void* right)
{
    const QpPull* const a = left;
    const QpPull* const b = right;
    return (a->id > b->id) - (a->id < b->id);
}

// What the facts say together: one observation of now, each pull request once, the queue without a gap, and nothing in it that has left it since.
static void qp_gather(QpPlan* plan)
{
    uint32_t observed = 0u;
    for (uint32_t i = 0; i < plan->facts.count; i += 1)
    {
        const QpLine* const line = &plan->facts.items[i];
        char* const* const f = line->fields;
        if (line->kind == QP_OBSERVED)
        {
            observed += 1u;
            plan->main = f[4];
            if (plan->now - qp_time(f[2]) > BUSTER_QP_FRESH)
            {
                qp_fault(plan, qp_text("the observation of %s is more than %u minutes old", f[2], BUSTER_QP_FRESH / 60u));
            }
            if (!qp_is(f[5], "complete"))
            {
                qp_fault(plan, qp_text("the observation isn't complete"));
            }
        }
        else if (line->kind == QP_PR)
        {
            const QpPull pull = {
                .number = f[1],
                .head = f[2],
                .base = f[3],
                .target = f[4],
                .state = f[5],
                .author = f[7],
                .id = strtoul(f[1], NULL, 10),
                .exits = (uint32_t)strtoul(f[8], NULL, 10),
                .map = qp_is(f[6], "map"),
                .unknown = qp_is(f[6], "unknown"),
            };
            plan->pulls = qp_grow(plan->pulls, plan->pull_count, sizeof(QpPull));
            plan->pulls[plan->pull_count] = pull;
            plan->pull_count += 1u;
        }
        else if (line->kind == QP_QUEUED)
        {
            plan->queue_count += 1u;
        }
        for (uint32_t k = i + 1u; line->kind == QP_REMOVED && k < plan->facts.count; k += 1)
        {
            if (plan->facts.items[k].kind == QP_REMOVED && qp_is(plan->facts.items[k].fields[6], f[6]))
            {
                qp_fault(plan, qp_text("the event %s is told in two ways", f[6]));
            }
        }
    }
    if (observed != 1u)
    {
        qp_fault(plan, qp_text("the facts have %u observations and not one", observed));
    }
    qp_sort(plan->pulls, plan->pull_count, sizeof(QpPull), qp_by_number);
    for (uint32_t i = 1; i < plan->pull_count; i += 1)
    {
        if (plan->pulls[i].id == plan->pulls[i - 1u].id)
        {
            qp_fault(plan, qp_text("#%s has two heads or states", plan->pulls[i].number));
        }
    }
    plan->queue = calloc(plan->queue_count + 1u, sizeof(*plan->queue));
    if (plan->queue == NULL)
    {
        qp_die("out of memory");
    }
    uint32_t at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_QUEUED, NULL, NULL); line != NULL; line = qp_next(plan, &at, QP_QUEUED, NULL, NULL))
    {
        const unsigned long place = strtoul(line->fields[1], NULL, 10);
        const char* const number = line->fields[2];
        bool stale = false;
        uint32_t next = 0u;
        for (const QpLine* left = qp_next(plan, &next, QP_REMOVED, number, NULL); left != NULL; left = qp_next(plan, &next, QP_REMOVED, number, NULL))
        {
            stale = stale || qp_time(left->fields[5]) >= qp_time(line->fields[5]);
        }
        const QpLine* const landed = qp_first(plan, QP_LANDED, number, NULL);
        if (stale || landed != NULL)
        {
            qp_fault(plan, qp_text("#%s is listed in the queue and has left it since: the list is stale", number));
        }
        if (place > plan->queue_count || plan->queue[place - 1u] != NULL)
        {
            qp_fault(plan, qp_text("the queue's places aren't 1 to %u, each once", plan->queue_count));
        }
        else
        {
            plan->queue[place - 1u] = line;
        }
        for (uint32_t i = 0; i < plan->pull_count; i += 1)
        {
            QpPull* const pull = &plan->pulls[i];
            if (qp_is(pull->number, number) && pull->queued)
            {
                qp_fault(plan, qp_text("#%s is in the queue twice", number));
            }
            pull->queued = pull->queued || qp_is(pull->number, number);
        }
    }
    at = 0u;
    for (const QpLine* line = qp_next(plan, &at, QP_LANDED, NULL, NULL); line != NULL; line = qp_next(plan, &at, QP_LANDED, NULL, NULL))
    {
        const QpLine* const pull = qp_first(plan, QP_PR, line->fields[1], NULL);
        if (qp_first(plan, QP_LANDED, line->fields[1], NULL) != line || (pull != NULL && !qp_is(pull->fields[5], "closed")))
        {
            qp_fault(plan, qp_text("#%s landed twice, or is still open", line->fields[1]));
        }
    }
}

// Which directives the facts have ended: a priority is for one admission, and a drain for a pull request ends once that is in the queue.
static void qp_settle(QpPlan* plan)
{
    for (uint32_t i = 0; i < plan->directive_count; i += 1)
    {
        QpDirective* const directive = &plan->directives[i];
        const bool once = directive->over == NULL && (directive->action == QP_PRIORITIZE || (directive->action == QP_DRAIN && !qp_is(directive->number, "-")));
        bool in = once && qp_first(plan, QP_LANDED, directive->number, NULL) != NULL;
        for (uint32_t k = 0; once && k < plan->queue_count; k += 1)
        {
            in = in || (plan->queue[k] != NULL && qp_is(plan->queue[k]->fields[2], directive->number));
        }
        uint32_t at = 0u;
        for (const QpLine* left = qp_next(plan, &at, QP_REMOVED, directive->number, NULL); once && left != NULL; left = qp_next(plan, &at, QP_REMOVED, directive->number, NULL))
        {
            in = in || (directive->action == QP_PRIORITIZE && qp_time(left->fields[5]) >= directive->given);
        }
        directive->over = in ? "used" : directive->over;
    }
}

static void qp_print_queue(const QpPlan* plan, FILE* output)
{
    const QpDirective* const drain = qp_directed(plan, QP_DRAIN, NULL);
    for (uint32_t i = 0; i < plan->queue_count; i += 1)
    {
        char* const* const f = plan->queue[i]->fields;
        const QpLine* const pull = qp_first(plan, QP_PR, f[2], NULL);
        const QpDirective* const hold = qp_hold(plan, f[2], f[3]);
        const char* state = "healthy";
        const char* detail = qp_text("its candidate is %s%s", f[6], drain != NULL ? "; the drain lets it finish" : "");
        if (qp_is(f[6], "failed"))
        {
            state = "failed";
            detail = "its candidate failed: GitHub takes it out, and its next head or a shown cause decides";
        }
        else if (pull != NULL && !qp_is(pull->fields[2], f[3]))
        {
            state = "superseded";
            detail = qp_text("the pull request is at %.10s now: its own owner or the queue's manager decides", pull->fields[2]);
        }
        else if (hold != NULL)
        {
            state = "held";
            detail = qp_text("held by the owner's directive %lu while it's queued: ask the owner whether it comes out", hold->id);
        }
        fprintf(output, "keep\t%s\t%s\t%s\t%s\t%s\n", f[1], f[2], f[3], state, detail);
    }
}

static void qp_print(const QpPlan* plan, QpPull* const* order, uint32_t count, FILE* output)
{
    uint32_t admitted = 0u;
    qp_print_queue(plan, output);
    for (uint32_t i = 0; i < count; i += 1)
    {
        const QpPull* const pull = order[i];
        if (pull->admitted)
        {
            admitted += 1u;
            fprintf(output, "admit\t%u\t%s\t%s\t%s\t%s\t%s\n", admitted, pull->number, pull->head, qp_classes[pull->class], qp_when(pull->ready), pull->why);
            fprintf(output, "evidence\t%s\t%s\t%s candidate=still-to-run\n", pull->number, pull->head, pull->evidence);
        }
    }
    uint32_t states[BUSTER_QP_COUNT(qp_states)] = { 0u };
    for (uint32_t i = 0; i < plan->pull_count; i += 1)
    {
        const QpPull* const pull = &plan->pulls[i];
        const bool gone = qp_first(plan, QP_LANDED, pull->number, NULL) != NULL;
        QpState state = QP_WAIT;
        for (uint32_t k = 0; k < pull->reason_count && !gone; k += 1)
        {
            const QpReason* const reason = &pull->reasons[k];
            state = reason->state < state ? reason->state : state;
            fprintf(output, "%s\t%s\t%s\t%s\t%s\n", qp_states[reason->state], pull->number, pull->head, reason->code, reason->detail);
        }
        states[state] += pull->reason_count != 0u && !gone ? 1u : 0u;
        const QpDirective* const asked = qp_directed(plan, QP_PRIORITIZE, pull->number);
        if (asked != NULL && !gone && plan->queue_count != 0u)
        {
            fprintf(output, "note\t%s\ta jump isn't planned: it would throw away every build of the queue (%u), and only the owner decides that, knowing this\n", pull->number, plan->queue_count);
        }
        uint32_t at = 0u;
        for (const QpLine* line = qp_next(plan, &at, QP_TASK, pull->number, NULL); line != NULL && !gone; line = qp_next(plan, &at, QP_TASK, pull->number, NULL))
        {
            if (!qp_verified(line->fields[3]))
            {
                fprintf(output, "note\t%s\tits author calls it %s, which lifts it only once something else shows it\n", pull->number, line->fields[2]);
            }
        }
    }
    fprintf(output, "end\tqueued %u\tadmit %u\twait %u\theld %u\trefused %u\n", plan->queue_count, admitted, states[QP_WAIT], states[QP_HELD], states[QP_REFUSED]);
}

// The whole of it, from the bytes of both files. A plan that can't be relied on is one line that says why.
static QpStatus qp_plan(const char* facts, size_t facts_length, const char* record, size_t record_length, int64_t now, FILE* output)
{
    QpPlan plan = { .now = now };
    qp_read_record(&plan, record, record_length);
    qp_read_facts(&plan, facts, facts_length);
    if (plan.fault == NULL)
    {
        qp_gather(&plan);
    }
    if (plan.fault == NULL)
    {
        qp_settle(&plan);
        QpPull** order = calloc(plan.pull_count + 1u, sizeof(QpPull*));
        if (order == NULL)
        {
            qp_die("out of memory");
        }
        uint32_t count = 0u;
        for (uint32_t i = 0; i < plan.pull_count; i += 1)
        {
            QpPull* const pull = &plan.pulls[i];
            if (!pull->queued)
            {
                qp_judge(&plan, pull);
                if (pull->reason_count == 0u)
                {
                    qp_classify(&plan, pull);
                    order[count] = pull;
                    count += 1u;
                }
            }
        }
        qp_sort(order, count, sizeof(QpPull*), qp_order);
        qp_admit(&plan, order, count);
        fprintf(output, "plan\t1\t%s\t%s\tfacts %s\trecord %s\n", qp_when(now), plan.main, plan.facts.digest, plan.record.digest);
        qp_print(&plan, order, count, output);
        free(order);
    }
    else
    {
        fprintf(output, "void\t%s\n", plan.fault);
    }
    return plan.fault == NULL ? QP_PLANNED : QP_VOID;
}

static QpStatus qp_show_record(const char* record, size_t length, int64_t now, FILE* output)
{
    QpPlan plan = { .now = now };
    qp_read_record(&plan, record, length);
    for (uint32_t i = 0; plan.fault == NULL && i < plan.directive_count; i += 1)
    {
        const QpDirective* const d = &plan.directives[i];
        const bool lasts = d->action != QP_RESUME && d->action != QP_WITHDRAW;
        fprintf(output, "%lu\t%s\t%s\t%s\t%s\t%s\n", d->id, d->over != NULL ? d->over : lasts ? "applies" : "done", qp_actions[d->action], d->number, d->argument, d->reason);
    }
    fprintf(output, "%s\t%s\n", plan.fault == NULL ? "record" : "void", plan.fault == NULL ? plan.record.digest : plan.fault);
    return plan.fault == NULL ? QP_PLANNED : QP_VOID;
}

// --- The command ---

// Reads a file whole. The record has to be a regular file of this user or root that nobody else can write: that the owner gave each line
// is the operator's word, and somebody else's file isn't that.
static char* qp_load(const char* path, bool private, size_t* length)
{
    const int file = qp_is(path, "-") && !private ? dup(STDIN_FILENO) : open(path, O_RDONLY | O_CLOEXEC | (private ? O_NOFOLLOW : 0));
    struct stat status = { 0 };
    if (file < 0 || fstat(file, &status) != 0)
    {
        qp_die(qp_text("cannot read %s: %s", path, strerror(errno)));
    }
    if (private && (!S_ISREG(status.st_mode) || (status.st_uid != geteuid() && status.st_uid != 0) || (status.st_mode & (S_IWGRP | S_IWOTH)) != 0))
    {
        qp_die(qp_text("%s has to be a file of yours that nobody else can write (chmod 600)", path));
    }
    char* bytes = NULL;
    size_t size = 0u;
    ssize_t got = 1;
    while (got > 0)
    {
        bytes = realloc(bytes, size + 65536u);
        if (bytes == NULL)
        {
            qp_die("out of memory");
        }
        got = read(file, bytes + size, 65536u);
        size += got > 0 ? (size_t)got : 0u;
    }
    if (got < 0)
    {
        qp_die(qp_text("cannot read %s: %s", path, strerror(errno)));
    }
    close(file);
    *length = size;
    return bytes;
}

#include "queue_plan_test.c"

// queue-facts.c includes this file and has a main of its own.
#ifndef BUSTER_QUEUE_FACTS
int main(int argc, char** argv)
{
    int status = QP_USAGE;
    const bool timed = argc >= 4 && qp_is(argv[2], "--now");
    const int64_t now = timed ? qp_time(argv[3]) : (int64_t)time(NULL);
    char** const files = argv + (timed ? 4 : 2);
    const int count = argc - (timed ? 4 : 2);
    size_t facts_length = 0u;
    size_t record_length = 0u;
    if ((argc == 2 || argc == 3) && qp_is(argv[1], "--self-test"))
    {
        status = qp_self_test(argc == 3 ? argv[2] : NULL);
    }
    else if (argc >= 3 && now > 0 && qp_is(argv[1], "plan") && count == 2)
    {
        const char* const record = qp_load(files[1], true, &record_length);
        const char* const facts = qp_load(files[0], false, &facts_length);
        status = (int)qp_plan(facts, facts_length, record, record_length, now, stdout);
    }
    else if (argc >= 3 && now > 0 && qp_is(argv[1], "record") && count == 1)
    {
        const char* const record = qp_load(files[0], true, &record_length);
        status = (int)qp_show_record(record, record_length, now, stdout);
    }
    else
    {
        fprintf(stderr, "usage: queue-plan plan [--now TIME] FACTS RECORD, record [--now TIME] RECORD, or --self-test [EXAMPLE]\n");
    }
    if (fflush(stdout) != 0 || ferror(stdout) != 0)
    {
        status = QP_VOID;
    }
    return status;
}
#endif
