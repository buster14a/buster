// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `profile` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/tools/dev/profile.h>

// Every command's arena: the input files and what it builds from them. Its pages are committed only as they are touched.
#define BUSTER_PROFILE_ARENA_CAPACITY (64ull << 30)
// The report's own arena, so that what is printed into it stays one run of bytes.
#define BUSTER_PROFILE_REPORT_CAPACITY (16ull << 30)

// ab's --cpu: sched_setaffinity's mask of 1,024 CPUs, as glibc's cpu_set_t.
#define BUSTER_PROFILE_CPUS 1024

// ---------------------------------------------------------------------------------------------------------------------
// The report

typedef struct ProfileReport ProfileReport;
struct ProfileReport
{
    // The text is arena.base, arena.length bytes: nothing else is pushed on it.
    Arena arena;
    // A push failed, so the text is incomplete.
    bool full;
};

String8 profile_report_text(const ProfileReport* report);

__attribute__((format(printf, 2, 3))) void profile_print(ProfileReport* report, const char* format, ...);

String8 profile_line(String8 text, uint64_t* position);

bool profile_equal(String8 a, String8 b);

bool profile_starts_with(String8 text, String8 prefix);

uint64_t profile_find(String8 text, String8 needle);

bool profile_hex(String8 text, uint64_t* position, uint64_t* value);

String8 profile_string(const char* text);

bool profile_hot_loops(Arena* arena, ProfileReport* report, String8 function, String8 disassembly_text, String8 samples_text, uint64_t loop_count);

bool profile_label_spills(ProfileReport* output, ProfileReport* report, String8 function, String8 tag, String8 assembly);

bool profile_spill_report(Arena* arena, ProfileReport* report, String8 function, String8 labeled, String8 disassembly_text, String8 samples_text,
                                 uint64_t slot_count);

bool profile_branch_misses(Arena* arena, ProfileReport* report, String8 brstack, uint64_t bias, String8 disassembly_text, uint64_t branch_count);

// The line that starts a trace in a sample file of several (start-trace writes one before each command's addresses).
#define BUSTER_PROFILE_START_TRACE "trace"

bool profile_start_order(Arena* arena, ProfileReport* report, String8 symbols, const String8* samples, uint32_t sample_count);
// ---------------------------------------------------------------------------------------------------------------------
// start-trace

// A breakpoint: a function's entry, as its address in the file; the byte the breakpoint replaced in the traced
// process; whether it was set there; and whether a task has reached it.
typedef struct ProfileBreakpoint ProfileBreakpoint;
struct ProfileBreakpoint
{
    uint64_t address;
    uint8_t original;
    bool set;
    bool reached;
};

ProfileBreakpoint* profile_trace_breakpoints(Arena* arena, String8 image, uint64_t* count, uint64_t* entry, bool* relocatable);

uint64_t profile_trace_find(const ProfileBreakpoint* breakpoints, uint64_t count, uint64_t address);

bool profile_start_trace(Arena* arena, ProfileReport* report, char** command, int* status);

typedef struct ProfileAb ProfileAb;
struct ProfileAb
{
    // The trees' executables.
    const char* const* executables;
    const char* const* names;
    uint64_t tree_count;
    // Argument lists: configuration c is arguments[starts[c]] to arguments[starts[c] + counts[c] - 1].
    char* const* arguments;
    const uint64_t* starts;
    const uint64_t* counts;
    uint64_t configuration_count;
    uint64_t rounds;
    // The CPU each run is pinned to, or -1.
    int64_t cpu;
    // The command each run goes through (exclusive.sh), or null.
    const char* lock;
    // Where the headings and the runs' output and errors go.
    int output;
};

uint64_t profile_ab_run(Arena* arena, const ProfileAb* ab);

// What time-runs runs. Its builds are executables, each at one or more placements (one executable per placement: a
// build linked at several code shifts, build.sh's `shifts`), and the executables are in the order the slots take them:
// placement by placement, each build's in turn, so that neighbouring slots are other builds'. With copies, each
// executable runs from that many copies of itself, made fresh for the command.
typedef struct ProfileTimeRuns ProfileTimeRuns;
struct ProfileTimeRuns
{
    // Executable e is placement placements[e] of build builds[e], named build_names[builds[e]].
    const char* const* executables;
    const uint64_t* builds;
    const uint64_t* placements;
    uint64_t executable_count;
    const char* const* build_names;
    uint64_t build_count;
    // How many copies of each executable run in its place (0: the executables themselves), and the directory to make
    // them in (null for $TMPDIR, or /tmp).
    uint64_t copies;
    const char* directory;
    // Argument lists, as ab's: list l is arguments[starts[l]] to arguments[starts[l] + counts[l] - 1].
    char* const* arguments;
    const uint64_t* starts;
    const uint64_t* counts;
    uint64_t list_count;
    uint64_t runs;
    uint64_t warmups;
    uint64_t after_scalar_ms;
    // --uncounted: open no counters (profile_time_one's count), leaving the core's to the processes themselves.
    bool uncounted;
    int output;
    // For a caller of profile_time_runs that reads the medians it prints (null for none): BUSTER_PROFILE_TIME_FIELDS
    // of them per slot, in the slots' order (profile_time_slot), each as the line prints it: the wall time in
    // nanoseconds, the user and system times in microseconds, the peak in KiB, the minor and major faults, the user
    // cycles and the instructions.
    uint64_t* medians;
    // And each slot's status in its first warm-up (null for none), as waitpid gives it, -1 if the process couldn't run:
    // time-runs fails a run only where its status differs from that one, which a caller that needs every process to
    // succeed checks.
    int* statuses;
};
#define BUSTER_PROFILE_TIME_FIELDS 8

bool profile_time_compare(Arena* arena, ProfileReport* report, const ProfileTimeRuns* t, const uint64_t* values, uint64_t list, const char* metric, double scale);

uint64_t profile_time_runs(Arena* arena, const ProfileTimeRuns* t);

String8 profile_read_file(Arena* arena, const char* path);

bool profile_write_file(const char* path, String8 text);
