// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// Adapted interface/base-layer patterns from RAD Debugger; locally implemented barrier, allocation and scheduling.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "lane_internal.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
// x86intrin.h has AMD's monitorx and mwaitx besides immintrin.h: lane_wait uses them where the build's target has mwaitx, __MWAITX__.
#include <x86intrin.h>

Scratch scratch_begin(const Arena* conflict)
{
    Arena* arena = &thread_context.scratch[0];
    for (uint32_t i = 1; arena == conflict && i < BUSTER_SCRATCH_ARENA_COUNT; i += 1)
    {
        arena = &thread_context.scratch[i];
    }
    if (arena->base == 0)
    {
        *arena = arena_reserve_small(BUSTER_SCRATCH_ARENA_CAPACITY, BUSTER_SCRATCH_ARENA_SMALL_BYTES);
    }
    Scratch result = {
        .arena = arena,
        .length = arena->length,
    };
    return result;
}

void scratch_end(Scratch scratch)
{
    arena_pop_to(scratch.arena, scratch.length);
}

// Releases a worker's scratch arenas after its whole operation, including when its thread is kept for the next one.
void scratch_release(void)
{
    for (uint32_t i = 0; i < BUSTER_SCRATCH_ARENA_COUNT; i += 1)
    {
        arena_release(&thread_context.scratch[i]);
    }
}

// Empties a worker's scratch arenas after its whole operation, keeping their pages for its next one.
void scratch_empty(void)
{
    for (uint32_t i = 0; i < BUSTER_SCRATCH_ARENA_COUNT; i += 1)
    {
        arena_pop_to(&thread_context.scratch[i], 0);
    }
}

uint32_t lane_index(void)
{
    return thread_context.lane.index;
}

uint32_t lane_count(void)
{
    return thread_context.lane.count;
}

// lane_wait's budget past the spins in TSC ticks, given the TSC read at the wait's start: BUSTER_LANE_WAIT_NANOSECONDS
// at this CPU's TSC rate. A thread measures the rate against CLOCK_MONOTONIC from its first such wait to the first one
// at least BUSTER_LANE_WAIT_CALIBRATION_NANOSECONDS later, waiting the 9700X's BUSTER_LANE_MWAITX_TICKS until then: a
// read of the clock (vDSO, about 20 ns) per wait that has spun 1.5 µs already, and none once measured. The budget is
// kept within mwaitx's 32-bit timer.
uint64_t lane_wait_ticks(uint64_t now)
{
    uint64_t result = thread_context.wait_ticks;
    if (result == 0)
    {
        result = BUSTER_LANE_MWAITX_TICKS;
        struct timespec time;
        clock_gettime(CLOCK_MONOTONIC, &time);
        const uint64_t nanoseconds = (uint64_t)time.tv_sec * 1000000000ull + (uint64_t)time.tv_nsec;
        if (thread_context.wait_origin_nanoseconds == 0)
        {
            thread_context.wait_origin_ticks = now;
            thread_context.wait_origin_nanoseconds = nanoseconds;
        }
        else if (nanoseconds - thread_context.wait_origin_nanoseconds >= BUSTER_LANE_WAIT_CALIBRATION_NANOSECONDS)
        {
            const uint64_t elapsed = nanoseconds - thread_context.wait_origin_nanoseconds;
            const unsigned __int128 ticks = (unsigned __int128)(now - thread_context.wait_origin_ticks) * BUSTER_LANE_WAIT_NANOSECONDS;
            const unsigned __int128 measured = ticks / elapsed;
            result = measured == 0 ? 1 : measured > UINT32_MAX ? UINT32_MAX : (uint64_t)measured;
            thread_context.wait_ticks = result;
        }
    }
    return result;
}

// Waits while *word, but for its bit 0, is `value`, and returns its new value without bit 0: sets bit 0, so that whoever
// changes the word wakes it, and sleeps on a futex while the word is unchanged. lane_wait's last step, and on its own a
// wait that is likely long (#777's board, whose lanes without units wait for parts while the others compile), during
// which a core that spun or waited in mwaitx would draw power that the cores at work lack for their clocks.
uint32_t lane_sleep(uint32_t* word, uint32_t value)
{
    uint32_t current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    while ((current & ~1u) == value)
    {
        if ((current & 1u) == 0)
        {
            // If the word changed meanwhile, the exchange fails and loads its new value into current.
            if (__atomic_compare_exchange_n(word, &current, current | 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
            {
                current |= 1u;
            }
        }
        else
        {
            // Returns at once if the word is no longer `current`, and on a wake or a signal.
            syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, current, 0, 0, 0);
            thread_context.sleeps += 1;
            current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        }
    }
    return current & ~1u;
}

// Whether the machine has more runnable threads than the CPUs the process may run on: /proc/loadavg's fourth field,
// the scheduling entities running or ready to run now, this thread and the other waiting lanes among them, against
// lane_cpu_count. A wait that ran out its mwaitx budget asks (#2545), a few microseconds after a millisecond spent:
// with every lane on a CPU, a long stretch of serial work runs the budget out too, and a lane that then slept at once
// would only pay the futex's wake at the syncs that follow.
bool lane_cpus_short(void)
{
    char text[128];
    const int file = open("/proc/loadavg", O_RDONLY | O_CLOEXEC);
    const ssize_t length = file >= 0 ? read(file, text, sizeof(text)) : -1;
    if (file >= 0)
    {
        close(file);
    }
    const uint64_t runnable = length > 0 ? arena_loadavg_runnable(text, (uint64_t)length) : 0;
    const bool result = runnable > lane_cpu_count();
    return result;
}

// Waits while *word, but for its bit 0, is `value`, and returns its new value without bit 0. Spins first, then waits in
// mwaitx; then sleeps (lane_sleep). A lane of a group that shares CPUs (LaneGroup.shares_cpus) leaves the waiting to
// lane_sleep: a wait in mwaitx, or the spin that takes its place in a build without it, keeps the lane's CPU for up to
// BUSTER_LANE_WAIT_NANOSECONDS, and the lanes that haven't arrived need those CPUs before they can arrive, so that every
// sync would cost a timeslice.
uint32_t lane_wait(uint32_t* word, uint32_t value)
{
    uint32_t current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    for (uint32_t spin = 0; (current & ~1u) == value && spin < BUSTER_LANE_SPINS; spin += 1)
    {
        _mm_pause();
        current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    }
    const LaneGroup* group = thread_context.lane.group;
    const bool shares_cpus = group != 0 && __atomic_load_n(&group->shares_cpus, __ATOMIC_RELAXED);
    const bool starved = thread_context.wait_starved != 0;
    thread_context.wait_starved -= starved && (current & ~1u) == value;
    // A wait that ended while spinning, as at most syncs, doesn't read the clock (rdtsc is 27 µops on Zen 5).
    if (!shares_cpus && !starved && (current & ~1u) == value)
    {
        const uint64_t begin = __rdtsc();
        const uint64_t budget = lane_wait_ticks(begin);
        uint64_t waited = 0;
        while ((current & ~1u) == value && waited < budget)
        {
#if defined(__MWAITX__)
            // The monitor is armed before the read, so a write after the read ends the wait. The wait also ends on an
            // interrupt, or when the timer runs out the rest of the ticks.
            _mm_monitorx(word, 0, 0);
            current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
            if ((current & ~1u) == value)
            {
                _mm_mwaitx(BUSTER_LANE_MWAITX_TIMER, BUSTER_LANE_MWAITX_C1, (uint32_t)(budget - waited));
                current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
            }
#else
            // A build whose target lacks mwaitx spins with pause for the same ticks instead: the same wake-up order, at
            // the cost of a busy core while it waits. The shipped version is one (#5827): it runs on every CPU with
            // isa.h's features, Intel's too, and the start check doesn't ask for mwaitx. A -march=native build on an
            // AMD CPU has the branch above.
            _mm_pause();
            current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
#endif
            waited = __rdtsc() - begin;
        }
        // Ran out the budget: a CPU short (BUSTER_LANE_STARVED_WAITS).
        const bool short_of_cpu = (current & ~1u) == value && lane_cpus_short();
        const uint32_t backoff = thread_context.wait_backoff != 0 ? thread_context.wait_backoff : BUSTER_LANE_STARVED_WAITS;
        thread_context.wait_starved = short_of_cpu ? backoff : 0;
        thread_context.wait_backoff = !short_of_cpu ? 0 : backoff < BUSTER_LANE_STARVED_WAITS_MOST ? 2 * backoff : backoff;
    }
    return (current & ~1u) == value ? lane_sleep(word, value) : current & ~1u;
}

// Sets *word to `value`, whose bit 0 is clear, and wakes the lanes sleeping on it in lane_wait. The exchange returns the
// word's latest value, so it sees bit 0 if a lane set it before the change; a lane that tries to set it after the change
// fails, sees the new value and doesn't sleep.
void lane_publish(uint32_t* word, uint32_t value)
{
    const uint32_t previous = __atomic_exchange_n(word, value, __ATOMIC_RELEASE);
    if ((previous & 1u) != 0)
    {
        syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT_MAX, 0, 0, 0);
    }
}

// Adds two to *word, its bit 0 cleared, and wakes the lanes sleeping on it in lane_wait: for a word that several threads
// advance at once, whose advances lane_publish's exchanges could set back (#777's board). A lane waiting on the old
// value sees the change, and one asleep on it is woken; one that already waits on the new value, if this clears its bit
// 0, finds the word changed under its futex and sets the bit again before it sleeps.
void lane_advance(uint32_t* word)
{
    const uint32_t previous = __atomic_fetch_add(word, 2, __ATOMIC_RELEASE);
    if ((previous & 1u) != 0)
    {
        __atomic_fetch_and(word, ~1u, __ATOMIC_RELAXED);
        syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT_MAX, 0, 0, 0);
    }
}

// Arrives at the sync of `generation`, read before arriving, and returns once every lane of the group has arrived. The
// release in each arrival and the acquire in the last one, and the release in advancing the generation and the acquire
// in each waiting lane's read of it, make every lane's writes before the sync visible to every lane after it.
void lane_arrive(LaneGroup* group, uint32_t count, uint32_t generation)
{
    if (__atomic_add_fetch(&group->arrived, 1, __ATOMIC_ACQ_REL) == count)
    {
        __atomic_store_n(&group->arrived, 0, __ATOMIC_RELAXED);
        group->value = group->offered;
        lane_publish(&group->generation, generation + 2);
    }
    else
    {
        lane_wait(&group->generation, generation);
    }
}

void lane_sync(void)
{
    const Lane lane = thread_context.lane;
    if (lane.count > 1)
    {
        // The generation can't advance until this lane has arrived.
        const uint32_t generation = __atomic_load_n(&lane.group->generation, __ATOMIC_RELAXED) & ~1u;
        lane_arrive(lane.group, lane.count, generation);
    }
}

uint64_t lane_broadcast(uint64_t value, uint32_t source_lane)
{
    const Lane lane = thread_context.lane;
    uint64_t result = value;
    assert(source_lane < lane.count);
    if (lane.count > 1)
    {
        // `offered` was last read by the last lane to arrive at the previous sync, before it let this lane leave.
        const uint32_t generation = __atomic_load_n(&lane.group->generation, __ATOMIC_RELAXED) & ~1u;
        if (lane.index == source_lane)
        {
            lane.group->offered = value;
        }
        lane_arrive(lane.group, lane.count, generation);
        result = lane.group->value;
    }
    return result;
}

uint32_t lane_from_task_index(uint64_t task_index)
{
    return (uint32_t)(task_index % thread_context.lane.count);
}

Range64 range_part(uint64_t count, uint64_t part, uint64_t parts)
{
    assert(parts != 0);
    const uint64_t share = count / parts;
    const uint64_t longer = count % parts;
    const uint64_t begin = part * share + (part < longer ? part : longer);
    Range64 result = {
        .begin = begin,
        .end = begin + share + (part < longer ? 1 : 0),
    };
    return result;
}

Range64 lane_range(uint64_t count)
{
    return range_part(count, thread_context.lane.index, thread_context.lane.count);
}

// The first item of part `part` of `parts` by cost: the first whose midpoint, in cost, is past `part` shares of the
// total. With prefix sums P (P[-1] being 0), item i's midpoint is (P[i - 1] + P[i]) / 2 and part k's share starts at
// total * k / parts, so the comparison, multiplied out, is exact. Its products fit in 97 bits.
uint64_t lane_cost_boundary(const uint64_t* cost_prefix, uint64_t count, uint64_t part, uint64_t parts)
{
    const unsigned __int128 target = (unsigned __int128)cost_prefix[count - 1] * 2 * part;
    uint64_t low = 0;
    uint64_t high = count;
    while (low < high)
    {
        const uint64_t middle = low + (high - low) / 2;
        const unsigned __int128 before = middle == 0 ? 0 : cost_prefix[middle - 1];
        if ((before + cost_prefix[middle]) * parts > target)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    return low;
}

Range64 range_part_by_cost(const uint64_t* cost_prefix, uint64_t count, uint64_t part, uint64_t parts)
{
    Range64 result;
    if (count == 0 || cost_prefix[count - 1] == 0)
    {
        result = range_part(count, part, parts);
    }
    else
    {
        result.begin = part == 0 ? 0 : lane_cost_boundary(cost_prefix, count, part, parts);
        result.end = part + 1 == parts ? count : lane_cost_boundary(cost_prefix, count, part + 1, parts);
    }
    return result;
}

Range64 lane_range_by_cost(const uint64_t* cost_prefix, uint64_t count)
{
    return range_part_by_cost(cost_prefix, count, thread_context.lane.index, thread_context.lane.count);
}

// lane_part_count for a group of `lanes` lanes.
uint64_t lane_part_count_for(uint64_t count, uint64_t lanes)
{
    const uint64_t parts = lanes == 1 ? 1 : BUSTER_LANE_PARTS_PER_LANE * lanes;
    return count < parts ? count : parts;
}

uint64_t lane_part_count(uint64_t count)
{
    return lane_part_count_for(count, thread_context.lane.count);
}

// Part i's boundary, the first item of `parts` parts cut by cost (range_part_by_cost's begin), and `count` for i == parts.
uint64_t lane_part_boundary(const uint64_t* cost_prefix, uint64_t count, uint64_t i, uint64_t parts)
{
    const bool costless = count == 0 || cost_prefix[count - 1] == 0;
    return i == parts ? count : costless ? range_part(count, i, parts).begin : i == 0 ? 0 : lane_cost_boundary(cost_prefix, count, i, parts);
}

// The parts' order to take them in, from their boundaries: a counting sort by bucket, which keeps index order within a
// bucket, after the costliest part, which it finds in the same pass: a bucket's costs differ by up to a factor of two,
// and a caller may give the costliest part to a lane of its choosing (the first lane, say, which runs fastest). A part's cost is the prefix at its end less the prefix at the last part's end, so finding the
// buckets reads the prefix sums once per part.
void lane_parts_order(const uint64_t* cost_prefix, const uint64_t* boundaries, uint64_t parts, uint32_t* order)
{
    uint8_t buckets[BUSTER_LANE_MAX_PARTS];
    uint64_t next[BUSTER_LANE_COST_BUCKETS] = { 0 };
    uint64_t before = 0;
    uint64_t costliest = 0;
    uint64_t most = 0;
    for (uint64_t part = 0; part < parts; part += 1)
    {
        const uint64_t end = boundaries[part + 1];
        const uint64_t after = end > boundaries[part] ? cost_prefix[end - 1] : before;
        const uint64_t cost = after - before;
        const uint32_t bucket = cost == 0 ? BUSTER_LANE_COST_BUCKETS - 1 : (uint32_t)__builtin_clzll(cost);
        buckets[part] = (uint8_t)bucket;
        next[bucket] += 1;
        costliest = cost > most ? part : costliest;
        most = cost > most ? cost : most;
        before = after;
    }
    // The costliest part takes the first place, and its bucket counts it no more.
    uint64_t offset = 0;
    if (parts != 0)
    {
        order[0] = (uint32_t)costliest;
        next[buckets[costliest]] -= 1;
        offset = 1;
    }
    for (uint32_t bucket = 0; bucket < BUSTER_LANE_COST_BUCKETS; bucket += 1)
    {
        const uint64_t in_bucket = next[bucket];
        next[bucket] = offset;
        offset += in_bucket;
    }
    for (uint64_t part = 0; part < parts; part += 1)
    {
        // The costliest part writes its own first place again, and leaves its bucket's next place to the others.
        const bool first = part == costliest;
        order[first ? 0 : next[buckets[part]]] = (uint32_t)part;
        next[buckets[part]] += !first;
    }
}

// The lanes find the boundaries together, a range of them each, with one binary search per boundary. Then each lane
// orders the parts (lane_parts_order).
uint64_t lane_parts_by_cost(const uint64_t* cost_prefix, uint64_t count, uint64_t* boundaries, uint32_t* order)
{
    const uint64_t parts = lane_part_count(count);
    const Range64 mine = lane_range(parts + 1);
    for (uint64_t i = mine.begin; i < mine.end; i += 1)
    {
        boundaries[i] = lane_part_boundary(cost_prefix, count, i, parts);
    }
    lane_sync();
    lane_parts_order(cost_prefix, boundaries, parts, order);
    return parts;
}

uint64_t parts_cut_by_cost(const uint64_t* cost_prefix, uint64_t count, uint64_t parts, uint64_t* boundaries, uint32_t* order)
{
    uint64_t cut = parts < count ? parts : count;
    cut = cut < BUSTER_LANE_MAX_PARTS ? cut : BUSTER_LANE_MAX_PARTS;
    for (uint64_t i = 0; i <= cut; i += 1)
    {
        boundaries[i] = lane_part_boundary(cost_prefix, count, i, cut);
    }
    lane_parts_order(cost_prefix, boundaries, cut, order);
    return cut;
}

uint64_t parts_by_cost(const uint64_t* cost_prefix, uint64_t count, uint32_t lanes, uint64_t* boundaries, uint32_t* order)
{
    return parts_cut_by_cost(cost_prefix, count, lane_part_count_for(count, lanes < BUSTER_LANE_MAX_COUNT ? lanes : BUSTER_LANE_MAX_COUNT), boundaries, order);
}

uint64_t lane_take(uint64_t parts)
{
    const Lane lane = thread_context.lane;
    uint64_t result = 0;
    if (lane.count > 1)
    {
        // The data the parts are made of was published by the sync before the loop, or by lane_run's dispatch for parts
        // cut before it (parts_by_cost), so the take orders nothing else.
        result = __atomic_fetch_add(&lane.group->taken, 1, __ATOMIC_RELAXED);
        // Each lane's last take gets `parts` or more, so a loop makes parts + count takes in all, and the one that gets
        // the last number is the loop's last. The next loop's takes come after a sync, which this store precedes.
        if (result == parts + lane.count - 1)
        {
            __atomic_store_n(&lane.group->taken, 0, __ATOMIC_RELAXED);
        }
    }
    else
    {
        result = thread_context.taken;
        thread_context.taken = result < parts ? result + 1 : 0;
    }
    return result;
}

Lane lane_alone(void)
{
    const Lane result = thread_context.lane;
    thread_context.lane = (Lane){
        .index = 0,
        .count = 1,
        .group = 0,
    };
    return result;
}

void lane_restore(Lane lane)
{
    thread_context.lane = lane;
}

// lane_arrive for a lane that waits out a long stretch: it sleeps at once (lane_sleep).
void lane_arrive_parked(LaneGroup* group, uint32_t count, uint32_t generation)
{
    if (__atomic_add_fetch(&group->arrived, 1, __ATOMIC_ACQ_REL) == count)
    {
        __atomic_store_n(&group->arrived, 0, __ATOMIC_RELAXED);
        group->value = group->offered;
        lane_publish(&group->generation, generation + 2);
    }
    else
    {
        lane_sleep(&group->generation, generation);
    }
}

void lane_park(void)
{
    const Lane lane = thread_context.lane;
    if (lane.count > 1)
    {
        const uint32_t generation = __atomic_load_n(&lane.group->generation, __ATOMIC_RELAXED) & ~1u;
        lane_arrive_parked(lane.group, lane.count, generation);
    }
}

uint64_t lane_park_broadcast(uint64_t value, uint32_t source_lane)
{
    const Lane lane = thread_context.lane;
    uint64_t result = value;
    assert(source_lane < lane.count);
    if (lane.count > 1)
    {
        // As lane_broadcast's: `offered` was last read by the last lane to arrive at the previous sync.
        const uint32_t generation = __atomic_load_n(&lane.group->generation, __ATOMIC_RELAXED) & ~1u;
        if (lane.index == source_lane)
        {
            lane.group->offered = value;
        }
        lane_arrive_parked(lane.group, lane.count, generation);
        result = lane.group->value;
    }
    return result;
}

bool lane_narrow(uint32_t lanes)
{
    const Lane outer = thread_context.lane;
    const uint32_t depth = thread_context.narrow_depth;
    const uint32_t count = lanes == 0 ? 1 : lanes < outer.count ? lanes : outer.count;
    const bool inside = outer.index < count;
    assert(depth < BUSTER_LANE_NARROW_DEPTH);
    assert(count == 1 || thread_context.session != 0);
    thread_context.narrowing[depth] = (LaneNarrowing){
        .outer = outer,
        .taken = thread_context.taken,
        .inside = inside,
    };
    thread_context.narrow_depth = depth + 1;
    if (inside)
    {
        // A narrowed group of several lanes shares the CPUs its session's lanes do, which the session worked out as it
        // started (LaneGroup.shares_cpus). Every inside lane copies it, the same value, as the lanes enter the group.
        if (count > 1)
        {
            __atomic_store_n(&thread_context.session->narrowed[depth].shares_cpus,
                             __atomic_load_n(&thread_context.session->group.shares_cpus, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
        }
        thread_context.lane = (Lane){
            .index = outer.index,
            .count = count,
            .group = count > 1 ? &thread_context.session->narrowed[depth] : 0,
        };
        thread_context.taken = 0;
    }
    return inside;
}

// lane_sync's arrival without the wait: the last lane to arrive advances the generation, and the others go on at once.
void lane_arrive_only(void)
{
    const Lane lane = thread_context.lane;
    if (lane.count > 1)
    {
        const uint32_t generation = __atomic_load_n(&lane.group->generation, __ATOMIC_RELAXED) & ~1u;
        if (__atomic_add_fetch(&lane.group->arrived, 1, __ATOMIC_ACQ_REL) == lane.count)
        {
            __atomic_store_n(&lane.group->arrived, 0, __ATOMIC_RELAXED);
            lane.group->value = lane.group->offered;
            lane_publish(&lane.group->generation, generation + 2);
        }
    }
}

// The region ends at its group's sync, which only lane 0 waits at: it goes on from the region with the narrowed lanes'
// writes, while the others arrive and go straight on to the outer group's next rendezvous, asleep, rather than waiting
// for the region's slowest lane. None of them meets the narrowed group again before lane 0 has left it: the next
// narrowing at its depth comes after an outer rendezvous that lane 0 reaches only after this. The lanes the narrowing
// left out never entered the region.
void lane_widen(void)
{
    const uint32_t depth = thread_context.narrow_depth - 1;
    const LaneNarrowing narrowing = thread_context.narrowing[depth];
    if (narrowing.inside && thread_context.lane.index == 0)
    {
        lane_sync();
    }
    else if (narrowing.inside)
    {
        lane_arrive_only();
    }
    thread_context.narrow_depth = depth;
    thread_context.lane = narrowing.outer;
    thread_context.taken = narrowing.taken;
}

// The CPUs the process may run on, counted from its affinity mask (lane_core_count counts those CPUs' cores instead).
// One read is a system call, and a group that pins no CPU of its own makes it once, as it starts.
uint32_t lane_cpu_count(void)
{
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const long written = syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask);
    const uint32_t words = written > 0 ? (uint32_t)((uint64_t)written / 8) : 0;
    uint32_t result = 0;
    for (uint32_t word = 0; word < words && word < BUSTER_LANE_CPU_MASK_WORDS; word += 1)
    {
        result += (uint32_t)__builtin_popcountll(mask[word]);
    }
    return result != 0 ? result : 1;
}

// Whether a group of `lanes` lanes shares the CPUs the process may run on: more lanes than CPUs, none of them pinned to a
// CPU of its own (`pinned`). A lane of such a group that waits sleeps at once (lane_wait), rather than hold the CPU a lane
// that hasn't arrived needs for up to BUSTER_LANE_WAIT_NANOSECONDS; with one lane per CPU its wait costs the group
// nothing.
bool lane_group_shares_cpus(uint32_t lanes, bool pinned)
{
    return !pinned && lanes > 1 && lanes > lane_cpu_count();
}

// Pins the calling thread to `cpu`. Returns false if the kernel refuses (the CPU is offline or not allowed).
bool lane_pin(uint32_t cpu)
{
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    bool result = false;
    if (cpu < BUSTER_LANE_CPU_MASK_WORDS * 64)
    {
        mask[cpu / 64] = 1ull << (cpu % 64);
        result = syscall(SYS_sched_setaffinity, 0, sizeof(mask), mask) == 0;
    }
    return result;
}

// Between whole operations there is no useful work to spin for. Park directly, with the same sleeper-bit protocol as
// lane_wait, so a publish either sees and wakes this waiter or prevents it from sleeping on an obsolete value.
uint32_t lane_team_wait(uint32_t* word, uint32_t value)
{
    uint32_t current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    while ((current & ~1u) == value)
    {
        if ((current & 1u) == 0)
        {
            if (__atomic_compare_exchange_n(word, &current, current | 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
            {
                current |= 1u;
            }
        }
        else
        {
            syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, current, 0, 0, 0);
            thread_context.sleeps += 1;
            current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        }
    }
    return current & ~1u;
}

void* lane_team_thread_main(void* parameter)
{
    LaneTeamWorker* worker = parameter;
    LaneTeam* team = worker->team;
    thread_context.team = team;
    worker->pinned = !team->has_cpus || lane_pin(team->cpus[worker->index]);
    // Request 2 is the initial parked state; publishing completion 2 reports that this worker has attempted its pin.
    uint32_t request = BUSTER_LANE_TEAM_READY;
    lane_publish(&worker->completed, request);
    bool stopping = false;
    while (!stopping)
    {
        request = lane_team_wait(&worker->request, request);
        stopping = team->stopping;
        if (!stopping)
        {
            thread_context.lane = (Lane){
                .index = worker->index,
                .count = team->count,
                .group = &team->group,
            };
            thread_context.taken = 0;
            thread_context.running = true;
            team->group.entry(team->group.argument);
            if (team->keep_scratch)
            {
                scratch_empty();
            }
            else
            {
                scratch_release();
            }
            thread_context.running = false;
            thread_context.lane = (Lane){ .count = 1 };
            // Everything the operation wrote, including scratch cleanup, precedes the owner's completion wait.
            lane_publish(&worker->completed, request);
        }
    }
    scratch_release();
    thread_context.team = 0;
    return 0;
}

// The owner alone calls this, after all dispatched callbacks have returned. Startup uses it for a partial group too.
void lane_team_join(LaneTeam* team, uint32_t created)
{
    team->stopping = true;
    for (uint32_t i = 1; i < created; i += 1)
    {
        LaneTeamWorker* worker = &team->workers[i];
        worker->issued += 2;
        lane_publish(&worker->request, worker->issued);
    }
    for (uint32_t i = 1; i < created; i += 1)
    {
        pthread_join(team->workers[i].thread, 0);
    }
    *team = (LaneTeam){ 0 };
}

bool lane_team_start(LaneTeam* team, uint32_t capacity, const uint32_t* cpus)
{
    bool result = team != 0 && capacity >= 1 && capacity <= BUSTER_LANE_MAX_COUNT && thread_context.team == 0 && !thread_context.running &&
                  lane_session_current() == 0;
#if BUSTER_SANITIZER_RESOURCES
    result = result && (capacity == 1 || !lane_test_resources.no_threads);
#endif
    result = result && team->capacity == 0;
    if (result)
    {
        *team = (LaneTeam){
            .capacity = capacity,
            .owner = pthread_self(),
            .process = getpid(),
            .has_cpus = cpus != 0,
        };
        if (cpus != 0)
        {
            memcpy(team->cpus, cpus, capacity * sizeof(*cpus));
            uint64_t affinity[BUSTER_LANE_CPU_MASK_WORDS];
            const bool saved = syscall(SYS_sched_getaffinity, 0, sizeof(affinity), affinity) > 0;
            result = saved && lane_pin(cpus[0]);
            if (saved)
            {
                result = syscall(SYS_sched_setaffinity, 0, sizeof(affinity), affinity) == 0 && result;
            }
        }
        uint32_t created = 1;
        for (uint32_t i = 1; result && i < capacity; i += 1)
        {
            LaneTeamWorker* worker = &team->workers[i];
            worker->team = team;
            worker->index = i;
            worker->request = BUSTER_LANE_TEAM_READY;
            worker->issued = BUSTER_LANE_TEAM_READY;
            result = pthread_create(&worker->thread, 0, lane_team_thread_main, worker) == 0;
            created += result ? 1 : 0;
        }
        __atomic_add_fetch(&lane_process.threads_created, created - 1, __ATOMIC_RELAXED);
        for (uint32_t i = 1; i < created; i += 1)
        {
            lane_wait(&team->workers[i].completed, 0);
            result = team->workers[i].pinned && result;
        }
        if (result)
        {
            thread_context.team = team;
        }
        else
        {
            lane_team_join(team, created);
        }
    }
    return result;
}

void lane_team_stop(LaneTeam* team)
{
    if (team != 0 && thread_context.team == team && !thread_context.running)
    {
        if (team->process != getpid())
        {
            // fork copied the memory but not the other threads. There is no live group to signal or join here.
            thread_context.team = 0;
            *team = (LaneTeam){ 0 };
        }
        else if (pthread_equal(team->owner, pthread_self()))
        {
            thread_context.team = 0;
            lane_team_join(team, team->capacity);
        }
    }
}

void lane_team_keep_scratch(LaneTeam* team)
{
    if (team != 0 && thread_context.team == team && !thread_context.running)
    {
        team->keep_scratch = true;
    }
}

bool lane_team_run(LaneTeam* team, uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus)
{
    bool result = !thread_context.running && team->process == getpid() && pthread_equal(team->owner, pthread_self()) &&
                  count >= 1 && count <= team->capacity && entry != 0 && team->has_cpus == (cpus != 0);
    for (uint32_t i = 0; result && cpus != 0 && i < count; i += 1)
    {
        result = cpus[i] == team->cpus[i];
    }
    uint64_t affinity[BUSTER_LANE_CPU_MASK_WORDS];
    const bool saved = result && cpus != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(affinity), affinity) > 0;
    result = result && (cpus == 0 || (saved && lane_pin(cpus[0])));
    if (result)
    {
        team->group = (LaneGroup){
            .entry = entry,
            .argument = argument,
            .shares_cpus = lane_group_shares_cpus(count, team->has_cpus),
        };
        team->count = count;
        const Lane previous = thread_context.lane;
        const uint64_t taken = thread_context.taken;
        thread_context.lane = (Lane){
            .count = count,
            .group = &team->group,
        };
        thread_context.taken = 0;
        thread_context.running = true;
        for (uint32_t i = 1; i < count; i += 1)
        {
            LaneTeamWorker* worker = &team->workers[i];
            worker->issued += 2;
            lane_publish(&worker->request, worker->issued);
        }
        entry(argument);
        for (uint32_t i = 1; i < count; i += 1)
        {
            LaneTeamWorker* worker = &team->workers[i];
            lane_wait(&worker->completed, worker->issued - 2);
        }
        thread_context.running = false;
        thread_context.taken = taken;
        thread_context.lane = previous;
    }
    if (saved)
    {
        result = syscall(SYS_sched_setaffinity, 0, sizeof(affinity), affinity) == 0 && result;
    }
    return result;
}

// The entry point of lane_run's threads.
void* lane_thread_main(void* parameter)
{
    LaneStart* start = parameter;
    start->pinned = start->cpu < 0 || lane_pin((uint32_t)start->cpu);
    // The lane is the group's before the gate, which a group that shares CPUs then waits at with lane_sleep (lane_wait):
    // the lanes created so far would otherwise hold their CPUs while the others are created.
    thread_context.lane = (Lane){
        .index = start->index,
        .count = start->count,
        .group = start->group,
    };
    if (lane_wait(&start->group->gate, 0) == BUSTER_LANE_GATE_RUN)
    {
        thread_context.running = true;
        start->group->entry(start->group->argument);
    }
    scratch_release();
    return 0;
}

bool lane_run_cold(uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus)
{
    LaneGroup group = {
        .entry = entry,
        .argument = argument,
        .shares_cpus = lane_group_shares_cpus(count, cpus != 0),
    };
    LaneStart starts[BUSTER_LANE_MAX_COUNT];
    pthread_t threads[BUSTER_LANE_MAX_COUNT];
    // A session's lanes are the only threads under a session: a cold group of several is refused there.
    bool valid = count >= 1 && count <= BUSTER_LANE_MAX_COUNT && entry != 0 && (count == 1 || lane_session_current() == 0);
#if BUSTER_SANITIZER_RESOURCES
    valid = valid && (count == 1 || !lane_test_resources.no_threads);
#endif
    uint32_t created = 1;
    for (uint32_t i = 1; valid && i < count && created == i; i += 1)
    {
        starts[i] = (LaneStart){
            .group = &group,
            .index = i,
            .count = count,
            .cpu = cpus != 0 ? (int32_t)cpus[i] : -1,
            .pinned = false,
        };
        created += pthread_create(&threads[i], 0, lane_thread_main, &starts[i]) == 0 ? 1 : 0;
    }
    __atomic_add_fetch(&lane_process.threads_created, created - 1, __ATOMIC_RELAXED);
    const bool started = valid && created == count;
    lane_publish(&group.gate, started ? BUSTER_LANE_GATE_RUN : BUSTER_LANE_GATE_CANCEL);
    bool pinned = true;
    if (started)
    {
        uint64_t affinity[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
        const bool saved = cpus != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(affinity), affinity) > 0;
        pinned = cpus == 0 || (saved && lane_pin(cpus[0]));
        const Lane previous = thread_context.lane;
        const uint64_t taken = thread_context.taken;
        const bool running = thread_context.running;
        thread_context.lane = (Lane){
            .index = 0,
            .count = count,
            .group = &group,
        };
        thread_context.taken = 0;
        thread_context.running = true;
        entry(argument);
        thread_context.running = running;
        thread_context.taken = taken;
        thread_context.lane = previous;
        if (saved)
        {
            pinned = syscall(SYS_sched_setaffinity, 0, sizeof(affinity), affinity) == 0 && pinned;
        }
    }
    for (uint32_t i = 1; i < created; i += 1)
    {
        pthread_join(threads[i], 0);
        pinned = pinned && starts[i].pinned;
    }
    return started && pinned;
}

// lane_run under a session: an operation of a lane alone, run on it as lane 0 of 1.
bool lane_session_alone(LaneSession* session, uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus)
{
    const bool result = count >= 1 && entry != 0 && thread_context.lane.count == 1 && (cpus == 0 || (session->has_cpus && cpus[0] == session->cpus[0]));
    if (result)
    {
        const Lane previous = thread_context.lane;
        const uint64_t taken = thread_context.taken;
        thread_context.lane = (Lane){ .count = 1 };
        thread_context.taken = 0;
        entry(argument);
        thread_context.lane = previous;
        thread_context.taken = taken;
    }
    return result;
}

bool lane_run(uint32_t count, void (*entry)(void* argument), void* argument, const uint32_t* cpus)
{
    LaneSession* session = lane_session_current();
    return session != 0                ? lane_session_alone(session, count, entry, argument, cpus) :
           thread_context.team != 0 ? lane_team_run(thread_context.team, count, entry, argument, cpus) :
                                        lane_run_cold(count, entry, argument, cpus);
}

LaneSession* lane_session_current(void)
{
    LaneSession* session = thread_context.session;
    if (session != 0 && session->process != getpid())
    {
        // fork copied this lane but not the others, as with a team (lane_team_stop): there is no group to meet here.
        thread_context.session = 0;
        thread_context.lane = (Lane){ .count = 1 };
        thread_context.narrow_depth = 0;
        thread_context.running = false;
        thread_context.taken = 0;
        session = 0;
    }
    return session;
}

uint32_t lane_cores_number(const char* text, ssize_t length, ssize_t* at, uint32_t* digits)
{
    uint32_t value = 0;
    *digits = 0;
    while (*at < length && text[*at] >= '0' && text[*at] <= '9')
    {
        value = value < BUSTER_LANE_CORES_SATURATED ? value * 10 + (uint32_t)(text[*at] - '0') : BUSTER_LANE_CORES_SATURATED;
        *digits += 1;
        *at += 1;
    }
    return value;
}

// A list's read is its open, kernfs' formatting and the close: on the 9700X 9.4 µs for its 8 cores, and 19 to 55 µs as
// a process's first count; on a 16-CPU Zen 4 31 µs, and 50 to 65 µs. The time is the system calls', with no vector path
// to take, and a session counts on lane 1, off lane 0's path (BUSTER_LANE_SESSION_PER_CORE).
uint32_t lane_cores(const char* topology, const uint64_t* mask, uint32_t words)
{
    const uint32_t cpus = (words < BUSTER_LANE_CPU_MASK_WORDS ? words : BUSTER_LANE_CPU_MASK_WORDS) * 64;
    uint64_t counted[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    uint32_t cores = 0;
    for (uint32_t cpu = 0; cpu < cpus; cpu += 1)
    {
        const uint64_t bit = UINT64_C(1) << (cpu % 64);
        if ((mask[cpu / 64] & bit) != 0 && (counted[cpu / 64] & bit) == 0)
        {
            char path[256];
            char text[512];
            const int written = snprintf(path, sizeof(path), "%s/cpu%u/topology/core_cpus_list", topology, cpu);
            const int fd = written > 0 && (uint32_t)written < sizeof(path) ? open(path, O_RDONLY | O_CLOEXEC) : -1;
            const ssize_t length = fd >= 0 ? read(fd, text, sizeof(text)) : -1;
            if (fd >= 0)
            {
                close(fd);
            }
            // The list's items, "a" or "a-b", up to a newline or its end; a list the buffer cuts, or with anything else,
            // is none. Its CPUs past the mask's don't count.
            uint64_t siblings[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
            bool valid = length > 0 && length < (ssize_t)sizeof(text);
            ssize_t at = 0;
            bool more = valid;
            while (more)
            {
                uint32_t digits = 0;
                const uint32_t first = lane_cores_number(text, length, &at, &digits);
                // A range's second number follows its dash.
                const bool range = digits != 0 && at < length && text[at] == '-';
                at += range ? 1 : 0;
                uint32_t last_digits = digits;
                const uint32_t last = range ? lane_cores_number(text, length, &at, &last_digits) : first;
                valid = digits != 0 && last_digits != 0 && first <= last;
                for (uint32_t sibling = first; valid && sibling <= last && sibling < cpus; sibling += 1)
                {
                    siblings[sibling / 64] |= UINT64_C(1) << (sibling % 64);
                }
                more = valid && at < length && text[at] == ',';
                at += more ? 1 : 0;
            }
            valid = valid && (at == length || text[at] == '\n') && (siblings[cpu / 64] & bit) != 0;
            for (uint32_t word = 0; valid && word < cpus / 64; word += 1)
            {
                counted[word] |= siblings[word];
            }
            counted[cpu / 64] |= bit;
            cores += 1;
        }
    }
    return cores != 0 ? cores : 1;
}

uint32_t lane_core_count(void)
{
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const long written = syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask);
    const char* topology = lane_process.topology != 0 ? lane_process.topology : "/sys/devices/system/cpu";
    return written > 0 ? lane_cores(topology, mask, (uint32_t)((uint64_t)written / 8)) : 1;
}

// Creates the session's lanes from `first` to `end` (their start records' and threads' slots), with the calling
// thread's signal mask, which has every asynchronous signal blocked, and the lanes' stack size: lane 0's creations, or a
// lazy session's lane 1's. Returns how many it created, stopping at the first that fails.
uint32_t lane_session_create(LaneSession* session, uint32_t first, uint32_t end)
{
    pthread_attr_t attributes;
    const bool attributed = pthread_attr_init(&attributes) == 0;
    bool valid = attributed && pthread_attr_setstacksize(&attributes, BUSTER_LANE_STACK_BYTES) == 0;
#if BUSTER_SANITIZER_RESOURCES
    valid = valid && !lane_test_resources.no_threads;
#endif
    uint32_t created = 0;
    for (uint32_t i = first; valid && i < end; i += 1)
    {
        session->starts[i] = (LaneSessionStart){
            .session = session,
            .index = i,
        };
        valid = i != lane_process.fail_at && pthread_create(&session->threads[i], &attributes, lane_session_thread_main, &session->starts[i]) == 0;
        created += valid ? 1 : 0;
    }
    if (attributed)
    {
        pthread_attr_destroy(&attributes);
    }
    __atomic_add_fetch(&lane_process.threads_created, created, __ATOMIC_RELAXED);
    return created;
}

// lane_session_create's lanes, created with every asynchronous signal blocked, which they keep, so that a signal sent to
// the process reaches lane 0; the synchronous ones stay as they are, for the handlers of tests that fault on purpose.
// The calling thread's mask is its own again after.
uint32_t lane_session_spawn(LaneSession* session, uint32_t first, uint32_t end)
{
    sigset_t blocked;
    sigset_t previous;
    sigfillset(&blocked);
    const int synchronous[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGSYS };
    for (uint32_t i = 0; i < sizeof(synchronous) / sizeof(synchronous[0]); i += 1)
    {
        sigdelset(&blocked, synchronous[i]);
    }
    const bool masked = pthread_sigmask(SIG_BLOCK, &blocked, &previous) == 0;
    const uint32_t created = masked ? lane_session_create(session, first, end) : 0;
    if (masked)
    {
        pthread_sigmask(SIG_SETMASK, &previous, 0);
    }
    return created;
}

// A created lane: it pins itself if asked, waits at the gate until lane 0 (or, in a lazy session, lane 1) knows every
// lane exists, and runs the flow. A lazy session's lane 1 creates the lanes after it first, and opens the gate: with
// BUSTER_LANE_SESSION_PER_CORE, once it has counted the cores and published the lanes it asks for, which may leave it
// none to create, or itself none to run (one core).
void* lane_session_thread_main(void* parameter)
{
    LaneSessionStart* start = parameter;
    LaneSession* session = start->session;
    if (session->has_cpus)
    {
        start->pinned = lane_pin(session->cpus[start->index]);
        lane_publish(&start->ready, BUSTER_LANE_GATE_RUN);
    }
    if (session->lazy && start->index == 1)
    {
        const uint32_t cores = session->per_core ? lane_core_count() : session->capacity;
        const uint32_t asked = cores < session->capacity ? cores : session->capacity;
        if (session->per_core)
        {
            lane_publish(&session->asked, asked << 1);
        }
        const uint32_t created = 2 + lane_session_create(session, 2, asked);
        const bool started = asked > 1 && created == asked;
        session->count = started ? asked : 1;
        session->created = created;
        lane_publish(&session->gate, started ? BUSTER_LANE_GATE_RUN : BUSTER_LANE_GATE_CANCEL);
    }
    // Asleep at once: the lanes after this one are created before the gate opens, and a lane that spun meanwhile would
    // take the CPU time they are created with.
    if (lane_sleep(&session->gate, 0) == BUSTER_LANE_GATE_RUN)
    {
        // Read before the flow: once it ends, a lane that stays parked reads nothing of the session's.
        const bool park = session->park_at_end;
        thread_context.session = session;
        thread_context.lane = (Lane){
            .index = start->index,
            .count = session->count,
            .group = &session->group,
        };
        thread_context.taken = 0;
        thread_context.running = true;
        session->entry(session->argument);
        // Lane 0 doesn't join a lane that stays parked; the process's exit ends it.
        uint32_t never = 0;
        while (park)
        {
            lane_sleep(&never, 0);
        }
        thread_context.running = false;
        thread_context.lane = (Lane){ .count = 1 };
        thread_context.session = 0;
    }
    scratch_release();
    return 0;
}

uint32_t lane_session_run(LaneSession* session, uint32_t capacity, const uint32_t* cpus, void (*entry)(void* argument), void* argument,
                                 uint32_t flags)
{
    uint32_t lanes = capacity == 0 ? 1 : capacity < BUSTER_LANE_MAX_COUNT ? capacity : BUSTER_LANE_MAX_COUNT;
    uint32_t result = 0;
    if (lane_session_current() == 0 && thread_context.team == 0 && !thread_context.running && entry != 0)
    {
        memset(session, 0, sizeof(*session));
        session->capacity = lanes;
        session->process = getpid();
        session->owner = pthread_self();
        session->entry = entry;
        session->argument = argument;
        session->park_at_end = (flags & BUSTER_LANE_SESSION_PARK_AT_END) != 0 && !BUSTER_SANITIZER_RESOURCES;
        session->per_core = (flags & BUSTER_LANE_SESSION_PER_CORE) != 0 && cpus == 0 && lanes > 1;
        // Lazily from 3 lanes, or from 2 counting the cores, which lane 1 then does; on demand, once lane 0 starts them.
        session->lazy = (flags & BUSTER_LANE_SESSION_LAZY) != 0 && (flags & BUSTER_LANE_SESSION_REQUIRE_START) == 0 && cpus == 0 && (lanes > 2 || session->per_core);
        session->pending = (flags & BUSTER_LANE_SESSION_ON_DEMAND) != 0 && session->lazy;
        if (session->per_core && !session->lazy)
        {
            const uint32_t cores = lane_core_count();
            lanes = cores < lanes ? cores : lanes;
        }
        // A lazy session counting the cores asks for its lanes once lane 1 has (lane_session_asked).
        session->asked = session->per_core && session->lazy ? 0 : lanes << 1;
        session->has_cpus = cpus != 0;
        if (cpus != 0)
        {
            memcpy(session->cpus, cpus, lanes * sizeof(*cpus));
        }
        uint64_t affinity[BUSTER_LANE_CPU_MASK_WORDS];
        const bool saved = cpus != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(affinity), affinity) > 0;
        bool valid = cpus == 0 || (saved && lane_pin(cpus[0]));
        uint32_t created = 1;
        if (lanes > 1 && !session->pending)
        {
            // Lazily, lane 0 creates lane 1 alone, which creates the others while lane 0 goes on, and decides the gate;
            // the session's count is the lanes asked for until lane 1 opens it.
            session->count = lanes;
            created += valid ? lane_session_spawn(session, 1, session->lazy ? 2 : lanes) : 0;
            for (uint32_t i = 1; cpus != 0 && i < created; i += 1)
            {
                lane_wait(&session->starts[i].ready, 0);
                valid = valid && session->starts[i].pinned;
            }
        }
        bool started = valid && created == lanes;
        if (session->pending)
        {
            // No lane but lane 0 until it starts them (lane_session_start), which runs on the capacity meanwhile.
            session->count = 1;
            session->created = 1;
            started = true;
        }
        else if (session->lazy && created == 2)
        {
            // Lane 1 opens the gate; lane 0 runs on the capacity until it settles (lane_session_settle).
            started = true;
        }
        else
        {
            // The created lanes read `lazy` as they start: it changes only for a lazy session whose lane 1 didn't start,
            // which has no other lane, and never counted the cores: the session asked for its capacity.
            if (session->lazy)
            {
                session->lazy = false;
                session->asked = lanes << 1;
            }
            session->count = started ? lanes : 1;
            session->created = created;
            __atomic_store_n(&session->group.shares_cpus, lane_group_shares_cpus(session->count, session->has_cpus), __ATOMIC_RELAXED);
            lane_publish(&session->gate, started ? BUSTER_LANE_GATE_RUN : BUSTER_LANE_GATE_CANCEL);
            for (uint32_t i = 1; !started && i < created; i += 1)
            {
                pthread_join(session->threads[i], 0);
            }
        }
        session->settled = !session->lazy;
        const uint32_t count = started ? lanes : 1;
        const Lane previous = thread_context.lane;
        const uint64_t taken = thread_context.taken;
        thread_context.session = session;
        thread_context.lane = (Lane){
            .count = count,
            .group = count > 1 ? &session->group : 0,
        };
        thread_context.taken = 0;
        thread_context.running = true;
        const bool run_entry = started || (flags & BUSTER_LANE_SESSION_REQUIRE_START) == 0;
        if (run_entry)
        {
            entry(argument);
        }
        // A lazy flow that never met its lanes: they are lane 1's to start, and the session's to end; an on-demand one's
        // that lane 0 never started stays on it alone.
        lane_session_settle();
        thread_context.running = false;
        thread_context.taken = taken;
        thread_context.lane = previous;
        thread_context.session = 0;
        for (uint32_t i = 1; session->count > 1 && !session->park_at_end && i < session->created; i += 1)
        {
            pthread_join(session->threads[i], 0);
        }
        if (saved)
        {
            syscall(SYS_sched_setaffinity, 0, sizeof(affinity), affinity);
        }
        result = run_entry ? session->count : 0;
    }
    return result;
}

// An on-demand session that lane 0 settles or asks before it has started its lanes: it never will, and stays on lane 0
// alone, which asked for one lane. Lane 0 settles it as a lazy session whose lane 1 didn't start: its gate cancelled, its
// count 1 and no lane created but lane 0's, as they are until lane_session_start.
void lane_session_forgo(LaneSession* session)
{
    session->pending = false;
    session->asked = 1u << 1;
    lane_publish(&session->gate, BUSTER_LANE_GATE_CANCEL);
}

void lane_session_start(void)
{
    LaneSession* session = lane_session_current();
    if (session != 0 && pthread_equal(session->owner, pthread_self()) && session->pending)
    {
        session->pending = false;
        // Lane 1 counts the cores, creates the lanes after it and publishes the count, the lanes it created and the
        // gate's state (lane_session_thread_main): the session's start, as lane_session_run's lazy one, from here. If it
        // doesn't start, the session runs on lane 0 alone, which never counted the cores: it asked for its capacity.
        if (lane_session_spawn(session, 1, 2) == 0)
        {
            session->asked = session->capacity << 1;
            lane_publish(&session->gate, BUSTER_LANE_GATE_CANCEL);
        }
    }
}

uint32_t lane_session_settle(void)
{
    LaneSession* session = lane_session_current();
    uint32_t result = 1;
    // `settled` is lane 0's alone, which it writes while the other lanes run: they never read it.
    if (session != 0 && pthread_equal(session->owner, pthread_self()) && !session->settled)
    {
        if (session->pending)
        {
            lane_session_forgo(session);
        }
        // Lane 1 publishes the count and the lanes it created before it opens the gate.
        const bool run = lane_sleep(&session->gate, 0) == BUSTER_LANE_GATE_RUN;
        session->settled = true;
        for (uint32_t i = 1; !run && i < session->created; i += 1)
        {
            pthread_join(session->threads[i], 0);
        }
        // Whether the lanes that run share the CPUs they run on, whichever group lane 0 is in as it settles: the
        // session's, or a flow's, which lane 0 began before it settled (lane_flow_begin makes it a group of one, as the C
        // driver's and link-foreign's flows do), and whose rounds then narrow from the session's answer.
        __atomic_store_n(&session->group.shares_cpus, lane_group_shares_cpus(run ? session->count : 1, session->has_cpus), __ATOMIC_RELAXED);
        // The lanes that run: with one per core, fewer than the capacity lane 0 started on.
        if (thread_context.lane.group == &session->group)
        {
            thread_context.lane = run ? (Lane){ .index = 0, .count = session->count, .group = &session->group } : (Lane){ .count = 1 };
        }
    }
    result = session != 0 ? session->count : 1;
    return result;
}

uint32_t lane_session_asked(void)
{
    LaneSession* session = lane_session_current();
    if (session != 0 && pthread_equal(session->owner, pthread_self()) && session->pending)
    {
        lane_session_forgo(session);
    }
    // A lazy session's lane 1 publishes it before it creates the lanes after it, which read it after the gate.
    return session != 0 ? lane_sleep(&session->asked, 0) >> 1 : 1;
}

void lane_flow_begin(LaneFlow* flow)
{
    flow->group = lane_alone();
    flow->alone = flow->group;
    flow->argument = 0;
}

// The flow's group, which lane 0 kept before its session settled (lane_flow_begin), as settled: a lazy session's lane 0
// learns here how its lanes started, and a group of the session's then counts the lanes that run, with one per core
// (BUSTER_LANE_SESSION_PER_CORE) fewer than lane 0 started on; one without other lanes to run the flow's rounds on.
Lane lane_flow_group(const LaneFlow* flow)
{
    const uint32_t lanes = lane_session_settle();
    LaneSession* session = lane_session_current();
    const bool grouped = session != 0 && flow->group.group == &session->group;
    const Lane group = grouped ? (Lane){ .index = flow->group.index, .count = lanes, .group = flow->group.group } : flow->group;
    return lanes > 1 && group.count > 1 ? group : (Lane){ .count = 1 };
}

uint32_t lane_flow_lanes(const LaneFlow* flow)
{
    return lane_flow_group(flow).count;
}

void lane_flow_round_begin(LaneFlow* flow, uint32_t kind, void* argument, uint32_t lanes)
{
    assert(kind != 0);
    flow->argument = argument;
    const Lane group = lane_flow_group(flow);
    flow->alone = lane_alone();
    if (group.count > 1)
    {
        lane_restore(group);
        lane_park_broadcast((uint64_t)kind << 32 | lanes, 0);
    }
    lane_narrow(group.count > 1 ? lanes : 1);
}

void lane_flow_round_end(LaneFlow* flow)
{
    lane_widen();
    lane_restore(flow->alone);
}

uint32_t lane_flow_next(LaneFlow* flow, void** argument)
{
    const uint64_t announced = lane_park_broadcast(0, 0);
    const uint32_t kind = (uint32_t)(announced >> 32);
    *argument = 0;
    if (kind != 0 && lane_narrow((uint32_t)announced))
    {
        *argument = flow->argument;
    }
    return kind;
}

void lane_flow_end(LaneFlow* flow)
{
    const Lane group = lane_flow_group(flow);
    if (group.count > 1)
    {
        lane_restore(group);
        lane_park_broadcast(0, 0);
    }
}
