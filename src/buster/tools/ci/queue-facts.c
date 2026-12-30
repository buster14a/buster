// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Collects what queue-plan reads (#6984): the facts about the open pull requests and the merge queue, from GitHub, Git and the records of
// buster-performance. A person, or the queue's manager, runs it in a checkout of the repository:
//
//   queue-facts collect [--with FILE] [--record RECORD] > FACTS   FILE: what only its writer can say; RECORD: the owner's directives
//   queue-facts changed BASE HEAD                                 what a change of this checkout's commits needs timed, offline
//   queue-facts --self-test [ROOT]                              ROOT: a checkout, whose names and texts are compared too
//
// Exit status: 0 the facts, 2 a wrong command, 3 no facts, since something couldn't be read or kept changing.
//
// It reads alone: `gh api PATH`, which is a GET, and Git, whose fetches go into a temporary repository of its own. It queues, merges, labels,
// comments and starts nothing. No file of a pull request is checked out or run.
//
// It guesses nothing. What can't be read ends the run, and what is unclear is left out with a note, so that the planner refuses. Text on GitHub
// is data: all agents write there by one account, so a CLEAR counts only if the manager's own file names that comment, and a link says only where
// a record may be. A comparison counts only if `wf_bench`'s own code makes the same report from the samples in the record, and those are the 9700X's. docs/commands/ci.md, "Collecting the facts", has the source of each line.
//
// Layout: running commands; GitHub's answers; who wrote a text; the pull requests; checks; verdicts; the queue and its exits; what a head changes;
// the records; the file; the command. queue_facts_test.c is its self-test.
#define _GNU_SOURCE

#pragma GCC diagnostic ignored "-Wunused-function"
#define BUSTER_QUEUE_FACTS 1
#include "queue-plan.c"
#include "queue-conflicts.c"
#include <ctype.h>
#include "../../string.c"
#include "../../json.c"
#include "moves.h"
// The reader of the comparisons is that of the tool that makes them.
#define main bench_main
#include "../dev/bench.c"
#undef main

#define BUSTER_QF_RECORDS "https://github.com/buster14a/buster-performance"
#define BUSTER_QF_RECORD_PATH "docs/measurements/"
#define BUSTER_QF_BOT "github-merge-queue[bot]"
#define BUSTER_QF_REQUESTS 12u // at once: GitHub's limit is a hundred
#define BUSTER_QF_TRIES 3u
#define BUSTER_QF_PAGE 100u
#define BUSTER_QF_PAGES 30u // of one list. A longer one isn't read to its end, which is no reading
#define BUSTER_QF_LARGE 1000u // changed lines of the drivers' sources. Above that somebody has to say how much is to be timed
#define BUSTER_QF_MOVES "src/buster/tools/ci/restructure*" // what a move works from: the map and the lists of names
#define BUSTER_QF_LINKS 32u // to records, that one pull request can have
#define BUSTER_QF_REPORT 262144u // bytes. No report is near that, and a longer file is something else
#define BUSTER_QF_SAMPLES 4096u // files of samples for one report
#define BUSTER_QF_MACHINE "AMD Ryzen 7 9700X 8-Core Processor" // whose timings decide the gate, as /proc/cpuinfo has it

// --- Running commands, many at once ---

// One program without a shell, and what it said. `optional`: its failure is an answer, not the end.
typedef struct QfCommand QfCommand;
struct QfCommand
{
    char* arguments[24];
    const char* input; // a file, or nothing
    char* output;
    size_t length;
    pid_t child;
    int status;
    uint32_t tries;
    bool optional;
    bool closed; // Git alone, with no configuration but the temporary repository's
};

static bool qf_quiet;

static void qf_fatal(const char* format, ...) __attribute__((format(printf, 1, 2), noreturn));

static void qf_fatal(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("queue-facts: no facts: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(QP_VOID);
}

static char* qf_said(const char* directory, uint32_t index)
{
    return qp_text("%s/said.%u", directory, index);
}

static void qf_start(QfCommand* command, const char* path)
{
    fflush(NULL);
    command->tries += 1u;
    command->child = fork();
    if (command->child == 0)
    {
        const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        const int input = command->input != NULL ? open(command->input, O_RDONLY | O_CLOEXEC) : null;
        const int said = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        dup2(input, 0);
        dup2(said, 1);
        dup2(null, 2);
        setenv("GIT_TERMINAL_PROMPT", "0", 1);
        setenv("GH_PROMPT_DISABLED", "1", 1);
        setenv("LC_ALL", "C", 1);
        if (command->closed)
        {
            setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
            setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
            setenv("GIT_ATTR_NOSYSTEM", "1", 1);
            unsetenv("GIT_CONFIG_COUNT");
            unsetenv("GIT_CONFIG_PARAMETERS");
        }
        if (said >= 0 && input >= 0)
        {
            execvp(command->arguments[0], command->arguments);
        }
        _exit(127);
    }
}

static void qf_take(QfCommand* command, const char* path)
{
    FILE* const file = fopen(path, "rb");
    struct stat status;
    const bool there = file != NULL && fstat(fileno(file), &status) == 0;
    command->length = there ? (size_t)status.st_size : 0u;
    command->output = qp_grow(NULL, command->length + 1u, 1u);
    if (there && fread(command->output, 1u, command->length, file) != command->length)
    {
        qf_fatal("cannot read what a command said");
    }
    command->output[command->length] = 0;
    if (file != NULL)
    {
        fclose(file);
    }
    (void)unlink(path);
}

// Runs them all, so many at once, each again where it failed.
static void qf_run(QfCommand* commands, uint32_t count, uint32_t at_once)
{
    uint32_t next = 0u;
    uint32_t running = 0u;
    uint32_t done = 0u;
    while (done < count)
    {
        while (next < count && running < at_once)
        {
            qf_start(&commands[next], qf_said(qc_work, next));
            running += 1u;
            next += 1u;
        }
        int status = 0;
        const pid_t child = waitpid(-1, &status, 0);
        for (uint32_t i = 0; i < next; i += 1)
        {
            QfCommand* const command = &commands[i];
            if (child > 0 && command->child == child)
            {
                command->child = 0;
                command->status = WIFEXITED(status) ? WEXITSTATUS(status) : 255;
                // Git answers with 1 where two commits don't merge. Whatever else failed may work the next time.
                if (command->status > (command->closed ? 1 : 0) && command->tries < BUSTER_QF_TRIES)
                {
                    (void)usleep(200000u * command->tries);
                    qf_start(command, qf_said(qc_work, i));
                }
                else
                {
                    qf_take(command, qf_said(qc_work, i));
                    running -= 1u;
                    done += 1u;
                }
            }
        }
    }
}

static uint32_t qf_cores(void)
{
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    return cores < 1 ? 1u : cores > 8 ? 8u : (uint32_t)cores;
}

// A command of Git in the temporary repository.
static QfCommand qf_git(char* const* arguments)
{
    QfCommand command = { .arguments = { "git", "--git-dir", qc_store }, .closed = true };
    uint32_t count = 3u;
    for (uint32_t i = 0; arguments[i] != NULL; i += 1)
    {
        if (count + 1u >= BUSTER_QP_COUNT(command.arguments))
        {
            qf_fatal("a command of Git is too long");
        }
        command.arguments[count] = arguments[i];
        count += 1u;
    }
    return command;
}

#define BUSTER_QF_GIT(...) qf_git((char*[]){ __VA_ARGS__, NULL })

// --- What GitHub says ---

// One answer, or all pages of a list.
typedef struct QfRequest QfRequest;
struct QfRequest
{
    char* path;
    PerfJson* pages;
    char* text; // of a log, which is no JSON
    uint32_t page_count;
    bool list;
    bool log;
    bool optional;
    bool missing;
};

static char* qf_path(const char* format, ...) __attribute__((format(printf, 1, 2)));

static char* qf_path(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* rest = NULL;
    if (vasprintf(&rest, format, arguments) < 0)
    {
        qp_die("out of memory");
    }
    va_end(arguments);
    return qp_text("repos/" BUSTER_QP_REPOSITORY "/%s", rest);
}

static uint32_t qf_items(const PerfJson* json, uint32_t array)
{
    uint32_t count = 0u;
    for (uint32_t item = array + 1u; item < json->nodes[array].next; item = json->nodes[item].next)
    {
        count += 1u;
    }
    return count;
}

// Asks for everything, page after page. An answer that isn't there or isn't JSON ends the run, but for one that may be missing.
static void qf_ask(QfRequest* requests, uint32_t count)
{
    const char* const given = getenv("QUEUE_FACTS_GH");
    char* const gh = given != NULL && given[0] != 0 ? (char*)given : "gh";
    QfCommand* const commands = qp_grow(NULL, count, sizeof(*commands));
    uint32_t* const asked = qp_grow(NULL, count, sizeof(*asked));
    bool more = count != 0u;
    for (uint32_t page = 1; more; page += 1)
    {
        uint32_t asking = 0u;
        for (uint32_t i = 0; i < count; i += 1)
        {
            QfRequest* const request = &requests[i];
            const PerfJson* const last = request->page_count != 0u ? &request->pages[request->page_count - 1u] : NULL;
            if (page == 1u || (request->list && !request->missing && request->page_count == page - 1u && qf_items(last, 0) == BUSTER_QF_PAGE))
            {
                char* const path = request->list ? qp_text("%s%sper_page=%u&page=%u", request->path, strchr(request->path, '?') != NULL ? "&" : "?", BUSTER_QF_PAGE, page) : request->path;
                commands[asking] = (QfCommand){ .arguments = { gh, "api", path }, .optional = request->optional };
                asked[asking] = i;
                asking += 1u;
            }
        }
        qf_run(commands, asking, BUSTER_QF_REQUESTS);
        for (uint32_t i = 0; i < asking; i += 1)
        {
            QfRequest* const request = &requests[asked[i]];
            if (commands[i].status != 0)
            {
                request->missing = true;
                if (!request->optional)
                {
                    qf_fatal("GitHub doesn't answer %s", commands[i].arguments[2]);
                }
            }
            else if (request->log)
            {
                request->text = commands[i].output;
            }
            else
            {
                request->pages = qp_grow(request->pages, request->page_count + 1u, sizeof(*request->pages));
                PerfJson* const json = &request->pages[request->page_count];
                *json = (PerfJson){ 0 };
                const bool read = perf_json_parse(json, (PerfBytes){ .data = (const unsigned char*)commands[i].output, .size = commands[i].length });
                if (!read || json->nodes[0].kind != (request->list ? PERF_JSON_ARRAY : PERF_JSON_OBJECT))
                {
                    qf_fatal("GitHub's answer to %s isn't what it should be", commands[i].arguments[2]);
                }
                request->page_count += 1u;
            }
        }
        more = asking != 0u;
        if (more && page == BUSTER_QF_PAGES)
        {
            qf_fatal("a list has more than %u pages", BUSTER_QF_PAGES);
        }
    }
}

// The text of a member of an object, by a path of names with dots. An empty text where there is none, or null.
static char* qf_member(const PerfJson* json, uint32_t object, const char* names)
{
    uint32_t at = object;
    char* rest = qp_text("%s", names);
    while (rest != NULL && at < json->node_count)
    {
        const char* const name = strsep(&rest, ".");
        at = json->nodes[at].kind == PERF_JSON_OBJECT ? perf_json_find(json, at, name) : UINT32_MAX;
    }
    const bool there = at < json->node_count && (json->nodes[at].kind == PERF_JSON_STRING || json->nodes[at].kind == PERF_JSON_NUMBER || json->nodes[at].kind == PERF_JSON_BOOLEAN);
    PerfBytes text = there ? perf_json_text(json, at) : (PerfBytes){ 0 };
    if (there && json->nodes[at].kind == PERF_JSON_BOOLEAN)
    {
        text = perf_literal(json->nodes[at].boolean ? "true" : "false");
    }
    char* const copy = qp_grow(NULL, text.size + 1u, 1u);
    memcpy(copy, text.size != 0u ? (const char*)text.data : "", text.size);
    copy[text.size] = 0;
    return copy;
}

// The next object of a list over all of its pages. `item` is UINT32_MAX before the first one.
static bool qf_each(const QfRequest* list, uint32_t* page, uint32_t* item)
{
    bool found = false;
    while (!found && *page < list->page_count)
    {
        const PerfJson* const json = &list->pages[*page];
        *item = *item == UINT32_MAX ? 1u : json->nodes[*item].next;
        found = *item < json->nodes[0].next;
        if (!found)
        {
            *page += 1u;
            *item = UINT32_MAX;
        }
    }
    return found;
}

// --- Who wrote a text ---

// A session's name in one word: what stands behind `Agent session:`, or a link to a session of Claude.
typedef struct QfNames QfNames;
struct QfNames
{
    char** items;
    uint32_t count;
};

static void qf_name(QfNames* names, char* name)
{
    bool known = name[0] == 0;
    for (uint32_t i = 0; i < names->count; i += 1)
    {
        known = known || qp_is(names->items[i], name);
    }
    if (!known)
    {
        names->items = qp_grow(names->items, names->count + 1u, sizeof(*names->items));
        names->items[names->count] = name;
        names->count += 1u;
    }
}

static char* qf_word(const char* text, size_t length)
{
    char* const word = qp_text("%.*s", (int)(length < 100u ? length : 100u), text);
    size_t end = strlen(word);
    while (end != 0u && strchr(" .,;:`*_)", word[end - 1u]) != NULL)
    {
        end -= 1u;
        word[end] = 0;
    }
    for (char* at = word; *at != 0; at += 1)
    {
        *at = (unsigned char)*at <= ' ' ? '-' : *at;
    }
    return word;
}

static QfNames qf_names(const char* text)
{
    static const char label[] = "Agent session:";
    static const char claude[] = "claude.ai/code/session_";
    QfNames names = { 0 };
    for (const char* at = strstr(text, label); at != NULL; at = strstr(at + 1, label))
    {
        const char* const start = at + strlen(label) + strspn(at + strlen(label), " \t*`");
        const size_t line = strcspn(start, "\r\n");
        const char* const link = memmem(start, line, "](", 2u);
        const char* const session = memmem(start, line, claude, strlen(claude));
        if (session == NULL)
        {
            const char* const from = link != NULL ? link + 2 : start;
            const size_t rest = line - (size_t)(from - start);
            const char* const note = memmem(from, rest, " (", 2u);
            qf_name(&names, qf_word(from, link != NULL ? strcspn(from, ")\r\n") : note != NULL ? (size_t)(note - from) : rest));
        }
        else
        {
            const char* const id = session + strlen("claude.ai/code/");
            qf_name(&names, qp_text("claude:%.*s", (int)strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"), id));
        }
    }
    for (const char* at = strstr(text, claude); at != NULL; at = strstr(at + 1, claude))
    {
        const char* const id = at + strlen("claude.ai/code/");
        qf_name(&names, qp_text("claude:%.*s", (int)strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"), id));
    }
    return names;
}

static bool qf_share(const QfNames* left, const QfNames* right)
{
    bool shared = false;
    for (uint32_t i = 0; i < left->count; i += 1)
    {
        for (uint32_t k = 0; k < right->count; k += 1)
        {
            shared = shared || qp_is(left->items[i], right->items[k]);
        }
    }
    return shared;
}

// --- The pull requests ---

typedef struct QfPull QfPull;
struct QfPull
{
    char* number;
    char* target;
    char* body;
    char head[41];
    char base[41]; // its merge base with main
    char tree[41]; // of its merge into main
    QfNames authors;
    char* author;
    uint32_t exits;
    char* added; // when it was last added to the queue
    bool inside; // no exit since then
    bool draft;
    const char* moves; // why it needs a receipt (moves.h), or NULL. Known only if it merges (`clean`)
    bool clean;
    bool cleared;
    bool queued;
};

typedef struct QfWorld QfWorld;
struct QfWorld
{
    QcSnapshot listing;
    QcSnapshot queue;
    QfPull* pulls;
    uint32_t pull_count;
    char* lines; // the facts so far
    char* notes;
    char* unconfirmed; // the CLEARs of today's heads that the manager's file doesn't have
    const QpLines* said; // what the manager says itself
    char* remote;
};

static void qf_fact(QfWorld* world, const char* format, ...) __attribute__((format(printf, 2, 3)));

static void qf_fact(QfWorld* world, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* line = NULL;
    if (vasprintf(&line, format, arguments) < 0)
    {
        qp_die("out of memory");
    }
    va_end(arguments);
    char* const lines = qp_text("%s%s\n", world->lines, line);
    free(world->lines);
    free(line);
    world->lines = lines;
}

static void qf_note(QfWorld* world, const char* format, ...) __attribute__((format(printf, 2, 3)));

static void qf_note(QfWorld* world, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* line = NULL;
    if (vasprintf(&line, format, arguments) < 0)
    {
        qp_die("out of memory");
    }
    va_end(arguments);
    char* const notes = qp_text("%s# %s\n", world->notes, line);
    free(world->notes);
    free(line);
    world->notes = notes;
}

// The open pull requests, as GitHub lists them. The head comes from Git a moment later: then it's the one that everything else is asked for.
static void qf_list_pulls(QfWorld* world)
{
    QfRequest list = { .path = qf_path("pulls?state=open"), .list = true };
    qf_ask(&list, 1u);
    uint32_t page = 0u;
    uint32_t item = UINT32_MAX;
    while (qf_each(&list, &page, &item))
    {
        const PerfJson* const json = &list.pages[page];
        world->pulls = qp_grow(world->pulls, world->pull_count + 1u, sizeof(*world->pulls));
        QfPull* const pull = &world->pulls[world->pull_count];
        *pull = (QfPull){
            .number = qf_member(json, item, "number"),
            .target = qf_member(json, item, "base.ref"),
            .body = qf_member(json, item, "body"),
            .draft = qp_is(qf_member(json, item, "draft"), "true"),
        };
        if (!qp_number(pull->number) || pull->target[0] == 0 || !qp_is(qf_member(json, item, "base.repo.full_name"), BUSTER_QP_REPOSITORY))
        {
            qf_fatal("GitHub's list of the pull requests isn't what it should be");
        }
        pull->authors = qf_names(pull->body);
        world->pull_count += 1u;
    }
}

static QfPull* qf_pull(const QfWorld* world, const char* number)
{
    QfPull* found = NULL;
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        found = qp_is(world->pulls[i].number, number) ? &world->pulls[i] : found;
    }
    return found;
}

// Fetches all heads, and asks Git for their base, their authors by the commits, the trailers of a move, and who contains whom.
static void qf_read_heads(QfWorld* world)
{
    const uint32_t count = world->pull_count;
    const char* const main = world->listing.main;
    char** const fetch = qp_grow(NULL, count + 24u, sizeof(*fetch));
    char* const first[] = { "git", "--git-dir", qc_store, "-c", "core.hooksPath=/dev/null", "-c", "gc.auto=0", "fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--no-write-fetch-head", world->remote };
    memcpy(fetch, first, sizeof(first));
    uint32_t used = BUSTER_QP_COUNT(first);
    for (uint32_t i = 0; i < count; i += 1)
    {
        fetch[used] = qp_text("+refs/pull/%s/head:refs/pulls/%s", world->pulls[i].number, world->pulls[i].number);
        used += 1u;
    }
    fetch[used] = NULL;
    if (count != 0u && qc_run(fetch, NULL, NULL, false, true) != 0)
    {
        qf_fatal("cannot fetch the heads of the pull requests");
    }
    enum
    {
        QF_HEAD,
        QF_BASE,
        QF_WRITERS,
        QF_TRAILERS,
        QF_OWN,
        QF_ASKED,
    };
    QfCommand* const asks = qp_grow(NULL, count * QF_ASKED, sizeof(*asks));
    for (uint32_t i = 0; i < count; i += 1)
    {
        char* const ref = qp_text("refs/pulls/%s", world->pulls[i].number);
        char* const range = qp_text("%s..%s", main, ref);
        QfCommand* const ask = &asks[i * QF_ASKED];
        ask[QF_HEAD] = BUSTER_QF_GIT("rev-parse", "--verify", ref);
        ask[QF_BASE] = BUSTER_QF_GIT("merge-base", (char*)main, ref);
        ask[QF_WRITERS] = BUSTER_QF_GIT("log", "--no-merges", "--format=%(trailers:key=Claude-Session,valueonly)", range);
        ask[QF_TRAILERS] = BUSTER_QF_GIT("log", "-1", "--format=%(trailers:only)", ref);
        ask[QF_OWN] = BUSTER_QF_GIT("rev-list", range);
    }
    qf_run(asks, count * QF_ASKED, qf_cores());
    uint32_t kept = 0u;
    for (uint32_t i = 0; i < count; i += 1)
    {
        QfPull* const pull = &world->pulls[i];
        const QfCommand* const ask = &asks[i * QF_ASKED];
        // Anybody can open one that has no history in common with main. It can't go in, and it mustn't keep the others from being read.
        const bool apart = ask[QF_HEAD].status == 0 && ask[QF_BASE].status == 1;
        for (uint32_t k = 0; !apart && k < QF_ASKED; k += 1)
        {
            if (ask[k].status != 0)
            {
                qf_fatal("Git doesn't know the history of #%s", pull->number);
            }
        }
        qc_format(pull->head, sizeof(pull->head), "%.40s", ask[QF_HEAD].output);
        qc_format(pull->base, sizeof(pull->base), "%.40s", ask[QF_BASE].output);
        const QfNames writers = qf_names(ask[QF_WRITERS].output);
        for (uint32_t k = 0; k < writers.count; k += 1)
        {
            qf_name(&pull->authors, writers.items[k]);
        }
        pull->author = pull->authors.count != 0u ? pull->authors.items[0] : qp_text("unnamed-author-of-%s", pull->number);
        // Whoever has the head of another one stands on it.
        for (uint32_t k = 0; !apart && k < count; k += 1)
        {
            const char* const other = asks[k * QF_ASKED + QF_HEAD].output;
            if (k != i && strncmp(other, pull->head, 40u) != 0 && strstr(ask[QF_OWN].output, qp_text("%.40s\n", other)) != NULL)
            {
                qf_fact(world, "depends\t%s\t%s\tstack", pull->number, asks[k * QF_ASKED + QF_HEAD].arguments[5] + strlen("refs/pulls/"));
            }
        }
        if (apart)
        {
            qf_note(world, "#%s has no history in common with main, so it's left out", pull->number);
        }
        else
        {
            world->pulls[kept] = *pull;
            kept += 1u;
        }
    }
    world->pull_count = kept;
}

// --- The checks ---

static const char* const qf_contexts[] = { "Integration qualification", "Measurement storage policy" };

// One run of a required check: its job has the attempt, and its run the workflow and the event.
typedef struct QfCheck QfCheck;
struct QfCheck
{
    const QfPull* pull;
    const char* context;
    char* id;
    char* conclusion;
    char* when;
    uint32_t run; // the request for its run
    char main[41]; // the two parents of the merge that its own job checked out, as its log says
    char head[41];
    char merge[41]; // and that commit
};

static const char qf_nobody[] = "0000000000000000000000000000000000000000";

// The merge that a job has tested, from what its checkout said: its title, which names both parents, and its name. That comes before anything
// of the pull request runs, so only the first such line counts.
static bool qf_merge_of(const char* log, QfCheck* check)
{
    const char* const said = log != NULL ? strstr(log, " HEAD is now at ") : NULL;
    const char* const merge = said != NULL ? memmem(said, strcspn(said, "\n"), " Merge ", 7u) : NULL;
    bool right = merge != NULL && strspn(merge + 7, "0123456789abcdef") == 40u && strncmp(merge + 47, " into ", 6u) == 0 && strspn(merge + 53, "0123456789abcdef") == 40u;
    const char* const command = right ? strstr(merge, "git log -1 --format=%H") : NULL;
    const char* const answer = command != NULL ? command + strcspn(command, "\n") : NULL;
    const char* const name = answer != NULL ? memmem(answer, strcspn(answer + (*answer != 0 ? 1 : 0), "\n") + 1u, "Z ", 2u) : NULL;
    const char* const begins = said != NULL ? said + strlen(" HEAD is now at ") : NULL;
    right = right && name != NULL && strspn(name + 2, "0123456789abcdef") == 40u && strncmp(name + 2, begins, strcspn(begins, " ")) == 0;
    qc_format(check->head, 41u, "%.40s", right ? merge + 7 : qf_nobody);
    qc_format(check->main, 41u, "%.40s", right ? merge + 53 : qf_nobody);
    qc_format(check->merge, 41u, "%.40s", right ? name + 2 : qf_nobody);
    return right;
}

static void qf_checks(QfWorld* world)
{
    const uint32_t kinds = BUSTER_QP_COUNT(qf_contexts);
    QfRequest* const lists = qp_grow(NULL, world->pull_count * kinds, sizeof(*lists));
    for (uint32_t i = 0; i < world->pull_count * kinds; i += 1)
    {
        const char* const name = i % kinds == 0u ? "Integration%20qualification" : "Measurement%20storage%20policy";
        lists[i] = (QfRequest){ .path = qf_path("commits/%s/check-runs?check_name=%s&filter=all&per_page=%u", world->pulls[i / kinds].head, name, BUSTER_QF_PAGE) };
    }
    qf_ask(lists, world->pull_count * kinds);
    QfCheck* checks = NULL;
    uint32_t count = 0u;
    for (uint32_t i = 0; i < world->pull_count * kinds; i += 1)
    {
        const PerfJson* const json = &lists[i].pages[0];
        const uint32_t array = perf_json_find(json, 0, "check_runs");
        if (array >= json->node_count || json->nodes[array].kind != PERF_JSON_ARRAY || !qp_is(qf_member(json, 0, "total_count"), qp_text("%u", qf_items(json, array))))
        {
            qf_fatal("GitHub's list of the checks of #%s isn't whole", world->pulls[i / kinds].number);
        }
        for (uint32_t item = array + 1u; item < json->nodes[array].next; item = json->nodes[item].next)
        {
            // Another app's check of this name is none. Its job couldn't be asked for either.
            if (qp_is(qf_member(json, item, "app.id"), BUSTER_QP_APP) && qp_is(qf_member(json, item, "name"), qf_contexts[i % kinds]))
            {
                char* const conclusion = qf_member(json, item, "conclusion");
                char* const end = qf_member(json, item, "completed_at");
                checks = qp_grow(checks, count + 1u, sizeof(*checks));
                checks[count] = (QfCheck){
                    .pull = &world->pulls[i / kinds],
                    .context = qf_contexts[i % kinds],
                    .id = qf_member(json, item, "id"),
                    .conclusion = conclusion[0] != 0 ? conclusion : "pending",
                    .when = end[0] != 0 ? end : qf_member(json, item, "started_at"),
                };
                count += 1u;
            }
        }
    }
    // The job of a check is its attempt's, and its log says what that attempt checked out. A run's other attempts say nothing about it.
    QfRequest* const jobs = qp_grow(NULL, count, sizeof(*jobs));
    QfRequest* const logs = qp_grow(NULL, count, sizeof(*logs));
    for (uint32_t i = 0; i < count; i += 1)
    {
        jobs[i] = (QfRequest){ .path = qf_path("actions/jobs/%s", checks[i].id) };
        logs[i] = (QfRequest){ .path = qf_path("actions/jobs/%s/logs", checks[i].id), .log = true, .optional = true };
    }
    qf_ask(jobs, count);
    qf_ask(logs, count);
    QfRequest* const runs = qp_grow(NULL, count, sizeof(*runs));
    QfRequest* const merges = qp_grow(NULL, count, sizeof(*merges));
    uint32_t run_count = 0u;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const char* const run = qf_member(&jobs[i].pages[0], 0, "run_id");
        checks[i].run = UINT32_MAX;
        for (uint32_t k = 0; k < i; k += 1)
        {
            checks[i].run = qp_is(qf_member(&jobs[k].pages[0], 0, "run_id"), run) ? checks[k].run : checks[i].run;
        }
        if (checks[i].run == UINT32_MAX)
        {
            checks[i].run = run_count;
            runs[run_count] = (QfRequest){ .path = qf_path("actions/runs/%s", run) };
            run_count += 1u;
        }
        (void)qf_merge_of(logs[i].text, &checks[i]);
        // GitHub itself says what the parents of that commit are. The commit of nobody has no answer.
        merges[i] = (QfRequest){ .path = qf_path("commits/%s", checks[i].merge), .optional = true };
    }
    qf_ask(runs, run_count);
    qf_ask(merges, count);
    for (uint32_t i = 0; i < count; i += 1)
    {
        QfCheck* const check = &checks[i];
        const PerfJson* const run = &runs[check->run].pages[0];
        const PerfJson* const job = &jobs[i].pages[0];
        const PerfJson* const merge = merges[i].missing ? NULL : &merges[i].pages[0];
        const uint32_t parents = merge != NULL ? perf_json_find(merge, 0, "parents") : UINT32_MAX;
        const bool two = parents != UINT32_MAX && merge->nodes[parents].kind == PERF_JSON_ARRAY && qf_items(merge, parents) == 2u;
        const bool same_job = qp_is(qf_member(job, 0, "id"), check->id) && qp_is(qf_member(job, 0, "name"), check->context) && qp_is(qf_member(job, 0, "head_sha"), check->pull->head);
        const bool known = same_job && two && qp_is(qf_member(merge, 0, "sha"), check->merge) && qp_is(qf_member(merge, parents + 1u, "sha"), check->main) &&
                           qp_is(qf_member(merge, merge->nodes[parents + 1u].next, "sha"), check->head);
        const bool success = qp_is(check->conclusion, "success");
        // A success counts only for the merge that is known. Anything else counts for this head, so that a run which can't be read hides none.
        const char* const main = known ? check->main : qf_nobody;
        const char* const head = known && (success || qp_is(check->head, check->pull->head)) ? check->head : success ? qf_nobody : check->pull->head;
        if (success && !known)
        {
            qf_note(world, "#%s: nobody can say which merge check %s tested, so it doesn't count", check->pull->number, check->id);
        }
        const char* const path = qf_member(run, 0, "path");
        const char* const event = qf_member(run, 0, "event");
        qf_fact(world, "check\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s.%s\t%s\t%s\t%s", check->pull->number, check->pull->head, check->context, qp_is(event, "pull_request") ? path : qp_text("%s@%s", path, event), BUSTER_QP_APP,
                check->conclusion, check->when, qf_member(job, 0, "run_id"), qf_member(job, 0, "run_attempt"), check->id, main, head);
    }
}

// --- The verdicts ---

// The verdict that a text leads with, and the commit behind it. A quote is none. A BLOCKED or INCOMPLETE counts at the start of any line, a CLEAR
// only at the start of the text.
static const char* qf_verdict(const char* text, char* commit)
{
    static const char* const verdicts[] = { "BLOCKED", "INCOMPLETE", "CLEAR" };
    const char* found = NULL;
    const char* line = text;
    bool first = true;
    commit[0] = 0;
    while (found == NULL && *line != 0)
    {
        const size_t length = strcspn(line, "\r\n");
        const char* const start = line + strspn(line, " \t*#_");
        const bool leads = start < line + length && strncmp(start, "REVIEW ", 7u) == 0;
        for (uint32_t i = 0; leads && found == NULL && i < BUSTER_QP_COUNT(verdicts); i += 1)
        {
            const size_t size = strlen(verdicts[i]);
            const bool ends = strncmp(start + 7, verdicts[i], size) == 0 && !isalnum((unsigned char)start[7u + size]);
            found = ends && (first || i < 2u) ? verdicts[i] : NULL;
        }
        for (const char* at = start; found != NULL && commit[0] == 0 && at < line + length;)
        {
            const size_t digits = strspn(at, "0123456789abcdef");
            const bool alone = (at == line || !isalnum((unsigned char)at[-1])) && !isalnum((unsigned char)at[digits]);
            if (alone && digits >= 7u && digits <= 40u && strcspn(at, "0123456789") < digits)
            {
                qc_format(commit, 41u, "%.*s", (int)digits, at);
            }
            at += digits + 1u;
        }
        first = first && start >= line + length;
        line += length + strspn(line + length, "\r\n");
    }
    return found;
}

// The whole name of a commit that a verdict names by its beginning. An unknown one is that of no commit.
static char* qf_commit(const char* named)
{
    char* whole = qp_text("%040d", 0);
    if (strlen(named) == 40u)
    {
        whole = qp_text("%s", named);
    }
    else if (named[0] != 0)
    {
        char found[64];
        char* const name = qp_text("%s^{commit}", named);
        char* ask[] = { "git", "--git-dir", qc_store, "rev-parse", "--verify", "--quiet", "--end-of-options", name, NULL };
        qc_line(ask, true, found, sizeof(found));
        whole = qc_sha(found) ? qp_text("%s", found) : whole;
    }
    return whole;
}

// Whether the manager's own file has this CLEAR: of this comment, for this commit and from that time. All agents write by one account, so what a
// comment says of its writer proves nothing, and only the manager can say that it knows who has looked.
static bool qf_confirmed(const QfWorld* world, const char* number, const char* commit, const char* when, const char* source)
{
    bool confirmed = false;
    for (uint32_t i = 0; world->said != NULL && i < world->said->count; i += 1)
    {
        const QpLine* const line = &world->said->items[i];
        confirmed = confirmed || (line->kind == QP_REVIEW && qp_is(line->fields[1], number) && qp_is(line->fields[2], commit) && qp_is(line->fields[4], when) && qp_is(line->fields[6], source));
    }
    return confirmed;
}

static void qf_reviews(QfWorld* world)
{
    QfRequest* const lists = qp_grow(NULL, world->pull_count * 2u, sizeof(*lists));
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        lists[i * 2u] = (QfRequest){ .path = qf_path("issues/%s/comments", world->pulls[i].number), .list = true };
        lists[i * 2u + 1u] = (QfRequest){ .path = qf_path("pulls/%s/reviews", world->pulls[i].number), .list = true };
    }
    qf_ask(lists, world->pull_count * 2u);
    for (uint32_t i = 0; i < world->pull_count * 2u; i += 1)
    {
        QfPull* const pull = &world->pulls[i / 2u];
        const bool formal = i % 2u == 1u;
        uint32_t page = 0u;
        uint32_t item = UINT32_MAX;
        while (qf_each(&lists[i], &page, &item))
        {
            const PerfJson* const json = &lists[i].pages[page];
            char* const body = qf_member(json, item, "body");
            char named[41];
            const char* verdict = qf_verdict(body, named);
            // GitHub's own refusal is one also where its text has no verdict. Its approval says nothing about what was reviewed.
            if (verdict == NULL && formal && qp_is(qf_member(json, item, "state"), "CHANGES_REQUESTED"))
            {
                verdict = "BLOCKED";
            }
            if (verdict != NULL)
            {
                const char* const id = qf_member(json, item, "id");
                const char* const source = qp_text("%s-%s", formal ? "review" : "comment", id);
                const bool clear = qp_is(verdict, "CLEAR");
                if (named[0] == 0 && formal)
                {
                    qc_format(named, sizeof(named), "%.40s", qf_member(json, item, "commit_id"));
                }
                QfNames reviewers = qf_names(body);
                const char* const login = qf_member(json, item, "user.login");
                const bool trusted = qp_word(qf_member(json, item, "author_association"), "OWNER|MEMBER|COLLABORATOR");
                const char* const first = qf_member(json, item, formal ? "submitted_at" : "created_at");
                const char* const last = formal ? first : qf_member(json, item, "updated_at");
                if (!trusted)
                {
                    qf_note(world, "#%s: %s is a verdict of %s, who has no place in the repository, so it doesn't count", pull->number, source, qf_word(login, strlen(login)));
                }
                else
                {
                    // An edit can have changed a verdict: a CLEAR counts from when it was written, and anything else from its last edit.
                    const char* const reviewer = reviewers.count == 0u ? "unnamed" : qf_share(&reviewers, &pull->authors) ? pull->author : reviewers.items[0];
                    char* const commit = qf_commit(named);
                    char* const line = qp_text("review\t%s\t%s\t%s\t%s\t%s\t%s", pull->number, commit, verdict, clear ? first : last, reviewer, source);
                    if (!clear || qf_confirmed(world, pull->number, commit, first, source))
                    {
                        qf_fact(world, "%s", line);
                    }
                    else if (qp_is(commit, pull->head) && !qp_is(reviewer, pull->author))
                    {
                        world->unconfirmed = qp_text("%s#   %s\n", world->unconfirmed, line);
                    }
                    pull->cleared = pull->cleared || (clear && qp_is(commit, pull->head) && !qp_is(reviewer, pull->author));
                }
            }
        }
    }
}

// --- The queue, and how pull requests have left it ---

typedef struct QfExit QfExit;
struct QfExit
{
    const QfPull* pull;
    char* event;
    char* actor;
    char* since; // when it was added
    char* when;
    bool bot;
};

static void qf_exits(QfWorld* world)
{
    QfRequest* const lists = qp_grow(NULL, world->pull_count, sizeof(*lists));
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        lists[i] = (QfRequest){ .path = qf_path("issues/%s/events", world->pulls[i].number), .list = true };
    }
    qf_ask(lists, world->pull_count);
    QfExit* exits = NULL;
    uint32_t count = 0u;
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        QfPull* const pull = &world->pulls[i];
        uint32_t page = 0u;
        uint32_t item = UINT32_MAX;
        while (qf_each(&lists[i], &page, &item))
        {
            const PerfJson* const json = &lists[i].pages[page];
            const char* const event = qf_member(json, item, "event");
            char* const when = qf_member(json, item, "created_at");
            if (qp_is(event, "added_to_merge_queue"))
            {
                pull->added = when;
                pull->inside = true;
            }
            else if (qp_is(event, "removed_from_merge_queue"))
            {
                char* const actor = qf_member(json, item, "actor.login");
                exits = qp_grow(exits, count + 1u, sizeof(*exits));
                exits[count] = (QfExit){
                    .pull = pull,
                    .event = qf_member(json, item, "id"),
                    .actor = actor[0] != 0 ? qf_word(actor, strlen(actor)) : "-",
                    .since = pull->added,
                    .when = when,
                    .bot = qp_is(actor, BUSTER_QF_BOT),
                };
                count += 1u;
                pull->exits += 1u;
                pull->inside = false;
            }
        }
    }
    // The candidate that it left with: the last run of the queue for this pull request between the two events.
    QfRequest* const runs = qp_grow(NULL, count, sizeof(*runs));
    for (uint32_t i = 0; i < count; i += 1)
    {
        runs[i] = (QfRequest){ .path = qf_path("actions/workflows/9700x.yml/runs?event=merge_group&created=%s..%s&per_page=%u", exits[i].since != NULL ? exits[i].since : exits[i].when, exits[i].when, BUSTER_QF_PAGE) };
    }
    qf_ask(runs, count);
    QfRequest* const commits = qp_grow(NULL, count, sizeof(*commits));
    uint32_t* const chosen = qp_grow(NULL, count, sizeof(*chosen));
    uint32_t* const places = qp_grow(NULL, count, sizeof(*places));
    uint32_t asked = 0u;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const PerfJson* const json = &runs[i].pages[0];
        const uint32_t array = perf_json_find(json, 0, "workflow_runs");
        const char* const prefix = qp_text("gh-readonly-queue/main/pr-%s-", exits[i].pull->number);
        if (array >= json->node_count || json->nodes[array].kind != PERF_JSON_ARRAY || !qp_is(qf_member(json, 0, "total_count"), qp_text("%u", qf_items(json, array))))
        {
            qf_fatal("GitHub's list of the queue's runs for #%s isn't whole", exits[i].pull->number);
        }
        chosen[i] = UINT32_MAX;
        places[i] = UINT32_MAX;
        for (uint32_t item = array + 1u; item < json->nodes[array].next; item = json->nodes[item].next)
        {
            const bool newer = chosen[i] == UINT32_MAX || strtoull(qf_member(json, item, "id"), NULL, 10) > strtoull(qf_member(json, chosen[i], "id"), NULL, 10);
            chosen[i] = strncmp(qf_member(json, item, "head_branch"), prefix, strlen(prefix)) == 0 && newer ? item : chosen[i];
        }
        if (chosen[i] != UINT32_MAX)
        {
            commits[asked] = (QfRequest){ .path = qf_path("commits/%s", qf_member(json, chosen[i], "head_sha")), .optional = true };
            places[i] = asked;
            asked += 1u;
        }
    }
    qf_ask(commits, asked);
    for (uint32_t i = 0; i < count; i += 1)
    {
        const QfExit* const left = &exits[i];
        const PerfJson* const json = &runs[i].pages[0];
        char* head = qp_text("-");
        const char* candidate = "-";
        const char* run = "-";
        const char* conclusion = "";
        if (chosen[i] != UINT32_MAX)
        {
            const QfRequest* const commit = &commits[places[i]];
            const uint32_t parents = commit->missing ? UINT32_MAX : perf_json_find(&commit->pages[0], 0, "parents");
            const bool two = parents != UINT32_MAX && commit->pages[0].nodes[parents].kind == PERF_JSON_ARRAY && qf_items(&commit->pages[0], parents) == 2u;
            head = two ? qf_member(&commit->pages[0], commit->pages[0].nodes[parents + 1u].next, "sha") : head;
            candidate = qf_member(json, chosen[i], "head_sha");
            run = qp_text("%s.%s", qf_member(json, chosen[i], "id"), qf_member(json, chosen[i], "run_attempt"));
            conclusion = qf_member(json, chosen[i], "conclusion");
        }
        // REST doesn't give the reason. A person's removal is MANUAL. The queue's own is a failure only if its run says so, and otherwise unknown.
        const char* const reason = !left->bot ? "MANUAL" : qp_is(conclusion, "failure") ? "CI_FAILURE" : qp_is(conclusion, "timed_out") ? "CI_TIMEOUT" : "UNKNOWN_REMOVAL_REASON";
        qf_fact(world, "removed\t%s\t%s\t%s\t%s\t%s\tevent-%s\t%s\t%s", left->pull->number, head, reason, left->actor, left->when, left->event, candidate, run);
    }
}

static int qf_by_added(const void* left, const void* right)
{
    const QfPull* const a = *(QfPull* const*)left;
    const QfPull* const b = *(QfPull* const*)right;
    return strcmp(a->added, b->added);
}

// The queue in its order: those that have a candidate, and behind them those that wait for one, which only their events show.
static void qf_queue(QfWorld* world)
{
    const QcSnapshot* const queue = &world->queue;
    QfRequest* const runs = qp_grow(NULL, queue->count, sizeof(*runs));
    for (uint32_t i = 0; i < queue->count; i += 1)
    {
        runs[i] = (QfRequest){ .path = qf_path("actions/workflows/9700x.yml/runs?event=merge_group&head_sha=%s&per_page=%u", queue->entries[i].candidate, BUSTER_QF_PAGE) };
    }
    qf_ask(runs, queue->count);
    uint32_t place = 0u;
    for (uint32_t i = 0; i < queue->count; i += 1)
    {
        const QcEntry* const entry = &queue->entries[i];
        QfPull* const pull = qf_pull(world, qp_text("%lu", entry->number));
        const PerfJson* const json = &runs[i].pages[0];
        const uint32_t array = perf_json_find(json, 0, "workflow_runs");
        const uint32_t first = array < json->node_count && json->nodes[array].kind == PERF_JSON_ARRAY && qf_items(json, array) != 0u ? array + 1u : UINT32_MAX;
        const char* const status = first != UINT32_MAX ? qf_member(json, first, "status") : "queued";
        const bool passed = first != UINT32_MAX && qp_is(qf_member(json, first, "conclusion"), "success");
        const char* const state = qp_is(status, "completed") ? (passed ? "passed" : "failed") : qp_is(status, "in_progress") ? "running" : "waiting";
        if (pull == NULL || pull->added == NULL)
        {
            qf_fatal("#%lu is in the queue, and GitHub doesn't list it as open or say when it was added", entry->number);
        }
        place += 1u;
        pull->queued = true;
        qf_fact(world, "queued\t%u\t%s\t%s\t%s\t%s\t%s", place, pull->number, entry->head, entry->candidate, pull->added, state);
    }
    QfPull** const waiting = qp_grow(NULL, world->pull_count, sizeof(*waiting));
    uint32_t count = 0u;
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        if (world->pulls[i].inside && !world->pulls[i].queued)
        {
            waiting[count] = &world->pulls[i];
            count += 1u;
        }
    }
    qp_sort(waiting, count, sizeof(*waiting), qf_by_added);
    for (uint32_t i = 0; i < count; i += 1)
    {
        place += 1u;
        waiting[i]->queued = true;
        qf_fact(world, "queued\t%u\t%s\t%s\t-\t%s\twaiting", place, waiting[i]->number, waiting[i]->head, waiting[i]->added);
    }
    if (queue->leftover != 0u)
    {
        qf_note(world, "%u branches of an older queue don't stand on main, so they are no entries", queue->leftover);
    }
}

// --- What a head changes ---

// The programs that are timed, by the files that their one unit begins with. buster-ldc is timed with buster-ld.
typedef struct QfProgram QfProgram;
struct QfProgram
{
    const char* name;
    const char* root;
    const char* before; // the one of a tree that hasn't `root`, or NULL
};

static const QfProgram qf_programs[] = {
    { "buster-cc", "src/buster/app/cc.c", NULL },
    { "buster-opt", "src/buster/app/opt.c", NULL },
    { "buster-cxx", "src/buster/app/cxx.c", NULL },
    { "buster-ld", "src/buster/unity/buster-ld.c", "src/buster/app/ld.c" },
    { "buster-ld", "src/buster/app/ldc.c", NULL },
};

// The sources of the lexer and the preprocessor: a change of theirs is timed with five corpora.
static const char* const qf_text_sources[] = {
    "src/buster/compiler/lex.c",
    "src/buster/compiler/pp.c",
    "src/buster/compiler/predefs.h",
    "src/buster/compiler/intern.c",
};

// One include of a tree: a file and what it includes, both by their paths.
typedef struct QfInclude QfInclude;
struct QfInclude
{
    char* from;
    char* to; // NULL: a name that only the preprocessor knows
};

typedef struct QfTree QfTree;
struct QfTree
{
    QfInclude* items;
    uint32_t count;
    char* files; // of src/buster, each with a line end before and behind it
};

// A path without `.` and `..`.
static char* qf_plain_path(const char* directory, const char* name)
{
    char* parts[64];
    uint32_t count = 0u;
    char* rest = qp_text("%s/%s", directory, name);
    while (rest != NULL && count < BUSTER_QP_COUNT(parts))
    {
        char* const part = strsep(&rest, "/");
        const bool up = qp_is(part, "..") && count != 0u;
        count -= up ? 1u : 0u;
        if (!up && part[0] != 0 && !qp_is(part, "."))
        {
            parts[count] = part;
            count += 1u;
        }
    }
    char* path = qp_text("%s", "");
    for (uint32_t i = 0; i < count; i += 1)
    {
        path = qp_text("%s%s%s", path, i != 0u ? "/" : "", parts[i]);
    }
    return path;
}

// Reads `COMMIT:PATH NUL LINE` for each include line, which Git's search printed.
static QfTree qf_tree(const QfCommand* includes, const QfCommand* files)
{
    QfTree tree = { .files = qp_text("\n%s", files->output) };
    const char* at = includes->output;
    const char* const end = includes->output + includes->length;
    while (at < end)
    {
        const char* const zero = memchr(at, 0, (size_t)(end - at));
        const char* const text = zero != NULL ? zero + 1 : end;
        const size_t length = text < end ? strcspn(text, "\n") : 0u;
        const char* const path = strchr(at, ':') != NULL ? strchr(at, ':') + 1 : at;
        const char* const word = length != 0u ? memmem(text, length, "include", 7u) : NULL;
        const char* const name = word != NULL ? word + 7 + strspn(word + 7, " \t") : NULL;
        if (name != NULL)
        {
            const char* const slash = strrchr(path, '/');
            char* const inner = qp_text("%.*s", (int)strcspn(name + 1, "\">\n"), name + 1);
            const bool quoted = *name == '"';
            const bool ours = *name == '<' && (strncmp(inner, "buster/", 7u) == 0 || strncmp(inner, "tests/", 6u) == 0);
            if (quoted || ours || *name != '<')
            {
                tree.items = qp_grow(tree.items, tree.count + 1u, sizeof(*tree.items));
                tree.items[tree.count] = (QfInclude){
                    .from = qp_text("%s", path),
                    .to = quoted ? qf_plain_path(slash != NULL ? qp_text("%.*s", (int)(slash - path), path) : ".", inner) : ours ? qp_text("src/%s", inner) : NULL,
                };
                tree.count += 1u;
            }
        }
        at = text + length + 1u;
    }
    return tree;
}

static bool qf_has(const char* files, const char* path)
{
    return strstr(files, qp_text("\n%s\n", path)) != NULL;
}

// All files that a program's unit includes, itself among them, each between line ends. `known` is false where one can't be followed.
static char* qf_sources(const QfTree* tree, const char* root, bool* known)
{
    char* seen = qp_text("\n%s\n", root);
    *known = qf_has(tree->files, root);
    for (const char* at = seen + 1; *at != 0;)
    {
        const size_t length = strcspn(at, "\n");
        const size_t offset = (size_t)(at - seen);
        for (uint32_t i = 0; i < tree->count; i += 1)
        {
            const QfInclude* const include = &tree->items[i];
            if (strlen(include->from) == length && strncmp(include->from, seen + offset, length) == 0)
            {
                *known = *known && include->to != NULL;
                if (include->to != NULL && qf_has(tree->files, include->to) && !qf_has(seen, include->to))
                {
                    seen = qp_text("%s%s\n", seen, include->to);
                }
            }
        }
        at = seen + offset + length + 1u;
    }
    return seen;
}

static bool qf_ends(const char* text, const char* end)
{
    const size_t length = strlen(text);
    return length >= strlen(end) && qp_is(text + length - strlen(end), end);
}

// Whether the two trees include a header differently that more than one unit shares, or one has it and the other hasn't. The compiler's
// drivers are one unit each, so a header of theirs is no matter of the build.
static const char* qf_shared_header(const QfTree* base, const QfTree* head, const char* sources)
{
    const char* found = NULL;
    for (uint32_t side = 0; side < 2u; side += 1)
    {
        const QfTree* const one = side == 0u ? base : head;
        const QfTree* const other = side == 0u ? head : base;
        for (uint32_t i = 0; found == NULL && i < one->count; i += 1)
        {
            const QfInclude* const include = &one->items[i];
            const bool counts = include->to != NULL && qf_ends(include->to, ".h") && strncmp(include->to, "src/buster/compiler/", 20u) != 0 && qf_has(sources, include->from) && qf_has(sources, include->to);
            bool same = !counts;
            for (uint32_t k = 0; counts && !same && k < other->count; k += 1)
            {
                same = other->items[k].to != NULL && qp_is(other->items[k].from, include->from) && qp_is(other->items[k].to, include->to);
            }
            found = same ? NULL : include->to;
        }
    }
    return found;
}

// The file that the program's unit begins with in `tree`.
static const char* qf_root(const QfTree* tree, const QfProgram* program)
{
    return program->before != NULL && !qf_has(tree->files, program->root) ? program->before : program->root;
}

// What has to be timed for a change, by the files that differ and what each program's unit includes in both trees.
typedef struct QfChange QfChange;
struct QfChange
{
    char* programs; // with commas
    char* builds;   // why the build times count, or NULL
    char* unclear;  // why nothing can be said, or NULL
    uint32_t files; // that differ
    uint32_t sources; // of them, in a timed program
    uint32_t lines; // changed in the drivers' sources
    bool text; // the lexer or the preprocessor
    bool flags; // of the drivers
};

enum
{
    QF_CHANGE_FILES,
    QF_CHANGE_LINES,
    QF_CHANGE_BASE,
    QF_CHANGE_BASE_FILES,
    QF_CHANGE_HEAD,
    QF_CHANGE_HEAD_FILES,
    QF_CHANGE_FLAGS,
    QF_CHANGE_ASKED,
};

static void qf_ask_change(QfCommand* asks, char* base, char* head)
{
    static char pattern[] = "^[[:space:]]*#[[:space:]]*include[[:space:]]*[^[:space:]]";
    asks[QF_CHANGE_FILES] = BUSTER_QF_GIT("diff", "--no-renames", "--no-ext-diff", "--name-status", base, head);
    asks[QF_CHANGE_LINES] = BUSTER_QF_GIT("diff", "--no-renames", "--no-ext-diff", "--numstat", base, head);
    asks[QF_CHANGE_BASE] = BUSTER_QF_GIT("grep", "-z", "-E", pattern, base, "--", "src/buster", ":!src/buster/tools");
    asks[QF_CHANGE_BASE_FILES] = BUSTER_QF_GIT("ls-tree", "-r", "--name-only", base, "--", "src/buster/");
    asks[QF_CHANGE_HEAD] = BUSTER_QF_GIT("grep", "-z", "-E", pattern, head, "--", "src/buster", ":!src/buster/tools");
    asks[QF_CHANGE_HEAD_FILES] = BUSTER_QF_GIT("ls-tree", "-r", "--name-only", head, "--", "src/buster/");
    asks[QF_CHANGE_FLAGS] = BUSTER_QF_GIT("diff", "--no-renames", "--no-ext-diff", "--unified=0", base, head, "--", "src/buster/app/drivers.flags");
}

static void qf_add_program(QfChange* change, const char* name)
{
    if (!qp_listed(change->programs, name))
    {
        change->programs = qp_text("%s%s%s", change->programs, change->programs[0] != 0 ? "," : "", name);
    }
}

static QfChange qf_change(const QfCommand* asks)
{
    QfChange change = { .programs = qp_text("%s", "") };
    const QfTree base = qf_tree(&asks[QF_CHANGE_BASE], &asks[QF_CHANGE_BASE_FILES]);
    const QfTree head = qf_tree(&asks[QF_CHANGE_HEAD], &asks[QF_CHANGE_HEAD_FILES]);
    char* all = qp_text("\n");
    for (uint32_t p = 0; p < BUSTER_QP_COUNT(qf_programs); p += 1)
    {
        bool known[2] = { false };
        char* const sources = qp_text("%s%s", qf_sources(&base, qf_root(&base, &qf_programs[p]), &known[0]), qf_sources(&head, qf_root(&head, &qf_programs[p]), &known[1]));
        if (!known[0] || !known[1])
        {
            change.unclear = qp_text("%s has no %s, or an include that can't be followed", known[0] ? "its head" : "its base", qf_programs[p].root);
        }
        char* rest = qp_text("%s", asks[QF_CHANGE_FILES].output);
        while (rest != NULL && rest[0] != 0)
        {
            char* const line = strsep(&rest, "\n");
            char* const path = strchr(line, '\t') != NULL ? strchr(line, '\t') + 1 : line;
            if (qf_has(sources, path))
            {
                qf_add_program(&change, qf_programs[p].name);
                change.builds = line[0] == 'D' ? qp_text("%s is gone or elsewhere", path) : change.builds;
            }
        }
        all = qp_text("%s%s", all, sources);
    }
    const char* const shared = qf_shared_header(&base, &head, all);
    change.builds = shared != NULL ? qp_text("the units include %s differently", shared) : change.builds;
    char* rest = qp_text("%s", asks[QF_CHANGE_FILES].output);
    while (rest != NULL && rest[0] != 0)
    {
        char* const line = strsep(&rest, "\n");
        const char* const path = strchr(line, '\t') != NULL ? strchr(line, '\t') + 1 : line;
        const bool script = qp_is(path, "build.sh");
        const bool cmake = qp_is(path, "CMakeLists.txt") || strncmp(path, "cmake/", 6u) == 0;
        change.files += 1u;
        change.sources += qf_has(all, path) ? 1u : 0u;
        for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_text_sources); i += 1)
        {
            change.text = change.text || qp_is(path, qf_text_sources[i]);
        }
        // build.sh has the target's flags of all programs, and CMake builds the linker.
        for (uint32_t p = 0; (script || cmake) && p < BUSTER_QP_COUNT(qf_programs); p += 1)
        {
            if (script || qp_is(qf_programs[p].name, "buster-ld"))
            {
                qf_add_program(&change, qf_programs[p].name);
            }
        }
        change.flags = change.flags || script || qp_is(path, "src/buster/app/drivers.flags");
        change.builds = script || cmake || qp_is(path, "src/buster/app/drivers.flags") ? qp_text("%s changes", path) : change.builds;
    }
    rest = qp_text("%s", asks[QF_CHANGE_FLAGS].output);
    while (rest != NULL && rest[0] != 0)
    {
        const char* const line = strsep(&rest, "\n");
        for (uint32_t p = 0; (line[0] == '+' || line[0] == '-') && p < BUSTER_QP_COUNT(qf_programs); p += 1)
        {
            const size_t length = strlen(qf_programs[p].name);
            if (strncmp(line + 1, qf_programs[p].name, length) == 0 && line[1u + length] == ' ')
            {
                qf_add_program(&change, qf_programs[p].name);
            }
        }
    }
    rest = qp_text("%s", asks[QF_CHANGE_LINES].output);
    while (rest != NULL && rest[0] != 0)
    {
        char* const line = strsep(&rest, "\n");
        char* save = NULL;
        const char* const more = strtok_r(line, "\t", &save);
        const char* const less = strtok_r(NULL, "\t", &save);
        const char* const path = strtok_r(NULL, "\t", &save);
        const bool counts = path != NULL && qf_has(all, path) && strncmp(path, "src/buster/linker/", 18u) != 0;
        change.lines += counts ? (uint32_t)(strtoul(more, NULL, 10) + strtoul(less, NULL, 10)) : 0u;
    }
    return change;
}

// What the manager says itself about a head, of one kind and for one program, or NULL.
static const QpLine* qf_theirs(const QfWorld* world, QpFact kind, const char* number, const char* head, const char* program)
{
    const QpLine* found = NULL;
    for (uint32_t i = 0; world->said != NULL && i < world->said->count; i += 1)
    {
        const QpLine* const line = &world->said->items[i];
        const bool about = line->kind == kind && qp_is(line->fields[1], number) && qp_is(line->fields[2], head) && (program == NULL || qp_is(line->fields[3], program));
        found = about ? line : found;
    }
    return found;
}

static void qf_measure(QfWorld* world, const char* number, const char* head, const char* program, const char* profile)
{
    if (qf_theirs(world, QP_MEASURE, number, head, program) == NULL)
    {
        qf_fact(world, "measure\t%s\t%s\t%s\t%s", number, head, program, profile);
    }
}

// Why a candidate with TREE needs a receipt, or NULL. The queue asks about main and what merging gives, and so does this: main can have other names by now than the
// commit that a branch started from.
static const char* qf_moves(const char* main, const char* tree)
{
    char* moved = NULL;
    char* ask[] = { "git", "--git-dir", qc_store, "diff-tree", "-r", "--no-renames", "--name-only", (char*)main, (char*)tree, "--", BUSTER_QF_MOVES, NULL };
    if (qc_run(ask, &moved, NULL, true, true) != 0)
    {
        qf_fatal("Git doesn't say what a candidate moves");
    }
    return moved[0] != 0 ? moves_need(qc_store, main, tree, moved) : NULL;
}

// The facts of a change: what it touches, and for each of that the profile that the guide's table names for it. Where the table needs a judgement, as
// for a large change, there is none, and the planner refuses until the manager's file has one. Each line gives way to the manager's own.
static void qf_changed(QfWorld* world, const char* number, const char* head, const QfChange* change, const char* moves)
{
    const QpLine* const theirs = qf_theirs(world, QP_CHANGED, number, head, NULL);
    const char* const programs = theirs == NULL ? change->programs : qp_is(theirs->fields[3], "-") ? "" : theirs->fields[3];
    const bool builds = theirs == NULL ? change->builds != NULL || moves != NULL : qp_is(theirs->fields[4], "builds");
    if (theirs == NULL)
    {
        const char* const why = change->builds != NULL ? change->builds : moves != NULL ? qp_text("it needs a receipt: %s", moves) : NULL;
        char* const shown = programs[0] != 0 || builds ? qp_text("%u of its %u files are sources of timed programs%s%s", change->sources, change->files, why != NULL ? "; " : "", why != NULL ? why : "")
                                                       : qp_text("none of its %u files is a source of a timed program", change->files);
        qf_fact(world, "changed\t%s\t%s\t%s\t%s\tpaths\t%s", number, head, programs[0] != 0 ? programs : "-", builds ? "builds" : "-", shown);
    }
    for (uint32_t p = 0; p < 4u; p += 1)
    {
        const char* const name = qf_programs[p].name;
        const bool corpora = qp_is(name, "buster-cc") || qp_is(name, "buster-opt");
        const bool large = change->lines > BUSTER_QF_LARGE && !change->flags;
        if (qp_listed(programs, name) && corpora && large)
        {
            if (qf_theirs(world, QP_MEASURE, number, head, name) == NULL)
            {
                qf_note(world, "#%s changes %u lines of the drivers' sources: the manager's file has to say how much of %s is timed, `text` or `full`", number, change->lines, name);
            }
        }
        else if (qp_listed(programs, name))
        {
            // Another flag changes all of a driver's code, and so do the rules ask for all of what the linker and C++ have.
            const char* const why = change->text ? "the lexer or the preprocessor" : "neither the lexer nor the preprocessor";
            qf_measure(world, number, head, name, !corpora || change->flags ? "full\t-" : qp_text("%s\t%s, %u changed lines", change->text ? "text" : "default", why, change->lines));
        }
    }
    // A shared file can hold a part for the optimizer, and shared code decides what it gets. So only a look at the objects can say that they are the same.
    if (qp_listed(programs, "buster-opt"))
    {
        qf_measure(world, number, head, "runtime", "full\t-");
    }
    if (builds)
    {
        qf_measure(world, number, head, "builds", "full\t-");
    }
}

static void qf_changes(QfWorld* world)
{
    QfCommand* const asks = qp_grow(NULL, world->pull_count * QF_CHANGE_ASKED, sizeof(*asks));
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        qf_ask_change(&asks[i * QF_CHANGE_ASKED], world->pulls[i].base, world->pulls[i].head);
    }
    qf_run(asks, world->pull_count * QF_CHANGE_ASKED, qf_cores());
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        const QfPull* const pull = &world->pulls[i];
        const QfCommand* const ask = &asks[i * QF_CHANGE_ASKED];
        for (uint32_t k = 0; k < QF_CHANGE_ASKED; k += 1)
        {
            // Git's search says 1 where nothing matches.
            if (ask[k].status > (k == QF_CHANGE_BASE || k == QF_CHANGE_HEAD ? 1 : 0))
            {
                qf_fatal("Git doesn't say what #%s changes", pull->number);
            }
        }
        const QfChange change = qf_change(ask);
        if (change.unclear != NULL)
        {
            qf_note(world, "#%s: %s, so somebody has to say what it changes and by which profiles that is timed", pull->number, change.unclear);
        }
        else
        {
            qf_changed(world, pull->number, pull->head, &change, pull->moves);
        }
    }
}

// --- How the heads merge ---

// Each with main, and whether what comes out needs a receipt. For one with a conflict nobody can say that yet.
static void qf_merges(QfWorld* world)
{
    const uint32_t count = world->pull_count;
    QfCommand* const asks = qp_grow(NULL, count, sizeof(*asks));
    for (uint32_t i = 0; i < count; i += 1)
    {
        asks[i] = BUSTER_QF_GIT("merge-tree", "--write-tree", "--name-only", "--no-messages", world->listing.main, world->pulls[i].head);
    }
    qf_run(asks, count, qf_cores());
    for (uint32_t i = 0; i < count; i += 1)
    {
        QfPull* const pull = &world->pulls[i];
        if (asks[i].status > 1 || strspn(asks[i].output, "0123456789abcdef") != 40u)
        {
            qf_fatal("Git doesn't say whether #%s merges into main", pull->number);
        }
        pull->clean = asks[i].status == 0;
        qc_format(pull->tree, sizeof(pull->tree), "%.40s", asks[i].output);
        pull->moves = pull->clean ? qf_moves(world->listing.main, pull->tree) : NULL;
        qf_fact(world, "merge\t%s\t%s\t%s\t%s", pull->number, pull->head, world->listing.main, pull->clean ? "clean" : "conflict");
    }
}

// Those that may go in, with each other and with the entries. The others wait for something else anyway.
static void qf_pairs(QfWorld* world)
{
    const uint32_t count = world->pull_count;
    QfPull** const near = qp_grow(NULL, count, sizeof(*near));
    uint32_t near_count = 0u;
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (world->pulls[i].queued || (world->pulls[i].cleared && world->pulls[i].clean && !world->pulls[i].draft))
        {
            near[near_count] = &world->pulls[i];
            near_count += 1u;
        }
    }
    QfCommand* const pairs = qp_grow(NULL, near_count * near_count, sizeof(*pairs));
    uint32_t pair_count = 0u;
    for (uint32_t i = 0; i < near_count; i += 1)
    {
        for (uint32_t k = i + 1u; k < near_count; k += 1)
        {
            pairs[pair_count] = BUSTER_QF_GIT("merge-tree", "--write-tree", "--name-only", "--no-messages", near[i]->head, near[k]->head);
            pair_count += 1u;
        }
    }
    qf_run(pairs, pair_count, qf_cores());
    uint32_t at = 0u;
    for (uint32_t i = 0; i < near_count; i += 1)
    {
        for (uint32_t k = i + 1u; k < near_count; k += 1)
        {
            if (pairs[at].status <= 1)
            {
                qf_fact(world, "pair\t%s\t%s\t%s\t%s\t%s", near[i]->number, near[i]->head, near[k]->number, near[k]->head, pairs[at].status == 0 ? "clean" : "conflict");
            }
            at += 1u;
        }
    }
}

// The lines of a head that needs a receipt, against the tree that its merge gives now.
static void qf_measured(QfWorld* world)
{
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        const QfPull* const pull = &world->pulls[i];
        if (pull->moves != NULL && pull->clean)
        {
            char said[2][64];
            static const char* const names[] = { "Measured-Base", "Measured-Tree" };
            for (uint32_t k = 0; k < 2u; k += 1)
            {
                char* const format = qp_text("--format=%%(trailers:key=%s,valueonly,separator=%%x20)", names[k]);
                char* ask[] = { "git", "--git-dir", qc_store, "log", "-1", format, (char*)pull->head, NULL };
                qc_line(ask, true, said[k], sizeof(said[k]));
            }
            if (qc_sha(said[0]) && qc_sha(said[1]))
            {
                qf_fact(world, "measured\t%s\t%s\t%s\t%s\t%s", pull->number, pull->head, said[0], said[1], pull->tree);
            }
        }
    }
}

// What has landed of those that somebody waits for by the owner's or the manager's word, and which heads have it.
static void qf_landed(QfWorld* world, const QpPlan* record)
{
    QfNames others = { 0 }; // numbers here, not sessions
    QfNames waiting = { 0 };
    for (uint32_t i = 0; world->said != NULL && i < world->said->count; i += 1)
    {
        const QpLine* const line = &world->said->items[i];
        if (line->kind == QP_DEPENDS || line->kind == QP_ALTERNATIVE)
        {
            qf_name(&waiting, line->fields[1]);
            qf_name(&others, line->fields[2]);
            qf_name(&others, line->fields[1]);
        }
    }
    for (uint32_t i = 0; i < record->directive_count; i += 1)
    {
        if (record->directives[i].action == QP_AFTER)
        {
            qf_name(&waiting, qp_text("%s", record->directives[i].number));
            qf_name(&others, qp_text("%s", record->directives[i].argument));
        }
    }
    char* history = NULL;
    char* ask[] = { "git", "--git-dir", qc_store, "log", "--first-parent", "--merges", "--format=%H %P %cd %s", "--date=format-local:%Y-%m-%dT%H:%M:%SZ", world->listing.main, NULL };
    setenv("TZ", "UTC", 1);
    if (others.count != 0u && qc_run(ask, &history, NULL, true, true) != 0)
    {
        qf_fatal("Git doesn't say what has landed");
    }
    for (uint32_t i = 0; i < others.count; i += 1)
    {
        const char* const subject = strstr(history, qp_text(" Merge pull request #%s from ", others.items[i]));
        if (subject != NULL && qf_pull(world, others.items[i]) == NULL)
        {
            const char* line = subject;
            while (line > history && line[-1] != '\n')
            {
                line -= 1;
            }
            char* const head = qp_text("%.40s", line + 82);
            qf_fact(world, "landed\t%s\t%s\t%.20s", others.items[i], head, line + 123);
            for (uint32_t k = 0; k < waiting.count; k += 1)
            {
                const QfPull* const pull = qf_pull(world, waiting.items[k]);
                char* has[] = { "git", "--git-dir", qc_store, "merge-base", "--is-ancestor", head, pull != NULL ? (char*)pull->head : head, NULL };
                if (pull != NULL && qc_run(has, NULL, NULL, true, true) == 0)
                {
                    qf_fact(world, "contains\t%s\t%s\t%s", pull->number, pull->head, head);
                }
            }
        }
    }
}

// --- The records of the 9700X ---

typedef struct QfReport QfReport;
struct QfReport
{
    char* id;
    char* kind; // `sweep`, `linker` or `times`, as the receipts have it
    char* program;
    char base[41];
    char head[41];
    char* rows;
    char* results; // the facts, one a line
    uint32_t placements;
    uint32_t copies;
    uint32_t retests;
    bool end;
    bool fails; // it has a result that is no pass
    bool failed; // its own control
    char* broken; // what is wrong with it, or NULL
};

// The builds by the names that their report prints, in the order of bench_times.c.
static const char* const qf_builds[][2] = {
    { "release", "Clean, Release" },
    { "develop", "Clean, Develop" },
    { "base", "A declaration in the shared header" },
    { "system", "A declaration beside the system's headers" },
    { "arena", "A declaration beside the arena's" },
    { "import", "A function of the linker" },
    { "lower", "A function of the C compiler" },
};

static const char* const qf_pads[] = { "p0", "p528", "p1056", "p1584", "p2112", "p2640", "p3168", "p3696" };

static void qf_break(QfReport* report, char* why)
{
    report->broken = report->broken != NULL ? report->broken : why;
}

static void qf_result(QfReport* report, const char* row, const char* verdict, const char* ratio)
{
    if (qp_listed(report->rows, row) || !qp_word(verdict, "within|over|slower|undecided|open|fault") || qp_ratio(ratio) == 0u)
    {
        qf_break(report, qp_text("its row %s has two results, or none that is known", row));
    }
    report->fails = report->fails || !qp_word(verdict, "within|open");
    report->rows = qp_text("%s%s%s", report->rows, report->rows[0] != 0 ? "," : "", row);
    report->results = qp_text("%sresult\t%s\t%s\t%s\t%s\n", report->results, report->id, row, verdict, ratio);
}

// The two results of a build, from its row of the table: `| NAME | s | s | +R% (+LOW to +HIGH) | s | s | +R% (+LOW to +HIGH) | rounds | verdict |`.
static void qf_build(QfReport* report, const char* text, const char* name, const char* title, const char* verdict)
{
    const char* const row = strstr(text, qp_text("\n| %s |", title));
    bool read = row != NULL;
    double low[2] = { 0.0 };
    double high[2] = { 0.0 };
    const char* at = row;
    for (uint32_t i = 0; read && i < 2u; i += 1)
    {
        at = strstr(at + 1, "% (");
        read = at != NULL && at < row + 1 + strcspn(row + 1, "\n") && sscanf(at, "%% (%lf to %lf)", &low[i], &high[i]) == 2;
    }
    const uint32_t worse = high[0] >= high[1] ? 0u : 1u;
    for (uint32_t i = 0; read && i < 2u; i += 1)
    {
        // The table rounds, so a report that says more than its numbers do is believed for the worse of the two.
        const char* word = high[i] <= 1.0 ? "within" : low[i] > 1.0 ? "slower" : "undecided";
        word = qp_is(verdict, "open") && i == 0u ? "open" : qp_is(verdict, "within") || (qp_is(verdict, "open") && i == 1u) ? "within" : i == worse ? verdict : word;
        qf_result(report, qp_text("%s-%s", name, i == 0u ? "wall" : "cpu"), word, qp_text("%.4f", 1.0 + high[i] / 100.0));
    }
    if (!read)
    {
        qf_break(report, qp_text("its table lacks the build %s", name));
    }
}

// Reads one report of `wf_bench`, from its first line to the next report's.
static QfReport qf_read_report(const char* text)
{
    static const char* const kinds[][2] = { { "(`wf_bench --sweep`, `", "sweep" }, { "(`wf_bench --linker`, `", "linker" }, { "(`wf_bench --build-times`, `", "times" } };
    char* const none = qp_text("%s", "");
    QfReport report = { .rows = none, .results = none, .program = none, .id = none, .kind = none };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(kinds); i += 1)
    {
        const char* const at = memmem(text, strcspn(text, "\n"), kinds[i][0], strlen(kinds[i][0]));
        if (at != NULL)
        {
            const char* const id = at + strlen(kinds[i][0]);
            report.kind = (char*)kinds[i][1];
            report.id = qp_text("%.*s", (int)strspn(id, "0123456789abcdef"), id);
        }
    }
    const bool sweep = qp_is(report.kind, "sweep");
    const bool linker = qp_is(report.kind, "linker");
    const bool times = qp_is(report.kind, "times");
    const char* const line = qp_text("%.*s", (int)strcspn(text, "\n"), text);
    const bool copies = strstr(line, sweep ? " 4 fresh copies a build," : linker ? "A round has both builds twice" : "rounds of two builds each") != NULL;
    report.program = times ? "builds" : linker ? "buster-ld" : none;
    report.copies = sweep ? 4u : 2u;
    report.placements = times ? 1u : linker ? 4u : BUSTER_QP_COUNT(qf_pads);
    if (strlen(report.id) != 16u || !copies)
    {
        qf_break(&report, qp_text("its first line lacks its identity or its copies"));
    }
    for (const char* at = strstr(text, " (first "); at != NULL; at = strstr(at + 1, " (first "))
    {
        report.retests += 1u;
    }
    char* rest = qp_text("%s", text);
    while (rest != NULL)
    {
        char* const one = strsep(&rest, "\n");
        char* words[8] = { NULL };
        uint32_t count = 0u;
        char* save = NULL;
        const bool evidence = strncmp(one, "evidence ", 9u) == 0;
        for (char* word = evidence ? strtok_r(one, " \r", &save) : NULL; word != NULL && count < BUSTER_QP_COUNT(words); word = strtok_r(NULL, " \r", &save))
        {
            words[count] = word;
            count += 1u;
        }
        if (count >= 3u && qp_word(words[1], "base|head"))
        {
            char* const side = qp_is(words[1], "base") ? report.base : report.head;
            if (!qc_sha(words[2]) || (side[0] != 0 && !qp_is(side, words[2])))
            {
                qf_break(&report, qp_text("it names no %s, or two", words[1]));
            }
            qc_format(side, 41u, "%.40s", words[2]);
        }
        else if (count >= 6u && qp_is(words[1], "result") && qp_is(words[2], "speed"))
        {
            const char* const ratio = count >= 7u ? words[6] : "-";
            if (times || (report.program[0] != 0 && !qp_is(report.program, words[3])) || !qp_word(words[3], sweep ? "buster-cc|buster-opt|buster-cxx" : "buster-ld"))
            {
                qf_break(&report, qp_text("it has results of two programs, or of an unknown one"));
            }
            report.program = words[3];
            qf_result(&report, words[4], words[5], ratio);
        }
        else if (count >= 5u && qp_is(words[1], "result") && qp_is(words[2], "times") && times)
        {
            bool known = false;
            for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_builds); i += 1)
            {
                if (qp_is(words[3], qf_builds[i][0]))
                {
                    known = true;
                    qf_build(&report, text, qf_builds[i][0], qf_builds[i][1], words[4]);
                }
            }
            if (!known)
            {
                qf_break(&report, qp_text("it has an unknown build"));
            }
        }
        else if (count >= 2u && qp_is(words[1], "end"))
        {
            report.end = true;
        }
        else if (count >= 2u && qp_is(words[1], "void"))
        {
            report.failed = true;
        }
    }
    if (report.base[0] == 0 || report.head[0] == 0 || report.rows[0] == 0)
    {
        qf_break(&report, qp_text("it lacks a commit or all results"));
    }
    return report;
}

// What is wrong with a report by its manifest, whose hash is its identity: both commits, the corpora and the flag, and a program of each side at each
// placement have to be there, once.
static char* qf_against_manifest(const QfReport* report, const char* manifest)
{
    static const char* const linker_pads[] = { "p0", "p1", "p2", "p3" };
    char* wrong = manifest == NULL ? qp_text("its manifest isn't in the record") : NULL;
    if (manifest != NULL)
    {
        char* const first = qp_text("%.*s", (int)strcspn(manifest, "\n"), manifest);
        const bool sweep = qp_is(report->kind, "sweep");
        const bool linker = qp_is(report->kind, "linker");
        char* const commits = qp_text(" %s %s", report->base, report->head);
        const char* const flag = qp_is(report->program, "buster-opt") ? " -O2" : " -";
        const bool named = sweep ? (qp_is(report->program, "buster-cxx") ? strncmp(first, report->rows, strlen(report->rows)) == 0 && qf_ends(first, commits) : qp_is(first, qp_text("%s%s%s", report->rows, flag, commits))) : qf_ends(first, commits);
        wrong = named ? NULL : qp_text("its manifest is of other commits, corpora or flags: %.120s", first);
        const uint32_t pads = sweep ? BUSTER_QP_COUNT(qf_pads) : linker ? BUSTER_QP_COUNT(linker_pads) : 0u;
        for (uint32_t i = 0; wrong == NULL && i < 2u * pads; i += 1)
        {
            char* const place = qp_text("  %s/%s/", i < pads ? "base" : "head", sweep ? qf_pads[i % pads] : linker_pads[i % pads]);
            const char* const there = strstr(manifest, place);
            const bool once = there != NULL && there - manifest >= 64 && strspn(there - 64, "0123456789abcdef") == 64u && strstr(there + 1, place) == NULL;
            wrong = once ? NULL : qp_text("its manifest hasn't one program at%s", place + 1);
        }
    }
    return wrong;
}

// Whether a line begins a report: every one of `wf_bench` has its command and identity there.
static const char* qf_next_report(const char* text)
{
    const char* const at = strstr(text, "(`wf_bench --");
    const char* line = at;
    while (line != NULL && line > text && line[-1] != '\n')
    {
        line -= 1;
    }
    return line;
}

// The records that the texts of pull requests link to. A link only says where to look.
static void qf_links(char** records, const char* text)
{
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
    uint32_t count = 0u;
    for (const char* at = strstr(text, BUSTER_QF_RECORD_PATH); at != NULL && count < BUSTER_QF_LINKS; at = strstr(at + 1, BUSTER_QF_RECORD_PATH))
    {
        const char* const name = at + strlen(BUSTER_QF_RECORD_PATH);
        char* const record = qp_text("%.*s", (int)strspn(name, allowed), name);
        if (record[0] != 0 && record[0] != '.' && record[0] != '-' && !qf_has(*records, record))
        {
            *records = qp_text("%s%s\n", *records, record);
            count += 1u;
        }
    }
}

// A file of a record: on main, or taken off it by the repository's archive.sh, which leaves its blob's name.
typedef struct QfFile QfFile;
struct QfFile
{
    char* path; // from the repository's root
    char blob[41];
    char* data;
    size_t length;
};

typedef struct QfStore QfStore;
struct QfStore
{
    char* path;
    char* remote;
    char commit[41]; // the records' main
};

// Fetches the content of these files in one go. False where one can't be had.
static bool qf_contents(const QfStore* store, QfFile* files, uint32_t count)
{
    char* const list = qp_text("%s/blobs", qc_work);
    FILE* const file = fopen(list, "w");
    bool right = file != NULL;
    for (uint32_t i = 0; right && i < count; i += 1)
    {
        right = fprintf(file, "%s\n", files[i].blob) == 41;
    }
    right = file != NULL && fclose(file) == 0 && right;
    QfCommand asks[] = {
        { .arguments = { "git", "--git-dir", store->path, "-c", "gc.auto=0", "-c", "maintenance.auto=false", "-c", "fetch.negotiationAlgorithm=noop", "fetch", "--quiet", "--no-tags", "--no-write-fetch-head", "--recurse-submodules=no", "--filter=blob:none", "--stdin", store->remote }, .input = list },
        { .arguments = { "git", "--git-dir", store->path, "cat-file", "--batch" }, .input = list },
    };
    for (uint32_t i = 0; right && count != 0u && i < BUSTER_QP_COUNT(asks); i += 1)
    {
        qf_run(&asks[i], 1u, 1u);
        right = asks[i].status == 0;
    }
    const char* at = asks[1].output;
    for (uint32_t i = 0; right && i < count; i += 1)
    {
        // `NAME blob SIZE`, the content, and a line end
        char* end = NULL;
        const size_t left = asks[1].length - (size_t)(at - asks[1].output);
        const size_t size = left > 46u && strncmp(at, files[i].blob, 40u) == 0 && strncmp(at + 40, " blob ", 6u) == 0 ? strtoul(at + 46, &end, 10) : 0u;
        right = end != NULL && *end == '\n' && size + 1u <= left - (size_t)(end + 1 - at);
        if (right)
        {
            files[i].data = qp_grow(NULL, size + 1u, 1u);
            memcpy(files[i].data, end + 1, size);
            files[i].data[size] = 0;
            files[i].length = size;
            at = end + 1 + size + 1u;
        }
    }
    return right;
}

static void qf_add_file(QfFile** files, uint32_t* count, const char* path, const char* blob)
{
    *files = qp_grow(*files, *count + 1u, sizeof(**files));
    QfFile* const file = &(*files)[*count];
    *file = (QfFile){ .path = qp_text("%s", path) };
    qc_format(file->blob, sizeof(file->blob), "%.40s", blob);
    *count += 1u;
}

// Writes a file of a comparison. False if there is one already that says something else: then nobody can tell which one is right.
static bool qf_put(const char* path, const char* data, size_t length)
{
    FILE* const before = fopen(path, "r");
    bool same = true;
    if (before != NULL)
    {
        char* const there = qp_grow(NULL, length + 2u, 1u);
        same = fread(there, 1u, length + 1u, before) == length && memcmp(there, data, length) == 0;
        fclose(before);
        free(there);
    }
    else
    {
        FILE* const file = fopen(path, "w");
        if (file == NULL || fwrite(data, 1u, length, file) != length || fclose(file) != 0)
        {
            qf_fatal("cannot write a comparison's files");
        }
    }
    return same;
}

typedef enum QfPut QfPut;
enum QfPut
{
    QF_PUT_NOTHING, // it's of another comparison
    QF_PUT_ONE,
    QF_PUT_CONFLICT, // another one says something else
};

// Puts one sample to those of the comparison, if its last line, its receipt, is of that. The linker's names its inputs, and the builds' the toolchain.
static QfPut qf_sample(const char* results, const char* kind, const char* id, const char* data, size_t length)
{
    QfPut put = QF_PUT_NOTHING;
    size_t end = length;
    while (end != 0u && data[end - 1u] == '\n')
    {
        end -= 1u;
    }
    size_t start = end;
    while (start != 0u && data[start - 1u] != '\n')
    {
        start -= 1u;
    }
    char* const receipt = qp_text("%.*s ", (int)(end - start), data + start);
    char* const begins = qp_text("complete %s=%s ", kind, id);
    const char* const cell = strstr(receipt, " cell=");
    char* const name = cell != NULL ? qp_text("%.*s", (int)strcspn(cell + 6, " "), cell + 6) : "";
    if (strncmp(receipt, begins, strlen(begins)) == 0 && name[0] != 0 && strchr(name, '/') == NULL)
    {
        put = qf_put(qp_text("%s/raw/%s.raw", results, name), data, length) ? QF_PUT_ONE : QF_PUT_CONFLICT;
        static const char* const shared[][2] = { { " inputs=", "inputs" }, { " tools=", "tools" } };
        for (uint32_t i = 0; i < BUSTER_QP_COUNT(shared); i += 1)
        {
            const char* const value = strstr(receipt, shared[i][0]);
            if (value != NULL)
            {
                const char* const start_of = value + strlen(shared[i][0]);
                char* const line = qp_text("%.*s\n", (int)strcspn(start_of, " "), start_of);
                put = qf_put(qp_text("%s/raw/%s", results, shared[i][1]), line, strlen(line)) ? put : QF_PUT_CONFLICT;
            }
        }
    }
    return put;
}

static bool qf_archive(const char* path)
{
    return qf_ends(path, ".tgz") || qf_ends(path, ".tar.gz") || qf_ends(path, ".tar.xz");
}

// Whether a file lies in one of these directories or below. Each stands between line ends.
static bool qf_beside(const char* homes, const char* path)
{
    bool beside = false;
    for (const char* at = homes + 1; *at != 0; at += strcspn(at, "\n") + 1u)
    {
        beside = beside || strncmp(path, at, strcspn(at, "\n")) == 0;
    }
    return beside;
}

// Gathers a comparison as it was where it was timed. Its homes are where its manifest lies. All samples there are looked at, loose ones and those
// in archives, and only if there are none those anywhere in the record. Whose they are, the file `machine` says that `wf_bench` leaves with them: beside the manifest, or in an archive that
// has samples of this very comparison. False if two of these files say something different, as after a second run on another machine.
static bool qf_gather(const QfStore* store, const QfFile* files, uint32_t count, const char* homes, const QfReport* report, const char* results)
{
    QfFile* samples = NULL;
    uint32_t sample_count = 0u;
    bool near = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        near = near || (qf_beside(homes, files[i].path) && (qf_ends(files[i].path, ".raw") || qf_archive(files[i].path)));
    }
    for (uint32_t i = 0; i < count; i += 1)
    {
        const char* const one = files[i].path;
        char* const home = qp_text("\n%.*s\n", (int)(strrchr(one, '/') - one + 1), one);
        char* const above = qf_ends(one, "/results/machine") ? qp_text("\n%.*s\n", (int)(strlen(one) - strlen("results/machine")), one) : home;
        const bool owner = qf_ends(one, "/machine") && (strstr(homes, home) != NULL || strstr(homes, above) != NULL);
        const bool sample = (qf_ends(one, ".raw") || qf_archive(one)) && (!near || qf_beside(homes, one));
        if (sample || owner)
        {
            qf_add_file(&samples, &sample_count, one, files[i].blob);
        }
    }
    const bool there = sample_count <= BUSTER_QF_SAMPLES && qf_contents(store, samples, sample_count);
    char* const machine = qp_text("%s/machine", results);
    bool agree = true;
    for (uint32_t i = 0; there && i < sample_count; i += 1)
    {
        const QfFile* const sample = &samples[i];
        if (qf_ends(sample->path, "/machine"))
        {
            agree = qf_put(machine, sample->data, sample->length) && agree;
        }
        else if (qf_ends(sample->path, ".raw"))
        {
            agree = qf_sample(results, report->kind, report->id, sample->data, sample->length) != QF_PUT_CONFLICT && agree;
        }
        else
        {
            // tar takes these files out into a directory of their own, and nothing else. It refuses a path that leaves it.
            char* const place = qp_text("%s/unpacked", qc_work);
            char* const packed = qp_text("%s/packed", qc_work);
            char* clean[] = { "rm", "-rf", "--", place, packed, NULL };
            char* unpack[] = { "tar", "--extract", "--no-same-owner", "--no-same-permissions", "--file", packed, "--directory", place, "--wildcards", "*.raw", "machine", "*/machine", NULL };
            char* find[] = { "find", place, "-type", "f", NULL };
            (void)qc_run(clean, NULL, NULL, false, true);
            FILE* const file = fopen(packed, "w");
            const bool written = file != NULL && fwrite(sample->data, 1u, sample->length, file) == sample->length;
            char* names = NULL;
            if (file == NULL || fclose(file) != 0 || !written || mkdir(place, 0700) != 0)
            {
                qf_fatal("cannot write an archive of samples");
            }
            // Its status is 2 where one of the names isn't there, so what it took out is looked at instead.
            (void)qc_run(unpack, NULL, NULL, false, true);
            (void)qc_run(find, &names, NULL, false, true);
            QfCommand owner = { 0 };
            bool of_this = false;
            for (char* one = strsep(&names, "\n"); one != NULL; one = strsep(&names, "\n"))
            {
                if (one[0] != 0)
                {
                    QfCommand inner = { 0 };
                    qf_take(&inner, one);
                    if (qf_ends(one, "/machine"))
                    {
                        agree = agree && (owner.output == NULL || qp_is(owner.output, inner.output));
                        owner = inner;
                    }
                    else
                    {
                        const QfPut put = qf_sample(results, report->kind, report->id, inner.output, inner.length);
                        of_this = of_this || put != QF_PUT_NOTHING;
                        agree = agree && put != QF_PUT_CONFLICT;
                        free(inner.output);
                    }
                }
            }
            if (of_this && owner.output != NULL)
            {
                agree = qf_put(machine, owner.output, owner.length) && agree;
            }
            (void)qc_run(clean, NULL, NULL, false, true);
        }
    }
    return agree;
}

// The report that `wf_bench` makes from these samples, by its own code. A process of its own, since that ends where it can't go on.
static char* qf_read_again(const QfReport* report, const char* directory)
{
    char* const results = qp_text("%s/results", directory);
    char* const said = qp_text("%s/said", directory);
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        // The reader ends by exit() where it can't go on, and this process has nothing to clean up.
        qc_work[0] = 0;
        const int output = open(said, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        int status = 1;
        if (output >= 0 && dup2(output, 1) == 1 && dup2(null, 2) == 2)
        {
            if (qp_is(report->kind, "sweep"))
            {
                const WfsSettings settings = wfs_settings(directory);
                status = wfs_print(results, &settings);
            }
            else if (qp_is(report->kind, "linker"))
            {
                LinkerSettings settings = linker_settings(directory);
                linker_take_inputs(&settings, results);
                status = linker_print(results, &settings);
            }
            else
            {
                TimesSettings settings = times_settings(directory);
                times_take_tools(&settings, results);
                status = times_print(results, &settings);
            }
        }
        fflush(NULL);
        _exit(status);
    }
    int status = 0;
    while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
    {
    }
    QfCommand answer = { 0 };
    qf_take(&answer, said);
    size_t end = child > 0 && WIFEXITED(status) && WEXITSTATUS(status) != 3 ? answer.length : 0u;
    while (end != 0u && answer.output[end - 1u] == '\n')
    {
        end -= 1u;
    }
    answer.output[end] = 0;
    return answer.output;
}

// What is wrong with a comparison that would let something in, by all that its record has: its manifest, whose samples they are, and what
// `wf_bench` reads from them. That has to be in the report letter for letter, and the report may have no result beyond it. `read` is what it read: the
// facts are from there, and not from the text that somebody has committed.
static char* qf_shown_whole(const QfStore* store, const QfReport* report, const char* text, QfReport* read, const QfFile* files, uint32_t count)
{
    const char* manifest = NULL;
    char* homes = qp_text("\n"); // the manifest's places, since a report is often quoted elsewhere
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (files[i].data != NULL)
        {
            char hash[65];
            const bool hashed = perf_sha256((PerfBytes){ .data = (const unsigned char*)files[i].data, .size = files[i].length }, hash);
            if (hashed && strncmp(hash, report->id, 16u) == 0)
            {
                manifest = files[i].data;
                homes = qp_text("%s%.*s\n", homes, (int)(strrchr(files[i].path, '/') - files[i].path + 1), files[i].path);
            }
        }
    }
    char* wrong = qf_against_manifest(report, manifest);
    if (wrong == NULL)
    {
        char* const directory = qp_text("%s/comparison", qc_work);
        char* const results = qp_text("%s/results", directory);
        char* clean[] = { "rm", "-rf", "--", directory, NULL };
        (void)qc_run(clean, NULL, NULL, false, true);
        FILE* const file = mkdir(directory, 0700) == 0 && mkdir(results, 0700) == 0 && mkdir(qp_text("%s/raw", results), 0700) == 0 ? fopen(qp_text("%s/manifest", directory), "w") : NULL;
        if (file == NULL || fputs(manifest, file) < 0 || fclose(file) != 0)
        {
            qf_fatal("cannot write a manifest");
        }
        const bool agree = qf_gather(store, files, count, homes, report, results);
        QfCommand machine = { 0 };
        qf_take(&machine, qp_text("%s/machine", results));
        (void)qf_put(qp_text("%s/machine", results), machine.output, machine.length);
        const bool ours = strncmp(machine.output, BUSTER_QF_MACHINE, strlen(BUSTER_QF_MACHINE)) == 0 && machine.output[strlen(BUSTER_QF_MACHINE) + strspn(machine.output + strlen(BUSTER_QF_MACHINE), "\n")] == 0;
        char* const again = ours ? qf_read_again(report, directory) : "";
        const bool same = again[0] != 0 && strstr(text, again) != NULL;
        // The reader names both commits by their first digits, and the manifest in full.
        *read = qf_read_report(qp_text("%s\nevidence base %s\nevidence head %s\nevidence end\n", again, report->base, report->head));
        const bool alike = read->broken == NULL && qp_is(read->id, report->id) && qp_is(read->program, report->program) && qp_is(read->rows, report->rows) && qp_is(read->results, report->results) && read->retests == report->retests;
        wrong = !agree ? qp_text("its record has two recordings of it that differ")
                : !ours ? qp_text("%s", machine.length == 0u ? "no file `machine` beside its manifest says whose samples they are" : "its samples are another machine's")
                      : again[0] == 0 ? qp_text("the record hasn't all of its samples") : !same ? qp_text("wf_bench reads something else from its samples") : !alike ? qp_text("it has results that wf_bench doesn't read from its samples") : NULL;
        (void)qc_run(clean, NULL, NULL, false, true);
    }
    return wrong;
}

// Writes down the comparison of a report, if it is of an open head or the manager's `same` names it. One that would let something in has to be shown whole.
static void qf_comparison(QfWorld* world, const QfStore* store, const QfReport* report, const char* text, const char* path, const QfFile* files, uint32_t count, char** seen)
{
    bool wanted = false;
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        wanted = wanted || qp_is(world->pulls[i].head, report->head);
    }
    for (uint32_t i = 0; world->said != NULL && i < world->said->count; i += 1)
    {
        wanted = wanted || (world->said->items[i].kind == QP_SAME && qp_is(world->said->items[i].fields[4], report->id));
    }
    // One that fails counts against the head in any case. If it isn't shown whole it's as void, so the owner can't accept its result either.
    char* wrong = wanted ? report->broken : NULL;
    const bool finished = report->end && !report->failed;
    QfReport read = { 0 };
    char* const unshown = wanted && wrong == NULL && finished ? qf_shown_whole(store, report, text, &read, files, count) : NULL;
    const QfReport* const facts_of = wanted && wrong == NULL && finished && unshown == NULL ? &read : report;
    wrong = unshown != NULL && !report->fails ? unshown : wrong;
    const char* const state = report->failed || unshown != NULL ? "void" : report->end ? "finished" : "unfinished";
    char* const facts = qp_text("%s\t%s\t%s\t%s\t%s\t%u\t%u\t%u/%u\t%s", facts_of->id, facts_of->program, facts_of->head, facts_of->base, state, facts_of->placements, facts_of->copies, facts_of->retests, facts_of->retests, facts_of->rows);
    if (wrong != NULL)
    {
        qf_note(world, "%s has a report for %.10s that doesn't count: %s", path, report->head, wrong);
    }
    else if (unshown != NULL)
    {
        qf_note(world, "%s has a report for %.10s that counts only against it: %s", path, report->head, unshown);
    }
    if (wanted && wrong == NULL && strstr(*seen, qp_text("\n%s\n%s", facts, facts_of->results)) == NULL)
    {
        // One comparison in two files is one, if both say the same. Its end is when it was published, by the last commit that has touched the
        // file, up to the very commit whose content was read. GitHub is asked for that, since the fetched history is one commit deep.
        *seen = qp_text("%s%s\n%s\n", *seen, facts, facts_of->results);
        QfRequest when = { .path = qp_text("repos/buster14a/buster-performance/commits?sha=%s&path=%s&per_page=1&page=1", store->commit, path), .log = true };
        qf_ask(&when, 1u);
        PerfJson json = { 0 };
        const bool read = perf_json_parse(&json, (PerfBytes){ .data = (const unsigned char*)when.text, .size = strlen(when.text) }) && json.nodes[0].kind == PERF_JSON_ARRAY && qf_items(&json, 0) == 1u;
        const char* const published = read ? qf_member(&json, 1u, "commit.committer.date") : "";
        if (qp_time(published) == 0)
        {
            qf_fatal("GitHub doesn't say when %s was published", path);
        }
        qf_fact(world, "comparison\t%s\t%s\t%s@%.10s\n%.*s", facts, published, path, store->commit, (int)strlen(facts_of->results) - 1, facts_of->results);
    }
}

// Reads the reports of those records on the records' main.
static void qf_records(QfWorld* world, const char* names)
{
    const char* const given = getenv("QUEUE_FACTS_RECORDS");
    QfStore store = {
        .path = qp_text("%s/records.git", qc_work),
        .remote = given != NULL && given[0] != 0 ? (char*)given : BUSTER_QF_RECORDS,
    };
    // The names of all files first, and then the content of those that can say something, in one go.
    char* create[] = { "git", "init", "--quiet", "--bare", "--template=", store.path, NULL };
    char* fetch[] = { "git", "--git-dir", store.path, "-c", "gc.auto=0", "-c", "maintenance.auto=false", "fetch", "--quiet", "--no-tags", "--no-write-fetch-head", "--filter=blob:none", "--depth=1", store.remote, "+refs/heads/main:refs/records", NULL };
    char* name[] = { "git", "--git-dir", store.path, "rev-parse", "--verify", "refs/records", NULL };
    if (qc_run(create, NULL, NULL, true, true) != 0 || qc_run(fetch, NULL, NULL, false, true) != 0)
    {
        qf_fatal("cannot fetch the records of buster-performance");
    }
    char commit[64];
    qc_line(name, true, commit, sizeof(commit));
    qc_format(store.commit, sizeof(store.commit), "%.40s", commit);
    QfCommand* trees = NULL;
    uint32_t tree_count = 0u;
    char* rest = qp_text("%s", names + 1);
    while (rest != NULL && rest[0] != 0)
    {
        trees = qp_grow(trees, tree_count + 1u, sizeof(*trees));
        trees[tree_count] = (QfCommand){ .arguments = { "git", "--git-dir", store.path, "ls-tree", "-r", "-z", "refs/records", "--", qp_text(BUSTER_QF_RECORD_PATH "%s/", strsep(&rest, "\n")) }, .closed = true };
        tree_count += 1u;
    }
    qf_run(trees, tree_count, qf_cores());
    char* seen = qp_text("\n");
    for (uint32_t t = 0; t < tree_count; t += 1)
    {
        if (trees[t].status != 0)
        {
            qf_fatal("cannot list the records of buster-performance");
        }
        QfFile* all = NULL;
        uint32_t count = 0u;
        QfFile* texts = NULL;
        uint32_t text_count = 0u;
        // `MODE blob NAME TAB PATH`, each with a zero byte behind it
        for (const char* at = trees[t].output; at < trees[t].output + trees[t].length; at += strlen(at) + 1u)
        {
            const char* const tab = strchr(at, '\t');
            const bool blob = strncmp(at, "100", 3u) == 0 && strncmp(at + 6, " blob ", 6u) == 0 && tab == at + 52;
            if (blob && strpbrk(tab + 1, "\n\t ") == NULL)
            {
                const bool text = qf_ends(at, ".txt") || qf_ends(at, ".md") || qf_ends(at, ".report") || qf_ends(at, "/manifest") || qf_ends(at, "/ARCHIVED.tsv");
                qf_add_file(text ? &texts : &all, text ? &text_count : &count, tab + 1, at + 12);
            }
        }
        if (!qf_contents(&store, texts, text_count))
        {
            qf_fatal("cannot read the records of buster-performance");
        }
        for (uint32_t i = 0; i < text_count; i += 1)
        {
            // What archive.sh has taken off main: `PATH TAB BYTES TAB BLOB TAB COMMIT`, the path from the record's own directory.
            const bool list = qf_ends(texts[i].path, "/ARCHIVED.tsv");
            char* lines = list ? qp_text("%s", texts[i].data) : NULL;
            while (lines != NULL)
            {
                char* save = NULL;
                char* const line = strsep(&lines, "\n");
                const char* const path = line[0] != '#' ? strtok_r(line, "\t", &save) : NULL;
                const char* const bytes = path != NULL ? strtok_r(NULL, "\t", &save) : NULL;
                const char* const blob = bytes != NULL ? strtok_r(NULL, "\t", &save) : NULL;
                if (blob != NULL && qc_sha(blob) && strpbrk(path, "\n ") == NULL)
                {
                    qf_add_file(&all, &count, qp_text("%.*s%s", (int)(strrchr(texts[i].path, '/') - texts[i].path + 1), texts[i].path, path), blob);
                }
            }
            all = qp_grow(all, count + 1u, sizeof(*all));
            all[count] = texts[i];
            count += 1u;
        }
        for (uint32_t i = 0; i < text_count; i += 1)
        {
            const bool readable = texts[i].length <= BUSTER_QF_REPORT && strlen(texts[i].data) == texts[i].length;
            for (const char* one = readable ? qf_next_report(texts[i].data) : NULL; one != NULL;)
            {
                const char* const next = qf_next_report(one + strcspn(one, "\n"));
                char* const own = qp_text("%.*s", next != NULL ? (int)(next - one) : (int)strlen(one), one);
                const QfReport report = qf_read_report(own);
                qf_comparison(world, &store, &report, own, texts[i].path, all, count, &seen);
                one = next;
            }
        }
    }
}

// --- The file ---

// What the manager says itself: facts of the kinds that nobody can read anywhere, in the planner's own form.
static QpLines qf_said_lines(const char* path)
{
    static const QpFact kinds[] = { QP_REVIEW, QP_RESOLVED, QP_CHANGED, QP_MEASURE, QP_COMPARISON, QP_RESULT, QP_SAME, QP_DEPENDS, QP_ALTERNATIVE, QP_RETRY, QP_TASK };
    size_t length = 0u;
    char* const bytes = qp_load(path, true, &length);
    QpPlan plan = { .now = time(NULL) };
    QpLines lines = qp_split(&plan, "FILE", bytes, length);
    for (uint32_t i = 0; plan.fault == NULL && i < lines.count; i += 1)
    {
        QpLine* const line = &lines.items[i];
        char* const text = qp_text("%s", line->text);
        qp_fields(line);
        bool right = false;
        for (uint32_t k = 0; k < BUSTER_QP_COUNT(kinds); k += 1)
        {
            const QpShape* const shape = &qp_facts[kinds[k]];
            if (qp_is(line->fields[0], shape->name))
            {
                uint32_t wanted = 1u;
                right = true;
                for (uint32_t f = 0; f < BUSTER_QP_FIELDS - 1u && shape->fields[f] != NULL; f += 1)
                {
                    right = right && f + 1u < line->count && qp_field(line->fields[f + 1u], shape->fields[f]);
                    wanted += 1u;
                }
                right = right && wanted == line->count;
                line->kind = kinds[k];
                // It can confirm a CLEAR, which has to be on GitHub too. `wf_bench` has a report for each comparison but the runtime's, and that is what counts.
                right = right && (kinds[k] != QP_REVIEW || qp_is(line->fields[3], "CLEAR")) && (kinds[k] != QP_COMPARISON || qp_is(line->fields[2], "runtime"));
            }
        }
        bool owned = line->kind != QP_RESULT;
        for (uint32_t k = 0; right && !owned && k < lines.count; k += 1)
        {
            const char* const whole = qp_text("comparison\t%s\truntime\t", line->fields[1]);
            owned = strncmp(lines.items[k].text, whole, strlen(whole)) == 0;
        }
        right = right && owned;
        line->text = text;
        if (!right)
        {
            qp_fault(&plan, qp_text("line %u of %s isn't a fact that somebody can say: %.80s", line->number, path, text));
        }
    }
    if (plan.fault != NULL)
    {
        qf_fatal("%s", plan.fault);
    }
    return lines;
}

static bool qf_same_queue(const QcSnapshot* left, const QcSnapshot* right)
{
    bool same = qp_is(left->main, right->main) && left->count == right->count;
    for (uint32_t i = 0; same && i < left->count; i += 1)
    {
        same = left->entries[i].number == right->entries[i].number && qp_is(left->entries[i].candidate, right->entries[i].candidate);
    }
    return same;
}

// One reading, from the list of the pull requests to the last fact. False where main or the queue has moved meanwhile.
static bool qf_read(QfWorld* world, const QpPlan* record, char* const* when)
{
    bool settled = qc_list(world->remote, NULL, &world->listing) && qc_fetch(world->remote, NULL, &world->listing) && qc_order(&world->listing, 0ul, &world->queue);
    if (settled)
    {
        char* records = qp_text("\n");
        qf_fact(world, "observed\t1\t%s\t" BUSTER_QP_REPOSITORY "\t%s\tcomplete", *when, world->listing.main);
        qf_list_pulls(world);
        qf_read_heads(world);
        qf_checks(world);
        qf_reviews(world);
        qf_exits(world);
        qf_queue(world);
        qf_merges(world);
        qf_changes(world);
        qf_pairs(world);
        qf_measured(world);
        qf_landed(world, record);
        for (uint32_t i = 0; i < world->pull_count; i += 1)
        {
            const QfPull* const pull = &world->pulls[i];
            qf_links(&records, pull->body);
            qf_fact(world, "pr\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%u", pull->number, pull->head, pull->base, pull->target, pull->draft ? "draft" : "open", !pull->clean ? "unknown" : pull->moves != NULL ? "map" : "-", pull->author, pull->exits);
        }
        qf_records(world, records);
        QcSnapshot after;
        settled = qc_list(world->remote, NULL, &after) && qf_same_queue(&world->listing, &after);
    }
    return settled;
}

static QpStatus qf_collect(const char* with, const char* record_path)
{
    static QfWorld world;
    char remote[PATH_MAX];
    char* ask[] = { "git", "remote", "get-url", "origin", NULL };
    qc_line(ask, false, remote, sizeof(remote));
    if (remote[0] == 0)
    {
        qf_fatal("run it in a checkout of %s", BUSTER_QP_REPOSITORY);
    }
    const QpLines said = with != NULL ? qf_said_lines(with) : (QpLines){ 0 };
    QpPlan record = { .now = time(NULL) };
    if (record_path != NULL)
    {
        size_t length = 0u;
        char* const bytes = qp_load(record_path, true, &length);
        qp_read_record(&record, bytes, length);
        if (record.fault != NULL)
        {
            qf_fatal("%s", record.fault);
        }
    }
    qc_open_store();
    bool settled = false;
    for (uint32_t i = 0; i < BUSTER_QF_TRIES && !settled; i += 1)
    {
        char* clean[] = { "rm", "-rf", "--", qp_text("%s/records.git", qc_work), NULL };
        (void)qc_run(clean, NULL, NULL, false, true);
        char* when = qp_when(time(NULL));
        world = (QfWorld){ .lines = qp_text("%s", ""), .notes = qp_text("%s", ""), .unconfirmed = qp_text("%s", ""), .said = &said, .remote = remote };
        settled = qf_read(&world, &record, &when);
    }
    if (!settled)
    {
        qf_fatal("main or the queue kept changing, or couldn't be read. Run it again");
    }
    for (uint32_t i = 0; i < said.count; i += 1)
    {
        // What it confirms is there already, as GitHub has it. If it isn't, that comment says something else now, or never said it.
        const QpLine* const line = &said.items[i];
        if (line->kind != QP_REVIEW)
        {
            qf_fact(&world, "%s", line->text);
        }
        else if (strstr(world.lines, qp_text("\nreview\t%s\t%s\tCLEAR\t%s\t", line->fields[1], line->fields[2], line->fields[4])) == NULL)
        {
            qf_note(&world, "#%s: %s isn't the CLEAR that the manager's file has", line->fields[1], line->fields[6]);
        }
    }
    // The planner itself reads the file before anybody else does, so that whatever it wouldn't take is found here.
    QpPlan check = { .now = time(NULL) };
    qp_read_facts(&check, world.lines, strlen(world.lines));
    char* const facts = qp_text("%send\t%u\n", world.lines, check.facts.count);
    char* plan = NULL;
    size_t length = 0u;
    FILE* const output = open_memstream(&plan, &length);
    static const char empty[] = "queue-record\t1\t" BUSTER_QP_REPOSITORY "\t" BUSTER_QP_OWNER "\nend\t0\n";
    const QpStatus status = output != NULL ? qp_plan(facts, strlen(facts), empty, strlen(empty), time(NULL), output) : QP_VOID;
    if (output == NULL || fclose(output) != 0 || status != QP_PLANNED)
    {
        qf_fatal("the planner can't use them: %.*s", (int)strcspn(plan != NULL ? plan : "", "\n"), plan != NULL ? plan : "");
    }
    printf("# Collected by queue-facts. docs/commands/ci.md, \"Collecting the facts\", says where each line is from.\n%s", world.notes);
    if (world.unconfirmed[0] != 0)
    {
        printf("# These CLEARs of today's heads count once the manager's own file has them, if it knows who has looked:\n%s", world.unconfirmed);
    }
    fputs(facts, stdout);
    if (!qf_quiet)
    {
        fprintf(stderr, "queue-facts: %u open pull requests, %u facts, main at %.10s\n", world.pull_count, check.facts.count, world.listing.main);
    }
    return fflush(stdout) == 0 && !ferror(stdout) ? QP_PLANNED : QP_VOID;
}

// What a change needs timed, for its author: two commits of this checkout.
static QpStatus qf_show_changed(const char* base, const char* head)
{
    const char* const names[] = { base, head };
    char commits[2][64];
    qc_open_store();
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        char* const name = qp_text("%s^{commit}", names[i]);
        char* ask[] = { "git", "rev-parse", "--verify", "--quiet", "--end-of-options", name, NULL };
        qc_line(ask, false, commits[i], sizeof(commits[i]));
        if (!qc_sha(commits[i]))
        {
            qf_fatal("this checkout has no commit %s", names[i]);
        }
    }
    char common[64];
    char* ask[] = { "git", "--git-dir", qc_store, "merge-base", commits[0], commits[1], NULL };
    qc_line(ask, true, common, sizeof(common));
    if (!qc_sha(common))
    {
        qf_fatal("the two commits have no common history here");
    }
    QfCommand asks[QF_CHANGE_ASKED];
    qf_ask_change(asks, common, commits[1]);
    qf_run(asks, QF_CHANGE_ASKED, qf_cores());
    const QfChange change = qf_change(asks);
    if (change.unclear != NULL)
    {
        qf_fatal("%s", change.unclear);
    }
    QfWorld world = { .lines = qp_text("%s", ""), .notes = qp_text("%s", "") };
    QfCommand merge = BUSTER_QF_GIT("merge-tree", "--write-tree", "--name-only", "--no-messages", commits[0], commits[1]);
    qf_run(&merge, 1u, 1u);
    if (merge.status > 1 || strspn(merge.output, "0123456789abcdef") != 40u)
    {
        qf_fatal("Git doesn't say whether the two merge");
    }
    if (merge.status == 1)
    {
        fputs("queue-facts: the two have a conflict, so nobody can say yet whether this needs a receipt\n", stderr);
    }
    qf_changed(&world, "0", commits[1], &change, merge.status == 0 ? qf_moves(commits[0], qp_text("%.40s", merge.output)) : NULL);
    char* rest = world.lines;
    while (rest != NULL && rest[0] != 0)
    {
        char* const line = strsep(&rest, "\n");
        char* save = NULL;
        const char* const kind = strtok_r(line, "\t", &save);
        (void)strtok_r(NULL, "\t", &save);
        (void)strtok_r(NULL, "\t", &save);
        printf("%s\t%s\n", kind, save);
    }
    return QP_PLANNED;
}

#include "queue_facts_test.c"

int main(int count, char** arguments)
{
    const char* with = NULL;
    const char* record = NULL;
    int at = 2;
    const bool collect = count >= 2 && qp_is(arguments[1], "collect");
    while (collect && at + 1 < count && ((qp_is(arguments[at], "--with") && with == NULL) || (qp_is(arguments[at], "--record") && record == NULL)))
    {
        with = qp_is(arguments[at], "--with") ? arguments[at + 1] : with;
        record = qp_is(arguments[at], "--record") ? arguments[at + 1] : record;
        at += 2;
    }
    int status = QP_USAGE;
    if (collect && at == count)
    {
        status = qf_collect(with, record);
    }
    else if (count == 4 && qp_is(arguments[1], "changed"))
    {
        status = qf_show_changed(arguments[2], arguments[3]);
    }
    else if ((count == 2 || count == 3) && qp_is(arguments[1], "--self-test"))
    {
        status = qft_self_test(count == 3 ? arguments[2] : NULL);
    }
    else
    {
        fputs("usage: queue-facts collect [--with FILE] [--record RECORD] | changed BASE HEAD | --self-test [ROOT]\n", stderr);
    }
    return status;
}
