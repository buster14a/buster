// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Whether a pull request's head conflicts with a change in the merge queue, before it lands (#6513):
//
//   queue-conflicts [--quiet] PR              against main and the queue as they are now
//   queue-conflicts --local                   committed HEAD against main and the queue, before a PR
//   queue-conflicts --at MAIN HEAD PEER...    offline, for commits this checkout has: PEER is each queued head, in order
//   queue-conflicts --compare MAIN POSTED LOCAL    would pushing LOCAL change the tree merged into MAIN?
//   queue-conflicts --self-test
//
// Exit status: 0 no conflict (equal trees for --compare), 1 a conflict, 2 a wrong command, 3 unknown, 4 different trees.
// It is advice for a person: it takes nothing
// out of the queue, changes no branch, cancels nothing, and a clean answer doesn't replace the queue's own candidate.
//
// Git's own merge engine decides, never a file name in both changes. It runs in a temporary bare repository, which has
// no work tree, no hooks and none of the person's configuration, so no file of a pull request is checked out or run.
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_QC_COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define BUSTER_QC_REPOSITORY "buster14a/buster"
#define BUSTER_QC_QUEUE "refs/heads/gh-readonly-queue/main/pr-"
#define BUSTER_QC_ENTRIES 64
#define BUSTER_QC_ARGUMENTS 96
#define BUSTER_QC_TRIES 3
#define BUSTER_QC_PATHS_SHOWN 8

typedef enum QcStatus QcStatus;
enum QcStatus
{
    QC_CLEAR = 0,
    QC_CONFLICT = 1,
    QC_USAGE = 2,
    QC_UNKNOWN = 3,
    QC_DIFFERENT = 4,
};

// One queued change: its pull request's number, 0 in a replay, the queue's candidate, and the head it merges.
typedef struct QcEntry QcEntry;
struct QcEntry
{
    unsigned long number;
    char candidate[41];
    char before[41];
    char head[41];
};

typedef struct QcSnapshot QcSnapshot;
struct QcSnapshot
{
    char main[41];
    char head[41];
    QcEntry entries[BUSTER_QC_ENTRIES];
    uint32_t count;
    // Queue references that don't stand on main: left over from a queue that is gone.
    uint32_t leftover;
};

typedef struct QcMerge QcMerge;
struct QcMerge
{
    QcStatus status;
    char tree[41];
    // The conflicting paths, each ending in a zero byte, and an empty one at the end.
    char* paths;
};

static char qc_work[PATH_MAX];
static char qc_store[PATH_MAX];

static void qc_fatal(QcStatus status, const char* format, ...) __attribute__((format(printf, 2, 3), noreturn));

static void qc_fatal(QcStatus status, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("queue-conflicts: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(status);
}

static void* qc_allocate(size_t size)
{
    void* memory = calloc(1, size);
    if (memory == NULL)
    {
        qc_fatal(QC_UNKNOWN, "out of memory");
    }
    return memory;
}

static void qc_format(char* output, size_t capacity, const char* format, ...) __attribute__((format(printf, 3, 4)));

static void qc_format(char* output, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int length = vsnprintf(output, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        qc_fatal(QC_UNKNOWN, "a path or name is too long");
    }
}

static bool qc_sha(const char* text)
{
    return strspn(text, "0123456789abcdef") == 40 && text[40] == 0;
}

// Runs one program without a shell. Its output is `*output`, with a zero byte after it, and its status the result, 255
// where it didn't start or was killed. `closed`: with no configuration but the temporary repository's own, so that a
// person's merge drivers and filters, which are programs, never see a pull request's content.
static int qc_run(char* const* arguments, char** output, size_t* length, bool closed, bool quiet)
{
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0)
    {
        qc_fatal(QC_UNKNOWN, "cannot make a pipe");
    }
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        dup2(null, 0);
        dup2(ends[1], 1);
        if (quiet)
        {
            dup2(null, 2);
        }
        setenv("GIT_TERMINAL_PROMPT", "0", 1);
        setenv("LC_ALL", "C", 1);
        if (closed)
        {
            setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
            setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
            setenv("GIT_ATTR_NOSYSTEM", "1", 1);
            unsetenv("GIT_CONFIG_COUNT");
            unsetenv("GIT_CONFIG_PARAMETERS");
        }
        static const char* const identity[] = { "GIT_AUTHOR_NAME", "GIT_COMMITTER_NAME", "GIT_AUTHOR_EMAIL", "GIT_COMMITTER_EMAIL", "GIT_AUTHOR_DATE", "GIT_COMMITTER_DATE" };
        for (size_t i = 0; closed && i < BUSTER_QC_COUNT(identity); i += 1)
        {
            setenv(identity[i], i < 2 ? "queue-conflicts" : i < 4 ? "queue-conflicts@invalid" : "1000000000 +0000", 1);
        }
        execvp(arguments[0], arguments);
        _exit(127);
    }
    close(ends[1]);
    size_t capacity = 1 << 14;
    size_t used = 0;
    char* data = qc_allocate(capacity);
    ssize_t got = 0;
    while (child > 0 && ((got = read(ends[0], data + used, capacity - used - 1)) > 0 || (got < 0 && errno == EINTR)))
    {
        used += got > 0 ? (size_t)got : 0;
        if (capacity - used < 2)
        {
            char* larger = qc_allocate(capacity * 2);
            memcpy(larger, data, used);
            free(data);
            data = larger;
            capacity *= 2;
        }
    }
    close(ends[0]);
    data[used] = 0;
    int status = 0;
    while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR)
    {
    }
    if (output != NULL)
    {
        *output = data;
    }
    else
    {
        free(data);
    }
    if (length != NULL)
    {
        *length = used;
    }
    return child > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

static void qc_clean(void)
{
    if (qc_work[0] != 0)
    {
        char* arguments[] = { "rm", "-rf", "--", qc_work, NULL };
        (void)qc_run(arguments, NULL, NULL, false, true);
    }
}

// The first line of a command's output, or an empty one where it failed.
static void qc_line(char* const* arguments, bool closed, char* output, size_t capacity)
{
    char* text = NULL;
    const bool ok = qc_run(arguments, &text, NULL, closed, true) == 0;
    text[strcspn(text, "\n")] = 0;
    qc_format(output, capacity, "%s", ok ? text : "");
    free(text);
}

// A temporary bare repository that reads this checkout's objects in place, unless the checkout itself lacks some: a
// shallow or partial clone's merge bases would be wrong or missing, so everything is fetched then.
static void qc_open_store(void)
{
    const char* parent = getenv("TMPDIR");
    qc_format(qc_work, sizeof(qc_work), "%s/queue-conflicts.XXXXXX", parent != NULL && parent[0] != 0 ? parent : "/tmp");
    if (mkdtemp(qc_work) == NULL)
    {
        qc_work[0] = 0;
        qc_fatal(QC_UNKNOWN, "cannot make a temporary directory");
    }
    atexit(qc_clean);
    qc_format(qc_store, sizeof(qc_store), "%s/store.git", qc_work);
    char* create[] = { "git", "init", "--quiet", "--bare", "--template=", qc_store, NULL };
    if (qc_run(create, NULL, NULL, true, false) != 0)
    {
        qc_fatal(QC_UNKNOWN, "cannot make a temporary repository");
    }
    char shallow[16];
    char partial[256];
    char objects[PATH_MAX];
    char* ask_shallow[] = { "git", "rev-parse", "--is-shallow-repository", NULL };
    char* ask_partial[] = { "git", "config", "--get-regexp", "^(remote\\..*\\.promisor|extensions\\.partialclone)$", NULL };
    char* ask_objects[] = { "git", "rev-parse", "--path-format=absolute", "--git-path", "objects", NULL };
    qc_line(ask_shallow, false, shallow, sizeof(shallow));
    qc_line(ask_partial, false, partial, sizeof(partial));
    qc_line(ask_objects, false, objects, sizeof(objects));
    if (strcmp(shallow, "false") == 0 && partial[0] == 0 && objects[0] == '/')
    {
        char alternates[PATH_MAX];
        qc_format(alternates, sizeof(alternates), "%s/objects/info/alternates", qc_store);
        FILE* file = fopen(alternates, "wb");
        const bool written = file != NULL && fprintf(file, "%s\n", objects) > 0;
        if (file == NULL || fclose(file) != 0 || !written)
        {
            qc_fatal(QC_UNKNOWN, "cannot use this checkout's objects");
        }
    }
}

// Merges two commits in memory and in the temporary repository's objects. Git merges
// nothing without a common ancestor or without an object that it needs, and the answer is unknown.
static QcMerge qc_merge(const char* ours, const char* theirs)
{
    QcMerge merge = { .status = QC_UNKNOWN };
    char* arguments[] = { "git", "--git-dir", qc_store, "merge-tree", "--write-tree", "--name-only", "--no-messages", "-z", (char*)ours, (char*)theirs, NULL };
    char* output = NULL;
    size_t length = 0;
    const int status = qc_run(arguments, &output, &length, true, true);
    if ((status == 0 || status == 1) && length > 40 && output[40] == 0 && qc_sha(output))
    {
        merge.status = status == 0 ? QC_CLEAR : QC_CONFLICT;
        memcpy(merge.tree, output, 41);
        merge.paths = qc_allocate(length - 41 + 2);
        memcpy(merge.paths, output + 41, length - 41);
    }
    free(output);
    return merge;
}

// `ours` with `theirs` merged into it, as a commit of the temporary repository; empty where they don't merge, which the
// result says why.
static QcStatus qc_merged(const char* ours, const char* theirs, char* commit)
{
    QcMerge merge = qc_merge(ours, theirs);
    commit[0] = 0;
    if (merge.status == QC_CLEAR)
    {
        char* arguments[] = { "git", "--git-dir", qc_store, "commit-tree", merge.tree, "-p", (char*)ours, "-p", (char*)theirs, "-m", "queue", NULL };
        qc_line(arguments, true, commit, 41);
        merge.status = qc_sha(commit) ? QC_CLEAR : QC_UNKNOWN;
        commit[0] = merge.status == QC_CLEAR ? commit[0] : 0;
    }
    free(merge.paths);
    return merge.status;
}

// --- The answer ---

typedef struct QcReport QcReport;
struct QcReport
{
    char* text;
    size_t length;
    FILE* file;
};

static bool qc_under(const char* path, const char* const* roots, size_t count)
{
    bool under = false;
    for (size_t i = 0; i < count; i += 1)
    {
        under = under || strncmp(path, roots[i], strlen(roots[i])) == 0;
    }
    return under;
}

// The conflict's paths, and which measurements of this head they put in question: the source that lands isn't the one
// that was measured. Which of them the change needs is the guides' to say.
static void qc_explain(FILE* file, const char* paths)
{
    static const char* const compiler[] = { "src/buster/compiler/", "src/buster/app/" };
    static const char* const linker[] = { "src/buster/linker/" };
    static const char* const tests[] = { "src/tests/", "src/samples/", "src/buster/tools/" };
    uint32_t count = 0;
    bool compiles = false;
    bool links = false;
    fprintf(file, "  paths:");
    for (const char* path = paths; *path != 0; path += strlen(path) + 1)
    {
        const bool source = strncmp(path, "src/buster/", 11) == 0 && !qc_under(path, tests, BUSTER_QC_COUNT(tests));
        const bool only_linker = qc_under(path, linker, BUSTER_QC_COUNT(linker));
        const bool only_compiler = qc_under(path, compiler, BUSTER_QC_COUNT(compiler));
        compiles = compiles || (source && !only_linker);
        links = links || (source && !only_compiler);
        if (count < BUSTER_QC_PATHS_SHOWN)
        {
            fputs(count == 0 ? " " : ", ", file);
            for (const char* c = path; *c != 0; c += 1)
            {
                fputc((unsigned char)*c < 0x20 || *c == 0x7f ? '?' : *c, file);
            }
        }
        count += 1;
    }
    if (count > BUSTER_QC_PATHS_SHOWN)
    {
        fprintf(file, " and %u more", count - BUSTER_QC_PATHS_SHOWN);
    }
    fprintf(file, "\n  measurements of this head that the resolved source may need again: %s%s%s\n", compiles ? "wf_bench --sweep" : "", compiles && links ? ", " : "", links ? "wf_bench --linker" : compiles ? "" : "none by these paths");
}

static void qc_name(FILE* file, const QcEntry* entry)
{
    if (entry->number != 0)
    {
        fprintf(file, "#%lu", entry->number);
    }
    else
    {
        fprintf(file, "%.12s", entry->head);
    }
}

// `head` against main, then against each queued change by itself on main, then against the queue up to it. By itself
// first: the conflict then stands even if a change before it fails and leaves the queue.
static QcStatus qc_compare(const QcSnapshot* snapshot, FILE* file, char* key, size_t key_capacity)
{
    QcStatus status = QC_CLEAR;
    QcMerge main = qc_merge(snapshot->main, snapshot->head);
    qc_format(key, key_capacity, "%s", snapshot->head);
    if (main.status == QC_CONFLICT)
    {
        // Every later conflict would only repeat this one.
        fprintf(file, "conflicts with main (%.12s) already, whatever the queue does\n", snapshot->main);
        qc_explain(file, main.paths);
        qc_format(key + strlen(key), key_capacity - strlen(key), " main");
        status = QC_CONFLICT;
    }
    else if (main.status == QC_UNKNOWN)
    {
        fprintf(file, "unknown: %.12s and main (%.12s) have no common history here\n", snapshot->head, snapshot->main);
        status = QC_UNKNOWN;
    }
    char queue[41];
    qc_format(queue, sizeof(queue), "%s", snapshot->main);
    bool shown = false;
    for (uint32_t i = 0; main.status == QC_CLEAR && i < snapshot->count; i += 1)
    {
        const QcEntry* entry = &snapshot->entries[i];
        char alone[41];
        char next[41];
        const QcStatus to_main = qc_merged(snapshot->main, entry->head, alone);
        const QcStatus to_queue = qc_merged(queue, entry->head, next);
        // One that needs a change before it has no merge with main alone, and one that conflicts with the queue before
        // it has none with that: GitHub drops it, and the queue goes on without it.
        QcMerge by_itself = alone[0] != 0 ? qc_merge(alone, snapshot->head) : (QcMerge){ .status = QC_CLEAR };
        QcMerge together = next[0] != 0 ? qc_merge(next, snapshot->head) : (QcMerge){ .status = QC_CLEAR };
        const bool conflict = by_itself.status == QC_CONFLICT || (together.status == QC_CONFLICT && !shown);
        if (to_main == QC_UNKNOWN || to_queue == QC_UNKNOWN || by_itself.status == QC_UNKNOWN || together.status == QC_UNKNOWN)
        {
            fprintf(file, "unknown for ");
            qc_name(file, entry);
            fprintf(file, ", %u of %u in the queue: its history can't be read here\n", i + 1, snapshot->count);
            status = status == QC_CLEAR ? QC_UNKNOWN : status;
        }
        else if (alone[0] == 0 && next[0] == 0)
        {
            fprintf(file, "  ");
            qc_name(file, entry);
            fprintf(file, ", %u of %u in the queue, conflicts with main or the queue itself, so it can't land and doesn't count\n", i + 1, snapshot->count);
        }
        else if (conflict)
        {
            fprintf(file, "conflicts with ");
            qc_name(file, entry);
            fprintf(file, ", %u of %u in the queue, which lands first%s\n", i + 1, snapshot->count, by_itself.status == QC_CONFLICT ? "" : ", together with a change before it");
            qc_explain(file, by_itself.status == QC_CONFLICT ? by_itself.paths : together.paths);
            qc_format(key + strlen(key), key_capacity - strlen(key), " %s", entry->head);
            status = QC_CONFLICT;
        }
        // The queue so far stays in conflict with every later change behind it: said once.
        shown = shown || conflict;
        if (next[0] != 0)
        {
            qc_format(queue, sizeof(queue), "%s", next);
        }
        free(by_itself.paths);
        free(together.paths);
    }
    free(main.paths);
    return status;
}

// --- The queue as it is now ---

// With no pull ref, resolve this checkout's HEAD each time we read the queue. The second
// reading catches local commits made during the check as well as a moving main or queue.
static bool qc_list(const char* remote, const char* pull, QcSnapshot* snapshot)
{
    char* arguments[] = { "git", "ls-remote", (char*)remote, "refs/heads/main", BUSTER_QC_QUEUE "*", (char*)pull, NULL };
    char* output = NULL;
    const bool listed = qc_run(arguments, &output, NULL, false, false) == 0;
    *snapshot = (QcSnapshot){ 0 };
    bool valid = listed;
    char* save = NULL;
    for (char* line = strtok_r(output, "\n", &save); valid && line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        char* name = strchr(line, '\t');
        valid = name != NULL;
        if (valid)
        {
            *name = 0;
            name += 1;
            valid = qc_sha(line);
        }
        if (valid && strcmp(name, "refs/heads/main") == 0)
        {
            memcpy(snapshot->main, line, 41);
        }
        else if (valid && pull != NULL && strcmp(name, pull) == 0)
        {
            memcpy(snapshot->head, line, 41);
        }
        else if (valid && strncmp(name, BUSTER_QC_QUEUE, strlen(BUSTER_QC_QUEUE)) == 0)
        {
            char* end = NULL;
            QcEntry* entry = &snapshot->entries[snapshot->count];
            valid = snapshot->count < BUSTER_QC_ENTRIES;
            if (valid)
            {
                entry->number = strtoul(name + strlen(BUSTER_QC_QUEUE), &end, 10);
                valid = entry->number != 0 && *end == '-' && qc_sha(end + 1);
                memcpy(entry->candidate, line, 41);
                snapshot->count += valid;
            }
        }
    }
    free(output);
    if (valid && pull == NULL)
    {
        char* head[] = { "git", "rev-parse", "--verify", "--quiet", "HEAD^{commit}", NULL };
        qc_line(head, false, snapshot->head, sizeof(snapshot->head));
        valid = qc_sha(snapshot->head);
    }
    return valid && snapshot->main[0] != 0 && snapshot->head[0] != 0;
}

static bool qc_same_listing(const QcSnapshot* left, const QcSnapshot* right)
{
    bool same = strcmp(left->main, right->main) == 0 && strcmp(left->head, right->head) == 0 && left->count == right->count;
    for (uint32_t i = 0; same && i < left->count; i += 1)
    {
        same = left->entries[i].number == right->entries[i].number && strcmp(left->entries[i].candidate, right->entries[i].candidate) == 0;
    }
    return same;
}

// The listed commits, by their names: false where one has gone or moved since.
static bool qc_fetch(const char* remote, const char* pull, const QcSnapshot* listing)
{
    char names[BUSTER_QC_ENTRIES + 2][160];
    char* arguments[BUSTER_QC_ARGUMENTS] = { "git", "--git-dir", qc_store, "-c", "core.hooksPath=/dev/null", "-c", "gc.auto=0", "fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--no-write-fetch-head", (char*)remote };
    size_t count = 13;
    qc_format(names[0], sizeof(names[0]), "+refs/heads/main:refs/seen/main");
    arguments[count] = names[0];
    count += 1;
    if (pull != NULL)
    {
        qc_format(names[1], sizeof(names[1]), "+%s:refs/seen/head", pull);
        arguments[count] = names[1];
        count += 1;
    }
    // A queue reference's name ends in the base that it was made for, which isn't kept: its commit is asked for instead.
    for (uint32_t i = 0; i < listing->count; i += 1)
    {
        qc_format(names[i + 2], sizeof(names[i + 2]), "+%s:refs/seen/%u", listing->entries[i].candidate, i);
        arguments[count] = names[i + 2];
        count += 1;
    }
    arguments[count] = NULL;
    bool fetched = qc_run(arguments, NULL, NULL, false, true) == 0;
    for (uint32_t i = 0; fetched && i < (pull == NULL ? 1u : 2u); i += 1)
    {
        char seen[64];
        char* ask[] = { "git", "--git-dir", qc_store, "rev-parse", "--verify", i == 0 ? "refs/seen/main" : "refs/seen/head", NULL };
        qc_line(ask, true, seen, sizeof(seen));
        fetched = strcmp(seen, i == 0 ? listing->main : listing->head) == 0;
    }
    return fetched;
}

// The candidates that stand on main, in the queue's order: each is a merge of the one before it, or main, and its pull
// request's head. `own`: this pull request's own candidate ends the list, as those behind it land later.
static bool qc_order(const QcSnapshot* listing, unsigned long own, QcSnapshot* queue)
{
    QcSnapshot all = *listing;
    bool valid = true;
    for (uint32_t i = 0; valid && i < all.count; i += 1)
    {
        QcEntry* entry = &all.entries[i];
        char parents[256];
        char* ask[] = { "git", "--git-dir", qc_store, "show", "--no-patch", "--format=%P", entry->candidate, NULL };
        qc_line(ask, true, parents, sizeof(parents));
        valid = strlen(parents) == 81 && parents[40] == ' ';
        if (valid)
        {
            parents[40] = 0;
            memcpy(entry->before, parents, 41);
            memcpy(entry->head, parents + 41, 41);
            valid = qc_sha(entry->before) && qc_sha(entry->head);
        }
    }
    *queue = all;
    queue->count = 0;
    char tip[41];
    memcpy(tip, all.main, 41);
    uint32_t standing = 0;
    bool mine = false;
    for (bool found = true; valid && found;)
    {
        found = false;
        const QcEntry* next = NULL;
        for (uint32_t i = 0; i < all.count; i += 1)
        {
            if (strcmp(all.entries[i].before, tip) == 0)
            {
                // Two candidates on one commit: the queue is being rebuilt.
                valid = valid && next == NULL;
                next = &all.entries[i];
            }
        }
        if (valid && next != NULL)
        {
            standing += 1;
            mine = mine || next->number == own;
            if (!mine)
            {
                queue->entries[queue->count] = *next;
                queue->count += 1;
            }
            memcpy(tip, next->candidate, 41);
            found = standing < all.count;
        }
    }
    queue->leftover = all.count - standing;
    return valid;
}

// The pull request's base branch by the API, or an empty name.
static void qc_base(const char* number, char* base, size_t capacity)
{
    char endpoint[128];
    const char* gh = getenv("QUEUE_CONFLICTS_GH");
    qc_format(endpoint, sizeof(endpoint), "repos/%s/pulls/%s", BUSTER_QC_REPOSITORY, number);
    char* arguments[] = { gh != NULL && gh[0] != 0 ? (char*)gh : "gh", "api", endpoint, "--jq", "select(.state == \"open\") | .base.ref", NULL };
    qc_line(arguments, false, base, capacity);
}

// Whether --quiet has shown this conflict for this head already. The note is this checkout's, under build/.
static bool qc_shown(const char* number, const char* key)
{
    char top[PATH_MAX];
    char directory[PATH_MAX];
    char path[PATH_MAX];
    char* ask[] = { "git", "rev-parse", "--show-toplevel", NULL };
    qc_line(ask, false, top, sizeof(top));
    bool shown = false;
    if (top[0] != 0)
    {
        qc_format(directory, sizeof(directory), "%s/build", top);
        (void)mkdir(directory, 0777);
        qc_format(directory, sizeof(directory), "%s/build/queue-conflicts", top);
        (void)mkdir(directory, 0777);
        qc_format(path, sizeof(path), "%s/%s", directory, number);
        char* before = qc_allocate(strlen(key) + 2);
        FILE* file = fopen(path, "rb");
        if (file != NULL)
        {
            const size_t length = fread(before, 1, strlen(key) + 1, file);
            shown = length == strlen(key) && memcmp(before, key, length) == 0;
            fclose(file);
        }
        free(before);
        file = shown ? NULL : fopen(path, "wb");
        if (file != NULL)
        {
            fputs(key, file);
            fclose(file);
        }
    }
    return shown;
}

static QcStatus qc_now(const char* number, bool quiet)
{
    char ref[64];
    const char* pull = NULL;
    char subject[64] = "local HEAD";
    char base[256] = "main";
    char remote[PATH_MAX];
    char* ask[] = { "git", "remote", "get-url", "origin", NULL };
    qc_line(ask, false, remote, sizeof(remote));
    if (remote[0] == 0)
    {
        qc_fatal(QC_UNKNOWN, "run it in a checkout of %s", BUSTER_QC_REPOSITORY);
    }
    if (number != NULL)
    {
        qc_format(ref, sizeof(ref), "refs/pull/%s/head", number);
        pull = ref;
        qc_format(subject, sizeof(subject), "#%s", number);
        qc_base(number, base, sizeof(base));
        if (base[0] == 0)
        {
            qc_fatal(QC_UNKNOWN, "#%s isn't an open pull request, or GitHub can't be read", number);
        }
    }
    const unsigned long own = number == NULL ? 0ul : strtoul(number, NULL, 10);
    qc_open_store();
    QcStatus status = QC_UNKNOWN;
    bool settled = false;
    for (uint32_t i = 0; i < BUSTER_QC_TRIES && !settled; i += 1)
    {
        // An answer holds for one head, main and queue: whatever moved while it was found starts it again.
        static QcSnapshot listing;
        static QcSnapshot queue;
        static QcSnapshot after;
        const bool ready = qc_list(remote, pull, &listing) && qc_fetch(remote, pull, &listing) && qc_order(&listing, own, &queue);
        if (ready)
        {
            QcReport report = { 0 };
            char key[(BUSTER_QC_ENTRIES + 2) * 41];
            report.file = open_memstream(&report.text, &report.length);
            if (report.file == NULL)
            {
                qc_fatal(QC_UNKNOWN, "out of memory");
            }
            status = qc_compare(&queue, report.file, key, sizeof(key));
            fclose(report.file);
            settled = qc_list(remote, pull, &after) && qc_same_listing(&listing, &after);
            // A clean answer clears the note, so that the same conflict coming back is shown again. An unknown one is
            // always shown, and leaves the note alone.
            const bool silent = settled && quiet && status != QC_UNKNOWN && (qc_shown(number, status == QC_CONFLICT ? key : "") || status == QC_CLEAR);
            if (settled && !silent)
            {
                printf("%s (%.12s) %s%s", subject, listing.head, status == QC_CLEAR ? "merges cleanly with main and the queue\n" : "", report.text);
                printf("  as of main %.12s and %u queued before it%s", listing.main, queue.count, queue.leftover != 0 ? ", with old queue branches ignored" : "");
                printf("%s%s\n", strcmp(base, "main") != 0 ? "; stacked on " : "", strcmp(base, "main") != 0 ? base : "");
            }
            free(report.text);
        }
    }
    if (!settled)
    {
        status = QC_UNKNOWN;
        fprintf(stderr, "queue-conflicts: unknown: main, the queue or %s kept changing, or couldn't be read. Run it again\n", subject);
    }
    return status;
}

// A merge of main into a branch can leave the result on main exactly as it was. Compare the
// two hypothetical merges against one fixed base. Neither conflict trees nor failures count.
static QcStatus qc_compare_push(const char* main, const char* posted, const char* local)
{
    const QcMerge before = qc_merge(main, posted);
    const QcMerge after = qc_merge(main, local);
    QcStatus status = QC_UNKNOWN;
    printf("main %s  posted %s  local %s\n", main, posted, local);
    if (before.status == QC_UNKNOWN || after.status == QC_UNKNOWN)
    {
        puts("Unknown merge result. Check the three commits and their history.");
    }
    else if (before.status == QC_CONFLICT || after.status == QC_CONFLICT)
    {
        status = QC_CONFLICT;
        printf("Conflict with main on %s. Resolve it before comparing trees.\n",
               before.status != QC_CONFLICT ? "the local head" : after.status != QC_CONFLICT ? "the posted head" : "both heads");
    }
    else if (strcmp(before.tree, after.tree) == 0)
    {
        status = QC_CLEAR;
        printf("Same merge tree %s. A refresh alone would restart PR checks.\n", before.tree);
    }
    else
    {
        status = QC_DIFFERENT;
        printf("Different merge trees. Posted gives %s and local gives %s.\n", before.tree, after.tree);
    }
    free(before.paths);
    free(after.paths);
    return status;
}

static QcStatus qc_at(int count, char** commits, bool compare)
{
    static QcSnapshot snapshot;
    qc_open_store();
    for (int i = 0; i < count; i += 1)
    {
        char name[256];
        char commit[64];
        qc_format(name, sizeof(name), "%s^{commit}", commits[i]);
        char* ask[] = { "git", "rev-parse", "--verify", "--quiet", "--end-of-options", name, NULL };
        qc_line(ask, false, commit, sizeof(commit));
        if (!qc_sha(commit) || i >= BUSTER_QC_ENTRIES + 2)
        {
            qc_fatal(QC_UNKNOWN, "this checkout has no commit %s", commits[i]);
        }
        memcpy(i == 0 ? snapshot.main : i == 1 ? snapshot.head : snapshot.entries[i - 2].head, commit, 41);
    }
    snapshot.count = (uint32_t)count - 2;
    char key[(BUSTER_QC_ENTRIES + 2) * 41];
    const QcStatus status = compare ? qc_compare_push(snapshot.main, snapshot.head, snapshot.entries[0].head) : qc_compare(&snapshot, stdout, key, sizeof(key));
    if (!compare && status == QC_CLEAR)
    {
        printf("%.12s merges cleanly with main and the queue\n", snapshot.head);
    }
    return status;
}

// --- The self-test: a small repository as GitHub would have it, read through the same commands ---

static uint32_t qc_checks;
static uint32_t qc_failures;
static char qc_self[PATH_MAX];
static char qc_fixture[PATH_MAX];

// One shell line of the fixture's own, in its working checkout.
static void qc_shell(const char* format, ...) __attribute__((format(printf, 1, 2)));

static void qc_shell(const char* format, ...)
{
    char line[8192];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    char* command[] = { "bash", "-euo", "pipefail", "-c", line, NULL };
    if (qc_run(command, NULL, NULL, false, false) != 0)
    {
        qc_fatal(QC_UNKNOWN, "self-test: failed: %s", line);
    }
}

// The command itself, as a person runs it: its status, and whether its output has `wanted` and lacks `unwanted`.
static void qc_expect(const char* what, const char* arguments, QcStatus status, const char* wanted, const char* unwanted)
{
    char line[PATH_MAX * 2];
    qc_format(line, sizeof(line), "'%s' %s 2>&1", qc_self, arguments);
    char* command[] = { "bash", "-c", line, NULL };
    char* output = NULL;
    const int got = qc_run(command, &output, NULL, false, false);
    const bool right = got == (int)status && strstr(output, wanted) != NULL && (unwanted == NULL || strstr(output, unwanted) == NULL) && (wanted[0] != 0 || output[0] == 0);
    qc_checks += 1;
    qc_failures += !right;
    if (!right)
    {
        fprintf(stderr, "failed: %s: status %d, not %d\n%s\n", what, got, (int)status, output);
    }
    free(output);
}

// Pull request `number` from `from`, with `edit` as its change.
static void qc_pull(unsigned int number, const char* from, const char* edit)
{
    qc_shell("git checkout -q --detach %s && { %s; } && git add -A && git commit -qm 'change %u' && git update-ref refs/pull/%u/head HEAD && git push -qf origin refs/pull/%u/head", from, edit, number, number, number);
}

// The queue as GitHub builds it: each candidate merges its pull request into the one before. A candidate that conflicts
// takes its pull request's files, as only its parents matter to the reader.
static void qc_queue(const char* numbers)
{
    qc_shell("git fetch -q origin main && tip=$(git rev-parse FETCH_HEAD); for old in $(git ls-remote origin 'refs/heads/gh-readonly-queue/*' | cut -f2); do git push -q origin \":$old\"; done; "
             "for n in %s; do tree=$(git merge-tree --write-tree $tip refs/pull/$n/head | head -n 1) || true; c=$(git commit-tree $tree -p $tip -p refs/pull/$n/head -m \"Merge $n\"); "
             "git push -q origin $c:refs/heads/gh-readonly-queue/main/pr-$n-$tip; tip=$c; done", numbers);
}

static int qc_self_test(void)
{
    const ssize_t length = readlink("/proc/self/exe", qc_self, sizeof(qc_self) - 1);
    const char* parent = getenv("TMPDIR");
    qc_format(qc_work, sizeof(qc_work), "%s/queue-conflicts-test.XXXXXX", parent != NULL && parent[0] != 0 ? parent : "/tmp");
    if (length <= 0 || mkdtemp(qc_work) == NULL)
    {
        qc_work[0] = 0;
        qc_fatal(QC_UNKNOWN, "self-test: no temporary directory");
    }
    atexit(qc_clean);
    qc_format(qc_fixture, sizeof(qc_fixture), "%s/work", qc_work);
    static const char* const settings[][2] = {
        { "GIT_CONFIG_NOSYSTEM", "1" }, { "GIT_AUTHOR_NAME", "Fixture" }, { "GIT_AUTHOR_EMAIL", "fixture@example.invalid" },
        { "GIT_COMMITTER_NAME", "Fixture" }, { "GIT_COMMITTER_EMAIL", "fixture@example.invalid" },
    };
    for (size_t i = 0; i < BUSTER_QC_COUNT(settings); i += 1)
    {
        setenv(settings[i][0], settings[i][1], 1);
    }
    char path[PATH_MAX];
    qc_format(path, sizeof(path), "%s/gitconfig", qc_work);
    setenv("GIT_CONFIG_GLOBAL", path, 1);
    setenv("QC", qc_work, 1);
    qc_format(path, sizeof(path), "%s/tmp", qc_work);
    (void)mkdir(path, 0777);
    setenv("TMPDIR", path, 1);
    qc_format(path, sizeof(path), "%s/gh", qc_work);
    setenv("QUEUE_CONFLICTS_GH", path, 1);
    unsetenv("GIT_DIR");
    // A merge driver of the person's, and hooks of the checkout's and of a template: none may run.
    qc_shell("cd \"$QC\"; mkdir -p template/hooks; printf '#!/bin/sh\\ntouch \"%%s/ran\"\\n' \"$QC\" > template/hooks/reference-transaction; chmod +x template/hooks/reference-transaction; "
             "git config --file gitconfig merge.evil.driver \"touch '$QC/ran'\"; git config --file gitconfig uploadpack.allowAnySHA1InWant true; git config --file gitconfig protocol.file.allow always; "
             "printf '#!/bin/sh\\ncase \"$2\" in */pulls/16) echo change-11 ;; */pulls/99) ;; *) echo main ;; esac\\n' > gh; chmod +x gh; "
             "git init -q --bare --initial-branch=main origin.git; git init -q --initial-branch=main work; git -C work remote add origin \"$QC/origin.git\"");
    if (chdir(qc_fixture) != 0)
    {
        qc_fatal(QC_UNKNOWN, "self-test: no checkout");
    }
    qc_shell("mkdir -p src/buster/compiler src/buster/linker docs; seq 1 40 > src/buster/compiler/a.c; seq 1 40 > src/buster/linker/l.c; seq 1 40 > docs/g.md; echo '*.md merge=evil' > .gitattributes; echo build > .gitignore; "
             "git add -A; git commit -qm start; git push -q origin main");
    qc_pull(10, "main", "sed -i '5s/.*/ten/' src/buster/compiler/a.c");
    qc_pull(11, "main", "sed -i '35s/.*/eleven/' src/buster/compiler/a.c");
    qc_pull(12, "main", "sed -i '5s/.*/twelve/' src/buster/compiler/a.c");
    qc_pull(13, "main", "git mv src/buster/linker/l.c src/buster/linker/moved.c");
    qc_pull(14, "main", "sed -i '7s/.*/fourteen/' src/buster/linker/l.c");
    qc_pull(15, "main", "sed -i '7s/.*/fifteen/' src/buster/linker/l.c; sed -i '5s/.*/fifteen/' src/buster/compiler/a.c");
    qc_pull(16, "refs/pull/11/head", "sed -i '35s/.*/sixteen/' src/buster/compiler/a.c");
    qc_pull(17, "main", "sed -i '9s/.*/seventeen/' docs/g.md");
    qc_pull(18, "main", "sed -i '9s/.*/eighteen/' docs/g.md");
    qc_pull(19, "main", "git rm -q src/buster/compiler/a.c");
    // It undoes line 35 of #11, so it conflicts with #20 only once #11 is under it.
    qc_pull(20, "refs/pull/11/head", "sed -i '20s/.*/twenty/' src/buster/compiler/a.c");
    qc_pull(21, "main", "sed -i '20s/.*/twentyone/' src/buster/compiler/a.c");

    qc_queue("");
    qc_expect("an empty queue", "10", QC_CLEAR, "merges cleanly with main and the queue", NULL);
    qc_queue("10");
    qc_expect("local head before a PR", "--local", QC_CLEAR, "local HEAD", "conflicts");
    qc_shell("git checkout -q --detach main && sed -i '5s/.*/unpublished/' src/buster/compiler/a.c && git commit -qam unpublished");
    qc_expect("a commit only in this checkout", "--local", QC_CONFLICT, "conflicts with #10", "merges cleanly");
    qc_expect("a file that both change, which merges", "11", QC_CLEAR, "1 queued before it", "conflicts");
    qc_expect("a real conflict names the change, the paths and the measurements", "12", QC_CONFLICT, "conflicts with #10, 1 of 1 in the queue, which lands first\n  paths: src/buster/compiler/a.c\n  measurements of this head that the resolved source may need again: wf_bench --sweep\n", NULL);
    qc_expect("a clean answer is quiet", "--quiet 11", QC_CLEAR, "", NULL);
    qc_expect("a conflict is shown once", "--quiet 12", QC_CONFLICT, "conflicts with #10", NULL);
    qc_expect("and not again for the same head and change", "--quiet 12", QC_CONFLICT, "", NULL);
    qc_expect("a deleted file", "19", QC_CONFLICT, "conflicts with #10", NULL);
    qc_queue("13");
    qc_expect("a renamed file merges with an edit of it", "14", QC_CLEAR, "merges cleanly", NULL);
    qc_queue("10 14");
    qc_expect("two conflicts at once are both named", "15", QC_CONFLICT, "conflicts with #14, 2 of 2", NULL);
    qc_expect("two conflicts at once, the first", "15", QC_CONFLICT, "conflicts with #10, 1 of 2", NULL);
    qc_expect("the linker's measurements", "15", QC_CONFLICT, "wf_bench --linker", NULL);
    qc_queue("14 10");
    qc_expect("the queue's order is its candidates' order", "15", QC_CONFLICT, "conflicts with #10, 2 of 2", NULL);
    qc_queue("12 10");
    qc_expect("a failed predecessor doesn't hide the change after it", "15", QC_CONFLICT, "conflicts with #10, 2 of 2", NULL);
    qc_queue("14");
    qc_expect("a predecessor that failed and left is forgotten", "12", QC_CLEAR, "1 queued before it", "conflicts");
    qc_queue("10 12");
    qc_expect("what is queued behind doesn't count", "10", QC_CLEAR, "0 queued before it", "conflicts");
    qc_queue("11");
    qc_expect("a stack on a queued change", "16", QC_CLEAR, "stacked on change-11", "conflicts");
    qc_queue("20");
    qc_expect("a stacked change in the queue", "21", QC_CONFLICT, "conflicts with #20", NULL);
    qc_queue("17");
    qc_expect("a conflict in the guides alone", "18", QC_CONFLICT, "none by these paths", NULL);
    qc_queue("10");
    // A person's own hooks, from a template and by a setting, stay out of the temporary repository.
    qc_shell("git config --file \"$GIT_CONFIG_GLOBAL\" core.hooksPath \"$QC/template/hooks\"");
    qc_format(path, sizeof(path), "%s/template", qc_work);
    setenv("GIT_TEMPLATE_DIR", path, 1);
    qc_expect("hooks don't run", "12", QC_CONFLICT, "conflicts with #10", NULL);
    unsetenv("GIT_TEMPLATE_DIR");
    qc_shell("git config --file \"$GIT_CONFIG_GLOBAL\" --unset core.hooksPath; [ ! -e \"$QC/ran\" ]");
    qc_pull(12, "main", "sed -i '25s/.*/again/' src/buster/compiler/a.c");
    qc_expect("a force push is a new head", "12", QC_CLEAR, "merges cleanly", NULL);
    // A leftover candidate of an old queue: its base is no longer main.
    qc_shell("git checkout -q main && echo later > later && git add later && git commit -qm later && git push -q origin main");
    qc_pull(12, "main~1", "sed -i '5s/.*/twelve/' src/buster/compiler/a.c");
    qc_expect("an old queue's branch is ignored", "12", QC_CLEAR, "with old queue branches ignored", "conflicts");
    qc_expect("a pull request that isn't open", "99", QC_UNKNOWN, "isn't an open pull request", NULL);
    qc_expect("a head that is gone", "98", QC_UNKNOWN, "unknown", "merges cleanly");
    qc_pull(22, "main", "echo 22 > docs/new.md");
    qc_expect("a quiet clean answer", "--quiet 22", QC_CLEAR, "", NULL);
    qc_shell("git checkout -q --orphan other && git commit -qm unrelated && git push -qf origin HEAD:refs/pull/22/head && git checkout -q main");
    qc_expect("an unknown answer is never quiet", "--quiet 22", QC_UNKNOWN, "no common history", NULL);
    qc_expect("not even after a quiet clean one", "--quiet 22", QC_UNKNOWN, "no common history", NULL);
    qc_expect("unrelated histories are unknown", "22", QC_UNKNOWN, "no common history", "merges cleanly");
    qc_shell("git checkout -q main && sed -i '5s/.*/main/' src/buster/compiler/a.c && git commit -qam 'main moves' && git push -q origin main");
    qc_queue("10");
    qc_expect("a queued change that can't land doesn't count", "13", QC_CLEAR, "#10, 1 of 1 in the queue, conflicts with main or the queue itself", NULL);
    qc_expect("a conflict with main hides the queue's", "12", QC_CONFLICT, "conflicts with main", "#10");
    qc_shell("git checkout -q --detach refs/pull/12/head");
    qc_expect("local head conflicts with main", "--local", QC_CONFLICT, "conflicts with main", "merges cleanly");
    qc_queue("");
    // A queue reference that disappears between the listing and the fetch, and one that keeps changing.
    qc_shell("mkdir -p \"$QC/bin\"; echo 1 > \"$QC/when\"; echo \"real=$(command -v git)\" > \"$QC/real\"; cat > \"$QC/bin/git\" <<'END'\n"
             "#!/bin/bash\n"
             "source \"$QC/real\"\n"
             "if [ \"$1\" = ls-remote ]; then\n"
             "    n=$(($(cat \"$QC/n\" 2> /dev/null || echo 0) + 1))\n"
             "    echo $n > \"$QC/n\"\n"
             "    if grep -qx $n \"$QC/when\"; then printf '%%040d\\trefs/heads/gh-readonly-queue/main/pr-30-%%040d\\n' $n $n; fi\n"
             "fi\n"
             "exec \"$real\" \"$@\"\n"
             "END\n"
             "chmod +x \"$QC/bin/git\"");
    char* search = NULL;
    if (asprintf(&search, "%s/bin:%s", qc_work, getenv("PATH")) < 0)
    {
        qc_fatal(QC_UNKNOWN, "out of memory");
    }
    char* kept = strdup(getenv("PATH"));
    setenv("PATH", search, 1);
    qc_expect("a reference that disappears is read again", "11", QC_CLEAR, "merges cleanly", NULL);
    // The first try lists the queue twice, before and after its merges.
    qc_shell("rm \"$QC/n\"; echo 2 > \"$QC/when\"");
    qc_expect("a queue that changes under the answer is read again", "11", QC_CLEAR, "merges cleanly", NULL);
    qc_shell("[ \"$(cat \"$QC/n\")\" = 4 ]; rm \"$QC/n\"; seq 1 99 > \"$QC/when\"");
    qc_expect("a queue that keeps changing is unknown", "11", QC_UNKNOWN, "kept changing", "merges cleanly");
    setenv("PATH", kept, 1);
    free(kept);
    free(search);
    qc_expect("a replay of commits", "--at main~1 refs/pull/12/head refs/pull/14/head refs/pull/10/head", QC_CONFLICT, ", 2 of 2 in the queue", NULL);
    qc_expect("a clean replay", "--at main~1 refs/pull/12/head refs/pull/14/head", QC_CLEAR, "merges cleanly", NULL);
    qc_expect("a commit that isn't here", "--at main nothing", QC_UNKNOWN, "no commit nothing", NULL);
    qc_shell("git checkout -q -b refreshed refs/pull/14/head && git merge -qm refresh main");
    qc_expect("refresh alone", "--compare main refs/pull/14/head refreshed", QC_CLEAR, "Same merge tree", NULL);
    qc_expect("new content", "--compare main refs/pull/14/head refs/pull/11/head", QC_DIFFERENT, "Different merge trees", "Same merge tree");
    qc_expect("conflicting posted head", "--compare main refs/pull/12/head refreshed", QC_CONFLICT, "the posted head", "Same merge tree");
    qc_expect("conflicting local head", "--compare main refreshed refs/pull/12/head", QC_CONFLICT, "the local head", "Same merge tree");
    qc_expect("same conflict twice", "--compare main refs/pull/12/head refs/pull/12/head", QC_CONFLICT, "both heads", "Same merge tree");
    qc_expect("missing proposed commit", "--compare main refreshed missing", QC_UNKNOWN, "no commit missing", "Same merge tree");
    qc_expect("unrelated proposed commit", "--compare main refreshed other", QC_UNKNOWN, "Unknown merge result", "Same merge tree");
    qc_expect("missing argument", "--compare main refreshed", QC_USAGE, "usage", NULL);
    qc_expect("a wrong command", "12x", QC_USAGE, "usage", NULL);
    qc_shell("git clone -q --depth 1 --no-local \"$QC/origin.git\" \"$QC/shallow\"");
    qc_format(path, sizeof(path), "%s/shallow", qc_work);
    qc_checks += 1;
    if (chdir(path) != 0)
    {
        qc_failures += 1;
    }
    qc_expect("a shallow checkout fetches the history that it lacks", "11", QC_CLEAR, "merges cleanly", NULL);
    qc_shell("[ -z \"$(git status --porcelain)\" ] && [ -z \"$(git for-each-ref refs/seen)\" ]");
    // The person's merge driver would have run in the merges of the guide.
    qc_shell("[ ! -e \"$QC/ran\" ] && [ -z \"$(ls \"$TMPDIR\")\" ]");
    printf("queue-conflicts --self-test: %u checks, %u failures\n", qc_checks, qc_failures);
    return qc_failures != 0;
}

// queue-facts.c includes this file and has a main of its own.
#ifndef BUSTER_QUEUE_FACTS
int main(int argc, char** argv)
{
    int status = QC_USAGE;
    const bool quiet = argc == 3 && strcmp(argv[1], "--quiet") == 0;
    const char* number = argc == 2 || quiet ? argv[argc - 1] : "";
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        status = qc_self_test();
    }
    else if (argc == 2 && strcmp(argv[1], "--local") == 0)
    {
        status = qc_now(NULL, false);
    }
    else if (argc >= 4 && strcmp(argv[1], "--at") == 0)
    {
        status = qc_at(argc - 2, argv + 2, false);
    }
    else if (argc == 5 && strcmp(argv[1], "--compare") == 0)
    {
        status = qc_at(3, argv + 2, true);
    }
    else if (number[0] >= '1' && number[0] <= '9' && strlen(number) < 10 && strspn(number, "0123456789") == strlen(number))
    {
        status = qc_now(number, quiet);
    }
    else
    {
        fprintf(stderr, "usage: queue-conflicts [--quiet] PR, --local, --at MAIN HEAD PEER..., --compare MAIN POSTED LOCAL, or --self-test\n");
    }
    return status;
}
#endif
