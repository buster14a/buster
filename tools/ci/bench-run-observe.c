// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The stray detector around a requested time-runs cohort: other owners' processes that took more than half a CPU over
// the cohort, from /proc's clock ticks before and after it (the threshold and accounting the all-core gauge used, kept
// here since tools/allcore went with #5156). Wait for the command before taking the second snapshot. Remaining CPU
// users make the requested cohort incomplete, including any candidate descendants left running. No observed stray is
// not proof of isolation: these snapshots cannot see other work that starts and exits entirely between them.

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// A stray: another owner's process that took more than half a CPU over a cohort.
#define BUSTER_OBSERVE_STRAY_SHARE 0.5

typedef struct ProcessTicks ProcessTicks;
struct ProcessTicks
{
    int pid;
    int cpu;
    uint64_t start;
    uint64_t ticks;
    char name[32];
};

typedef struct Snapshot Snapshot;
struct Snapshot
{
    ProcessTicks* items;
    size_t count;
    size_t capacity;
    int64_t when_ns;
};

static int64_t observe_now_ns(void)
{
    struct timespec now = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

// Every process in /proc with its consumed clock ticks; an empty snapshot where /proc can't be read or memory runs out.
static Snapshot observe_strays_take(void)
{
    Snapshot snapshot = { 0 };
    snapshot.when_ns = observe_now_ns();
    bool valid = true;
    DIR* directory = opendir("/proc");
    struct dirent* entry = directory != NULL ? readdir(directory) : NULL;
    while (entry != NULL && valid)
    {
        if (isdigit((unsigned char)entry->d_name[0]))
        {
            char path[300];
            snprintf(path, sizeof(path), "/proc/%s/stat", entry->d_name);
            FILE* file = fopen(path, "r");
            char line[1024];
            const bool read = file != NULL && fgets(line, sizeof(line), file) != NULL;
            // The name is in parentheses and may hold spaces and parentheses: the fields follow the last ')'.
            char* open = read ? strchr(line, '(') : NULL;
            char* close = read ? strrchr(line, ')') : NULL;
            if (open != NULL && close != NULL && close > open)
            {
                ProcessTicks item = { 0 };
                item.pid = atoi(line);
                const size_t name_length = (size_t)(close - open - 1) < sizeof(item.name) - 1 ? (size_t)(close - open - 1) : sizeof(item.name) - 1;
                memcpy(item.name, open + 1, name_length);
                // Fields from the state (3): utime is 14, stime 15, starttime 22, processor 39.
                int field = 3;
                char* save = NULL;
                for (char* token = strtok_r(close + 2, " ", &save); token != NULL; token = strtok_r(NULL, " ", &save))
                {
                    item.ticks += field == 14 || field == 15 ? strtoull(token, NULL, 10) : 0;
                    item.start = field == 22 ? strtoull(token, NULL, 10) : item.start;
                    item.cpu = field == 39 ? atoi(token) : item.cpu;
                    field += 1;
                }
                if (snapshot.count == snapshot.capacity)
                {
                    const size_t capacity = snapshot.capacity != 0 ? snapshot.capacity * 2 : 256;
                    ProcessTicks* grown = realloc(snapshot.items, capacity * sizeof(*grown));
                    valid = grown != NULL;
                    snapshot.items = grown != NULL ? grown : snapshot.items;
                    snapshot.capacity = grown != NULL ? capacity : snapshot.capacity;
                }
                if (valid)
                {
                    snapshot.items[snapshot.count] = item;
                    snapshot.count += 1;
                }
            }
            if (file != NULL)
            {
                fclose(file);
            }
        }
        entry = readdir(directory);
    }
    if (directory != NULL)
    {
        closedir(directory);
    }
    if (!valid)
    {
        free(snapshot.items);
        snapshot = (Snapshot){ 0 };
    }
    return snapshot;
}

// Writes the strays between two snapshots to `path` (a line each: its CPU, its share of a CPU, its ID and its name) and
// returns their count, or -1 where the file can't be written. This process and its parent are not strays.
static int observe_strays_write(const Snapshot* before, const Snapshot* after, const char* path)
{
    int strays = 0;
    FILE* out = fopen(path, "w");
    if (out == NULL)
    {
        fprintf(stderr, "bench-run-observe: can't write %s: %s\n", path, strerror(errno));
        strays = -1;
    }
    const double seconds = (double)(after->when_ns - before->when_ns) / 1e9;
    const double hertz = (double)sysconf(_SC_CLK_TCK);
    const int self = getpid();
    const int parent = getppid();
    for (size_t i = 0; out != NULL && i < after->count && seconds > 0.0; i += 1)
    {
        const ProcessTicks* now = &after->items[i];
        uint64_t earlier = 0;
        for (size_t j = 0; j < before->count; j += 1)
        {
            earlier = before->items[j].pid == now->pid && before->items[j].start == now->start ? before->items[j].ticks : earlier;
        }
        const double share = (double)(now->ticks - earlier) / hertz / seconds;
        if (share > BUSTER_OBSERVE_STRAY_SHARE && now->pid != self && now->pid != parent)
        {
            fprintf(out, "cpu\t%d\tshare\t%.2f\tpid\t%d\t%s\n", now->cpu, share, now->pid, now->name);
            strays += 1;
        }
    }
    if (out != NULL)
    {
        fclose(out);
    }
    return strays;
}

static int bench_observe_test(void)
{
    char path[] = "/tmp/buster-bench-strays.XXXXXXXX";
    int file = mkstemp(path);
    int result = 2;
    if (file >= 0)
    {
        close(file);
        const uint64_t hertz = (uint64_t)sysconf(_SC_CLK_TCK);
        ProcessTicks early = {
            .pid = INT_MAX,
            .start = 7,
            .ticks = hertz,
            .cpu = 3,
            .name = "fixture",
        };
        ProcessTicks late = early;
        Snapshot before = {
            .items = &early,
            .count = 1,
            .when_ns = 1000000000,
        };
        Snapshot after = {
            .items = &late,
            .count = 1,
            .when_ns = 2000000000,
        };
        unsigned failed = 0;
        // Exactly the existing threshold does not count; strictly more does. Use its constant, never a new cutoff.
        late.ticks = early.ticks + (uint64_t)((double)hertz * BUSTER_OBSERVE_STRAY_SHARE);
        failed += observe_strays_write(&before, &after, path) != 0;
        late.ticks += 1;
        failed += observe_strays_write(&before, &after, path) != 1;
        early.pid = late.pid = getpid();
        failed += observe_strays_write(&before, &after, path) != 0;
        early.pid = late.pid = getppid();
        failed += observe_strays_write(&before, &after, path) != 0;
        unlink(path);
        fprintf(stderr, "bench-run-observe: 4 checks, %u failed\n", failed);
        result = failed == 0 ? 0 : 1;
    }
    return result;
}

static int bench_observe_command(const char* path, char** command)
{
    Snapshot before = observe_strays_take();
    int result = 2;
    if (before.count == 0)
    {
        fputs("bench-run: cannot observe process activity\n", stderr);
    }
    else
    {
        const pid_t child = fork();
        if (child == 0)
        {
            execvp(command[0], command);
            _exit(127);
        }
        int status = 0;
        pid_t waited = -1;
        if (child > 0)
        {
            do
            {
                waited = waitpid(child, &status, 0);
            } while (waited < 0 && errno == EINTR);
        }
        Snapshot after = observe_strays_take();
        const int strays = observe_strays_write(&before, &after, path);
        const bool observed = after.count != 0;
        free(after.items);
        if (strays != 0)
        {
            // This line shares timing.txt with time-runs and invalidates a numerically complete but contaminated cohort.
            fprintf(stderr, "bench-run: observed-strays: %d; cohort is incomplete\n", strays);
            result = 75;
        }
        else if (!observed || waited != child || child <= 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        {
            fputs("bench-run: cohort or process observation failed\n", stderr);
            result = waited == child && WIFEXITED(status) && WEXITSTATUS(status) != 0 ? WEXITSTATUS(status) : 1;
        }
        else
        {
            result = 0;
        }
    }
    free(before.items);
    return result;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = bench_observe_test();
    }
    else if (argc < 4 || strcmp(argv[2], "--") != 0)
    {
        fputs("usage: bench-run-observe STRAYS_FILE -- COMMAND...\n", stderr);
    }
    else
    {
        result = bench_observe_command(argv[1], argv + 3);
    }
    return result;
}
