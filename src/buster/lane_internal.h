// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// What the files of `lane` share, and what its tests look at.
#pragma once

#include "lane.h"
#include <sys/types.h>

// The base pages each starts with (#672). A thread's temporaries are mostly a few kilobytes, and its larger ones mostly
// room of which it touches the start: a large file's windowed preparation (pp_prepare_windows) pushes three arrays of a
// word for every 64 of its bytes, 3.5 MB for sqlite3.c's 9.5 MB, and touches each one's start. On #672's cloud VM, in
// huge pages those took two, 4 MB; in base pages the C driver's scratch held 1 MB at sqlite3.c's peak.
#define BUSTER_SCRATCH_ARENA_SMALL_BYTES (4ull << 20)

void scratch_empty(void);

// ---------------------------------------------------------------------------------------------------------------------
// Lanes

// How many times a waiting lane reads the generation word, with a pause between reads (11.7 ns on the 9700X), before it
// waits in mwaitx: 1.5 µs, far longer than a sync at which every lane arrives at once takes (35 to 200 ns with 2 to 8
// lanes), so such a sync never waits in mwaitx.
#define BUSTER_LANE_SPINS 128
// How long a lane then waits in mwaitx before it sleeps on a futex: 1 ms. Woken from mwaitx, a lane there leaves 0.2 to
// 0.3 µs after the word changes, against 10 to 14 µs from the futex, and a core waiting either way draws about 2 W, half
// what a spinning one does. What a long wait costs comes after it: a core that waited longer than 0.6 ms on the futex,
// or 1.5 ms in mwaitx, has its clock halved and loses 25 to 50% of the next millisecond's work
// (docs/object-writer-and-linker.md, "Lanes"). Past 1 ms the lane sleeps, since the waits that slow it down do so
// whichever way it waits, and on the futex its core can go into its deepest idle state, at 0.07 W.
#define BUSTER_LANE_WAIT_NANOSECONDS 1000000ull
// A wait that runs out that budget while the machine has more runnable threads than the process's CPUs
// (lane_cpus_short) is a CPU short, as when another process computes on one of the CPUs the group's lanes run on
// (#2545): the lane that hasn't arrived waits for a CPU the waiting lanes hold in mwaitx, and every sync costs the
// budget; a link of 2 ms took 63. The thread's next waits past the spins sleep at once, as a group that shares CPUs does
// (lane_group_shares_cpus), then one tries mwaitx again: this many at first, twice as many after each such try that
// runs it out as well, up to BUSTER_LANE_STARVED_WAITS_MOST. A wait that ends within the budget starts over from the
// first count.
#define BUSTER_LANE_STARVED_WAITS 8u
#define BUSTER_LANE_STARVED_WAITS_MOST 1024u
// The same in TSC ticks at the 9700X's 3.79 GHz, which a thread waits until it has measured its own TSC's rate: the
// TSC runs at a rate of each CPU's own, so that another CPU's 1 ms is another number of ticks.
#define BUSTER_LANE_MWAITX_TICKS 3800000ull
// How far apart in time a thread's two readings of the TSC and CLOCK_MONOTONIC must be for their ratio to give the
// rate: 10 ms, over which the gap between the two clocks' reads (tens of nanoseconds) is an error of 10^-5.
#define BUSTER_LANE_WAIT_CALIBRATION_NANOSECONDS 10000000ull
// mwaitx's arguments: bit 1 of its extensions enables its timer, and its hint asks for C1, which on the 9700X wakes as
// fast as C0's (0xf0) and draws a little less.
#define BUSTER_LANE_MWAITX_TIMER 2u
#define BUSTER_LANE_MWAITX_C1 0u

// lane_parts_by_cost's order: a part's bucket is the count of leading zeros of its cost, 64 for a part without one.
#define BUSTER_LANE_COST_BUCKETS 65

uint64_t lane_wait_ticks(uint64_t now);

uint32_t lane_sleep(uint32_t* word, uint32_t value);

bool lane_cpus_short(void);

uint32_t lane_wait(uint32_t* word, uint32_t value);

void lane_publish(uint32_t* word, uint32_t value);

void lane_advance(uint32_t* word);

void lane_arrive(LaneGroup* group, uint32_t count, uint32_t generation);

uint64_t lane_cost_boundary(const uint64_t* cost_prefix, uint64_t count, uint64_t part, uint64_t parts);

uint64_t lane_part_count_for(uint64_t count, uint64_t lanes);

uint64_t lane_part_boundary(const uint64_t* cost_prefix, uint64_t count, uint64_t i, uint64_t parts);

void lane_parts_order(const uint64_t* cost_prefix, const uint64_t* boundaries, uint64_t parts, uint32_t* order);

void lane_arrive_parked(LaneGroup* group, uint32_t count, uint32_t generation);

void lane_arrive_only(void);

// ---------------------------------------------------------------------------------------------------------------------
// Starting lanes

// The values of LaneGroup.gate: lane_run's threads wait while it is 0.
#define BUSTER_LANE_GATE_RUN 2u
#define BUSTER_LANE_GATE_CANCEL 4u
// A team's initial request, published as completed once a worker has attempted its pin. Later requests advance by 2.
#define BUSTER_LANE_TEAM_READY 2u

bool lane_group_shares_cpus(uint32_t lanes, bool pinned);

#define BUSTER_LANE_SESSION_REQUIRE_START 8u
#define BUSTER_LANE_SESSION_ON_DEMAND 16u

typedef struct LaneStart LaneStart;
struct LaneStart
{
    LaneGroup* group;
    uint32_t index;
    uint32_t count;
    // The CPU to pin the lane to, or -1.
    int32_t cpu;
    // Whether the lane's thread could pin itself, written by that thread.
    bool pinned;
};

uint32_t lane_team_wait(uint32_t* word, uint32_t value);

void* lane_team_thread_main(void* parameter);

void lane_team_join(LaneTeam* team, uint32_t created);

bool lane_team_run(LaneTeam* team, uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus);

void* lane_thread_main(void* parameter);

bool lane_run_cold(uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus);

bool lane_session_alone(LaneSession* session, uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus);

// ---------------------------------------------------------------------------------------------------------------------
// Sessions (#905)

// The stack each of a session's lanes has, whatever RLIMIT_STACK says: 32 MB, of which a lane touches what its
// deepest phase takes (the deleted C checker's phases under the sanitizers passed 8 MB).
#define BUSTER_LANE_STACK_BYTES (32ull << 20)

// lane_cores' number at text[*at], of the decimal digits there, which *at passes and *digits counts; past the most CPUs
// a mask holds, it stays at BUSTER_LANE_CORES_SATURATED.
#define BUSTER_LANE_CORES_SATURATED (1u << 24)
uint32_t lane_cores_number(const char* text, ssize_t length, ssize_t* at, uint32_t* digits);

void* lane_session_thread_main(void* parameter);

uint32_t lane_session_create(LaneSession* session, uint32_t first, uint32_t end);

uint32_t lane_session_spawn(LaneSession* session, uint32_t first, uint32_t end);

void lane_session_forgo(LaneSession* session);

Lane lane_flow_group(const LaneFlow* flow);
