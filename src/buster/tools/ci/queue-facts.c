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
// is data: a verdict counts only from somebody with a place in the repository, and a link says only where a record may be, whose content is
// read from the records' main. docs/commands/ci.md, "Collecting the facts", has the source of each line.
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

#define BUSTER_QF_RECORDS "https://github.com/buster14a/buster-performance"
#define BUSTER_QF_RECORD_PATH "docs/measurements/"
#define BUSTER_QF_BOT "github-merge-queue[bot]"
#define BUSTER_QF_REQUESTS 12u // at once: GitHub's limit is a hundred
#define BUSTER_QF_TRIES 3u
#define BUSTER_QF_PAGE 100u
#define BUSTER_QF_PAGES 30u // of one list. A longer one isn't read to its end, which is no reading
#define BUSTER_QF_LARGE 1000u // changed lines of a driver's sources that make a change a large one, which needs five corpora
#define BUSTER_QF_LINKS 32u // to records, that one pull request can have
#define BUSTER_QF_REPORT 262144u // bytes. No report is near that, and a longer file is something else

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
    bool map;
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
        QF_MAP,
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
        ask[QF_MAP] = BUSTER_QF_GIT("diff", "--name-only", qp_text("%s...%s", main, ref), "--", "src/buster/tools/ci/restructure.map");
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
        pull->map = ask[QF_MAP].length != 0u;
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

// One run of a required check: its job has the attempt, its run the workflow and the event.
typedef struct QfCheck QfCheck;
struct QfCheck
{
    const QfPull* pull;
    const char* context;
    char* id;
    char* conclusion;
    char* when;
    uint32_t run; // the request for its run
    uint32_t log; // the request for the log that names the tested merge
};

// The two parents of the merge that a run tested, from what its checkout said. That comes before anything of the pull request runs.
static bool qf_parents(const char* log, char* main, char* head)
{
    const char* const said = log != NULL ? strstr(log, " HEAD is now at ") : NULL;
    const char* const merge = said != NULL ? memmem(said, strcspn(said, "\n"), " Merge ", 7u) : NULL;
    const bool right = merge != NULL && strspn(merge + 7, "0123456789abcdef") == 40u && strncmp(merge + 47, " into ", 6u) == 0 && strspn(merge + 53, "0123456789abcdef") == 40u;
    qc_format(head, 41u, "%.40s", right ? merge + 7 : "0000000000000000000000000000000000000000");
    qc_format(main, 41u, "%.40s", right ? merge + 53 : "0000000000000000000000000000000000000000");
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
    QfRequest* const jobs = qp_grow(NULL, count, sizeof(*jobs));
    for (uint32_t i = 0; i < count; i += 1)
    {
        jobs[i] = (QfRequest){ .path = qf_path("actions/jobs/%s", checks[i].id) };
    }
    qf_ask(jobs, count);
    QfRequest* const runs = qp_grow(NULL, count, sizeof(*runs));
    QfRequest* const logs = qp_grow(NULL, count, sizeof(*logs));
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
        // The policy job checks the merge out before anything else, in whichever attempt it ran. A log that has expired says nothing.
        uint32_t policy = i;
        for (uint32_t k = 0; k < count; k += 1)
        {
            policy = qp_is(checks[k].context, qf_contexts[1]) && qp_is(qf_member(&jobs[k].pages[0], 0, "run_id"), run) ? k : policy;
        }
        checks[i].log = policy;
        logs[i] = (QfRequest){ .path = qf_path("actions/jobs/%s/logs", checks[i].id), .log = true, .optional = true };
    }
    qf_ask(runs, run_count);
    // Only the logs that name a merge: one for each run.
    QfRequest* const wanted = qp_grow(NULL, count, sizeof(*wanted));
    uint32_t* const places = qp_grow(NULL, count, sizeof(*places));
    uint32_t wanted_count = 0u;
    for (uint32_t i = 0; i < count; i += 1)
    {
        places[i] = UINT32_MAX;
        for (uint32_t k = 0; k < count && places[i] == UINT32_MAX; k += 1)
        {
            if (checks[k].log == i)
            {
                places[i] = wanted_count;
                wanted[wanted_count] = logs[i];
                wanted_count += 1u;
            }
        }
    }
    qf_ask(wanted, wanted_count);
    for (uint32_t i = 0; i < count; i += 1)
    {
        const QfCheck* const check = &checks[i];
        const PerfJson* const run = &runs[check->run].pages[0];
        char main[41];
        char head[41];
        const bool named = qf_parents(wanted[places[check->log]].text, main, head);
        // A success counts only for the merge that is known. Anything else counts for this head, so that a run which can't be read hides none.
        if (!qp_is(check->conclusion, "success") && (!named || !qp_is(head, check->pull->head)))
        {
            qc_format(head, sizeof(head), "%s", check->pull->head);
        }
        if (qp_is(check->conclusion, "success") && !named)
        {
            qf_note(world, "#%s: check %s doesn't say which merge it tested, so it doesn't count", check->pull->number, check->id);
        }
        const char* const path = qf_member(run, 0, "path");
        const char* const event = qf_member(run, 0, "event");
        qf_fact(world, "check\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s.%s\t%s\t%s\t%s", check->pull->number, check->pull->head, check->context, qp_is(event, "pull_request") ? path : qp_text("%s@%s", path, event), BUSTER_QP_APP,
                check->conclusion, check->when, qf_member(&jobs[i].pages[0], 0, "run_id"), qf_member(&jobs[i].pages[0], 0, "run_attempt"), check->id, main, head);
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
                else if (clear && reviewers.count == 0u)
                {
                    qf_note(world, "#%s: %s is a CLEAR that names no session, so it doesn't count", pull->number, source);
                }
                else
                {
                    // An edit can have changed a verdict: a CLEAR counts from when it was written, and anything else from its last edit.
                    const char* const reviewer = reviewers.count == 0u ? "unnamed" : qf_share(&reviewers, &pull->authors) ? pull->author : reviewers.items[0];
                    char* const commit = qf_commit(named);
                    qf_fact(world, "review\t%s\t%s\t%s\t%s\t%s\t%s", pull->number, commit, verdict, clear ? first : last, reviewer, source);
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
};

static const QfProgram qf_programs[] = {
    { "buster-cc", "src/buster/app/cc.c" },
    { "buster-opt", "src/buster/app/opt.c" },
    { "buster-cxx", "src/buster/app/cxx.c" },
    { "buster-ld", "src/buster/app/ld.c" },
    { "buster-ld", "src/buster/app/ldc.c" },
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
    bool cxx; // what only buster-cxx has
    bool optimizer; // what only buster-opt has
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
    char* compiler = qp_text("\n");
    for (uint32_t p = 0; p < BUSTER_QP_COUNT(qf_programs); p += 1)
    {
        bool known[2] = { false };
        char* const sources = qp_text("%s%s", qf_sources(&base, qf_programs[p].root, &known[0]), qf_sources(&head, qf_programs[p].root, &known[1]));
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
                // buster-cc comes first, so its sources are known when the others' are looked at.
                const bool own = !qf_has(compiler, path);
                qf_add_program(&change, qf_programs[p].name);
                change.cxx = change.cxx || (own && qp_is(qf_programs[p].name, "buster-cxx"));
                change.optimizer = change.optimizer || (own && qp_is(qf_programs[p].name, "buster-opt"));
                change.builds = line[0] == 'D' ? qp_text("%s is gone or elsewhere", path) : change.builds;
            }
        }
        all = qp_text("%s%s", all, sources);
        compiler = p == 0u ? sources : compiler;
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
        change.cxx = change.cxx || script;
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
                change.cxx = change.cxx || qp_is(qf_programs[p].name, "buster-cxx");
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

// The facts of a change: what it touches, and for each of that the profile that the rules ask for. Somebody who has looked at the code knows more
// than its paths, so each of these lines gives way to the manager's own.
static void qf_changed(QfWorld* world, const char* number, const char* head, const QfChange* change, bool map)
{
    const QpLine* const theirs = qf_theirs(world, QP_CHANGED, number, head, NULL);
    const char* const programs = theirs == NULL ? change->programs : qp_is(theirs->fields[3], "-") ? "" : theirs->fields[3];
    const bool builds = theirs == NULL ? change->builds != NULL || map : qp_is(theirs->fields[4], "builds");
    if (theirs == NULL)
    {
        const char* const why = change->builds != NULL ? change->builds : map ? "restructure.map changes" : NULL;
        char* const shown = programs[0] != 0 || builds ? qp_text("%u of its %u files are sources of timed programs%s%s", change->sources, change->files, why != NULL ? "; " : "", why != NULL ? why : "")
                                                       : qp_text("none of its %u files is a source of a timed program", change->files);
        qf_fact(world, "changed\t%s\t%s\t%s\t%s\tpaths\t%s", number, head, programs[0] != 0 ? programs : "-", builds ? "builds" : "-", shown);
    }
    for (uint32_t p = 0; p < 4u; p += 1)
    {
        const char* const name = qf_programs[p].name;
        const bool wide = change->text || change->lines > BUSTER_QF_LARGE;
        const bool corpora = qp_is(name, "buster-cc") || qp_is(name, "buster-opt");
        if (qp_listed(programs, name) && corpora)
        {
            qf_measure(world, number, head, name, qp_text("%s\t%s, %u changed lines", wide ? "text" : "default", change->text ? "the lexer or the preprocessor" : wide ? "a large change" : "neither the lexer nor the preprocessor", change->lines));
        }
        else if (qp_listed(programs, name))
        {
            qf_measure(world, number, head, name, qp_is(name, "buster-cxx") && !change->cxx ? "shared-code\tbuster-cc has all of it" : "full\t-");
        }
    }
    if (qp_listed(programs, "buster-opt"))
    {
        qf_measure(world, number, head, "runtime", change->optimizer ? "full\t-" : "shared-code\tbuster-cc has all of it");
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
            qf_changed(world, pull->number, pull->head, &change, pull->map);
        }
    }
}

// --- How the heads merge ---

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
        qf_fact(world, "merge\t%s\t%s\t%s\t%s", pull->number, pull->head, world->listing.main, pull->clean ? "clean" : "conflict");
    }
    // Those that may go in, with each other and with the entries. The others wait for something else anyway.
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

// The lines of a head that changes restructure.map, against the tree that its merge gives now.
static void qf_measured(QfWorld* world)
{
    for (uint32_t i = 0; i < world->pull_count; i += 1)
    {
        const QfPull* const pull = &world->pulls[i];
        if (pull->map && pull->clean)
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
    char* program;
    char base[41];
    char head[41];
    char* rows;
    char* results; // the facts, one a line
    uint32_t placements;
    uint32_t copies;
    uint32_t again; // cells that were timed again
    uint32_t first; // and that had to be
    bool end;
    bool broken; // it contradicts itself
    bool failed; // its own control
};

// The builds by the names that their report prints, in the order of bench_times.c.
static const char* const qf_builds[][2] = {
    { "release", "Clean, Release" },
    { "develop", "Clean, Develop" },
    { "base", "A declaration in the shared header" },
    { "arena", "A declaration beside the arena's" },
    { "import", "A function of the linker" },
    { "lower", "A function of the C compiler" },
};

static void qf_result(QfReport* report, const char* row, const char* verdict, const char* ratio)
{
    report->broken = report->broken || qp_listed(report->rows, row) || !qp_word(verdict, "within|over|slower|undecided|open|fault") || qp_ratio(ratio) == 0u;
    report->rows = qp_text("%s%s%s", report->rows, report->rows[0] != 0 ? "," : "", row);
    report->results = qp_text("%sresult\t%s\t%s\t%s\t%s\n", report->results, report->id, row, verdict, ratio);
}

// The two results of a build, from its row of the table: `| NAME | s | s | +R% (+LOW to +HIGH) | s | s | +R% (+LOW to +HIGH) | rounds | verdict |`.
static bool qf_build(QfReport* report, const char* table, const char* name, const char* title, const char* verdict)
{
    const char* const row = strstr(table, qp_text("\n| %s |", title));
    bool read = row != NULL;
    double low[2] = { 0.0 };
    double high[2] = { 0.0 };
    const char* at = row;
    for (uint32_t i = 0; read && i < 2u; i += 1)
    {
        at = strstr(at + 1, "% (");
        read = at != NULL && at < strchr(row + 1, '\n') && sscanf(at, "%% (%lf to %lf)", &low[i], &high[i]) == 2;
    }
    const uint32_t worse = high[0] >= high[1] ? 0u : 1u;
    for (uint32_t i = 0; read && i < 2u; i += 1)
    {
        // The table rounds, so a report that says more than its numbers do is believed for the worse of the two.
        const char* word = high[i] <= 1.0 ? "within" : low[i] > 1.0 ? "slower" : "undecided";
        word = qp_is(verdict, "open") && i == 0u ? "open" : qp_is(verdict, "within") || (qp_is(verdict, "open") && i == 1u) ? "within" : i == worse ? verdict : word;
        qf_result(report, qp_text("%s-%s", name, i == 0u ? "wall" : "cpu"), word, qp_text("%.4f", 1.0 + high[i] / 100.0));
    }
    return read;
}

// Reads one report of `wf_bench`, from its first line to the next report's.
static QfReport qf_read_report(const char* text)
{
    static const char* const kinds[] = { "(`wf_bench --sweep`, `", "(`wf_bench --linker`, `", "(`wf_bench --build-times`, `" };
    QfReport report = { .rows = qp_text("%s", ""), .results = qp_text("%s", ""), .program = "", .id = "" };
    uint32_t kind = 0u;
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(kinds); i += 1)
    {
        const char* const at = memmem(text, strcspn(text, "\n"), kinds[i], strlen(kinds[i]));
        if (at != NULL)
        {
            const char* const id = at + strlen(kinds[i]);
            kind = i;
            report.id = qp_text("%.*s", (int)strspn(id, "0123456789abcdef"), id);
        }
    }
    const char* const line = qp_text("%.*s", (int)strcspn(text, "\n"), text);
    const char* const copies = strstr(line, " fresh copies a build");
    const char* digits = copies;
    while (digits != NULL && digits > line && isdigit((unsigned char)digits[-1]))
    {
        digits -= 1;
    }
    report.copies = kind == 0u && copies != NULL ? (uint32_t)strtoul(digits, NULL, 10) : kind == 1u && strstr(line, "A round has both builds twice") != NULL ? 2u : kind == 2u && strstr(line, "rounds of two builds each") != NULL ? 2u : 0u;
    report.program = kind == 2u ? "builds" : kind == 1u ? "buster-ld" : "";
    report.placements = kind == 2u ? 1u : 0u;
    report.broken = !qp_field(report.id, "id");
    for (const char* at = strstr(text, " (first "); at != NULL; at = strstr(at + 1, " (first "))
    {
        report.first += 1u;
    }
    const char* const again = strstr(text, "\nTimed again with twice the copies:\n");
    for (const char* at = again != NULL ? strstr(again, " at p") : NULL; at != NULL; at = strstr(at + 1, " at p"))
    {
        report.again += 1u;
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
        if (count >= 3u && (qp_is(words[1], "base") || qp_is(words[1], "head")))
        {
            char* const side = qp_is(words[1], "base") ? report.base : report.head;
            report.broken = report.broken || !qc_sha(words[2]) || (side[0] != 0 && !qp_is(side, words[2]));
            qc_format(side, 41u, "%.40s", words[2]);
        }
        else if (count >= 5u && qp_is(words[1], "program") && qp_is(words[2], "head"))
        {
            report.placements += kind == 2u || strncmp(words[3], "buster-ldc+", 11u) == 0 ? 0u : 1u;
        }
        else if (count >= 6u && qp_is(words[1], "result") && qp_is(words[2], "speed"))
        {
            report.broken = report.broken || kind == 2u || (report.program[0] != 0 && !qp_is(report.program, words[3])) || !qp_word(words[3], BUSTER_QP_PROGRAMS);
            report.program = words[3];
            qf_result(&report, words[4], words[5], count >= 7u ? words[6] : "-");
        }
        else if (count >= 5u && qp_is(words[1], "result") && qp_is(words[2], "times") && kind == 2u)
        {
            bool read = false;
            for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_builds); i += 1)
            {
                read = read || (qp_is(words[3], qf_builds[i][0]) && qf_build(&report, text, qf_builds[i][0], qf_builds[i][1], words[4]));
            }
            report.broken = report.broken || !read;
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
    report.broken = report.broken || report.base[0] == 0 || report.head[0] == 0 || report.rows[0] == 0 || report.placements == 0u || report.copies == 0u;
    return report;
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

// Writes down the comparison of a report, if it is of an open head or the manager's `same` names it.
static void qf_comparison(QfWorld* world, const QfReport* report, const char* path, char** seen)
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
    const char* const state = report->failed ? "void" : report->end ? "finished" : "unfinished";
    char* const facts = qp_text("%s\t%s\t%s\t%s\t%s\t%u\t%u\t%u/%u\t%s", report->id, report->program, report->head, report->base, state, report->placements, report->copies, report->again, report->first, report->rows);
    if (wanted && report->broken)
    {
        qf_note(world, "%s has a report for %.10s that isn't whole or contradicts itself, so it doesn't count", path, report->head);
    }
    else if (wanted && strstr(*seen, qp_text("\n%s\n%s", facts, report->results)) == NULL)
    {
        // One comparison in two files is one, if both say the same. Its end is when it was published, by the last commit that has touched the
        // file. GitHub is asked for that, since the fetched history is one commit deep.
        *seen = qp_text("%s%s\n%s\n", *seen, facts, report->results);
        QfRequest when = { .path = qp_text("repos/buster14a/buster-performance/commits?sha=main&path=%s&per_page=1&page=1", path), .log = true };
        qf_ask(&when, 1u);
        PerfJson json = { 0 };
        const bool read = perf_json_parse(&json, (PerfBytes){ .data = (const unsigned char*)when.text, .size = strlen(when.text) }) && json.nodes[0].kind == PERF_JSON_ARRAY && qf_items(&json, 0) == 1u;
        const char* const published = read ? qf_member(&json, 1u, "commit.committer.date") : "";
        if (qp_time(published) == 0)
        {
            qf_fatal("GitHub doesn't say when %s was published", path);
        }
        qf_fact(world, "comparison\t%s\t%s\t%s\n%.*s", facts, published, path, (int)strlen(report->results) - 1, report->results);
    }
}

// Reads the reports of those records on the records' main.
static void qf_records(QfWorld* world, const char* names)
{
    const char* const given = getenv("QUEUE_FACTS_RECORDS");
    char* const remote = given != NULL && given[0] != 0 ? (char*)given : BUSTER_QF_RECORDS;
    char* const store = qp_text("%s/records.git", qc_work);
    char* const list = qp_text("%s/blobs", qc_work);
    // The names of all files first, and then the text of those that can be reports, in one go.
    char* create[] = { "git", "init", "--quiet", "--bare", "--template=", store, NULL };
    char* fetch[] = { "git", "--git-dir", store, "-c", "gc.auto=0", "-c", "maintenance.auto=false", "fetch", "--quiet", "--no-tags", "--no-write-fetch-head", "--filter=blob:none", "--depth=1", remote, "+refs/heads/main:refs/records", NULL };
    if (qc_run(create, NULL, NULL, true, true) != 0 || qc_run(fetch, NULL, NULL, false, true) != 0)
    {
        qf_fatal("cannot fetch the records of buster-performance");
    }
    QfCommand* trees = NULL;
    uint32_t tree_count = 0u;
    char* rest = qp_text("%s", names + 1);
    while (rest != NULL && rest[0] != 0)
    {
        trees = qp_grow(trees, tree_count + 1u, sizeof(*trees));
        trees[tree_count] = (QfCommand){ .arguments = { "git", "--git-dir", store, "ls-tree", "-r", "-z", "refs/records", "--", qp_text(BUSTER_QF_RECORD_PATH "%s/", strsep(&rest, "\n")) }, .closed = true };
        tree_count += 1u;
    }
    qf_run(trees, tree_count, qf_cores());
    char** paths = NULL;
    uint32_t count = 0u;
    FILE* const file = fopen(list, "w");
    bool right = file != NULL;
    for (uint32_t i = 0; right && i < tree_count; i += 1)
    {
        right = trees[i].status == 0;
        // `MODE blob NAME TAB PATH`, each with a zero byte behind it
        for (const char* at = trees[i].output; right && at < trees[i].output + trees[i].length; at += strlen(at) + 1u)
        {
            const char* const tab = strchr(at, '\t');
            const bool blob = strncmp(at, "100", 3u) == 0 && strncmp(at + 6, " blob ", 6u) == 0 && tab == at + 52;
            if (blob && strpbrk(tab + 1, "\n\t ") == NULL && (qf_ends(at, ".txt") || qf_ends(at, ".md") || qf_ends(at, ".report")))
            {
                paths = qp_grow(paths, count + 1u, sizeof(*paths));
                paths[count] = qp_text("%s", tab + 1);
                count += 1u;
                right = fprintf(file, "%.40s\n", at + 12) == 41;
            }
        }
    }
    if (file == NULL || fclose(file) != 0 || !right)
    {
        qf_fatal("cannot list the records of buster-performance");
    }
    QfCommand texts[] = {
        { .arguments = { "git", "--git-dir", store, "-c", "gc.auto=0", "-c", "maintenance.auto=false", "-c", "fetch.negotiationAlgorithm=noop", "fetch", "--quiet", "--no-tags", "--no-write-fetch-head", "--recurse-submodules=no", "--filter=blob:none", "--stdin", remote }, .input = list },
        { .arguments = { "git", "--git-dir", store, "cat-file", "--batch" }, .input = list },
    };
    for (uint32_t i = 0; count != 0u && i < BUSTER_QP_COUNT(texts); i += 1)
    {
        qf_run(&texts[i], 1u, 1u);
        if (texts[i].status != 0)
        {
            qf_fatal("cannot read the records of buster-performance");
        }
    }
    char* seen = qp_text("\n");
    const char* at = texts[1].output;
    for (uint32_t i = 0; i < count; i += 1)
    {
        // `NAME blob SIZE`, the text, and a line end
        char* end = NULL;
        const size_t left = texts[1].length - (size_t)(at - texts[1].output);
        const size_t size = left > 46u && strncmp(at + 40, " blob ", 6u) == 0 ? strtoul(at + 46, &end, 10) : 0u;
        if (end == NULL || *end != '\n' || size + 1u > left - (size_t)(end + 1 - at))
        {
            qf_fatal("a file of the records isn't what Git says");
        }
        char* const text = qp_text("%.*s", (int)(size <= BUSTER_QF_REPORT ? size : 0u), end + 1);
        at = end + 1 + size + 1u;
        for (const char* one = qf_next_report(text); one != NULL;)
        {
            const char* const next = qf_next_report(one + strcspn(one, "\n"));
            const QfReport report = qf_read_report(qp_text("%.*s", next != NULL ? (int)(next - one) : (int)strlen(one), one));
            qf_comparison(world, &report, paths[i], &seen);
            one = next;
        }
    }
}

// --- The file ---

// What the manager says itself: facts of the kinds that nobody can read anywhere, in the planner's own form.
static QpLines qf_said_lines(const char* path)
{
    static const QpFact kinds[] = { QP_RESOLVED, QP_CHANGED, QP_MEASURE, QP_COMPARISON, QP_RESULT, QP_SAME, QP_DEPENDS, QP_ALTERNATIVE, QP_RETRY, QP_TASK };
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
            }
        }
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
        qf_changes(world);
        qf_merges(world);
        qf_measured(world);
        qf_landed(world, record);
        for (uint32_t i = 0; i < world->pull_count; i += 1)
        {
            const QfPull* const pull = &world->pulls[i];
            qf_links(&records, pull->body);
            qf_fact(world, "pr\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%u", pull->number, pull->head, pull->base, pull->target, pull->draft ? "draft" : "open", pull->map ? "map" : "-", pull->author, pull->exits);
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
        world = (QfWorld){ .lines = qp_text("%s", ""), .notes = qp_text("%s", ""), .said = &said, .remote = remote };
        settled = qf_read(&world, &record, &when);
    }
    if (!settled)
    {
        qf_fatal("main or the queue kept changing, or couldn't be read. Run it again");
    }
    for (uint32_t i = 0; i < said.count; i += 1)
    {
        qf_fact(&world, "%s", said.items[i].text);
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
    printf("# Collected by queue-facts. docs/commands/ci.md, \"Collecting the facts\", says where each line is from.\n%s%s", world.notes, facts);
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
    char map[64];
    char* moved[] = { "git", "--git-dir", qc_store, "diff", "--name-only", common, commits[1], "--", "src/buster/tools/ci/restructure.map", NULL };
    qc_line(moved, true, map, sizeof(map));
    qf_changed(&world, "0", commits[1], &change, map[0] != 0);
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
