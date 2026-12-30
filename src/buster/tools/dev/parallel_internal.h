// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `parallel` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/tools/dev/parallel.h>
#include <sys/resource.h>
#include <sys/types.h>

extern char** environ;

// The command's arena: the list, the scripts copied from it, and the report's parts. Its pages are committed only as they
// are touched.
#define BUSTER_PARALLEL_ARENA_CAPACITY (16ull << 30)

#define BUSTER_PARALLEL_NANOSECONDS 1000000000ull

// ---------------------------------------------------------------------------------------------------------------------
// The list

typedef struct ParallelCommand ParallelCommand;
struct ParallelCommand
{
    // The heading's title, in the list's text, with its `[N CPUs]` if it has one.
    String8 title;
    // The script's lines, copied with a NUL after them for bash's -c.
    char* script;
    // The heading's line in the list, from 1.
    uint64_t line;
    // The CPUs it keeps busy: its title's N, or 1.
    uint64_t cpus;
    // Its peak memory in MiB, as the costs give it (`#: peak`, #2031), or 0 when they don't: what it holds of the
    // memory the commands running at once may hold.
    uint64_t peak;
};

typedef struct ParallelList ParallelList;
struct ParallelList
{
    ParallelCommand* commands;
    uint64_t count;
    // The first problem: what it is, or null for a valid list, and its line (from 1, or 0 for the whole list).
    const char* error;
    uint64_t error_line;
};

bool parallel_equal(String8 a, String8 b);

ParallelList parallel_list_parse(Arena* arena, String8 text);

// ---------------------------------------------------------------------------------------------------------------------
// Shards

// What a command costs, in milliseconds of the CPUs it holds, when the costs have no line for it: its CPUs times this.
#define BUSTER_PARALLEL_DEFAULT_COST_MILLISECONDS 10000ull

typedef struct ParallelCosts ParallelCosts;
struct ParallelCosts
{
    // Each command's cost in milliseconds, by its place in the list.
    uint64_t* milliseconds;
    // The CPUs of the runner the costs were measured on, from a `#: runner-cpus N` line, or 0 without one: with them, the
    // deal simulates each shard's schedule on that many (test_deal_scheduled, #2031), the same on every machine.
    uint64_t runner_cpus;
    // The time of the steps that the row's shard 1 alone runs besides its commands, in milliseconds, from a
    // `#: first-shard SECONDS` line, or 0 without one: the scheduled deal starts shard 1 that much later (#2031).
    uint64_t first_milliseconds;
    bool first_given;
    // Each command's peak memory in MiB, by its place in the list, from `#: peak MIB TITLE` lines, 0 without one; and
    // the runner's memory, from a `#: runner-memory MIB` line, or 0 without one: with both, the scheduled deal holds the
    // commands running at once to their share of it (#2031).
    uint64_t* peaks;
    uint64_t runner_memory;
    // The first problem: what it is, or null, and its line (from 1).
    const char* error;
    uint64_t error_line;
};

ParallelCosts parallel_costs_parse(Arena* arena, const ParallelList* list, String8 text);

// ---------------------------------------------------------------------------------------------------------------------
// The run

typedef struct ParallelOptions ParallelOptions;
struct ParallelOptions
{
    // The CPUs the commands running at once may keep busy: at least 1.
    uint64_t jobs;
    // A command still running this many nanoseconds after it started is killed, or never when 0.
    uint64_t timeout;
    // GitHub Actions' workflow commands: a group around each command's output, and an annotation for each failure.
    bool github;
    // The shell that runs each script, found on PATH as GitHub Actions finds bash.
    const char* shell;
    // Where the report goes.
    int output;
    // With --shard K/N, K (from 1) and N, and the commands of the whole list, which the opening line names; N is 0
    // without it.
    uint64_t shard;
    uint64_t shards;
    uint64_t listed;
    // The memory, in MiB, that the commands running at once may hold by their peaks (#2031): 90% of the machine's. 0 is
    // no limit.
    uint64_t memory;
    // --fail-fast (#2703): the first command that fails stops the run. Nothing more starts, and the running commands'
    // groups are killed.
    bool fail_fast;
};

typedef enum ParallelState
{
    PARALLEL_STATE_WAITING,
    PARALLEL_STATE_RUNNING,
    PARALLEL_STATE_ENDED,
} ParallelState;

typedef struct ParallelResult ParallelResult;
struct ParallelResult
{
    // When the command started and ended, in nanoseconds from the run's start: before its shell started, and after it
    // was reaped.
    uint64_t start;
    uint64_t end;
    // Its shell, the leader of its process group.
    pid_t pid;
    // The CPUs it holds while it runs, and its BUSTER_PARALLEL_CPUS: its command's, or all of --jobs when those are
    // fewer.
    uint64_t cpus;
    // The capture of its output and errors while it runs, or -1.
    int capture;
    // waitpid's status, once it has ended.
    int status;
    // The CPU time of its shell and of the processes under it that were waited for, in nanoseconds: wait4's user and
    // system times, once it has ended.
    uint64_t cpu;
    // The peak resident memory, in KiB, of the largest of its shell and the processes under it that were waited for:
    // wait4's ru_maxrss, once it has ended (#2031). It is one process's peak, not the sum of those that ran at once, and
    // a process the runner killed after the shell ended isn't counted. It is at least the runner's own peak: the shell
    // starts in the runner's memory (posix_spawn), whose peak its exec records.
    uint64_t memory;
    // Why it couldn't start (an errno), or 0.
    int start_error;
    ParallelState state;
    // The runner killed it at its timeout, or sent its group the signal that stopped the run.
    bool timed_out;
    bool interrupted;
    // --fail-fast killed it, after another command failed, and its shell died of that (#2703): it didn't fail itself.
    bool stopped;
    // It ended with exit status 0, before its timeout, or with the skip status, which leaves its check to another
    // stage.
    bool passed;
    bool skipped;
    // Its part of the report, its heading with its outcome and time and then its output, once it has ended (or the run
    // stopped before it started): null until then.
    String8 report;
};

typedef struct ParallelSummary ParallelSummary;
struct ParallelSummary
{
    uint64_t passed;
    uint64_t failed;
    uint64_t skipped;
    uint64_t not_started;
    // The commands --fail-fast killed after another failed (#2703), which `failed` doesn't count.
    uint64_t stopped;
    // --fail-fast stopped the run at its first failure.
    bool failed_fast;
    // The most commands that ran at once.
    uint64_t peak;
    // The run's time, and its commands' CPU time, in nanoseconds.
    uint64_t elapsed;
    uint64_t cpu;
    // The signal that stopped the run, or 0.
    int signal;
    // A write of the report failed (EPIPE, when nothing reads it), or a signal dropped the rest of it, or the arena
    // couldn't hold a part of it.
    bool report_lost;
    bool memory_full;
    // Every command passed, no signal stopped the run, and the report went out whole.
    bool succeeded;
};

uint64_t parallel_clock(void);

bool parallel_render(Arena* arena, const ParallelCommand* command, const ParallelOptions* options, ParallelResult* result, const struct rusage* usage);

String8 parallel_render_summary(Arena* arena, const ParallelList* list, const ParallelOptions* options, const ParallelResult* results, const ParallelSummary* summary,
                                       uint64_t jobs, int signal_error, bool* full);

ParallelSummary parallel_run(Arena* arena, const ParallelList* list, const ParallelOptions* options, ParallelResult* results);

String8 parallel_read(Arena* arena, int fd);
