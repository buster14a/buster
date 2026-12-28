// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// Adapted interface/base-layer patterns from RAD Debugger; locally implemented barrier, allocation and scheduling.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// Lanes: groups of threads that all run the same code.
//
// Every phase of the linker is one function that every lane of a group runs (Ryan Fleury's
// "multi-core by default"; docs/object-writer-and-linker.md, "Lanes"): the lanes cut each loop into parts by cost with
// lane_parts_by_cost and take the parts with lane_take, costliest first, or split it once with lane_range or
// lane_range_by_cost; they meet at lane_sync, and each writes only what it owns. With one lane, which is how the
// compiler runs, lane_sync and lane_broadcast return at once, lane_range returns everything and a loop is one part.
//
// The interface is the RAD Debugger's, as its base layer has it today (base_thread_context.h, and radbin, which starts
// its lanes once and runs the whole program on them), in this repository's style. Three things differ, each measured
// by benchmark-lanes: the calling thread is lane 0 rather than waiting for the others, so one lane starts no thread; a
// broadcast is one barrier rather than two (see LaneGroup); and the barrier spins and then waits in mwaitx before it
// sleeps on a futex, where the RAD Debugger's on Linux is pthread_barrier_wait, which sleeps at every wait. Its GUI's
// asynchronous lanes are one group for the process's life too, which lane_session_run is, without its unconditional
// helper threads: a session of one lane creates none.
//
// Each translation unit that includes the base (base_unity.c) owns its thread context and any command-long team, but for main.c's
// units, which share one (thread_context): a command runs in its own unit's code and in the homes of the modules it
// calls (main.c). A team or a session must therefore be started in the command's code, not in main.c's dispatcher,
// which also runs the benchmarks' units, whose contexts are their own.
//
// The compiler's commands (the C driver's and link-foreign's) run on a session (#905): the process's lanes, created once,
// right after the command's options and before any of its inputs is read, the calling thread lane 0, with as many lanes
// as the command may take (one creates no thread), or for the C driver's one source file once it is preprocessed, if it
// is large enough for a second lane to pay (#1444, BUSTER_LANE_SESSION_ON_DEMAND). Every lane runs the command's flow
// (lane_session_run's entry), lane 0 its serial parts while the others park (lane_park), and each wide part on as many
// lanes as it pays for and the worker budget gives (lane_narrow), so that nothing in the command creates or joins a
// thread after its start. In this order:
//   - The thread context: thread_context, which holds the thread's lane and its scratch arenas, and scratch_begin and
//     scratch_end.
//   - Lanes: Lane, LaneGroup, LaneSession, lane_index, lane_count, lane_sync, lane_broadcast, lane_from_task_index,
//     lane_range, lane_range_by_cost, range_part, range_part_by_cost, lane_part_count, lane_parts_by_cost,
//     parts_by_cost, lane_take, lane_alone, lane_restore, lane_park, lane_park_broadcast, lane_narrow and lane_widen.
//   - Starting lanes: lane_team_start and lane_team_stop own a command's fixed threads; lane_run dispatches a whole
//     operation to them, and lane_team_keep_scratch has them keep their scratch arenas from one to the next. Without a
//     team or a session, lane_run starts and joins a fresh group, as the cold-start benchmark needs.
//   - Sessions: lane_session_run, lane_session_start, lane_session_current, lane_session_settle, and a command's flow of
//     rounds: LaneFlow, lane_flow_begin, lane_flow_lanes, lane_flow_round_begin, lane_flow_round_end, lane_flow_next and
//     lane_flow_end.
//
// The barrier, dispatch/completion and lane_take use atomics. lane_take adds one to its group's counter, and the last
// take of a loop resets it, since every lane takes once more than it gets parts. In lane_arrive, each lane counts itself
// in, and the last one advances the group's generation word with lane_publish while the others wait for it in
// lane_wait. A waiting lane spins for BUSTER_LANE_SPINS pauses, waits in mwaitx for the word's line to be written for up
// to BUSTER_LANE_WAIT_NANOSECONDS (lane_wait_ticks), and then sleeps on the word with a futex, setting its bit 0 first
// so that the lane that advances it knows to wake the sleepers: a sync at which no lane slept makes no system call.
// A group with more lanes than the CPUs the process may run on shares them (lane_group_shares_cpus), and there a lane
// that would wait in mwaitx sleeps at once instead: a wait in mwaitx, or the spin that takes its place in a build without
// it, keeps the lane's CPU for up to BUSTER_LANE_WAIT_NANOSECONDS, and the lanes that haven't arrived need those CPUs
// before they can arrive, so that every sync would cost a timeslice. Another process computing on one of the CPUs is the
// same shortage, which the affinity mask doesn't show: a lane whose wait ran out the mwaitx budget while the machine had
// more runnable threads than the process's CPUs sleeps at once for its next waits as well (BUSTER_LANE_STARVED_WAITS).
#pragma once

#include "arena.h"
#include <pthread.h>

// ---------------------------------------------------------------------------------------------------------------------
// The thread context

// Each thread's scratch arenas: two, so that a function that pushes its results into one of them can take scratch memory
// from the other. Each is reserved when it is first used.
#define BUSTER_SCRATCH_ARENA_COUNT 2
#define BUSTER_SCRATCH_ARENA_CAPACITY (64ull << 30)

typedef struct LaneGroup LaneGroup;
typedef struct LaneTeam LaneTeam;
typedef struct LaneSession LaneSession;

// How deep lane_narrow's narrowings nest.
#define BUSTER_LANE_NARROW_DEPTH 8

// A thread's place in its group: its index and the group's size. A thread outside any group, or one that has made
// itself a group of one with lane_alone, is lane 0 of 1, without a group.
typedef struct Lane Lane;
struct Lane
{
    uint32_t index;
    uint32_t count;
    LaneGroup* group;
};

// A narrowing's record on its lane (lane_narrow): the lane and the single-lane counter it narrowed from, and whether the
// lane is one of the narrowed lanes.
typedef struct LaneNarrowing LaneNarrowing;
struct LaneNarrowing
{
    Lane outer;
    uint64_t taken;
    bool inside;
};

typedef struct ThreadContext ThreadContext;
struct ThreadContext
{
    Lane lane;
    // A command's fixed team, or 0 for standalone calls. running also guards calls made after lane_alone.
    LaneTeam* team;
    // The process's lane session the thread is a lane of (#905), or 0. Under a session nothing creates a thread.
    LaneSession* session;
    // lane_narrow's narrowings, innermost last.
    LaneNarrowing narrowing[BUSTER_LANE_NARROW_DEPTH];
    uint32_t narrow_depth;
    bool running;
    Arena scratch[BUSTER_SCRATCH_ARENA_COUNT];
    // How many times the thread has slept on a futex, waiting for its group: for the tests and the benchmark.
    uint64_t sleeps;
    // lane_take's counter while the thread is a lane of one.
    uint64_t taken;
    // lane_wait's budget in TSC ticks once the thread has measured its TSC's rate, or 0, and the TSC's and
    // CLOCK_MONOTONIC's readings at its first wait past the spins, which it measures the rate from (lane_wait_ticks).
    uint64_t wait_ticks;
    uint64_t wait_origin_ticks;
    uint64_t wait_origin_nanoseconds;
    // lane_wait's measure of a CPU short (#2545): how many more of its waits past the spins sleep at once, as a group that
    // shares CPUs does, since a wait ran out its whole mwaitx budget; and how many the next such wait sets, 0 for
    // BUSTER_LANE_STARVED_WAITS, doubling while each wait that tries mwaitx again runs it out too.
    uint32_t wait_starved;
    uint32_t wait_backoff;
};

// main.c's units share one context, the driver's unit's, since a command's code runs in more than one of them (main.c:
// a module's entry points compile in one unit, their home, which the others call); a unit of its own, such as a
// benchmark's, has its own.
extern _Thread_local ThreadContext thread_context;

#if BUSTER_SANITIZER_RESOURCES
// The injected failures, the process's rather than a thread's: lanes reserve their arenas on their own threads. A test
// sets them before the lanes start and puts them back after they end.
typedef struct LaneTestResources LaneTestResources;
struct LaneTestResources
{
    bool no_threads;
    bool arena_limited;
    uint64_t arena_limit;
};

extern LaneTestResources lane_test_resources;
#endif

// What the process's lanes keep (#905): the threads the compiler has created in it (a session's, a team's and a cold
// group's, joined or not), for the tests' accounting; and two tests' hooks, in every build: a directory of CPU topology
// files that lane_core_count reads in place of sysfs' (0 for sysfs'), and a session's lane of index `fail_at` that
// fails to be created, as pthread_create fails when the process may start no more threads (UINT32_MAX for none).
// Process-wide, as main.c's units share it, and in .data rather than .bss, as its initializer isn't zero: the first
// write to a 2 MB region of the executable's .bss clears a transparent huge page, which a compile that touched nothing
// else there paid for (2 MB of peak RSS, on the 9700X).
typedef struct LaneProcess LaneProcess;
struct LaneProcess
{
    uint64_t threads_created;
    const char* topology;
    uint32_t fail_at;
};
extern LaneProcess lane_process;

typedef struct Scratch Scratch;
struct Scratch
{
    Arena* arena;
    // The arena's length when the scratch began, which scratch_end returns it to.
    uint64_t length;
};

// Scratch memory from one of the thread's scratch arenas that isn't `conflict` (the arena the caller pushes its results
// into, or 0), until scratch_end frees it. If the arena can't be reserved, its pushes fail.
Scratch scratch_begin(const Arena* conflict);
void scratch_end(Scratch scratch);

void scratch_release(void);

#define BUSTER_LANE_CACHE_LINE_BYTES 64
// Zen's adjacent-line prefetcher fetches lines in pairs, so a line written by every lane is kept from its neighbours.
#define BUSTER_LANE_LINE_PAIR_BYTES 128
#define BUSTER_LANE_MAX_COUNT 256
// lane_parts_by_cost cuts a loop into this many parts per lane (docs/object-writer-and-linker.md, "Lanes", rule 1):
// enough that a lane that runs slow takes fewer, few enough that cutting and taking them costs a phase 2 to 7 µs with 8
// lanes on the 9700X.
#define BUSTER_LANE_PARTS_PER_LANE 64
#define BUSTER_LANE_MAX_PARTS (BUSTER_LANE_PARTS_PER_LANE * BUSTER_LANE_MAX_COUNT)

typedef struct Range64 Range64;
struct Range64
{
    uint64_t begin;
    uint64_t end;
};

// What a group's lanes share: the barrier's two cache lines, and lane_run's. Every lane writes the arrival line at every
// sync, while the generation line is written once per sync, by the last lane to arrive, and read by the lanes waiting
// for it, so arrivals never disturb the waiting. A broadcast's source offers its value on the arrival line, which it
// writes anyway as it arrives; the last lane to arrive, which has that line, copies the value next to the generation, and
// a waiting lane gets both in one read of the line. On the 9700X that makes a broadcast cost what a sync does, at every
// lane count, where two slots on the generation line, written by the source, made it about 40% dearer than a sync with 3
// to 8 lanes; putting everything on one line instead made syncs with 7 and 8 lanes 13-16% dearer (benchmark-lanes;
// docs/object-writer-and-linker.md, "Lanes").
struct LaneGroup
{
    // How many lanes have arrived at the current sync. The last one resets it to 0 before it advances the generation.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint32_t arrived;
    // A broadcast's value, which its source lane writes before it arrives.
    uint64_t offered;
    // Twice the number of syncs completed. Bit 0 is set while a lane sleeps on the word.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint32_t generation;
    // `offered` as it was when every lane had arrived, which the lanes read after the sync. The last lane to arrive at the
    // next sync, which is the next to write it, does so only after every lane has arrived there, and so read it.
    uint64_t value;
    // lane_run's: the gate its threads wait at until it has created them all, and the entry point they run.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint32_t gate;
    void (*entry)(void* argument);
    void* argument;
    // lane_take's counter, which every lane adds to: on a pair of lines of its own, so that taking never disturbs the
    // barrier.
    _Alignas(BUSTER_LANE_LINE_PAIR_BYTES) uint64_t taken;
    // Whether the group's lanes share CPUs (lane_group_shares_cpus), which a lane that waits for its group reads
    // (lane_wait): with the barrier's lines written every sync, this one is written as the group starts. A narrowed
    // group's lanes each copy the session's answer in as they start (lane_narrow), all the same value, so a read and a
    // write of it there are atomic.
    bool shares_cpus;
};

// A session's lane start (lane_session_run): its session and index, and with a CPU list whether its thread pinned
// itself, which it publishes in `ready`.
typedef struct LaneSessionStart LaneSessionStart;
struct LaneSessionStart
{
    LaneSession* session;
    uint32_t index;
    uint32_t ready;
    bool pinned;
};

// A process's lanes (#905): the calling thread as lane 0 and capacity - 1 threads, created once, before the command's
// work, which run its outer flow (entry) together, every lane calling it, until it ends. A session of one creates no
// thread. Under a session nothing creates a thread: a command's wide parts are rounds of its flow (LaneFlow) on the
// session's lanes, and lane_run runs an operation on a lane alone.
struct LaneSession
{
    // Every lane's group: the outer flow's rendezvous and the announcements of its rounds (LaneFlow).
    LaneGroup group;
    // lane_narrow's groups, one per depth. A narrowing's lanes leave its group as they found it (every sync complete,
    // the take counter back at 0), so the next narrowing at its depth takes it as it is.
    LaneGroup narrowed[BUSTER_LANE_NARROW_DEPTH];
    // The start's gate, which the created lanes wait at until lane 0 knows every lane exists: BUSTER_LANE_GATE_RUN or
    // BUSTER_LANE_GATE_CANCEL.
    uint32_t gate;
    // The lanes the command may take (its capacity); of them, the lanes the session asks for, at most one per core with
    // BUSTER_LANE_SESSION_PER_CORE, shifted left by one for lane_publish's bit 0 (0 until a lazy session's lane 1 has
    // counted the cores, lane_session_asked); the lanes that run (1 after a failed start); and the lanes that existed
    // (lane 0's among them).
    uint32_t capacity;
    uint32_t asked;
    uint32_t count;
    uint32_t created;
    pid_t process;
    void (*entry)(void* argument);
    void* argument;
    // Whether the lanes stay parked when the flow ends, for the process's exit to end (a terminal command's), rather than
    // being joined; whether lane 1 creates the lanes after it while lane 0 runs (BUSTER_LANE_SESSION_LAZY); whether the
    // session runs on a lane per core at most (BUSTER_LANE_SESSION_PER_CORE); whether lane 0 knows how its lanes' start
    // went (lane_session_settle), and whether it has yet to start them (BUSTER_LANE_SESSION_ON_DEMAND,
    // lane_session_start), which only lane 0 reads and writes: no other lane exists until it starts them.
    bool park_at_end;
    bool lazy;
    bool per_core;
    bool settled;
    bool pending;
    bool has_cpus;
    // Lane 0's thread, the one that settles.
    pthread_t owner;
    uint32_t cpus[BUSTER_LANE_MAX_COUNT];
    pthread_t threads[BUSTER_LANE_MAX_COUNT];
    LaneSessionStart starts[BUSTER_LANE_MAX_COUNT];
};

// The calling thread's lane: its index, and the group's size.
uint32_t lane_index(void);
uint32_t lane_count(void);
// Waits for every lane of the group. With one lane, returns at once.
void lane_sync(void);
// Every lane gets source_lane's value. Like lane_sync, it waits for every lane.
uint64_t lane_broadcast(uint64_t value, uint32_t source_lane);
// The lane that runs narrow task `task_index` of several spread over the lanes, each of which then broadcasts its
// task's result from that lane.
uint32_t lane_from_task_index(uint64_t task_index);
// This lane's part of [0, count): contiguous, in lane order, the first count % lane_count() parts one longer.
Range64 lane_range(uint64_t count);
// The same, split by cost: cost_prefix holds the inclusive prefix sums of the items' costs (so it never decreases), and
// each item goes to the lane whose share of the total cost holds the item's midpoint. Each part's cost is then within
// the largest item's of an equal share. Without any cost, it is lane_range's split.
Range64 lane_range_by_cost(const uint64_t* cost_prefix, uint64_t count);
// Part `part` of [0, count) cut into `parts`: what lane_range would give lane `part` of a group of `parts` lanes.
Range64 range_part(uint64_t count, uint64_t part, uint64_t parts);
// The same by cost: what lane_range_by_cost would give that lane.
Range64 range_part_by_cost(const uint64_t* cost_prefix, uint64_t count, uint64_t part, uint64_t parts);
// How many parts lane_parts_by_cost cuts `count` items into: BUSTER_LANE_PARTS_PER_LANE per lane, but no more than the
// items, and one part (none without items) with one lane.
uint64_t lane_part_count(uint64_t count);
// Cuts [0, count) by cost into lane_part_count(count) parts, as range_part_by_cost cuts, and returns how many. The
// parts are contiguous and in canonical order: part i is [boundaries[i], boundaries[i + 1]), and boundaries gets
// parts + 1 values. order gets the parts in the order to take them: the costliest first (the first of them on a tie),
// then the others by decreasing cost, to within a factor of two (the cost's bit width), ties in index order. Every lane
// calls it with the same boundaries, which the lanes fill together and which is read-only once it returns, and with an
// order of its own, which every lane fills alike. Like lane_sync, it waits for every lane, so it can be the sync that
// starts a phase. A loop over the parts:
//
//     const uint64_t parts = lane_parts_by_cost(cost_prefix, count, boundaries, order);
//     for (uint64_t taken = lane_take(parts); taken < parts; taken = lane_take(parts))
//     {
//         const uint32_t part = order[taken];
//         ... the items from boundaries[part] to boundaries[part + 1] ...
//     }
uint64_t lane_parts_by_cost(const uint64_t* cost_prefix, uint64_t count, uint64_t* boundaries, uint32_t* order);
// lane_parts_by_cost's parts and order for a group of `lanes` lanes (BUSTER_LANE_MAX_COUNT for more, as no group has
// more), made by the calling thread alone, and how many: for a phase cut before its lanes start, whose lanes then take
// the parts with no sync before their first take (the first lane may read the costliest part while the others
// wake). The lanes read boundaries and order as lane_run's dispatch publishes them.
uint64_t parts_by_cost(const uint64_t* cost_prefix, uint64_t count, uint32_t lanes, uint64_t* boundaries, uint32_t* order);
// The same for `parts` parts (no more than `count`, and at most BUSTER_LANE_MAX_PARTS), whatever the lanes: for a caller
// whose parts are fewer per lane than lane_parts_by_cost's (a team that grows as it goes).
uint64_t parts_cut_by_cost(const uint64_t* cost_prefix, uint64_t count, uint64_t parts, uint64_t* boundaries, uint32_t* order);
// The next number this lane takes from its group's counter: 0, 1, 2, ... across the group's lanes, and `parts` or more
// once they are all taken. Every lane of the group takes until it gets `parts` or more, and then no more until the
// lanes have synced: the last take of the loop resets the counter for the next one.
uint64_t lane_take(uint64_t parts);
// Makes the calling thread a group of one (lane 0 of 1, which syncs with no one), to run a phase alone while the rest of
// its group does something else, and returns its lane for lane_restore.
Lane lane_alone(void);
void lane_restore(Lane lane);
// lane_sync and lane_broadcast for lanes that wait out a long stretch, such as lane 0's serial work (#905): a lane that
// waits sleeps on the futex at once, as a team's workers wait between operations, rather than spinning and waiting in
// mwaitx first. With one lane, they return at once.
void lane_park(void);
uint64_t lane_park_broadcast(uint64_t value, uint32_t source_lane);
// Narrows the group to its first `lanes` lanes for a region (#905): each of them becomes a lane of a group of that many,
// the session's group for the narrowing's depth, and gets true; the others get false and nothing changes for them.
// lane_widen ends the region: the narrowed lanes meet at their group's sync, and every lane gets its lane back. Every
// lane of the group calls both. Only a session's groups narrow to more than one lane, nesting to
// BUSTER_LANE_NARROW_DEPTH.
bool lane_narrow(uint32_t lanes);
void lane_widen(void);

uint32_t lane_cpu_count(void);

// sched_setaffinity's masks: 1,024 CPUs, as glibc's cpu_set_t.
#define BUSTER_LANE_CPU_MASK_WORDS 16

// Runs one whole operation on `count` lanes, with the calling thread as lane 0. Its phases call one another directly
// inside entry; this is the runtime's only work callback. With a command team, count selects a prefix of its fixed
// threads and cpus must match that prefix of the team's CPU list (including whether it has one). The call waits for
// all active lanes, then restores the caller's lane, single-lane counter and affinity. A nested, oversized or otherwise
// invalid team dispatch runs nothing and returns false; it never starts extra threads. A team inherited across fork
// also refuses dispatch, since its worker threads do not exist in the child.
//
// Without a team, starts count - 1 threads and joins them before returning, preserving the standalone and cold-start
// path. A failed thread creation runs no entry; a pinning failure on this path runs unpinned and returns false.
//
// Under a session (#905) it creates no thread: a lane alone (lane 0 between its flow's rounds, a session of one) runs
// the operation on its own, and a lane of a group of several is refused, as a nested run is; a command's wide parts are
// rounds of its flow (LaneFlow). cpus must be null or start with the session's first.
bool lane_run(uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus);

// lane_session_run's flags. PARK_AT_END: the lanes stay parked when the flow ends, for the process's exit to end them (a
// terminal command's, whose process exits next), but in sanitizer builds, which join them always; the session must then
// outlive the process. LAZY: lane 0 creates lane 1 alone and runs the flow at once, while lane 1 creates the others; lane
// 0 learns how their start went with lane_session_settle, which it must call before it meets any other lane or counts on
// them (but for lane_count, which says the capacity until then, and lane_session_asked). Without LAZY, or with a CPU
// list, lane 0 creates every lane before the flow. PER_CORE: the session asks for no more lanes than the cores of the
// CPUs the process may run on (lane_core_count), as two lanes on one core's SMT siblings share its pipes, caches and
// power: lazily, from 2 lanes on, lane 1 counts them while lane 0 runs, before it creates the lanes after it, and an
// eager session's lane 0 counts them before it creates any. Ignored with a CPU list. ON_DEMAND, of a lazy session
// (#1444): lane 0 creates no lane as the session starts, but as it calls lane_session_start, from which the lanes start
// as LAZY's do. Lane 0 runs on the capacity until then, as LAZY's does until it settles, and must start them before it
// first settles or asks for lanes (lane_session_settle, lane_session_asked), which otherwise leave the session on lane 0
// alone, asking for one lane: a flow that doesn't call it creates no thread, for a command whose input may not pay for
// its lanes (the C driver's one source file).
#define BUSTER_LANE_SESSION_PARK_AT_END 1u
#define BUSTER_LANE_SESSION_LAZY 2u
#define BUSTER_LANE_SESSION_PER_CORE 4u

// Runs entry(argument) on every lane of a new session of `capacity` lanes (#905), the process's outer flow: the calling
// thread is lane 0, and the session creates capacity - 1 threads (none for one; with BUSTER_LANE_SESSION_PER_CORE, one
// fewer than the lanes it asks for, but lazily lane 1 where one core leaves it none) with the asynchronous signals
// blocked, so that a signal sent to the process reaches lane 0, and an explicit stack size. With `cpus`, each lane pins
// itself to its CPU, and lane 0 waits for the pins; without, it waits for nothing but each thread's creation, or with
// BUSTER_LANE_SESSION_LAZY for lane 1's alone, and with BUSTER_LANE_SESSION_ON_DEMAND for none until lane_session_start.
// A failed creation or pin cancels every lane created, which the session joins, and runs the flow on lane 0 alone: one
// lane, never a retry. Returns how many lanes ran it (0 if a session of the calling thread's is live: sessions don't
// nest). With REQUIRE_START, a failed start returns 0 without running the flow, rather than falling back to one lane. The
// lanes are joined when the flow ends, but with BUSTER_LANE_SESSION_PARK_AT_END (`flags`).
uint32_t lane_session_run(LaneSession* session, uint32_t capacity, const uint32_t* cpus, void (*entry)(void* argument),
                                                         void* argument, uint32_t flags);
// On lane 0 of an on-demand session (BUSTER_LANE_SESSION_ON_DEMAND) that it hasn't settled or asked for lanes yet, starts
// its lanes as a lazy session's start does: lane 0 creates lane 1, which counts the cores, creates the lanes after it and
// opens the gate while lane 0 goes on, which learns how their start went as it settles (lane_session_settle). Its first
// call alone does this; elsewhere, and after, it does nothing.
void lane_session_start(void);
// The lanes the calling thread's session runs on: for lane 0 of a lazy session, once lane 1 has said how their start
// went, which it waits for the first time; lane 0's lane in the session's group then counts them, and on a failed start
// becomes a lane alone, the session's count 1. 1 outside a session, and for an on-demand session that lane 0 settles
// before it starts its lanes, which then stays on lane 0 alone.
uint32_t lane_session_settle(void);
// The lanes the calling thread's session asks for: its capacity, at most one per core with BUSTER_LANE_SESSION_PER_CORE.
// Lane 0 of a lazy session waits only for lane 1 to have counted the cores, not for their lanes' start
// (lane_session_settle), which may still leave it on one. 1 outside a session, and for an on-demand session that lane 0
// asks before it starts its lanes, which then stays on lane 0 alone.
uint32_t lane_session_asked(void);
// The cores of the CPUs in `mask`, `words` 64-bit words of a sched_getaffinity mask, at least 1: each CPU's core is the
// set of its siblings that `topology`'s cpuN/topology/core_cpus_list gives ("0,8", "0-1" or "5", sysfs' format), read
// for one CPU of each core, the others skipped. A CPU whose list can't be read, doesn't parse or leaves it out counts as
// a core of its own.
uint32_t lane_cores(const char* topology, const uint64_t* mask, uint32_t words);
// The cores of the CPUs this process may run on, at least 1: lane_cores of sched_getaffinity's mask, in sysfs (or in a
// test's LaneProcess.topology).
uint32_t lane_core_count(void);
// The session the calling thread is a lane of, or 0. A child forked from a lane of a session forgets it here, and runs as
// one lane: its other lanes don't exist in the child.
LaneSession* lane_session_current(void);

// A command's flow of rounds (#905), which every lane of a session's group runs: lane 0 runs the command alone from
// lane_flow_begin, and each of its wide parts is a round, which lane 0 announces with its kind (the command's own,
// nonzero) and its lanes. Lane 0 runs its part of a round itself, between lane_flow_round_begin and
// lane_flow_round_end; the flow's other lanes take each round from lane_flow_next and run its operation by its kind
// when they are among its lanes, then lane_widen; lane_flow_end, which they get as kind 0, ends the flow. Lane 0 calling
// its own operation directly, and the others by kind, keeps a command's calls from leading back to its round through a
// shared dispatch, which the call graph check refuses. A flow without other lanes (a session of one, one whose lanes
// didn't start, or none) runs its rounds on lane 0 alone. Only a round's lanes read its operation, before they arrive at
// its end, which lane 0 waits for before it announces another.
typedef struct LaneFlow LaneFlow;
struct LaneFlow
{
    // The flow's group, which lane 0 leaves to run alone, and lane 0's lane alone during a round.
    Lane group;
    Lane alone;
    // The operation of the round lane 0 announced last.
    void* argument;
};
void lane_flow_begin(LaneFlow* flow);
// The lanes the flow's rounds may take: its group's, or one; a lazy session's lane 0 learns here how its lanes started.
uint32_t lane_flow_lanes(const LaneFlow* flow);
// Lane 0: a round of `kind` on `lanes` of the flow's lanes (at most its own), `argument` its operation's, which lane 0,
// always among its lanes, runs before lane_flow_round_end.
void lane_flow_round_begin(LaneFlow* flow, uint32_t kind, void* argument, uint32_t lanes);
void lane_flow_round_end(LaneFlow* flow);
// The flow's other lanes: the next round's kind, 0 at the flow's end, and with one, its operation in `*argument` for a
// lane among its lanes or null for the others; either then calls lane_widen.
uint32_t lane_flow_next(LaneFlow* flow, void** argument);
void lane_flow_end(LaneFlow* flow);

typedef struct LaneTeamWorker LaneTeamWorker;
struct LaneTeamWorker
{
    // Only this worker is woken for a dispatch which includes it. Unused workers remain asleep.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint32_t request;
    LaneTeam* team;
    pthread_t thread;
    uint32_t index;
    // The last request issued by the owner, without lane_wait's sleeper bit.
    uint32_t issued;
    bool pinned;
    // A separate line: the worker publishes completion after it has stopped using the operation's shared data.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint32_t completed;
};

struct LaneTeam
{
    // The operation's barrier, broadcast and part counter, distinct from dispatch and completion.
    LaneGroup group;
    LaneTeamWorker workers[BUSTER_LANE_MAX_COUNT];
    uint32_t cpus[BUSTER_LANE_MAX_COUNT];
    uint32_t capacity;
    uint32_t count;
    pthread_t owner;
    pid_t process;
    bool has_cpus;
    bool stopping;
    // Whether the workers keep their scratch arenas, emptied, from one operation to the next (lane_team_keep_scratch).
    bool keep_scratch;
};

// A zero-initialized handle is closed. Start creates capacity - 1 workers once, validates every requested pin, and
// selects the team on its calling thread only after all workers are ready. Failure joins any partial group and leaves
// the handle closed. It neither changes the caller's lane nor leaves it pinned. Another team, or an operation in
// progress even under lane_alone, refuses a start. Keep the handle alive until stop and use it only on its owner.
bool lane_team_start(LaneTeam* team, uint32_t capacity, const uint32_t* cpus);
// Joins the fixed workers and closes the handle. A closed, non-current or running team's stop is a no-op. In a forked
// child, forgets the inherited handle without joining vanished workers. Stopping twice is safe; a closed handle may
// be started again. The caller's own scratch arenas keep their existing lifetime.
void lane_team_stop(LaneTeam* team);
// Has the team's workers keep their scratch arenas from one operation to the next, emptied, rather than release them
// after each: a command whose operations follow one another (link-foreign's, #501) then finds the pages its last one
// touched, rather than reserving, faulting in and unmapping them again. The workers release them when the team stops.
// Call it on the owner, between operations; a closed, non-current or running team's is a no-op.
void lane_team_keep_scratch(LaneTeam* team);

bool lane_pin(uint32_t cpu);
