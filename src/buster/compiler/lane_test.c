// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The lane tests, for the test-lanes command:
//
//   build/compiler test-lanes [--rounds N] [--seed N]
//
// main.c includes this file after lane.c and calls run_lane_tests for the command. The arenas are checked on the
// calling thread. Every other check runs on groups of 1, 2, 3 and 8 lanes (lane_test_counts), started by lane_run
// without pinning, and what the lanes produce is compared with a sequential reference. The checks, in this order:
//   - Arenas: a push at every power-of-two alignment from 1 to 2 MB after a push that misaligns the arena; invalid
//     alignments; a push that fills the arena exactly, and one more byte, which fails and leaves the arena as it was;
//     sizes and counts whose arithmetic overflows; pop_to; arenas that couldn't be reserved; a 64 GB reservation of which
//     only the touched page is committed (mincore); and the page sizes asked for, read back from /proc/self/smaps: base
//     pages up to base + BUSTER_ARENA_SMALL_BYTES, which is on a huge page boundary, and huge pages from there, the same
//     where 2 MB or more of base pages are mapped MAP_STACK as where they are advised (#1444). An arena of tables
//     (#1128): its tables zero, writable, apart and each in the pages an arena of its own would have, and in a pool for
//     the same tables alone; for random tables, a layout that maps no more than their own arenas; and tables refused
//     for their size under RLIMIT_AS, which past 64 MB switch the thread to compact reservations.
//   - Ranges: lane_range for every count from 0 to BUSTER_LANE_TEST_MAX_RANGE, and lane_range_by_cost for the same
//     counts with each pattern of lane_test_cost: the parts must cover [0, count) in lane order, lane_range's first
//     count % lanes parts must be the longer ones, and lane_range_by_cost must give each item to the lane whose share of
//     the total cost holds the item's midpoint, which keeps each part within the largest cost of an equal share. Once,
//     on the calling thread, the same of range_part and range_part_by_cost with lane_test_part_counts parts, for
//     lane_test_part_range_counts.
//   - Syncs: --rounds rounds (BUSTER_LANE_TEST_DEFAULT_ROUNDS by default) in which each lane writes its slot, syncs and
//     reads every lane's slot, and then gets a broadcast from a different lane each round. Once every
//     BUSTER_LANE_TEST_STALL_INTERVAL rounds a lane comes late, in turn to the sync and to the broadcast, and in turn
//     late enough that the others sleep on the futex and only so late that they wait in mwaitx; with more than one
//     lane, some must have slept. Then as many broadcasts back to back, from changing lanes, with no sync between them,
//     and narrow tasks spread over the lanes by lane_from_task_index, each result broadcast from its task's lane.
//   - Alone: the last lane makes itself a group of one, in which it syncs with no one, broadcasts to itself and gets
//     whole ranges, and then rejoins its group, which goes on broadcasting.
//   - Scratch: the scratch arenas of all lanes are distinct, a conflict with one gets the other, and scratch_end frees
//     what was pushed.
//   - Exchange: records whose keys repeat, split across the lanes, counted per hash partition
//     (BUSTER_LANE_TEST_PARTITIONS of them), placed and filled into one array, and resolved a range of partitions per
//     lane: each key's winner is its record of lowest precedence, the earliest of them on a tie, as a strong definition
//     beats a weak one. For each of lane_test_record_counts, the partitioned records and the winners must be
//     byte-identical to the sequential reference's for every lane count.
//   - Parts: for each of lane_test_part_inputs (a count and a cost pattern), every lane cuts the items with
//     lane_parts_by_cost and the lanes count, place and fill by part (rule 3 in "Lanes"): each item has 0 to 4 bytes of
//     output, the lanes take parts and count their bytes, and after a sync each lane places the parts it took by the
//     prefix sums of every part's bytes and fills them. One lane comes late to each input's loop, by turns long enough to
//     sleep and only briefly. Lane 0 then checks that the output is byte-identical to the sequential reference's, that
//     every part was taken once, that the boundaries are range_part_by_cost's, and that every lane got the same order:
//     the costliest part first (the first of them on a tie), then the others by decreasing bit width of cost and then
//     by index (one input's costs grow within one bucket, so that its costliest part is its bucket's last). The loops
//     follow each other with a sync between them, as the counter must reset itself.
//   - Advance: the lanes but lane 0 (all of them, with one) each advance one word with lane_advance, pausing together now
//     and then long enough that lane 0, waiting on it with lane_wait for every advance, sleeps on its futex (with more
//     than one lane, it must have slept): each value it sees must be even and larger than the last, and none lost.
//   - Shared CPUs: a group with more lanes than the CPUs the process may run on, which pins no CPU of its own, shares
//     them (lane_group_shares_cpus), and each of its lanes that waits then sleeps at once (lane_wait) rather than hold
//     the CPU a lane that hasn't arrived needs, in mwaitx or in the spin that takes its place without it: two lanes on one
//     CPU, which this thread's mask is cut to, read their group as sharing it, and the lane that waited for lane 0's
//     stall must have slept; two lanes on the process's own CPUs, where it has more than one, read theirs as not sharing
//     them.
//   - The exit helper's look at the executable's pages (#2873) and the probe that decides it: the segments it takes
//     from program headers, the pages it counts of a scan's regions by 2 MB range, the placed code past a probe's range,
//     the processes that look whatever their probe says, and the look on a mapped file of the test's, whose hot range
//     the kernel collapses or refuses, with the probe's read and query of a page no read touched
//     (lane_test_exit_executable); and a look within a refusal's hold (#4388), which asks for nothing, the refusals'
//     file's name and the note and hold of a refusal (lane_test_exit_refusals).
//   - Thread counts, which the teams and sessions checks compare: a thread is counted from /proc/self/task unless its
//     stat's flags say it has begun to exit, as a thread just joined may still be listed (lane_test_task_exiting). The
//     flags read from stat texts of a command with spaces and parentheses, and none from texts that stop short of them;
//     this thread read as live; and BUSTER_LANE_TEST_JOINS threads started and joined, the count after each join the
//     count before them.
//   - Teams: one group kept across operations with different active lane counts, with the same thread identities,
//     published inputs and completed outputs, no work on inactive lanes, and worker scratch released between runs, or
//     with lane_team_keep_scratch kept, emptied, and released when the team stops.
//     One-lane teams start no thread. Invalid and nested dispatches run nothing, including through lane_alone, and a
//     forked child refuses the inherited team without waiting for workers that exist only in its parent.
//   - Sessions (#905): sessions of 1, 2, 3 and 8 lanes, and lazy ones of 1, 3 and 8, each lane running the flow once,
//     lane 0 on the calling thread, with capacity - 1 threads created (LaneProcess.threads_created, and the process's
//     threads) and joined after; a session of one creates none. In the flow: every lane but lane 0 with the
//     asynchronous signals blocked and the synchronous ones not; a signal sent to the process handled on lane 0; parked
//     broadcasts from each lane; narrowings to 1, 2, 3, every lane and more, nested, each narrowed group syncing,
//     broadcasting and taking parts, the others untouched; a flow of rounds (LaneFlow) of 1, 3, every lane and more, of
//     two kinds, lane 0 running its part itself and the others theirs by kind, each round's lanes running it once, a
//     nested run in a round refused; a lane alone running lane_run on itself; a run, a team, a cold group and a session
//     of several refused where they would create a thread; and a child forked
//     from lane 0, which forgets the session and runs as one lane. Then sessions whose third lane fails to start
//     (LaneProcess.fail_at), eagerly and lazily, and a lazy one whose second does: the lanes created joined, the flow on
//     lane 0 alone; on-demand sessions (BUSTER_LANE_SESSION_ON_DEMAND, #1444) of 3 and 8 lanes, whose lane 0 runs on the
//     capacity with no lane created until it starts them (lane_session_start, which a second call and a call after the
//     session settled ignore): one that starts them, its flow's rounds on every lane, one that settles first, which
//     creates no thread and runs its rounds on lane 0 alone, asking for one lane, and ones whose lane 1 and third lane
//     fail as it starts them, the lanes created joined, the rounds on lane 0 alone; sessions of a lane per core at most
//     (BUSTER_LANE_SESSION_PER_CORE), eagerly, lazily, lazily with a flow of rounds that lane 0 begins before it settles
//     and on demand, started in such a flow, of 2 and 8 lanes, on test topologies (LaneProcess.topology)
//     of this process's CPUs in pairs, in fours and all one core: as many lanes as the capacity and the cores allow, each
//     round on them, each lane's lane_session_asked as many, a lazy session's lane 1 created though it runs on one,
//     where one core leaves it no other lane; a lazy session of three lanes on one CPU, whose flow of rounds lane 0 begins
//     before it settles, which must read its lanes as sharing the CPU in each round's narrowed group, and every narrowed
//     group and round of the sessions' flows must read what its session's lanes do; and in a child, a session that leaves
//     its lanes parked at its end (but in sanitizer builds, which join them).
//   - Cores (#905): lane_cores on a test topology of SMT siblings n and n + 8 (Linux's numbering of AMD's), adjacent
//     pairs (Intel's), single threads (efficient cores), CPUs without a list, lists that don't parse (a dash without a
//     number, letters, nothing, a range backwards, a letter after it), that leave their CPU out or that the read's buffer
//     cuts, a newline, a CPU whose sibling's list doesn't parse (so that it must be skipped), siblings past the mask's
//     words and an empty mask, against counts worked out by hand; a topology that doesn't exist, every CPU a core; and
//     lane_core_count against /proc/cpuinfo's cores of this process's CPUs (lane_test_cpuinfo), where it lists them,
//     then with the process's affinity set to a core's two siblings, one, and to CPUs of two cores, two. Before them,
//     that oracle's reader on texts of /proc/cpuinfo's shape (lane_test_cpuinfo_controls): four processors' blocks with
//     long flags lines of names with digits, values at and past their bounds, malformed values and near-miss keys.
//   - Unwinding (#652), in a static executable: backtrace from two of the test's calls deep walks them and every frame
//     below them to the process's start. glibc unwinds a thread for pthread_exit and pthread_cancel through libgcc,
//     which finds a static executable's frames through _dl_find_object, as its start doesn't register them (main.c's
//     __wrap___register_frame_info): so a thread three of the test's frames below the one that pushed its cleanup
//     handler is cancelled in pause, and another calls pthread_exit there; each must run its handler and join with its
//     value (PTHREAD_CANCELED, or the one it exits with).
//
// A watchdog ends a group that makes no progress for BUSTER_LANE_TEST_TIMEOUT_SECONDS. Syncs may take longer when
// the lanes share CPUs, so completed rounds renew their watchdog; a stalled collective still times out. The other
// checks have a fixed deadline. The exit status is 1 if the arguments are invalid or a check fails.
//
// Layout, in this order: the inputs (lane_test_random, lane_test_cost, lane_test_make_records and lane_test_output_byte),
// the arena checks (lane_test_arenas), the lanes' side of each check (lane_test_ranges, lane_test_syncs,
// lane_test_alone, lane_test_scratch, lane_test_exchange, lane_test_parts, lane_test_shared and lane_test_main, which
// runs them), their verification (lane_test_check_parts and the others), and run_lane_tests.

#include <buster/compiler/test_paths.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
#include <execinfo.h>
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// uname, for lane_test_kernel_at_least: the driver's arena checks alone ask the kernel's release.
#include <sys/utsname.h>
// flock and statfs, for the driver's warm arenas' checks alone (#2850).
#include <sys/file.h>
#include <sys/vfs.h>
#define BUSTER_LANE_TEST_MAX_LANES 8
// Ranges: every count up to this, and the cost patterns of lane_test_cost.
#define BUSTER_LANE_TEST_MAX_RANGE 1000
#define BUSTER_LANE_TEST_COST_PATTERNS 7
// Syncs: rounds by default, and a late lane once every BUSTER_LANE_TEST_STALL_INTERVAL rounds. Its delay is in turn far
// past the BUSTER_LANE_WAIT_NANOSECONDS (1 ms) that the lanes waiting for it spend in mwaitx before they sleep,
// and well within them.
#define BUSTER_LANE_TEST_DEFAULT_ROUNDS 10000
#define BUSTER_LANE_TEST_STALL_INTERVAL 1000
#define BUSTER_LANE_TEST_STALL_NANOSECONDS 3000000
#define BUSTER_LANE_TEST_SHORT_STALL_NANOSECONDS 100000
// Exchange: the top bits of a record's hash pick its partition.
#define BUSTER_LANE_TEST_PARTITION_BITS 6
#define BUSTER_LANE_TEST_PARTITIONS (1u << BUSTER_LANE_TEST_PARTITION_BITS)
#define BUSTER_LANE_TEST_TIMEOUT_SECONDS 60
#define BUSTER_LANE_TEST_STRINGIFY_(value) #value
#define BUSTER_LANE_TEST_STRINGIFY(value) BUSTER_LANE_TEST_STRINGIFY_(value)
// The arenas: the large reservation, and how much of /proc/self/smaps is read.
#define BUSTER_LANE_TEST_LARGE_ARENA (64ull << 30)
#endif
#define BUSTER_LANE_TEST_SMAPS_BYTES (16ull << 20)
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// 2^64 divided by the golden ratio: splitmix64's increment, and the multiplier that turns --seed N into a state.
#define BUSTER_LANE_TEST_GOLDEN_RATIO 0x9E3779B97F4A7C15ull
// Each check prints its first problems, up to this many.
#define BUSTER_LANE_TEST_REPORTED 3
#define BUSTER_LANE_TEST_TEAM_ROUNDS 256
// Advance: each advancing lane's advances, and after how many of them each pauses, long enough
// (BUSTER_LANE_TEST_STALL_NANOSECONDS) that lane 0, waiting for the word, sleeps on its futex.
#define BUSTER_LANE_TEST_ADVANCES 20000
#define BUSTER_LANE_TEST_ADVANCE_PAUSE_INTERVAL 5000
#define BUSTER_LANE_TEST_TEAM_PARTS 13
// Unwinding: the frames backtrace may return, and the least it must from lane_test_unwind_inner: that function, its
// caller, the frame that calls that (run_lane_tests, or the main_command it is inlined into), main and the C library's
// three below main (__libc_start_call_main, __libc_start_main and _start).
#define BUSTER_LANE_TEST_UNWIND_FRAMES 64
#define BUSTER_LANE_TEST_UNWIND_LEAST 7
// The value a thread that the unwinding check ends with pthread_exit exits with.
#define BUSTER_LANE_TEST_UNWIND_EXIT 42

static const uint32_t lane_test_counts[] = { 1, 2, 3, 8 };
static const uint64_t lane_test_record_counts[] = { 0, 1, 2, 3, 63, 64, 65, 1000, 100000 };
// range_part's checks: these part counts, beyond the lane counts, and these item counts, with every cost pattern.
static const uint64_t lane_test_part_counts[] = { 64, 512, 1001 };
static const uint64_t lane_test_part_range_counts[] = { 0, 1, 2, 3, 5, 31, 63, 64, 65, 100, 255, 256, 257, 511, 512, 513, 999, 1000 };

// The parts check's inputs: an item count and the cost pattern of lane_test_cost. Pattern 5's costs add up past 2^64
// beyond BUSTER_LANE_TEST_MAX_RANGE items.
typedef struct LaneTestPartInput LaneTestPartInput;
struct LaneTestPartInput
{
    uint64_t count;
    uint32_t pattern;
};

static const LaneTestPartInput lane_test_part_inputs[] = {
    {
        .count = 0,
        .pattern = 0,
    },
    {
        .count = 1,
        .pattern = 1,
    },
    {
        .count = 2,
        .pattern = 6,
    },
    {
        .count = 3,
        .pattern = 3,
    },
    {
        .count = 63,
        .pattern = 1,
    },
    {
        .count = 64,
        .pattern = 4,
    },
    {
        .count = 65,
        .pattern = 0,
    },
    {
        .count = 1000,
        .pattern = 2,
    },
    {
        .count = 1000,
        .pattern = 5,
    },
    {
        .count = 4097,
        .pattern = 6,
    },
    {
        .count = 100000,
        .pattern = 1,
    },
    {
        .count = 100000,
        .pattern = 3,
    },
    {
        .count = 100,
        .pattern = 7,
    },
};

#define BUSTER_LANE_TEST_PART_INPUT_COUNT (sizeof(lane_test_part_inputs) / sizeof(lane_test_part_inputs[0]))

typedef enum LaneTestCheck
{
    LANE_TEST_RANGES,
    LANE_TEST_SYNCS,
    LANE_TEST_ALONE,
    LANE_TEST_SCRATCH,
    LANE_TEST_EXCHANGE,
    LANE_TEST_PARTS,
    LANE_TEST_ADVANCE,
    LANE_TEST_SHARED,
} LaneTestCheck;

static const char* const lane_test_check_names[] = {
    "ranges",
    "syncs",
    "alone",
    "scratch",
    "exchange",
    "parts",
    "advance",
    "shared CPUs",
};

typedef struct LaneTestRecord LaneTestRecord;
struct LaneTestRecord
{
    uint64_t hash;
    uint32_t input;
    // The lowest wins, as a strong definition beats a weak one.
    uint32_t precedence;
};

// What a check's lanes share.
typedef struct LaneTest LaneTest;
struct LaneTest
{
    LaneTestCheck check;
    // Each lane's failures and futex sleeps in the check, each written by its lane.
    uint64_t failures[BUSTER_LANE_TEST_MAX_LANES];
    uint64_t sleeps[BUSTER_LANE_TEST_MAX_LANES];
    // Ranges: each pattern's inclusive cost prefix, and every lane's part of every count, lane_range's first and then each
    // pattern's (lane_test_part).
    const uint64_t* cost_prefix[BUSTER_LANE_TEST_COST_PATTERNS];
    Range64* parts;
    // Syncs: the rounds, and each lane's slot, double-buffered by the round's parity.
    uint64_t rounds;
    uint64_t slots[2][BUSTER_LANE_TEST_MAX_LANES];
    // Scratch: the bases of each lane's scratch arenas.
    const uint8_t* scratch_bases[BUSTER_LANE_TEST_MAX_LANES][BUSTER_SCRATCH_ARENA_COUNT];
    // Exchange: the records, each lane's counts per partition (row by lane), the partitioned records, and each input's
    // winner.
    const LaneTestRecord* records;
    uint64_t record_count;
    uint32_t counts[BUSTER_LANE_TEST_MAX_LANES * BUSTER_LANE_TEST_PARTITIONS];
    LaneTestRecord* exchanged;
    uint32_t* winners;
    // Parts: each input's cost prefix and its reference output, one after another (part_prefix_offsets and
    // part_output_offsets say where each starts); the lanes' output, the boundaries, each part's bytes and the lane that
    // took it (plus one), each lane's count of parts taken and its order, for lane 0 to check.
    const uint64_t* part_prefixes;
    const uint8_t* part_references;
    uint64_t part_prefix_offsets[BUSTER_LANE_TEST_PART_INPUT_COUNT];
    uint64_t part_output_offsets[BUSTER_LANE_TEST_PART_INPUT_COUNT + 1];
    uint8_t* part_output;
    uint64_t* part_boundaries;
    uint64_t* part_bytes;
    uint32_t* part_takers;
    uint64_t part_taken[BUSTER_LANE_TEST_MAX_LANES];
    const uint32_t* part_orders[BUSTER_LANE_TEST_MAX_LANES];
    // Advance: the word the lanes advance (lane_advance) and lane 0 waits on.
    _Alignas(64) uint32_t advanced;
    // Shared CPUs: whether each lane read its group as one that shares the process's CPUs (LaneGroup.shares_cpus).
    bool shares[BUSTER_LANE_TEST_MAX_LANES];
};

// ---------------------------------------------------------------------------------------------------------------------
// Inputs

// splitmix64's finalizer, which also turns a record's key into its hash.
static uint64_t lane_test_mix(uint64_t x)
{
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// splitmix64.
static uint64_t lane_test_random(uint64_t* state)
{
    *state += BUSTER_LANE_TEST_GOLDEN_RATIO;
    return lane_test_mix(*state);
}

// Item i's cost in a pattern, each skewed its own way.
static uint64_t lane_test_cost(uint64_t* state, uint32_t pattern, uint64_t i)
{
    uint64_t result = 0;
    switch (pattern)
    {
        // Small and uniform, zero included.
        case 0: result = lane_test_random(state) % 10; break;
        // Heavy-tailed: powers of two up to 2^23.
        case 1: result = 1ull << (lane_test_random(state) % 24); break;
        // One item outweighs all the others together.
        case 2: result = i == BUSTER_LANE_TEST_MAX_RANGE / 2 ? 1000000000 : 1; break;
        // Mostly free, with a costly item now and then.
        case 3: result = lane_test_random(state) % 50 == 0 ? 1000 : 0; break;
        // Growing: the last items cost the most.
        case 4: result = i * i; break;
        // So large that the boundary's arithmetic needs more than 64 bits: the total approaches 2^63.
        case 5: result = (1ull << 52) + lane_test_random(state) % (1ull << 52); break;
        // One bucket, growing: the costliest part is the last of its bucket, and goes first.
        case 7: result = (1ull << 20) + i; break;
        // No cost at all, which lane_range_by_cost splits as lane_range does.
        default: result = 0; break;
    }
    return result;
}

// Records whose keys repeat about four times each, with random precedences.
static void lane_test_make_records(uint64_t* state, LaneTestRecord* records, uint64_t count)
{
    const uint64_t keys = count / 4 + 1;
    for (uint64_t i = 0; i < count; i += 1)
    {
        const uint64_t key = lane_test_random(state) % keys;
        records[i] = (LaneTestRecord){
            .hash = lane_test_mix(key + 1),
            .input = (uint32_t)i,
            .precedence = (uint32_t)(lane_test_random(state) % 5),
        };
    }
}

// How many bytes of output item `item` of the parts check makes (0 to 4), and the value of its byte `byte`.
static uint64_t lane_test_output_bytes(uint64_t item)
{
    return lane_test_mix(item * 3 + 1) % 5;
}

static uint8_t lane_test_output_byte(uint64_t item, uint64_t byte)
{
    return (uint8_t)lane_test_mix(item * 5 + byte + 7);
}

// ---------------------------------------------------------------------------------------------------------------------
// Arenas

typedef struct LaneTestTally LaneTestTally;
struct LaneTestTally
{
    uint64_t checks;
    uint64_t failures;
};

static void lane_test_expect(LaneTestTally* tally, bool condition, const char* what)
{
    tally->checks += 1;
    if (!condition)
    {
        tally->failures += 1;
        printf("  arenas: %s\n", what);
    }
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Lowercase hexadecimal digits from `text`, as /proc/self/smaps writes addresses. Returns the end of the digits.
static const char* lane_test_parse_hex(const char* text, const char* end, uint64_t* value)
{
    uint64_t result = 0;
    const char* p = text;
    while (p < end && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')))
    {
        result = result * 16 + (uint64_t)(*p <= '9' ? *p - '0' : *p - 'a' + 10);
        p += 1;
    }
    *value = result;
    return p;
}

// Whether the VmFlags of the mapping that holds `address`, in /proc/self/smaps, include `flag` (two letters: "hg" for
// MADV_HUGEPAGE, "nh" for MADV_NOHUGEPAGE, "wr" for writable). Sets *found if the mapping and its flags were found, and
// *first and *last to the mapping's bounds.
static bool lane_test_vm_flag_in(uintptr_t address, const char* flag, bool* found, uint64_t* first, uint64_t* last)
{
    bool result = false;
    *found = false;
    Scratch scratch = scratch_begin(0);
    char* buffer = arena_push(scratch.arena, BUSTER_LANE_TEST_SMAPS_BYTES, 1);
    const int fd = open("/proc/self/smaps", O_RDONLY | O_CLOEXEC);
    uint64_t length = 0;
    bool reading = buffer != 0 && fd >= 0;
    while (reading)
    {
        const ssize_t got = read(fd, buffer + length, BUSTER_LANE_TEST_SMAPS_BYTES - length);
        length += got > 0 ? (uint64_t)got : 0;
        reading = got > 0 && length < BUSTER_LANE_TEST_SMAPS_BYTES;
    }
    // A mapping's first line is "begin-end perms ...", and its VmFlags line is "VmFlags: rd wr mr mw me ac nh".
    const char* end = buffer + length;
    const char* line = buffer;
    bool inside = false;
    while (buffer != 0 && line < end && !*found)
    {
        const char* newline = memchr(line, '\n', (size_t)(end - line));
        const char* line_end = newline != 0 ? newline : end;
        uint64_t begin = 0;
        uint64_t stop = 0;
        const char* dash = lane_test_parse_hex(line, line_end, &begin);
        const bool header = dash > line && dash < line_end && *dash == '-' && lane_test_parse_hex(dash + 1, line_end, &stop) > dash + 1;
        if (header)
        {
            inside = begin <= address && address < stop;
            *first = inside ? begin : *first;
            *last = inside ? stop : *last;
        }
        else if (inside && line_end - line >= 8 && memcmp(line, "VmFlags:", 8) == 0)
        {
            *found = true;
            for (const char* p = line + 8; p + 2 <= line_end; p += 1)
            {
                result = result || (p[-1] == ' ' && p[0] == flag[0] && p[1] == flag[1] && (p + 2 == line_end || p[2] == ' '));
            }
        }
        line = line_end + 1;
    }
    if (fd >= 0)
    {
        close(fd);
    }
    scratch_end(scratch);
    return result;
}

static bool lane_test_vm_flag(uintptr_t address, const char* flag, bool* found)
{
    uint64_t first = 0;
    uint64_t last = 0;
    return lane_test_vm_flag_in(address, flag, found, &first, &last);
}

// Whether the kernel may back the page at `address` with a huge page (#652): its mapping is writable, isn't advised
// MADV_NOHUGEPAGE, and covers the whole huge page that holds it. Sets *found as lane_test_vm_flag does.
static bool lane_test_huge_capable(uintptr_t address, bool* found)
{
    uint64_t first = 0;
    uint64_t last = 0;
    const bool writable = lane_test_vm_flag_in(address, "wr", found, &first, &last);
    const bool refused = lane_test_vm_flag(address, "nh", found);
    const uint64_t page = address & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
    return writable && !refused && page >= first && page + BUSTER_ARENA_HUGE_PAGE_BYTES <= last;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Whether the page at `address` is resident.
static bool lane_test_resident(const uint8_t* address)
{
    unsigned char vector = 0;
    return mincore((void*)address, BUSTER_ARENA_PAGE_BYTES, &vector) == 0 && (vector & 1) != 0;
}

// A busy host's arena with medium pages (arena_pages_medium, #2536): advised as an idle host's, its huge pages `hg`, but
// the first page of each 2 MB of them that a commit has reached, a mapping of its own advised base pages (`nh`), so that
// no mapping covers a whole 2 MB there; none past its commits; and an arena of tables left base pages, as a busy
// host's. And the knob's readings arena_medium_offered takes.
static void lane_test_medium_pages(LaneTestTally* tally)
{
    // A knob's text, how many of its bytes were read, the word asked for, and whether it is the one in brackets.
    static const struct
    {
        const char* text;
        uint64_t length;
        const char* word;
        bool selects;
    } knobs[] = {
        { "always inherit [madvise] never\n", 31, "madvise", true }, { "always inherit [madvise] never\n", 31, "always", false },
        { "[always] inherit madvise never\n", 31, "always", true },  { "always [inherit] madvise never\n", 31, "inherit", true },
        { "always inherit madvise [never]\n", 31, "madvise", false }, { "always inherit madvise [never]\n", 31, "never", true },
        { "", 0, "always", false },                                   { "[madvis", 7, "madvise", false },
        { "[madvise", 8, "madvise", false },                          { "x[madvise]", 10, "madvise", true },
        { "[madvise]", 8, "madvise", false },                         { "[madvise]", 9, "madvise", true },
        { " madvise] [never]", 17, "madvise", false },                { "[madvise never]", 15, "madvise", false },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(knobs); i += 1)
    {
        lane_test_expect(tally, arena_knob_selects(knobs[i].text, knobs[i].length, knobs[i].word) == knobs[i].selects, "a huge page knob's text was misread");
    }
    const bool was_busy = arena_pages_busy;
    const bool was_medium = arena_pages_medium;
    const uint32_t were_split = arena_medium_splits;
    // The policy's choice: whether the host is busy, whether it gives medium pages, and the two flags.
    static const bool choices[][4] = {
        { false, false, false, false },
        { false, true, false, false },
        { true, false, true, false },
        { true, true, false, true },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(choices); i += 1)
    {
        arena_pages_choose(choices[i][0], choices[i][1]);
        lane_test_expect(tally, arena_pages_busy == choices[i][2] && arena_pages_medium == choices[i][3], "a host's page policy was chosen wrong");
    }
    arena_pages_busy = false;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    bool found = false;
    uint64_t first = 0;
    uint64_t last = 0;
    Arena medium = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    // Past its base pages, into the fourth 2 MB of its huge pages: whatever its commits took beyond, three boundaries are
    // inside them.
    const uint64_t pushed = medium.small + 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 1;
    const bool reached = medium.base != 0 && arena_push(&medium, pushed, 1) == medium.base;
    // (Read before the checks below, whose scratch arena commits too.)
    const uint32_t split_first = arena_medium_splits;
    bool split = reached && medium.huge;
    for (uint32_t block = 0; split && block < 3; block += 1)
    {
        const uintptr_t boundary = (uintptr_t)medium.base + medium.small + block * BUSTER_ARENA_HUGE_PAGE_BYTES;
        split = (boundary & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) == 0 && lane_test_vm_flag_in(boundary, "nh", &found, &first, &last) && found && first == boundary &&
                last == boundary + BUSTER_ARENA_PAGE_BYTES && lane_test_vm_flag(boundary + BUSTER_ARENA_PAGE_BYTES, "hg", &found) && found &&
                lane_test_vm_flag(boundary + BUSTER_ARENA_HUGE_PAGE_BYTES - 1, "hg", &found) && found;
    }
    lane_test_expect(tally, split, "an arena with medium pages didn't keep the first page of each 2 MB of its huge pages a base page");
    // Past what it committed, the reservation is one mapping, advised huge pages and inaccessible.
    const uintptr_t committed_end = medium.base != 0 ? (uintptr_t)medium.base - medium.mapping_offset + medium.committed : 0;
    const bool rest = reached && lane_test_vm_flag_in(committed_end, "hg", &found, &first, &last) && found && first == committed_end &&
                      last > committed_end + 8 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    lane_test_expect(tally, rest, "an arena with medium pages split its reservation past its commits");
    // One of the budget for each 2 MB its commits reached, and for no 2 MB twice as they go on.
    const uint64_t huge_begin = medium.base != 0 ? (uintptr_t)medium.base + medium.small : 0;
    const bool counted = reached && split_first == (committed_end - huge_begin) / BUSTER_ARENA_HUGE_PAGE_BYTES;
    const uint32_t split_before = arena_medium_splits;
    const bool more = counted && arena_push(&medium, medium.committed, 1) != 0;
    const uint32_t split_more = arena_medium_splits - split_before;
    const uintptr_t more_end = medium.base != 0 ? (uintptr_t)medium.base - medium.mapping_offset + medium.committed : 0;
    const bool recounted = more && more_end > committed_end && split_more == (more_end - committed_end) / BUSTER_ARENA_HUGE_PAGE_BYTES &&
                           lane_test_vm_flag_in(more_end - BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found, &first, &last) && found &&
                           first == more_end - BUSTER_ARENA_HUGE_PAGE_BYTES && last == first + BUSTER_ARENA_PAGE_BYTES;
    lane_test_expect(tally, counted && recounted, "an arena with medium pages didn't count each 2 MB of its commits once");
    arena_release(&medium);
    // The split itself, from inside a 2 MB (a commit the kernel refused past what was needed ends there): the 2 MB that
    // start in its bytes alone, not the one it starts in.
    uint8_t* const raw = mmap(0, 5 * BUSTER_ARENA_HUGE_PAGE_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw != MAP_FAILED)
    {
        uint8_t* const aligned = (uint8_t*)(((uintptr_t)raw + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1));
        arena_medium_splits = 0;
        arena_medium_split(aligned, 3 * BUSTER_ARENA_PAGE_BYTES, 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 5);
        const uint32_t inside = arena_medium_splits;
        const bool started = !lane_test_vm_flag((uintptr_t)aligned, "nh", &found) && found;
        bool later = true;
        for (uint32_t block = 1; later && block < 4; block += 1)
        {
            later = lane_test_vm_flag((uintptr_t)aligned + block * BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found) && found;
        }
        lane_test_expect(tally, inside == 3 && started && later, "a split from inside a 2 MB took the wrong pages");
        munmap(raw, 5 * BUSTER_ARENA_HUGE_PAGE_BYTES);
    }
    lane_test_expect(tally, raw != MAP_FAILED, "the split's mapping couldn't be made");
    // An arena with 8 MB of base pages keeps them whole: its commits count the 2 MB past them alone.
    const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    arena_medium_splits = 0;
    Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
    const bool wide_pushed = wide.base != 0 && arena_push(&wide, BUSTER_ARENA_HUGE_PAGE_BYTES, 1) == wide.base && arena_push(&wide, wide_small + 1, 1) != 0;
    const uint32_t wide_split = arena_medium_splits;
    const uint64_t wide_past = wide.base != 0 ? wide.committed - wide.mapping_offset - wide.small : 0;
    lane_test_expect(tally, wide_pushed && wide_past != 0 && wide_split == wide_past / BUSTER_ARENA_HUGE_PAGE_BYTES, "an arena with medium pages split its base pages");
    arena_release(&wide);
#if BUSTER_ARENA_GROWTH
    // An arena that grows its mapping in place (arena_extend) keeps each stretch it maps out of 2 MB pages as well.
    // In steps, most of which start inside a 2 MB an earlier one split; and one with 8 MB of base pages, as above.
    arena_medium_splits = 0;
    Arena growing = arena_reserve_growing(1ull << 30, 1ull << 30, BUSTER_ARENA_SMALL_BYTES);
    bool grown = growing.base != 0 && arena_push(&growing, growing.small + 1, 1) == growing.base;
    for (uint32_t step = 0; grown && step < 12; step += 1)
    {
        grown = arena_push(&growing, BUSTER_ARENA_HUGE_PAGE_BYTES / 4, 1) != 0;
    }
    const uint32_t grown_count = arena_medium_splits;
    const uint64_t grown_past = growing.base != 0 ? growing.committed - growing.mapping_offset - growing.small : 0;
    grown = grown && growing.huge && grown_past >= 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 1 &&
            grown_count == (grown_past + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) / BUSTER_ARENA_HUGE_PAGE_BYTES;
    arena_medium_splits = 0;
    Arena growing_wide = arena_reserve_growing(1ull << 30, 1ull << 30, wide_small);
    const bool wide_grown = growing_wide.base != 0 && arena_push(&growing_wide, BUSTER_ARENA_HUGE_PAGE_BYTES, 1) == growing_wide.base &&
                            arena_push(&growing_wide, wide_small + 1, 1) != 0;
    const uint32_t wide_grown_count = arena_medium_splits;
    const uint64_t wide_grown_past = growing_wide.base != 0 ? growing_wide.committed - growing_wide.mapping_offset - growing_wide.small : 0;
    lane_test_expect(tally, growing_wide.base == 0 || (wide_grown && wide_grown_past != 0 &&
                                                       wide_grown_count == (wide_grown_past + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) / BUSTER_ARENA_HUGE_PAGE_BYTES),
                     "a growing arena with medium pages split its base pages");
    arena_release(&growing_wide);
    bool grown_split = grown;
    for (uint32_t block = 0; grown_split && block < 3; block += 1)
    {
        const uintptr_t boundary = (uintptr_t)growing.base + growing.small + block * BUSTER_ARENA_HUGE_PAGE_BYTES;
        grown_split = (boundary & (BUSTER_ARENA_HUGE_PAGE_BYTES - 1)) == 0 && lane_test_vm_flag_in(boundary, "nh", &found, &first, &last) && found && first == boundary &&
                      last == boundary + BUSTER_ARENA_PAGE_BYTES && lane_test_vm_flag(boundary + BUSTER_ARENA_PAGE_BYTES, "hg", &found) && found;
    }
    lane_test_expect(tally, growing.base == 0 || grown_split, "a growing arena with medium pages didn't keep the first page of each 2 MB a base page");
    arena_release(&growing);
#endif
    // With one left of the process's budget of them, the first 2 MB alone is kept out of huge pages.
    arena_medium_splits = BUSTER_ARENA_MEDIUM_SPLITS - 1;
    Arena budgeted = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uintptr_t budgeted_huge = (uintptr_t)budgeted.base + budgeted.small;
    const bool spent = budgeted.base != 0 && arena_push(&budgeted, pushed, 1) == budgeted.base && lane_test_vm_flag(budgeted_huge, "nh", &found) && found &&
                       lane_test_vm_flag_in(budgeted_huge + BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found, &first, &last) && found &&
                       first == budgeted_huge + BUSTER_ARENA_PAGE_BYTES && last >= budgeted_huge + 3 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    lane_test_expect(tally, spent, "an arena with medium pages didn't stop at the process's budget of them");
    arena_release(&budgeted);
    ArenaTable tables[] = {
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES },
    };
    Arena table_arena = arena_reserve_tables(tables, 1);
    const bool base_pages = table_arena.base != 0 && !lane_test_vm_flag((uintptr_t)tables[0].base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found) && found;
    lane_test_expect(tally, base_pages, "an arena of tables took huge pages' advice with medium pages");
    arena_release(&table_arena);
    arena_pages_busy = was_busy;
    arena_pages_medium = was_medium;
    arena_medium_splits = were_split;
}

// The reservations that keep 2 MB or more in base pages (#1444), mapped VM_NOHUGEPAGE (arena_stack_base_pages:
// MAP_STACK) where the kernel maps MAP_STACK so, and advised MADV_NOHUGEPAGE by a call of their own elsewhere: the same
// pages either way. An arena with 8 MB of base pages, before its first commit and as it commits past them; a busy host's
// arena (arena_pages_busy); and an arena of tables, a table of base pages throughout beside one with huge pages past
// its first 2 MB. MAP_STACK splits no mapping: before its first commit, the wide arena's base pages are one mapping with
// the rest of its reservation, where the advice split them off. And the kernel releases arena_page_policy reads.
static void lane_test_stack_base_pages(LaneTestTally* tally)
{
    static const struct
    {
        const char* release;
        bool maps;
    } releases[] = {
        { "6.18.50-2-lts", true }, { "6.7.0", true }, { "6.7", true }, { "6.07.1", true }, { "7.0.0", true }, { "10.1", true },
        { "6.6.69", false },       { "5.15.0-91-generic", false }, { "6", false }, { "6.", false }, { "6.x", false },
        { "", false },             { "abc", false }, { "16000000000.1", false },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(releases); i += 1)
    {
        lane_test_expect(tally, arena_kernel_maps_stack_base_pages(releases[i].release) == releases[i].maps, "a kernel's release was misread");
    }
    struct utsname kernel;
    const bool supported = uname(&kernel) == 0 && arena_kernel_maps_stack_base_pages(kernel.release);
    const bool was_stack = arena_stack_base_pages;
    const bool was_busy = arena_pages_busy;
    for (uint32_t mode = 0; mode < (supported ? 2u : 1u); mode += 1)
    {
        arena_stack_base_pages = mode == 1;
        bool found = false;
        uint64_t first = 0;
        uint64_t last = 0;
        const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
        if (wide.base != 0)
        {
            const bool head = lane_test_vm_flag_in((uintptr_t)wide.base, "nh", &found, &first, &last) && found;
            const bool whole = last > (uintptr_t)wide.base + wide_small;
            lane_test_expect(tally, head && whole == arena_stack_base_pages, "an arena's 8 MB of base pages weren't mapped or advised as asked");
            const bool pushed = arena_push(&wide, wide_small, 1) == wide.base;
            const bool base_pages = lane_test_vm_flag((uintptr_t)wide.base + wide_small - 1, "nh", &found) && found &&
                                    !(lane_test_huge_capable((uintptr_t)wide.base + wide_small / 2, &found) || !found);
            const bool past = arena_push(&wide, 1, 1) != 0 && lane_test_vm_flag((uintptr_t)wide.base + wide_small, "hg", &found) && found &&
                              lane_test_vm_flag((uintptr_t)wide.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "hg", &found) && found;
            const bool kept = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found;
            lane_test_expect(tally, pushed && base_pages && past && kept && wide.huge, "an arena with 8 MB of base pages took other pages than it asked for");
        }
        lane_test_expect(tally, wide.base != 0, "an arena with 8 MB of base pages couldn't be reserved");
        arena_release(&wide);
        arena_pages_busy = true;
        Arena busy = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const bool busy_pushed = busy.base != 0 && arena_push(&busy, 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, 1) == busy.base;
        const bool busy_base = busy_pushed && lane_test_vm_flag((uintptr_t)busy.base, "nh", &found) && found &&
                               lane_test_vm_flag((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found) && found &&
                               lane_test_vm_flag((uintptr_t)busy.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "nh", &found) && found &&
                               !(lane_test_huge_capable((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found) && !busy.huge;
        lane_test_expect(tally, busy_base, "a busy host's arena may take huge pages");
        arena_release(&busy);
        arena_pages_busy = was_busy;
        ArenaTable tables[] = {
            { .bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES + 5, .small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES },
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena held = arena_reserve_tables(tables, BUSTER_ARRAY_LENGTH(tables));
        if (held.base != 0)
        {
            const uintptr_t plain = (uintptr_t)tables[0].base;
            const uintptr_t split = (uintptr_t)tables[1].base;
            const bool plain_base = lane_test_vm_flag(plain, "nh", &found) && found && lane_test_vm_flag(plain + tables[0].bytes - 1, "nh", &found) && found &&
                                    !(lane_test_huge_capable(plain + BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found);
            const bool split_head = lane_test_vm_flag(split, "nh", &found) && found && !(lane_test_huge_capable(split, &found) || !found);
            const bool split_tail = (split + BUSTER_ARENA_HUGE_PAGE_BYTES) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0 &&
                                    lane_test_vm_flag(split + BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found) && found &&
                                    lane_test_huge_capable(split + BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found;
            lane_test_expect(tally, plain_base && split_head && split_tail, "an arena of tables' pages aren't each table's own arena's");
        }
        lane_test_expect(tally, held.base != 0, "an arena of tables couldn't be reserved");
        arena_release(&held);
    }
    arena_stack_base_pages = was_stack;
}

// Whether [mapping, mapping + bytes) is in the stretch that reservations are taken from together (arena_regions), in
// its lower half (`down` 1) or its upper one (0). A mapping of a reservation's own can be there too, in the hole a
// released arena left: lane_test_carved says which.
static bool lane_test_in_region(uint32_t down, uintptr_t mapping, uint64_t bytes)
{
    const uintptr_t middle = __atomic_load_n(&arena_regions.middle, __ATOMIC_ACQUIRE);
    const bool mapped = middle > BUSTER_ARENA_REGION_REFUSED;
    return mapped && (down != 0 ? mapping >= middle - BUSTER_ARENA_REGION_BYTES && mapping + bytes <= middle : mapping >= middle && mapping + bytes <= middle + BUSTER_ARENA_REGION_BYTES);
}

// The bytes carved so far from the stretch's lower half (`down` 1) or upper half (0).
static uint64_t lane_test_carved(uint32_t down)
{
    return __atomic_load_n(&arena_regions.carved[down], __ATOMIC_RELAXED);
}

// Reservations taken together (#2873: arena_reservation_map). With the limits fixed and the address space unlimited,
// as a compile's command has them: two arenas reserved one after the other are next to each other in the stretch's
// upper half, each zero-filled and writable where it pushed, as an arena of its own mapping is, and advised huge pages
// past its base pages from its reservation; a release without a pool leaves a small arena mapped and unmaps a large
// one, and unmaps small ones too once BUSTER_ARENA_KEPT_COUNT have been kept, or where commit is charged
// (arena_release_keeps); an arena
// of base pages and an arena of tables come from the lower half, each right below the one before, with their
// mappings' flags; a pool takes a released arena and gives the same one back; commits take an arena's base pages at
// once and then four times what is committed where the kernel charges none, 64 KB and then twice where it does
// (arena_commit); and a region with no room left, a thread
// switched to compact reservations and limits that aren't fixed each leave a reservation a mapping of its own, in no
// region. Where the build has no regions (a sanitizer's) or the kernel refused one, every reservation has its own. In
// a process of its own (lane_test_arena_regions), since a region's bytes count against the address-space limit that
// the checks after this one lower.
static void lane_test_arena_regions_child(LaneTestTally* tally)
{
    static ArenaPool pool;
    const ArenaLimits was_limits = arena_limits;
    const bool was_compact = arena_compact;
    ArenaPool* was_pool = arena_pool;
    arena_pool = 0;
    arena_compact = false;
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    Arena first = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    Arena second = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uintptr_t first_mapping = (uintptr_t)first.base - first.mapping_offset;
    const uintptr_t second_mapping = (uintptr_t)second.base - second.mapping_offset;
    const bool regions = BUSTER_ARENA_REGIONS && lane_test_in_region(0, first_mapping, first.mapping_bytes);
    const bool together = lane_test_in_region(0, second_mapping, second.mapping_bytes) && second_mapping == first_mapping + first.mapping_bytes;
    lane_test_expect(tally, first.base != 0 && second.base != 0 && (!regions || together), "two reservations weren't next to each other in a region");
    lane_test_expect(tally, BUSTER_ARENA_REGIONS || !lane_test_in_region(0, first_mapping, first.mapping_bytes), "a build without regions took a reservation from one");
    uint8_t* first_bytes = first.base != 0 ? arena_push(&first, 3 * BUSTER_ARENA_PAGE_BYTES, 1) : 0;
    uint8_t* second_bytes = second.base != 0 ? arena_push(&second, BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES, 1) : 0;
    bool zero = first_bytes != 0 && second_bytes != 0;
    for (uint64_t i = 0; zero && i < 3 * BUSTER_ARENA_PAGE_BYTES; i += 1)
    {
        zero = first_bytes[i] == 0 && second_bytes[i] == 0;
    }
    if (first_bytes != 0 && second_bytes != 0)
    {
        memset(first_bytes, 0x5a, 3 * BUSTER_ARENA_PAGE_BYTES);
        memset(second_bytes, 0xa5, BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES);
    }
    lane_test_expect(tally, zero, "a reservation from a region wasn't zero-filled where it pushed");
    // The region of mappings without flags is advised huge pages whole, so its arena needs no advice of its own: its
    // pages past its base pages are advised, and those could be mapped by a huge page.
    bool flagged = false;
    const bool advised = second_bytes != 0 && second.huge && lane_test_vm_flag((uintptr_t)second.base + BUSTER_ARENA_SMALL_BYTES, "hg", &flagged) && flagged &&
                         lane_test_huge_capable((uintptr_t)second.base + BUSTER_ARENA_SMALL_BYTES, &flagged) && flagged;
    const bool base_pages = second_bytes != 0 && !(lane_test_huge_capable((uintptr_t)second.base, &flagged) || !flagged);
    lane_test_expect(tally, !regions || (advised && base_pages), "a region's arena wasn't advised huge pages past its base pages, or its base pages could be huge");
    // Releases without a pool (arena_release_keeps). The first, which pushed three pages, stays mapped; the second,
    // which pushed more than BUSTER_ARENA_KEPT_BYTES, is unmapped: the kernel has no page there. Then small arenas
    // until BUSTER_ARENA_KEPT_COUNT have been kept: the next one's release unmaps it, small as it is.
    const uint8_t* first_page = (const uint8_t*)((uintptr_t)first.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1));
    const uint8_t* second_page = (const uint8_t*)((uintptr_t)second.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1));
    const bool neighbour = second_bytes != 0 && second_bytes[0] == 0xa5 && second_bytes[BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES - 1] == 0xa5;
    arena_release(&first);
    arena_release(&second);
    unsigned char vector = 0;
    const bool first_mapped = first_page != 0 && mincore((void*)first_page, BUSTER_ARENA_PAGE_BYTES, &vector) == 0;
    const bool second_unmapped = second_page != 0 && mincore((void*)second_page, BUSTER_ARENA_PAGE_BYTES, &vector) != 0 && errno == ENOMEM;
    lane_test_expect(tally, neighbour && first.base == 0 && second_unmapped && (!regions || first_mapped), "a small arena's release unmapped it, or a large one's didn't");
    bool every_kept = true;
    uint32_t releases = 1;
    for (; regions && releases < BUSTER_ARENA_KEPT_COUNT; releases += 1)
    {
        Arena small = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint8_t* page = small.base != 0 && arena_push(&small, 1, 1) != 0 ? (const uint8_t*)((uintptr_t)small.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1)) : 0;
        arena_release(&small);
        every_kept = every_kept && page != 0 && mincore((void*)page, BUSTER_ARENA_PAGE_BYTES, &vector) == 0;
    }
    Arena past = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* past_page = past.base != 0 && arena_push(&past, 1, 1) != 0 ? (const uint8_t*)((uintptr_t)past.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1)) : 0;
    arena_release(&past);
    const bool past_unmapped = past_page != 0 && mincore((void*)past_page, BUSTER_ARENA_PAGE_BYTES, &vector) != 0 && errno == ENOMEM;
    lane_test_expect(tally, every_kept && past_unmapped, "a process's releases kept more small arenas mapped than they may, or fewer");
    // Where commit is charged, a small arena's release unmaps it, whatever has been kept: with the count as it was
    // before any release.
    const uint32_t kept_count = __atomic_exchange_n(&arena_regions.kept, 0, __ATOMIC_RELAXED);
    arena_limits.commit_unbounded = false;
    Arena charged_small = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* charged_page = charged_small.base != 0 && arena_push(&charged_small, 1, 1) != 0 ? (const uint8_t*)((uintptr_t)charged_small.base & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1)) : 0;
    arena_release(&charged_small);
    const bool charged_unmapped = charged_page != 0 && mincore((void*)charged_page, BUSTER_ARENA_PAGE_BYTES, &vector) != 0 && errno == ENOMEM;
    lane_test_expect(tally, charged_unmapped && __atomic_load_n(&arena_regions.kept, __ATOMIC_RELAXED) == 0, "a small arena's release stayed mapped where commit is charged");
    arena_limits.commit_unbounded = true;
    __atomic_store_n(&arena_regions.kept, kept_count, __ATOMIC_RELAXED);
    // The other flags' regions: base pages of 2 MB or more (MAP_STACK where the kernel maps them so), and tables.
    Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, 4 * BUSTER_ARENA_HUGE_PAGE_BYTES);
    ArenaTable tables[] = {
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES },
        { .bytes = BUSTER_ARENA_SMALL_BYTES, .small = BUSTER_ARENA_SMALL_BYTES },
    };
    Arena held = arena_reserve_tables(tables, BUSTER_ARRAY_LENGTH(tables));
    const uint32_t wide_down = arena_stack_base_pages ? 1 : 0;
    const uintptr_t wide_mapping = (uintptr_t)wide.base - wide.mapping_offset;
    const uintptr_t held_mapping = (uintptr_t)held.base - held.mapping_offset;
    const bool wide_placed = wide.base != 0 && (!regions || lane_test_in_region(wide_down, wide_mapping, wide.mapping_bytes));
    const bool held_placed = held.base != 0 && (!regions || (lane_test_in_region(1, held_mapping, held.mapping_bytes) && (wide_down == 0 || held_mapping + held.mapping_bytes == wide_mapping)));
    bool found = false;
    const bool uncharged = held.base != 0 && lane_test_vm_flag((uintptr_t)tables[0].base, "nr", &found) && found;
    const bool tabled = held.base != 0 && ((uint8_t*)tables[0].base)[0] == 0 && ((uint8_t*)tables[1].base)[BUSTER_ARENA_SMALL_BYTES - 1] == 0;
    lane_test_expect(tally, wide_placed && held_placed && uncharged && tabled, "an arena of base pages or of tables wasn't in the half of its mapping's flags");
    arena_release(&wide);
    arena_release(&held);
    // A pool takes a released arena of a region and gives the same one back.
    arena_pool = &pool;
    Arena pooled = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* pooled_base = pooled.base;
    uint8_t* pooled_bytes = pooled.base != 0 ? arena_push(&pooled, BUSTER_ARENA_SMALL_BYTES, 1) : 0;
    const bool pooled_pushed = pooled_bytes != 0;
    if (pooled_pushed)
    {
        memset(pooled_bytes, 0x77, BUSTER_ARENA_SMALL_BYTES);
    }
    arena_release(&pooled);
    Arena again = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* again_bytes = again.base != 0 ? arena_push(&again, BUSTER_ARENA_PAGE_BYTES, 1) : 0;
    lane_test_expect(tally, pooled_pushed && again.base == pooled_base && again_bytes != 0 && again_bytes[0] == 0, "a pool didn't give a region's arena back, emptied");
    arena_release(&again);
    arena_pool_release(&pool);
    arena_pool = 0;
    // Commits where the kernel charges none (arena_commit): an arena's base pages at once, up to
    // BUSTER_ARENA_COMMIT_BYTES of them, then BUSTER_ARENA_COMMIT_GROWTH times what is committed; and where it charges,
    // 64 KB first, whatever the arena's base pages.
    for (uint32_t charged = 0; charged < 2; charged += 1)
    {
        arena_limits.commit_unbounded = charged == 0;
        Arena based = arena_reserve_small(8 * BUSTER_ARENA_HUGE_PAGE_BYTES, BUSTER_ARENA_HUGE_PAGE_BYTES + BUSTER_ARENA_SMALL_BYTES);
        Arena widest = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, 2 * BUSTER_ARENA_COMMIT_BYTES);
        Arena plain = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const bool pushed = based.base != 0 && widest.base != 0 && plain.base != 0 && arena_push(&based, 1, 1) != 0 && arena_push(&widest, 1, 1) != 0 && arena_push(&plain, 1, 1) != 0;
        const uint64_t based_first = pushed ? based.committed - based.mapping_offset : 0;
        const uint64_t widest_first = pushed ? widest.committed - widest.mapping_offset : 0;
        const uint64_t plain_first = pushed ? plain.committed - plain.mapping_offset : 0;
        const bool first_commits = charged == 0 ? based_first == BUSTER_ARENA_HUGE_PAGE_BYTES + BUSTER_ARENA_SMALL_BYTES && widest_first == BUSTER_ARENA_COMMIT_BYTES && plain_first == BUSTER_ARENA_SMALL_BYTES :
                                                  based_first == BUSTER_ARENA_SMALL_BYTES && widest_first == BUSTER_ARENA_SMALL_BYTES && plain_first == BUSTER_ARENA_SMALL_BYTES;
        // Past what is committed: four times it where nothing is charged, twice where it is (the plain arena's to its
        // next huge page boundary, at least).
        const bool more = pushed && arena_push(&widest, widest_first, 1) != 0 && arena_push(&plain, plain_first, 1) != 0;
        const uint64_t widest_second = more ? widest.committed - widest.mapping_offset : 0;
        const uint64_t plain_second = more ? plain.committed - plain.mapping_offset : 0;
        // Where commit is charged, a commit past the first 64 KB takes what its push needs, within twice what was
        // committed.
        const bool widest_grew = charged == 0 ? widest_second == BUSTER_ARENA_COMMIT_GROWTH * widest_first : widest_second > widest_first && widest_second <= 2 * widest_first + BUSTER_ARENA_PAGE_BYTES;
        const uint64_t factor = charged == 0 ? BUSTER_ARENA_COMMIT_GROWTH : 2;
        const bool second_commits = widest_grew && plain_second >= factor * plain_first && plain_second < factor * plain_first + BUSTER_ARENA_HUGE_PAGE_BYTES;
        if (!pushed || !first_commits || !more || !second_commits)
        {
            printf("  arenas: with commit %s, first commits of %llu, %llu and %llu bytes, then %llu and %llu\n", charged == 0 ? "uncharged" : "charged", (unsigned long long)based_first,
                   (unsigned long long)widest_first, (unsigned long long)plain_first, (unsigned long long)widest_second, (unsigned long long)plain_second);
        }
        lane_test_expect(tally, pushed && first_commits && more && second_commits, "an arena's commits weren't its base pages and then a multiple of what it had committed");
        arena_release(&based);
        arena_release(&widest);
        arena_release(&plain);
    }
    // No room left in the region, compact reservations, and limits that aren't fixed: a mapping of the reservation's own,
    // which carves nothing.
    arena_limits.commit_unbounded = true;
    const uint64_t carved = lane_test_carved(0);
    __atomic_store_n(&arena_regions.carved[0], BUSTER_ARENA_REGION_BYTES - BUSTER_ARENA_PAGE_BYTES, __ATOMIC_RELAXED);
    Arena full = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const bool full_own = lane_test_carved(0) == BUSTER_ARENA_REGION_BYTES - BUSTER_ARENA_PAGE_BYTES;
    __atomic_store_n(&arena_regions.carved[0], carved, __ATOMIC_RELAXED);
    arena_compact = true;
    Arena compact = arena_reserve(BUSTER_ARENA_SMALL_BYTES);
    arena_compact = false;
    arena_limits = (ArenaLimits){ 0 };
    Arena unfixed = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const bool own = full.base != 0 && compact.base != 0 && unfixed.base != 0 && arena_push(&full, 1, 1) != 0 && arena_push(&compact, 1, 1) != 0 && arena_push(&unfixed, 1, 1) != 0 &&
                     full_own && lane_test_carved(0) == carved;
    lane_test_expect(tally, own, "a reservation that a region can't take didn't map its own");
    // With the limits fixed again, the next one is carved where the last one ended.
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    Arena next = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    lane_test_expect(tally, next.base != 0 && (!regions || lane_test_carved(0) == carved + next.mapping_bytes), "a reservation after those wasn't carved from the region");
    arena_release(&next);
    arena_release(&full);
    arena_release(&compact);
    arena_release(&unfixed);
    arena_limits = was_limits;
    arena_compact = was_compact;
    arena_pool = was_pool;
}

// lane_test_arena_regions_child in a process of its own: one check here, that every check of its passed.
static void lane_test_arena_regions(LaneTestTally* tally)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        lane_test_arena_regions_child(&own);
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of reservations taken together failed in their process");
}

// A compile's reservations taken together where huge pages are taken unadvised (arena_pages_unadvised, #1213), in a
// process of its own with a region of its own, mapped unadvised: an arena with huge pages past its base pages, and one
// with 8 MB of base pages, are carved from the upper half, neither advised huge pages nor against them past their base
// pages; an arena of tables with huge pages is carved from the upper half too, its tables' base pages advised against
// huge pages and their huge pages neither, where the lower half, mapped MAP_STACK and so VM_NOHUGEPAGE whole, would keep
// them base pages (as it did until this check); an arena of tables of base pages alone comes from the lower half. A
// units lane's (a thread with a pool) arenas the same, but its arena of tables stays base pages, in the lower half,
// advised huge pages nowhere.
static void lane_test_arena_regions_unadvised_child(LaneTestTally* tally)
{
    ArenaPool lane_pool = { 0 };
    arena_pool = 0;
    arena_compact = false;
    arena_pages_unadvised = true;
    arena_pages_busy = false;
    arena_pages_medium = false;
    arena_regions.middle = 0;
    arena_regions.carved[0] = 0;
    arena_regions.carved[1] = 0;
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    bool found = false;
    for (uint32_t pooled = 0; pooled < 2; pooled += 1)
    {
        arena_pool = pooled != 0 ? &lane_pool : 0;
        Arena plain = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
        const bool pushed = plain.base != 0 && wide.base != 0 && arena_push(&plain, BUSTER_ARENA_SMALL_BYTES + BUSTER_ARENA_HUGE_PAGE_BYTES, 1) != 0 &&
                            arena_push(&wide, wide_small + 1, 1) != 0;
        const bool regions = BUSTER_ARENA_REGIONS && __atomic_load_n(&arena_regions.middle, __ATOMIC_ACQUIRE) > BUSTER_ARENA_REGION_REFUSED;
        bool arenas = false;
        if (pushed)
        {
            const uintptr_t plain_huge = (uintptr_t)plain.base + BUSTER_ARENA_SMALL_BYTES;
            const uintptr_t wide_huge = (uintptr_t)wide.base + wide_small;
            const bool upper = lane_test_in_region(0, (uintptr_t)plain.base - plain.mapping_offset, plain.mapping_bytes) &&
                               lane_test_in_region(0, (uintptr_t)wide.base - wide.mapping_offset, wide.mapping_bytes);
            const bool plain_ok = lane_test_huge_capable(plain_huge, &found) && found && !lane_test_vm_flag(plain_huge, "hg", &found) && found;
            const bool wide_ok = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found && lane_test_huge_capable(wide_huge, &found) && found &&
                                 !lane_test_vm_flag(wide_huge, "hg", &found) && found;
            arenas = (!regions || upper) && plain_ok && wide_ok;
        }
        lane_test_expect(tally, pushed && arenas, "an unadvised compile's arena wasn't carved from the upper half, or its huge pages aren't as an advised one's");
        ArenaTable tables[] = {
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES / 2 },
            { .bytes = 64, .small = BUSTER_ARENA_SMALL_BYTES },
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena held = arena_reserve_tables(tables, BUSTER_ARRAY_LENGTH(tables));
        ArenaTable based_tables[] = {
            { .bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
            { .bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena based = arena_reserve_tables(based_tables, BUSTER_ARRAY_LENGTH(based_tables));
        bool placed = false;
        if (held.base != 0 && based.base != 0)
        {
            const uintptr_t first = (uintptr_t)tables[0].base;
            const uintptr_t last = (uintptr_t)tables[2].base;
            const bool upper = lane_test_in_region(0, (uintptr_t)held.base - held.mapping_offset, held.mapping_bytes);
            const bool lower = lane_test_in_region(1, (uintptr_t)based.base - based.mapping_offset, based.mapping_bytes);
            const bool lane_lower = lane_test_in_region(1, (uintptr_t)held.base - held.mapping_offset, held.mapping_bytes);
            const bool capable = lane_test_huge_capable(first + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found &&
                                 lane_test_huge_capable(last + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found;
            const bool advised = (lane_test_vm_flag(first + tables[0].bytes - 1, "hg", &found) || !found) ||
                                 (lane_test_vm_flag(last + tables[2].bytes - 1, "hg", &found) || !found);
            const bool base = lane_test_vm_flag(first, "nh", &found) && found && lane_test_vm_flag(last, "nh", &found) && found &&
                              !(lane_test_huge_capable((uintptr_t)based_tables[0].base + BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found);
            placed = pooled != 0 ? (!regions || (lane_lower && lower)) && !capable && !advised && base
                                 : (!regions || (upper && lower)) && capable && !advised && base;
        }
        lane_test_expect(tally, placed, pooled != 0 ? "an unadvised compile's lane's arena of tables may take huge pages, or is advised them"
                                                    : "an unadvised compile's arena of tables was carved from the lower half, whose VM_NOHUGEPAGE keeps its huge pages base pages");
        arena_release(&held);
        arena_release(&based);
        arena_release(&plain);
        arena_release(&wide);
    }
    arena_pool = 0;
    arena_pool_release(&lane_pool);
}

// lane_test_arena_regions_unadvised_child in a process of its own: one check here, that every check of its passed.
static void lane_test_arena_regions_unadvised(LaneTestTally* tally)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        lane_test_arena_regions_unadvised_child(&own);
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of an unadvised compile's reservations failed in their process");
}

// Whether `count` bytes at `bytes` are all zero.
static bool lane_test_zero(const uint8_t* bytes, uint64_t count)
{
    bool zero = bytes != 0;
    for (uint64_t i = 0; zero && i < count; i += 1)
    {
        zero = bytes[i] == 0;
    }
    return zero;
}

// Whether the kernel's release (uname's) is `major`.`minor` or later.
static bool lane_test_kernel_at_least(uint64_t major, uint64_t minor)
{
    struct utsname kernel;
    uint64_t numbers[2] = { 0, 0 };
    const bool named = uname(&kernel) == 0;
    const char* at = kernel.release;
    for (uint32_t part = 0; named && part < 2; part += 1)
    {
        while (*at >= '0' && *at <= '9')
        {
            numbers[part] = numbers[part] * 10 + (uint64_t)(*at - '0');
            at += 1;
        }
        at += *at == '.' ? 1 : 0;
    }
    return named && (numbers[0] > major || (numbers[0] == major && numbers[1] >= minor));
}

// A reservation during teardown must see completed resets. Exercise a short return within the second
// range and a refused fallback as well: the latter mapping must disappear without losing its neighbour.
static void lane_test_pool_discards(LaneTestTally* tally, ArenaPool* pool)
{
    const uint64_t bytes = 2 * BUSTER_ARENA_PAGE_BYTES;
    for (uint32_t pass = 0; pass < 3; pass += 1)
    {
        Arena arenas[3];
        uint8_t* data[3];
        bool ready = true;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            arenas[i] = arena_reserve(bytes);
            data[i] = arena_push(&arenas[i], bytes, 1);
            if (data[i] != NULL)
            {
                memset(data[i], 0x5a, bytes);
            }
            ready &= data[i] != NULL;
        }
        pool->batching = true;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            arena_release(&arenas[i]);
        }
        ready &= pool->count == 0 && pool->pending == 3;
        lane_test_expect(tally, ready, "a pending discard was published before reset");
        if (ready && pass == 1)
        {
            const struct iovec first = pool->ranges[0];
            const bool prefix = madvise(first.iov_base, first.iov_len, MADV_DONTNEED) == 0 &&
                                madvise(pool->ranges[1].iov_base, BUSTER_ARENA_PAGE_BYTES, MADV_DONTNEED) == 0;
            lane_test_expect(tally, prefix, "could not set up a short batch discard");
            arena_pool_finish_discards(pool, prefix ? first.iov_len + BUSTER_ARENA_PAGE_BYTES : 0);
        }
        if (ready && pass == 2)
        {
            // madvise refuses an unaligned address; the arena's original mapping is still owned.
            pool->ranges[1].iov_base = data[1] + 1;
            arena_pool_finish_discards(pool, 0);
            unsigned char resident;
            lane_test_expect(tally, pool->count == 2 && mincore(data[1], BUSTER_ARENA_PAGE_BYTES, &resident) < 0 && errno == ENOMEM,
                             "a failed reset kept its mapping");
        }
        const uint32_t expected = pass == 2 ? 2 : 3;
        for (uint32_t i = 0; ready && i < expected; i += 1)
        {
            arenas[i] = arena_reserve(bytes);
            const uint32_t source = pass == 2 && i == 1 ? 0 : 2 - i;
            lane_test_expect(tally, arenas[i].base == data[source] && lane_test_zero(arena_push(&arenas[i], bytes, 1), bytes),
                             "a batched mapping was reused out of order or before its pages were zero");
        }
        pool->batching = false;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            arena_release(&arenas[i]);
        }
        arena_pool_release(pool);
    }
    // Without a writable-prefix query these two ranges exceed MAX_RW_COUNT together, and the third
    // exceeds it on its own. Only one page per mapping needs backing.
    Arena wide[3];
    uint8_t* first[3];
    for (uint32_t i = 0; i < 3; i += 1)
    {
        wide[i] = arena_reserve((i == 2 ? 3ull : 1ull) << 30);
        first[i] = arena_push(&wide[i], 1, 1);
        if (first[i] != NULL)
        {
            first[i][0] = 0xa5;
        }
    }
    pool->opened = true;
    pool->maps = -1;
    pool->batching = true;
    arena_release(&wide[0]);
    arena_release(&wide[1]);
    lane_test_expect(tally, pool->count == 1 && pool->pending == 1 && pool->pending_bytes <= BUSTER_ARENA_DISCARD_BYTES,
                     "two large ranges overfilled the discard vector");
    arena_release(&wide[2]);
    lane_test_expect(tally, pool->count == 3 && pool->pending == 0, "an oversized range entered the discard vector");
    for (uint32_t i = 0; i < 3; i += 1)
    {
        lane_test_expect(tally, first[i] != NULL && !lane_test_resident(first[i]), "a large mapping kept its written page");
    }
    arena_pool_release(pool);
}

// A pool's releases free the pages of their arenas' writable prefixes alone (#3070, arena_pool_writable), where commit
// isn't charged. The prefix is the arena's commit where no copy of it committed further, which one query answers; a
// released arena's pages there are freed, and it is taken again zero. A copy that commits past the arena's commit and
// writes there: the query finds the writable mapping it made, the release frees the copy's page, and reuse reads zero
// there. Without the query (a kernel before Linux 6.11), the release frees the whole mapping's pages, and reuse reads
// zero all the same. arena_pool_release closes the pool's /proc/self/maps. In a process of its own
// (lane_test_arena_pool_writable), as the regions' checks are: its reservations' regions count against the
// address-space limit that later checks lower.
static void lane_test_arena_pool_writable_child(LaneTestTally* tally)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const bool queries = lane_test_kernel_at_least(6, 11);
    arena_limits = (ArenaLimits){
        .fixed = true,
        .address_share = BUSTER_ARENA_MAX_CAPACITY,
        .commit_unbounded = true,
    };
    static ArenaPool pool;
    arena_pool = &pool;
    lane_test_pool_discards(tally, &pool);
    for (uint32_t asked = 0; asked < 2; asked += 1)
    {
        // The second round's pool can't ask, as on a kernel without PROCMAP_QUERY.
        if (asked == 1)
        {
            if (pool.opened && pool.maps >= 0)
            {
                close(pool.maps);
            }
            pool.opened = true;
            pool.maps = -1;
        }
        const bool asks = asked == 0 && queries;
        Arena arena = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        uint8_t* const bytes = arena.base != 0 ? arena_push(&arena, 3 * page, page) : 0;
        uint8_t* const mapping = arena.base - arena.mapping_offset;
        if (bytes != 0)
        {
            memset(bytes, 0x5a, 3 * page);
        }
        const uint64_t writable = bytes != 0 ? arena_pool_writable(&pool, mapping, arena.mapping_bytes, arena.committed) : 0;
        lane_test_expect(tally, bytes != 0 && writable == (asks ? arena.committed : arena.mapping_bytes) && (asked == 1 || !queries || pool.maps >= 0),
                         "a pooled arena's writable prefix wasn't its commit, or the whole mapping without the query");
        const uint8_t* const base = arena.base;
        arena_release(&arena);
        lane_test_expect(tally, pool.count == 1 && !lane_test_resident(bytes) && !lane_test_resident(bytes + 2 * page), "a pooled arena's written pages weren't freed");
        // Taken again zero; then a copy commits past its commit and writes at the end of what it pushed.
        arena = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint8_t* const again = arena.base == base && base != 0 ? arena_push(&arena, 3 * page, page) : 0;
        lane_test_expect(tally, again == bytes && lane_test_zero(again, 3 * page), "a pooled arena wasn't taken again zero");
        const uint64_t arena_end = again != 0 ? arena.committed - arena.mapping_offset : 0;
        Arena copy = arena;
        uint8_t* const far = again != 0 ? arena_push(&copy, arena_end + 8 * page, page) : 0;
        const bool past = far != 0 && copy.committed > arena.committed;
        uint8_t* const far_page = past ? far + arena_end + 7 * page : 0;
        if (past)
        {
            *far_page = 0x55;
        }
        const uint64_t copied = past ? arena_pool_writable(&pool, mapping, arena.mapping_bytes, arena.committed) : 0;
        lane_test_expect(tally, past && (asks ? copied >= copy.committed && copied < arena.mapping_bytes : copied == arena.mapping_bytes),
                         "a pooled arena's writable prefix didn't reach what its copy committed");
        arena_release(&arena);
        lane_test_expect(tally, past && !lane_test_resident((const uint8_t*)((uintptr_t)far_page & ~(uintptr_t)(page - 1))), "a copy's page past its arena's commit wasn't freed");
        arena = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
        const uint8_t* const reused = arena.base == base && past ? arena_push(&arena, 2 * arena_end + 16 * page, page) : 0;
        lane_test_expect(tally, reused != 0 && reused[(uint64_t)(far_page - bytes)] == 0, "a pooled arena whose copy committed past it wasn't taken again zero there");
        arena_release(&arena);
    }
    arena_pool = 0;
    arena_pool_release(&pool);
    lane_test_expect(tally, !pool.opened && pool.count == 0, "a released pool kept its /proc/self/maps");
}

// lane_test_arena_pool_writable_child in a process of its own: one check here, that every check of its passed.
static void lane_test_arena_pool_writable(LaneTestTally* tally)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        lane_test_arena_pool_writable_child(&own);
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of a pool's writable prefixes failed in their process");
}

// arena_clear and arena_rewind (#3070), for memory its owner keeps and knows the written extent of: a short stretch is
// zero again with its pages kept and the bytes on each side of it as they were; of a stretch longer than
// BUSTER_ARENA_CLEAR_BYTES, the first of them are cleared in place and the whole pages past them given back, with the
// bytes on each side, in pages of their own or the stretch's, as they were; and a rewound arena has its length, the
// bytes before it and nothing past it, with its peak at its length.
static void lane_test_arena_clear(LaneTestTally* tally)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const uint64_t long_bytes = BUSTER_ARENA_CLEAR_BYTES + 37 * page + 123;
    const uint64_t bytes = long_bytes + 4 * page;
    Arena arena = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, 64 * BUSTER_ARENA_CLEAR_BYTES);
    uint8_t* const memory = arena_push(&arena, bytes, page);
    lane_test_expect(tally, memory != 0, "the cleared arena couldn't be reserved");
    if (memory != 0)
    {
        // A short stretch that starts and ends inside pages.
        memset(memory, 0x5a, bytes);
        arena_clear(memory + 100, 3 * page + 11);
        bool kept = true;
        for (uint64_t i = 0; i < bytes; i += 1)
        {
            const bool cleared = i >= 100 && i < 100 + 3 * page + 11;
            kept = kept && memory[i] == (cleared ? 0 : 0x5a);
        }
        lane_test_expect(tally, kept && lane_test_resident(memory + page) && lane_test_resident(memory + 2 * page),
                         "a short stretch wasn't cleared in place, alone");
        // A long one: its first bytes in place, and the whole pages past them back to the kernel.
        memset(memory, 0x5a, bytes);
        uint8_t* const begin = memory + page + 77;
        arena_clear(begin, long_bytes);
        kept = true;
        for (uint64_t i = 0; i < bytes; i += 1)
        {
            const bool cleared = i >= page + 77 && i < page + 77 + long_bytes;
            kept = kept && memory[i] == (cleared ? 0 : 0x5a);
        }
        lane_test_expect(tally, kept, "a long stretch wasn't cleared, alone");
        // Reading them above mapped the zero page: cleared again, the pages past the first megabyte are the kernel's.
        memset(memory, 0x5a, bytes);
        arena_clear(begin, long_bytes);
        uint8_t* const first_page = (uint8_t*)(((uintptr_t)begin + BUSTER_ARENA_CLEAR_BYTES + page - 1) & ~(uintptr_t)(page - 1));
        uint8_t* const last_page = (uint8_t*)(((uintptr_t)begin + long_bytes) & ~(uintptr_t)(page - 1));
        // (The page of the stretch's middle that is cleared in place: its start, as mincore asks for.)
        const uint8_t* const middle_page = (const uint8_t*)(((uintptr_t)begin + BUSTER_ARENA_CLEAR_BYTES / 2) & ~(uintptr_t)(page - 1));
        lane_test_expect(tally, lane_test_resident(middle_page) && !lane_test_resident(first_page) && !lane_test_resident(last_page - page) &&
                                    lane_test_resident(last_page) && last_page[page - 1] == 0x5a && begin[-1] == 0x5a,
                         "a long stretch didn't keep its first pages and give back the whole ones past them");
        // Rewound: the bytes before the length stay, those up to the peak are zero, and the next pushes start there.
        memset(memory, 0x5a, bytes);
        arena_pop_to(&arena, 5 * page);
        arena_rewind(&arena, 2 * page + 9);
        bool rewound = arena.length == 2 * page + 9 && arena.peak == 2 * page + 9;
        for (uint64_t i = 0; i < bytes; i += 1)
        {
            rewound = rewound && memory[i] == (i < 2 * page + 9 ? 0x5a : 0);
        }
        const uint8_t* const next = arena_push(&arena, 16, 1);
        lane_test_expect(tally, rewound && next == memory + 2 * page + 9 && lane_test_zero(next, 16), "a rewound arena didn't keep its bytes to its length and none past it");
    }
    arena_release(&arena);
}

// Whether each of `count` bytes is `value`.
static bool lane_test_bytes(const uint8_t* bytes, uint64_t count, uint8_t value)
{
    bool result = true;
    for (uint64_t i = 0; i < count; i += 1)
    {
        result = result && bytes[i] == value;
    }
    return result;
}

// Whether each base page of [bytes, bytes + count) is mapped in the process's page table (bit 63 of its
// /proc/self/pagemap entry): a discard that gave the pages back would have unmapped them, and only a fault maps them
// again. The page table says so where the process's count of its faults can't: a sanitizer's runtime faults in its own
// memory (MemorySanitizer maps a large range's shadow afresh when the range is written whole, and the reads that
// check the range fault that shadow in).
static bool lane_test_mapped(const uint8_t* bytes, uint64_t count)
{
    uint64_t entries[512];
    const uint64_t batch = sizeof(entries) / sizeof(entries[0]);
    const uint64_t first = (uintptr_t)bytes / BUSTER_ARENA_PAGE_BYTES;
    const uint64_t end = ((uintptr_t)bytes + count + BUSTER_ARENA_PAGE_BYTES - 1) / BUSTER_ARENA_PAGE_BYTES;
    const int pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    bool result = pagemap >= 0 && count != 0;
    for (uint64_t page = first; result && page < end; page += batch)
    {
        const uint64_t wanted = end - page < batch ? end - page : batch;
        result = pread(pagemap, entries, wanted * sizeof(uint64_t), (off_t)(page * sizeof(uint64_t))) == (ssize_t)(wanted * sizeof(uint64_t));
        for (uint64_t i = 0; result && i < wanted; i += 1)
        {
            result = (entries[i] >> 63) != 0;
        }
    }
    if (pagemap >= 0)
    {
        close(pagemap);
    }
    return result;
}

#define BUSTER_LANE_TEST_WARM_CAPACITY (64ull << 20)

// A process whose warm arenas are a file's (#2850, arena_reserve_warm), `directory` a tmpfs's: the claim and its lock;
// what a warm reservation is, and which are ordinary ones; commits, in whole huge pages allocated in the file; clears in
// place and discards that do nothing; a slot's next arena, which finds the bytes its last one left; a refused
// allocation, past which the arena is the process's own memory; another process's claim, of the next file; and the
// claim's end.
static void lane_test_arena_warm_file_child(LaneTestTally* tally, const char* directory)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const uint64_t huge = BUSTER_ARENA_HUGE_PAGE_BYTES;
    const uint64_t bytes = 3 * huge + 123;
    char path[PATH_MAX];
    char next_path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/buster-arena-0", directory);
    snprintf(next_path, sizeof(next_path), "%s/buster-arena-1", directory);
    // A call with neither a directory nor the fill begins nothing; the first with one does, and a later one changes
    // nothing while it stands.
    const bool begun = !arena_warm_begin(0, BUSTER_ARENA_WARM_BASE_PAGES) && arena_warm.state == 0 && arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES) &&
                       !arena_warm_begin(0, BUSTER_ARENA_WARM_FILL);
    Arena arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    const ArenaWarmSlot* slot = arena_warm.slots + 2;
    struct stat status = { 0 };
    const bool claimed = begun && stat(path, &status) == 0 && (status.st_mode & 0777) == 0600 && !arena_warm.fill && arena_warm.pid == getpid();
    lane_test_expect(tally, claimed && arena.warm == 3 && ((uintptr_t)arena.base & (huge - 1)) == 0 && arena.capacity == BUSTER_LANE_TEST_WARM_CAPACITY && !arena_untouched(&arena) &&
                                arena_warm_holds(arena.base) && arena_warm_holds(arena.base + BUSTER_LANE_TEST_WARM_CAPACITY - 1) && !arena_warm_holds(arena.base - 1) &&
                                !arena_warm_holds(arena.base + BUSTER_LANE_TEST_WARM_CAPACITY) && slot->place == 2 * BUSTER_ARENA_WARM_SLOT_BYTES && !slot->own,
                     "a warm arena wasn't its slot's part of the claimed file, from a huge page's boundary and never untouched");
    // What another process's claim would meet: a second description of the file, which can't be locked.
    const int second = open(path, O_RDWR | O_CLOEXEC);
    lane_test_expect(tally, second >= 0 && flock(second, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK, "the claimed file wasn't held");
    // Ordinary arenas: the slot's second, one of no slot, and one that its base pages hold.
    Arena again = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    Arena past = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, BUSTER_ARENA_WARM_SLOTS);
    Arena little = arena_reserve_warm(BUSTER_ARENA_SMALL_BYTES, 3);
    lane_test_expect(tally, again.base != 0 && again.warm == 0 && arena_untouched(&again) && past.base != 0 && past.warm == 0 && little.base != 0 && little.warm == 0 &&
                                arena_warm.taken == 4,
                     "a taken slot's reservation, one past the slots or one of base pages alone wasn't an ordinary arena");
    arena_release(&again);
    arena_release(&past);
    arena_release(&little);
    // A commit: whole huge pages, allocated in the file. On a busy host that gives medium pages (#2536), the file's are
    // still the mount's: none of them is split (arena_medium_split).
    const bool was_medium = arena_pages_medium;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    uint8_t* memory = arena_push(&arena, bytes, 1);
    arena_pages_medium = was_medium;
    const bool allocated = memory == arena.base && arena.committed == 4 * huge && slot->allocated == 4 * huge && fstat(arena_warm.file, &status) == 0 &&
                           (uint64_t)status.st_blocks * 512 >= 4 * huge && arena_medium_splits == 0;
    lane_test_expect(tally, allocated, "a warm arena's commit wasn't whole huge pages, allocated in its file");
    if (allocated)
    {
        // A long stretch is cleared in place, alone: given back, a file's pages return as they were.
        memset(memory, 0x5a, bytes);
        const uint64_t cleared = BUSTER_ARENA_CLEAR_BYTES + 5 * page + 9;
        arena_clear(memory + 77, cleared);
        lane_test_expect(tally, lane_test_bytes(memory, 77, 0x5a) && lane_test_zero(memory + 77, cleared) && lane_test_bytes(memory + 77 + cleared, bytes - 77 - cleared, 0x5a),
                         "a long stretch of a warm arena wasn't cleared, alone");
        // A discard leaves its pages mapped: each is in the page table after it, as before (lane_test_mapped), and holds
        // what it held.
        memset(memory, 0x5a, bytes);
        arena_pop_to(&arena, huge);
        const bool mapped = lane_test_mapped(memory, bytes);
        arena_discard(&arena);
        arena_discard_huge(&arena);
        lane_test_expect(tally, mapped && lane_test_mapped(memory, bytes) && lane_test_bytes(memory, bytes, 0x5a), "a warm arena's discard unmapped its pages");
        // A rewind clears to the peak in place, and the arena is as little untouched as before.
        arena_rewind(&arena, page + 9);
        lane_test_expect(tally, arena.length == page + 9 && lane_test_bytes(memory, page + 9, 0x5a) && lane_test_zero(memory + page + 9, bytes - page - 9) && !arena_untouched(&arena),
                         "a rewound warm arena didn't keep its bytes to its length and none past it, or was untouched");
        // The slot's next arena finds the bytes its last one left, at their places.
        memset(memory, 0x5a, bytes);
        memory[huge + 3] = 0x77;
    }
    arena_release(&arena);
    lane_test_expect(tally, arena.base == 0 && arena_warm.taken == 0 && slot->mapping == 0 && !arena_warm_holds(memory), "a released warm arena kept its slot");
    arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    memory = arena_push(&arena, bytes, 1);
    lane_test_expect(tally, allocated && arena.warm == 3 && memory != 0 && lane_test_bytes(memory, huge + 3, 0x5a) && memory[huge + 3] == 0x77 &&
                                lane_test_bytes(memory + huge + 4, bytes - huge - 4, 0x5a),
                     "a slot's next arena didn't find the bytes its last one left");
    // An allocation the file system refuses (here a descriptor in the file's place, which has none): the arena goes on
    // in the process's own memory past what the file holds of it, which stays. That memory takes an ordinary arena's
    // pages: on a busy host that gives medium pages, each 2 MB of it is split, 6 of them, from the 4 the file holds.
    const int file = arena_warm.file;
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    arena_warm.file = null;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    uint8_t* more = memory != 0 && null >= 0 ? arena_push(&arena, 6 * huge, 1) : 0;
    arena_pages_medium = was_medium;
    arena_warm.file = file;
    const bool own = more != 0 && slot->own && slot->allocated == 4 * huge && arena.committed == 10 * huge && lane_test_zero(memory + 4 * huge, 5 * huge + 123) &&
                     arena_medium_splits == 6;
    lane_test_expect(tally, own, "a warm arena whose allocation was refused didn't go on in the process's own memory");
    if (own)
    {
        memset(more, 0x33, 6 * huge);
        // The file holds what was written before the refusal, and nothing of what was written after it.
        uint8_t held = 0;
        uint8_t past = 0xff;
        const bool read = pread(file, &held, 1, (off_t)(slot->place + huge + 3)) == 1 && pread(file, &past, 1, (off_t)(slot->place + 5 * huge)) == 1;
        lane_test_expect(tally, lane_test_bytes(memory, huge + 3, 0x5a) && memory[huge + 3] == 0x77 && lane_test_bytes(memory + huge + 4, bytes - huge - 4, 0x5a) &&
                                    lane_test_bytes(more, 6 * huge, 0x33) && read && held == 0x77 && past == 0,
                         "a warm arena that went on in the process's own memory lost its bytes, or wrote the file's");
    }
    arena_release(&arena);
    // A file that can't be mapped (the same descriptor, a device's): the reservation is an ordinary arena, its slot free.
    arena_warm.file = null;
    Arena unmapped = null >= 0 ? arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2) : (Arena){ 0 };
    arena_warm.file = file;
    lane_test_expect(tally, unmapped.base != 0 && unmapped.warm == 0 && arena_untouched(&unmapped) && arena_warm.taken == 0,
                     "a reservation whose file couldn't be mapped wasn't an ordinary arena, or kept its slot");
    arena_release(&unmapped);
    if (null >= 0)
    {
        close(null);
    }
    // Another process's claim: the next file, this one's being held.
    fflush(stdout);
    const pid_t other = fork();
    if (other == 0)
    {
        // The process this one forked has its descriptor and not its claim: an ordinary arena, until it has ended what
        // it inherited and begun for itself, which claims the next file.
        Arena inherited = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 0);
        const bool ordinary = inherited.base != 0 && inherited.warm == 0 && !arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES);
        arena_release(&inherited);
        arena_warm_end();
        const bool again = arena_warm.state == 0 && arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES);
        Arena its = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 0);
        const bool next = its.warm == 1 && arena_warm.file >= 0 && fstat(arena_warm.file, &status) == 0 && stat(next_path, &status) == 0 && arena_push(&its, 16, 1) != 0;
        _exit(ordinary && again && next ? 0 : 1);
    }
    int ended = 0;
    lane_test_expect(tally, other > 0 && waitpid(other, &ended, 0) == other && WIFEXITED(ended) && WEXITSTATUS(ended) == 0,
                     "a forked process took its parent's file, or didn't claim the next one for itself");
    // Unlocked, the file is free for the next process, and the claim stands.
    arena_warm_unlock();
    lane_test_expect(tally, second >= 0 && flock(second, LOCK_EX | LOCK_NB) == 0 && flock(second, LOCK_UN) == 0 && arena_warm.state == 2, "the unlocked file stayed held");
    // The end does nothing while a warm arena is reserved; after it, the process begins again, by other flags.
    arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 5);
    arena_warm_end();
    const bool standing = arena.warm == 6 && arena_warm.state == 2 && arena_warm.file == file;
    arena_release(&arena);
    arena_warm_end();
    const bool ended_claim = arena_warm.state == 0 && arena_warm.file == -1 && fcntl(file, F_GETFD) == -1;
    Arena ordinary = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    const bool none = ordinary.base != 0 && ordinary.warm == 0;
    arena_release(&ordinary);
    const bool anew = arena_warm_begin(directory, BUSTER_ARENA_WARM_BASE_PAGES | BUSTER_ARENA_WARM_FILL) && arena_warm.state == 2 && arena_warm.fill && arena_warm.file >= 0;
    arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 2);
    memory = arena_push(&arena, 16, 1);
    lane_test_expect(tally, standing && ended_claim && none && anew && arena.warm == 3 && memory != 0 && lane_test_bytes(memory, 16, BUSTER_ARENA_WARM_PATTERN),
                     "a claim ended under a reserved arena, or its end didn't close the file and let the process begin again");
    arena_release(&arena);
    arena_warm_end();
    if (second >= 0)
    {
        close(second);
    }
    unlink(path);
    unlink(next_path);
}

// A process whose claim finds no file to take: a directory that isn't there (`refusal` 0), a file of the directory's that
// is open to others (1), a directory that is no tmpfs's (2), one of a tmpfs's that gives its files base pages, which
// only the tests' flag takes (3), and a file that is another user's, which only root can make (4). Its warm
// reservations are ordinary arenas.
static void lane_test_arena_warm_refused_child(LaneTestTally* tally, const char* directory, uint32_t refusal)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", directory, refusal == 0 ? "missing" : "buster-arena-0");
    const int open_file = refusal == 1 || refusal == 4 ? open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600) : -1;
    const bool prepared = (refusal != 1 || (open_file >= 0 && fchmod(open_file, 0644) == 0)) && (refusal != 4 || (open_file >= 0 && fchown(open_file, 65534, (gid_t)-1) == 0));
    arena_warm_begin(refusal == 0 ? path : directory, refusal == 3 ? 0 : BUSTER_ARENA_WARM_BASE_PAGES);
    Arena arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 0);
    static const char* const refusals[] = {
        "a directory that isn't there gave a warm arena",
        "a file that is open to others was claimed",
        "a file of no tmpfs was claimed",
        "a file of a tmpfs's base pages was claimed unasked",
        "another user's file was claimed",
    };
    lane_test_expect(tally, prepared && arena_warm.state == 3 && arena_warm.file == -1 && arena.base != 0 && arena.warm == 0 && arena_untouched(&arena) && arena_warm.taken == 0,
                     refusals[refusal]);
    arena_release(&arena);
    // The end of a claim that took no file lets the process begin again.
    arena_warm_end();
    lane_test_expect(tally, arena_warm.state == 0 && arena_warm_begin(0, BUSTER_ARENA_WARM_FILL) && arena_warm.state == 2, "a claim that took no file didn't end");
    if (open_file >= 0)
    {
        close(open_file);
    }
    if (refusal != 0)
    {
        unlink(path);
    }
}

// A process whose warm arenas are filled, without a file: each commit's bytes are the pattern before a push returns
// them, once, whichever copy of the arena commits.
static void lane_test_arena_warm_fill_child(LaneTestTally* tally)
{
    const uint64_t huge = BUSTER_ARENA_HUGE_PAGE_BYTES;
    arena_warm_begin(0, BUSTER_ARENA_WARM_FILL);
    Arena arena = arena_reserve_warm(BUSTER_LANE_TEST_WARM_CAPACITY, 1);
    const ArenaWarmSlot* slot = arena_warm.slots + 1;
    // The process's own memory from the start, without a file to allocate in, which takes an ordinary arena's pages: on
    // a busy host that gives medium pages (#2536), each 2 MB of its first commit is split.
    const bool own = arena.warm == 2 && arena_warm.file == -1 && slot->own && !arena_untouched(&arena);
    const bool was_medium = arena_pages_medium;
    arena_pages_medium = true;
    arena_medium_splits = 0;
    uint8_t* memory = arena_push(&arena, huge + 5, 1);
    arena_pages_medium = was_medium;
    const bool filled = own && memory != 0 && arena.committed == 2 * huge && slot->filled == 2 * huge && lane_test_bytes(memory, 2 * huge, BUSTER_ARENA_WARM_PATTERN) &&
                        arena_medium_splits == 2;
    lane_test_expect(tally, filled, "a filled warm arena's first commit wasn't the pattern");
    if (filled)
    {
        memset(memory, 0x11, huge + 5);
        // A copy commits past the arena, and writes there; the arena's next commit, from where its own ended, fills only
        // what no commit has.
        Arena copy = arena;
        uint8_t* copied = arena_push(&copy, 3 * huge, 1);
        const bool through = copied != 0 && copy.committed == 5 * huge && arena.committed == 2 * huge && lane_test_bytes(copied + huge - 5, 3 * huge, BUSTER_ARENA_WARM_PATTERN);
        if (through)
        {
            memset(copied, 0x22, 3 * huge);
        }
        uint8_t* next = through ? arena_push(&arena, 5 * huge, 1) : 0;
        lane_test_expect(tally, next == copied && next != 0 && arena.committed == 7 * huge && slot->filled == 7 * huge && lane_test_bytes(memory, huge + 5, 0x11) &&
                                    lane_test_bytes(next, 3 * huge, 0x22) && lane_test_bytes(next + 3 * huge, 2 * huge, BUSTER_ARENA_WARM_PATTERN),
                         "a commit after a copy's filled what the copy wrote, or left bytes of its own unfilled");
        // A commit takes a quarter more than is committed, in whole huge pages, where the push needs less: 9 after 7.
        const bool full = next != 0 && arena_push(&arena, 7 * huge - arena.length, 1) != 0 && arena.committed == 7 * huge;
        lane_test_expect(tally, full && arena_push(&arena, 16, 1) != 0 && arena.committed == 9 * huge && slot->filled == 9 * huge,
                         "a warm arena's commit didn't grow by a quarter of what was committed");
    }
    arena_release(&arena);
}

// The warm arenas' cases, each in a process of its own, as a process claims once: `kind` 0 is the file's, 1 to 5 the
// refusals and 6 the fill's. One check here, that every check of the case passed.
static void lane_test_arena_warm_case(LaneTestTally* tally, const char* directory, uint32_t kind)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        LaneTestTally own = { 0 };
        if (kind == 0)
        {
            lane_test_arena_warm_file_child(&own, directory);
        }
        else if (kind < 6)
        {
            lane_test_arena_warm_refused_child(&own, directory, kind - 1);
        }
        else
        {
            lane_test_arena_warm_fill_child(&own);
        }
        fflush(stdout);
        _exit(own.failures == 0 && own.checks != 0 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    lane_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "the checks of a process's warm arenas failed in their process");
}

// Warm arenas (#2850). The file's cases need a tmpfs the tests may write: /dev/shm, or the user's runtime directory.
// The case of a directory that is no tmpfs's takes the tests' temporary directory, where that is none.
static void lane_test_arena_warm(LaneTestTally* tally)
{
    char directory[PATH_MAX];
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    struct statfs system = { 0 };
    snprintf(directory, sizeof(directory), "/dev/shm/buster-warm-XXXXXX");
    bool made = mkdtemp(directory) != 0;
    if (!made && runtime != 0 && runtime[0] != 0)
    {
        snprintf(directory, sizeof(directory), "%s/buster-warm-XXXXXX", runtime);
        made = mkdtemp(directory) != 0;
    }
    if (made && statfs(directory, &system) == 0 && (uint64_t)system.f_type == BUSTER_ARENA_WARM_TMPFS)
    {
        lane_test_arena_warm_case(tally, directory, 0);
        lane_test_arena_warm_case(tally, directory, 1);
        lane_test_arena_warm_case(tally, directory, 2);
        // Where the tmpfs gives a file base pages, which the file's block size says, no claim takes it unasked.
        char probe[PATH_MAX];
        struct stat status = { 0 };
        snprintf(probe, sizeof(probe), "%s/probe", directory);
        const int probed = open(probe, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        const bool base_pages = probed >= 0 && fstat(probed, &status) == 0 && (uint64_t)status.st_blksize < BUSTER_ARENA_HUGE_PAGE_BYTES;
        if (probed >= 0)
        {
            close(probed);
            unlink(probe);
        }
        if (base_pages)
        {
            lane_test_arena_warm_case(tally, directory, 4);
        }
        if (geteuid() == 0)
        {
            lane_test_arena_warm_case(tally, directory, 5);
        }
    }
    else
    {
        printf("  arenas: no tmpfs to write a file in: the warm arenas' file checks are skipped\n");
    }
    if (made)
    {
        rmdir(directory);
    }
    char other[PATH_MAX];
    snprintf(other, sizeof(other), "%s/buster-warm-XXXXXX", oracle_temporary_directory());
    if (mkdtemp(other) != 0)
    {
        if (statfs(other, &system) == 0 && (uint64_t)system.f_type != BUSTER_ARENA_WARM_TMPFS)
        {
            lane_test_arena_warm_case(tally, other, 3);
        }
        rmdir(other);
    }
    lane_test_arena_warm_case(tally, directory, 6);
}

static bool lane_test_arenas(void)
{
    LaneTestTally tally = { 0 };
    // The checks choose the arenas' page policy themselves, from an idle host's: the process may have started on a busy
    // one, with either of its policies (arena_pages_busy, arena_pages_medium).
    const bool started_busy = arena_pages_busy;
    const bool started_medium = arena_pages_medium;
    arena_pages_busy = false;
    arena_pages_medium = false;
    lane_test_stack_base_pages(&tally);
    lane_test_medium_pages(&tally);
    lane_test_arena_regions(&tally);
    lane_test_arena_regions_unadvised(&tally);
    lane_test_arena_pool_writable(&tally);
    lane_test_arena_clear(&tally);
    lane_test_arena_warm(&tally);

    // /proc/loadavg's runnable tasks, which arena_host_busy compares with the CPUs online (#672).
    static const struct
    {
        const char* text;
        uint64_t runnable;
    } loads[] = {
        { "0.52 0.58 0.59 8/1234 56789\n", 8 },
        { "12.00 9.50 7.25 1/987 4321\n", 1 },
        { "0.00 0.00 0.00 15/15 1", 15 },
        { "0.00 0.00 0.00 99999999999/5 1\n", UINT32_MAX },
        { "0.00 0.00 0.00 /5 1\n", 0 },
        { "no slash here\n", 0 },
        { "", 0 },
    };
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(loads); i += 1)
    {
        lane_test_expect(&tally, arena_loadavg_runnable(loads[i].text, strlen(loads[i].text)) == loads[i].runnable,
                         "/proc/loadavg's runnable tasks were misread");
    }
    // Text cut before the slash says nothing.
    lane_test_expect(&tally, arena_loadavg_runnable(loads[0].text, 15) == 0, "/proc/loadavg cut before its slash was read");

    // Every power-of-two alignment, each after a 1-byte push that leaves the arena misaligned.
    Arena arena = arena_reserve(64ull << 20);
    lane_test_expect(&tally, arena.base != 0 && arena.capacity == 64ull << 20, "a 64 MB arena couldn't be reserved");
    for (uint64_t alignment = 1; arena.base != 0 && alignment <= BUSTER_ARENA_HUGE_PAGE_BYTES; alignment *= 2)
    {
        arena_pop_to(&arena, 0);
        const uint8_t* first = arena_push(&arena, 1, 1);
        const uint8_t* aligned = arena_push(&arena, 100, alignment);
        const uintptr_t expected = ((uintptr_t)arena.base + 1 + alignment - 1) & ~(alignment - 1);
        lane_test_expect(&tally, first == arena.base && (uintptr_t)aligned == expected && arena.length == expected - (uintptr_t)arena.base + 100,
                         "a push isn't at the first aligned address after the last");
    }

    // Invalid alignments fail and leave the arena as it was.
    static const uint64_t invalid_alignments[] = { 0, 3, 12, 48, 1000, (1ull << 20) + 1 };
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(invalid_alignments); i += 1)
    {
        const uint64_t length = arena.length;
        lane_test_expect(&tally, arena_push(&arena, 1, invalid_alignments[i]) == 0 && arena.length == length, "an alignment that isn't a power of two was accepted");
    }
    arena_release(&arena);
    lane_test_expect(&tally, arena.base == 0 && arena.capacity == 0 && arena.length == 0, "a released arena keeps its memory");

    // arena_discard (#628): past the length, from the first huge page boundary after it, the bytes read zero again, and a
    // push there takes them so; below that boundary they keep what was written, and the length and the peak stay. At a
    // length on a boundary, every byte past it goes. Borrowed storage keeps every byte.
    const uint64_t written_bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 100;
    static const uint64_t discard_lengths[] = { BUSTER_ARENA_HUGE_PAGE_BYTES / 2 + 7, 0, BUSTER_ARENA_PAGE_BYTES };
    for (uint64_t l = 0; l < BUSTER_ARRAY_LENGTH(discard_lengths); l += 1)
    {
        Arena discarded = arena_reserve(64ull << 20);
        uint8_t* bytes = discarded.base != 0 ? arena_push(&discarded, written_bytes, 64) : 0;
        lane_test_expect(&tally, bytes == discarded.base && bytes != 0, "an arena to discard couldn't be pushed");
        if (bytes != 0)
        {
            memset(bytes, 0x5a, written_bytes);
            const uint64_t length = discard_lengths[l];
            arena_pop_to(&discarded, length);
            const uint64_t peak = discarded.peak;
            arena_discard(&discarded);
            const uintptr_t boundary = ((uintptr_t)bytes + length + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uint64_t cut = boundary - (uintptr_t)bytes;
            bool kept = true;
            bool zeroed = true;
            for (uint64_t i = 0; i < written_bytes; i += 1)
            {
                kept &= i >= cut || bytes[i] == 0x5a;
                zeroed &= i < cut || bytes[i] == 0;
            }
            lane_test_expect(&tally, kept && zeroed && discarded.length == length && discarded.peak == peak,
                             "a discard changed the bytes below the boundary past the length, left those past it, or moved the length or the peak");
            const uint8_t* again = arena_push(&discarded, written_bytes - length, 1);
            bool fresh = again == bytes + length;
            for (uint64_t i = cut; fresh && i < written_bytes; i += 1)
            {
                fresh = bytes[i] == 0;
            }
            lane_test_expect(&tally, fresh, "a push past a discard didn't take its pages again, zero");
        }
        arena_release(&discarded);
    }
    // arena_discard_huge (#777): the same from the first huge page boundary past the length, but only to the last one at or
    // below the peak, so that no huge page is freed in part: the bytes past it keep what was written, the length and the
    // peak stay, and a push past the length takes the freed pages again, zero.
    for (uint64_t l = 0; l < BUSTER_ARRAY_LENGTH(discard_lengths); l += 1)
    {
        Arena discarded = arena_reserve(64ull << 20);
        uint8_t* bytes = discarded.base != 0 ? arena_push(&discarded, written_bytes, 64) : 0;
        lane_test_expect(&tally, bytes == discarded.base && bytes != 0, "an arena to discard in whole huge pages couldn't be pushed");
        if (bytes != 0)
        {
            memset(bytes, 0x5a, written_bytes);
            const uint64_t length = discard_lengths[l];
            arena_pop_to(&discarded, length);
            const uint64_t peak = discarded.peak;
            arena_discard_huge(&discarded);
            const uintptr_t boundary = ((uintptr_t)bytes + length + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uintptr_t last = ((uintptr_t)bytes + peak) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uint64_t cut = boundary - (uintptr_t)bytes;
            const uint64_t stop = last > boundary ? last - (uintptr_t)bytes : cut;
            bool kept = true;
            bool zeroed = true;
            for (uint64_t i = 0; i < written_bytes; i += 1)
            {
                const bool freed = i >= cut && i < stop;
                kept &= freed || bytes[i] == 0x5a;
                zeroed &= !freed || bytes[i] == 0;
            }
            lane_test_expect(&tally, stop > cut && kept && zeroed && discarded.length == length && discarded.peak == peak,
                             "a discard in whole huge pages freed part of one, missed a whole one, or moved the length or the peak");
            const uint8_t* again = arena_push(&discarded, stop - length, 1);
            bool fresh = again == bytes + length;
            for (uint64_t i = cut; fresh && i < stop; i += 1)
            {
                fresh = bytes[i] == 0;
            }
            lane_test_expect(&tally, fresh, "a push past a discard in whole huge pages didn't take its pages again, zero");
        }
        arena_release(&discarded);
    }
    uint8_t borrowed_bytes[2 * BUSTER_ARENA_PAGE_BYTES];
    memset(borrowed_bytes, 0x77, sizeof(borrowed_bytes));
    Arena borrowed = { .base = borrowed_bytes, .capacity = sizeof(borrowed_bytes), .peak = sizeof(borrowed_bytes) };
    arena_discard(&borrowed);
    bool borrowed_kept = true;
    for (uint64_t i = 0; i < sizeof(borrowed_bytes); i += 1)
    {
        borrowed_kept &= borrowed_bytes[i] == 0x77;
    }
    lane_test_expect(&tally, borrowed_kept, "a discard touched borrowed storage");

    // The driver's arenas start with arena_small_floor's 16 MB of base pages: a discard at a length inside them goes from
    // the next huge page boundary after it there, across the region's end into its huge pages, and one past the region
    // as in any other arena.
    const uint64_t small_region = 16ull << 20;
    const uint64_t small_written = small_region + 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 100;
    const uint64_t small_lengths[] = { 3 * BUSTER_ARENA_HUGE_PAGE_BYTES + 7, small_region - 1, small_region + BUSTER_ARENA_PAGE_BYTES };
    for (uint64_t l = 0; l < BUSTER_ARRAY_LENGTH(small_lengths); l += 1)
    {
        Arena discarded = arena_reserve_small(64ull << 20, small_region);
        uint8_t* bytes = discarded.base != 0 ? arena_push(&discarded, small_written, 64) : 0;
        lane_test_expect(&tally, bytes == discarded.base && bytes != 0 && discarded.small == small_region, "an arena with base pages to discard couldn't be pushed");
        if (bytes != 0)
        {
            memset(bytes, 0x5a, small_written);
            const uint64_t length = small_lengths[l];
            arena_pop_to(&discarded, length);
            const uint64_t peak = discarded.peak;
            arena_discard(&discarded);
            const uintptr_t boundary = ((uintptr_t)bytes + length + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
            const uint64_t cut = boundary - (uintptr_t)bytes;
            bool kept = true;
            bool zeroed = true;
            for (uint64_t i = 0; i < small_written; i += 1)
            {
                kept &= i >= cut || bytes[i] == 0x5a;
                zeroed &= i < cut || bytes[i] == 0;
            }
            lane_test_expect(&tally, kept && zeroed && discarded.length == length && discarded.peak == peak,
                             "a discard in an arena's base pages changed the bytes below the boundary, left those past it, or moved the length or the peak");
        }
        arena_release(&discarded);
    }

    // An arena whose writable extent is unknown (arena_unaccounted) keeps every byte.
    Arena unknown = arena_reserve(64ull << 20);
    uint8_t* unknown_bytes = unknown.base != 0 ? arena_push(&unknown, written_bytes, 64) : 0;
    lane_test_expect(&tally, unknown_bytes != 0, "an unaccounted arena couldn't be pushed");
    if (unknown_bytes != 0)
    {
        memset(unknown_bytes, 0x3c, written_bytes);
        arena_unaccounted(&unknown, unknown.committed);
        arena_pop_to(&unknown, 0);
        arena_discard(&unknown);
        bool unknown_kept = true;
        for (uint64_t i = 0; i < written_bytes; i += 1)
        {
            unknown_kept &= unknown_bytes[i] == 0x3c;
        }
        lane_test_expect(&tally, unknown.unaccounted && unknown_kept, "a discard touched an unaccounted arena");
    }
    arena_release(&unknown);

    // Commits run ahead of the peak (to the next huge page boundary here), and the discard stops at the peak's page: what
    // lies past it, which no push wrote, it leaves alone.
    Arena ahead = arena_reserve(64ull << 20);
    const uint64_t ahead_peak = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES + 100;
    uint8_t* ahead_bytes = ahead.base != 0 ? arena_push(&ahead, ahead_peak, 64) : 0;
    const uint64_t ahead_written = ahead.committed - ahead.mapping_offset;
    const uint64_t ahead_page = (ahead_peak + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
    lane_test_expect(&tally, ahead_bytes != 0 && ahead_written > ahead_page + BUSTER_ARENA_PAGE_BYTES, "an arena's commit didn't run ahead of its peak");
    if (ahead_bytes != 0 && ahead_written > ahead_page + BUSTER_ARENA_PAGE_BYTES)
    {
        memset(ahead_bytes, 0x5a, ahead_written);
        arena_pop_to(&ahead, 0);
        arena_discard(&ahead);
        const uintptr_t boundary = ((uintptr_t)ahead_bytes + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1);
        const uint64_t cut = boundary - (uintptr_t)ahead_bytes;
        bool ahead_zeroed = true;
        bool ahead_kept = true;
        for (uint64_t i = 0; i < ahead_written; i += 1)
        {
            const bool discarded = i >= cut && i < ahead_page;
            ahead_zeroed &= !discarded || ahead_bytes[i] == 0;
            ahead_kept &= discarded || ahead_bytes[i] == 0x5a;
        }
        lane_test_expect(&tally, ahead_zeroed && ahead_kept && ahead.peak == ahead_peak, "a discard went past its arena's peak, or stopped short of it");
    }
    arena_release(&ahead);

    // Filled exactly, then one more byte, which fails without changing the arena.
    const uint64_t small_capacity = 3 * BUSTER_ARENA_PAGE_BYTES + 100;
    Arena small = arena_reserve(small_capacity);
    uint8_t* all = arena_push(&small, small_capacity, 1);
    lane_test_expect(&tally, small.capacity == small_capacity && all == small.base && small.length == small_capacity, "a push of the whole capacity failed");
    lane_test_expect(&tally, arena_push(&small, 1, 1) == 0 && small.length == small_capacity, "a push past the capacity was accepted");
    lane_test_expect(&tally, arena_push(&small, 0, 1) == small.base + small_capacity && small.length == small_capacity, "an empty push at the end failed");
    if (all != 0)
    {
        // Every byte of the reservation can be written.
        memset(all, 0xab, small_capacity);
        lane_test_expect(&tally, all[0] == 0xab && all[small_capacity - 1] == 0xab, "the arena's bytes can't be written");
    }

    // Sizes and counts whose arithmetic overflows fail.
    arena_pop_to(&small, 10);
    lane_test_expect(&tally, arena_push(&small, UINT64_MAX, 1) == 0 && arena_push(&small, UINT64_MAX - 5, 1) == 0 && small.length == 10, "an enormous push was accepted");
    lane_test_expect(&tally, arena_push(&small, small_capacity - 9, 1) == 0 && small.length == 10, "a push one byte too large was accepted");
    lane_test_expect(&tally, arena_push(&small, 16, 1ull << 63) == 0 && small.length == 10, "a push aligned past the address space was accepted");
    lane_test_expect(&tally, arena_push_array(&small, 1ull << 62, 8, 8) == 0 && arena_push_array(&small, UINT64_MAX, UINT64_MAX, 1) == 0 && small.length == 10,
                     "an array whose size overflows was accepted");
    const uint64_t* words = BUSTER_ARENA_PUSH_ARRAY(&small, uint64_t, (small_capacity - 16) / 8);
    lane_test_expect(&tally, words == (const uint64_t*)(small.base + 16) && small.length == 16 + (small_capacity - 16) / 8 * 8, "an array that fits was refused");

    // A measuring arena takes, push for push, what an arena reserved at a page boundary takes, from a base past the user's
    // addresses, and refuses what the capacity doesn't hold.
    Arena measure = arena_measure();
    Arena reserved = arena_reserve_small(8ull << 20, 8ull << 20);
    bool alike = reserved.base != 0 && ((uintptr_t)reserved.base & (BUSTER_ARENA_PAGE_BYTES - 1)) == 0;
    uint64_t random = 0x9e3779b97f4a7c15ull;
    for (uint32_t i = 0; alike && i < 1000; i += 1)
    {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        const uint64_t size = (random >> 33) % 3000;
        const uint64_t alignment = 1ull << ((random >> 20) % 13);
        const uint8_t* counted = arena_push(&measure, size, alignment);
        const uint8_t* held = arena_push(&reserved, size, alignment);
        // As integers: a measuring arena's addresses are in no object, so subtracting them as pointers is undefined.
        alike = counted != 0 && held != 0 && measure.length == reserved.length &&
                (uintptr_t)counted - (uintptr_t)measure.base == (uintptr_t)held - (uintptr_t)reserved.base;
    }
    lane_test_expect(&tally, alike, "a measuring arena's pushes take other room than a reserved arena's");
    lane_test_expect(&tally, (uintptr_t)measure.base >= BUSTER_ARENA_MAX_CAPACITY && arena_push(&measure, BUSTER_ARENA_MAX_CAPACITY, 1) == 0,
                     "a measuring arena's base is a user's address, or it takes more than its capacity");
    // Its 8 MB of base pages could hold huge pages: advised against them.
    bool found = false;
    const bool advised = lane_test_vm_flag((uintptr_t)reserved.base, "nh", &found) && found;
    lane_test_expect(&tally, advised && !lane_test_huge_capable((uintptr_t)reserved.base, &found) && found, "an arena of 8 MB of base pages may take huge pages");
    arena_release(&reserved);

    // pop_to frees what was pushed since, and the next push gets the same memory.
    arena_pop_to(&small, 10);
    const uint8_t* again = arena_push(&small, 100, 1);
    lane_test_expect(&tally, again == small.base + 10, "a push after pop_to doesn't reuse the memory");
    lane_test_expect(&tally, !lane_test_huge_capable((uintptr_t)small.base, &found) && found, "a small arena isn't kept in base pages");
    arena_release(&small);

    // Arenas that couldn't be reserved have no capacity, and every push fails.
    Arena empty = arena_reserve(0);
    Arena enormous = arena_reserve(1ull << 62);
    lane_test_expect(&tally, empty.base == 0 && empty.capacity == 0 && enormous.base == 0 && enormous.capacity == 0, "an impossible reservation succeeded");
    lane_test_expect(&tally, arena_push(&empty, 1, 1) == 0 && arena_push(&enormous, 1, 1) == 0 && BUSTER_ARENA_PUSH_ARRAY(&empty, uint32_t, 1) == 0,
                     "a push into an arena without capacity was accepted");
    arena_release(&empty);
    arena_release(&enormous);

    // A large reservation: only touched pages are committed, base pages up to base + BUSTER_ARENA_SMALL_BYTES and huge
    // pages from there, which are advised so only once a commit reaches them (#652).
    Arena large = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    lane_test_expect(&tally, large.base != 0 && large.capacity == BUSTER_LANE_TEST_LARGE_ARENA, "a 64 GB arena couldn't be reserved");
    if (large.base != 0)
    {
        uint8_t* first = arena_push(&large, 1, 1);
        lane_test_expect(&tally, first != 0, "a large arena could not commit its first page");
        if (first != 0)
        {
            first[0] = 1;
        }
        lane_test_expect(&tally, lane_test_resident(large.base), "a touched page isn't committed");
        lane_test_expect(&tally, !lane_test_resident(large.base + BUSTER_ARENA_SMALL_BYTES - BUSTER_ARENA_PAGE_BYTES), "the first touch committed more than its page");
        lane_test_expect(&tally, !lane_test_resident(large.base + (BUSTER_LANE_TEST_LARGE_ARENA / 2)), "an untouched page is committed");
        lane_test_expect(&tally, ((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0, "the huge pages don't start on a huge page boundary");
        bool head = !lane_test_huge_capable((uintptr_t)large.base, &found) && found;
        bool head_end = !lane_test_huge_capable((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES - 1, &found) && found;
        bool head_huge = lane_test_vm_flag((uintptr_t)large.base, "hg", &found);
        lane_test_expect(&tally, head && head_end && !head_huge, "the start of an arena isn't kept in base pages");
        const bool early = lane_test_vm_flag((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES, "hg", &found) || !found;
        lane_test_expect(&tally, !early && !large.huge, "an arena asked for huge pages before a commit reached them");
        // A push past the base pages commits the first huge page, and asks for huge pages from there to the end.
        const uint8_t* past = arena_push(&large, BUSTER_ARENA_SMALL_BYTES, 1);
        lane_test_expect(&tally, past == large.base + 1, "a large arena could not commit past its base pages");
        const bool tail = lane_test_vm_flag((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES, "hg", &found) && found;
        const bool tail_end = lane_test_vm_flag((uintptr_t)large.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "hg", &found) && found;
        lane_test_expect(&tally, tail && tail_end && large.huge, "an arena doesn't ask for huge pages past its start");
        head = !lane_test_huge_capable((uintptr_t)large.base, &found) && found;
        head_end = !lane_test_huge_capable((uintptr_t)large.base + BUSTER_ARENA_SMALL_BYTES - 1, &found) && found;
        head_huge = lane_test_vm_flag((uintptr_t)large.base, "hg", &found);
        lane_test_expect(&tally, head && head_end && !head_huge, "the start of an arena takes huge pages once its pushes go past it");
    }
    arena_release(&large);

    // On a busy host (arena_pages_busy, #672) an arena is advised against huge pages throughout, and its commits past its
    // base pages advise none; so is an arena of tables. The process's own setting (PR_SET_THP_DISABLE) stays as it was,
    // for the processes it starts.
    const bool was_busy = arena_pages_busy;
    const int was_disabled = prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0);
    arena_pages_busy = true;
    Arena busy = arena_reserve(BUSTER_LANE_TEST_LARGE_ARENA);
    const uint8_t* busy_past = busy.base != 0 ? arena_push(&busy, 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, 1) : 0;
    lane_test_expect(&tally, busy_past == busy.base && busy.base != 0, "a busy host's arena couldn't be pushed past its base pages");
    if (busy_past != 0)
    {
        const bool busy_head = lane_test_vm_flag((uintptr_t)busy.base, "nh", &found) && found;
        const bool busy_tail = lane_test_vm_flag((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "nh", &found) && found;
        const bool busy_end = lane_test_vm_flag((uintptr_t)busy.base + BUSTER_LANE_TEST_LARGE_ARENA - 1, "nh", &found) && found;
        const bool busy_huge = lane_test_vm_flag((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, "hg", &found);
        const bool busy_capable = lane_test_huge_capable((uintptr_t)busy.base + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) || !found;
        lane_test_expect(&tally, busy_head && busy_tail && busy_end && !busy_huge && !busy_capable && !busy.huge,
                         "a busy host's arena may take huge pages");
    }
    arena_release(&busy);
    ArenaTable busy_tables[] = {
        { .bytes = 8 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_SMALL_BYTES },
        { .bytes = 8 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_SMALL_BYTES },
    };
    Arena busy_arena = arena_reserve_tables(busy_tables, BUSTER_ARRAY_LENGTH(busy_tables));
    if (busy_arena.base != 0)
    {
        const uintptr_t inside = (uintptr_t)busy_tables[1].base + 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        const bool tables_refused = lane_test_vm_flag(inside, "nh", &found) && found;
        const bool tables_capable = lane_test_huge_capable(inside, &found) || !found;
        lane_test_expect(&tally, tables_refused && !tables_capable, "a busy host's arena of tables may take huge pages");
    }
    lane_test_expect(&tally, busy_arena.base != 0, "a busy host's arena of tables couldn't be reserved");
    arena_release(&busy_arena);
    arena_pages_busy = was_busy;
    lane_test_expect(&tally, prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0) == was_disabled, "a busy host's arenas changed the process's huge pages");

    // An arena with 2 MB or more of base pages (a units lane's floor, #152) is advised against huge pages there, and
    // asks for them past.
    const uint64_t wide_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
    Arena wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
    lane_test_expect(&tally, wide.base != 0 && arena_push(&wide, wide_small, 1) == wide.base, "an arena with 8 MB of base pages couldn't be pushed");
    if (wide.base != 0)
    {
        const bool wide_head = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found;
        const bool wide_end = lane_test_vm_flag((uintptr_t)wide.base + wide_small - 1, "nh", &found) && found;
        const bool wide_capable = lane_test_huge_capable((uintptr_t)wide.base + wide_small / 2, &found) || !found;
        lane_test_expect(&tally, wide_head && wide_end && !wide_capable && !wide.huge, "an arena's 8 MB of base pages may take huge pages");
        const bool wide_tail = arena_push(&wide, 1, 1) != 0 && lane_test_vm_flag((uintptr_t)wide.base + wide_small, "hg", &found) && found;
        lane_test_expect(&tally, wide_tail && wide.huge, "an arena with 8 MB of base pages doesn't ask for huge pages past them");
    }
    // Through a pool, which frees its pages with MADV_DONTNEED and hands it out again: the advice of both parts stays
    // with the mapping, and Arena.huge with the arena, so that its next commit past the base pages advises nothing again.
    ArenaPool* const saved_pool = arena_pool;
    ArenaPool pool = { 0 };
    arena_pool = &pool;
    const uint8_t* const wide_base = wide.base;
    arena_release(&wide);
    lane_test_expect(&tally, wide_base == 0 || pool.count == 1, "a released arena didn't go to the pool");
    wide = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, wide_small);
    lane_test_expect(&tally, wide.base == wide_base && pool.count == 0 && wide.length == 0, "a reservation didn't take the pool's arena");
    if (wide.base != 0 && wide.base == wide_base)
    {
        const bool pooled_huge = wide.huge;
        const bool pushed = arena_push(&wide, wide_small + 1, 1) == wide.base;
        const bool pooled_head = lane_test_vm_flag((uintptr_t)wide.base, "nh", &found) && found;
        const bool pooled_tail = lane_test_vm_flag((uintptr_t)wide.base + wide_small, "hg", &found) && found;
        const bool pooled_capable = lane_test_huge_capable((uintptr_t)wide.base + wide_small / 2, &found) || !found;
        lane_test_expect(&tally, pooled_huge && pushed && pooled_head && pooled_tail && !pooled_capable,
                         "a pooled arena lost Arena.huge or its pages' advice");
    }
    arena_pool = saved_pool;
    arena_release(&wide);
    arena_pool_release(&pool);

    // A compile's arenas where the host gives every mapping huge pages (arena_pages_unadvised, #1213): no MADV_HUGEPAGE,
    // and huge pages still where an advised arena has them. An arena with 8 MB of base pages and huge pages past them
    // isn't mapped MAP_STACK, whose VM_NOHUGEPAGE only that advice lifts: its base pages are advised `nh` by a call of
    // their own, and its huge pages aren't. An arena of tables advises its base pages around its tables' huge pages,
    // which no advice covers (the region's lower half, MAP_NORESERVE, has none), whether the region's upper half was
    // advised (as this test's process, a test's, did as it started) or not (a compile's). No pool: these arenas'
    // advice isn't an advised process's.
    {
        ArenaPool* const unadvised_pool = arena_pool;
        arena_pool = 0;
        const bool was_unadvised = arena_pages_unadvised;
        arena_pages_unadvised = true;
        const uint64_t unadvised_small = 4 * BUSTER_ARENA_HUGE_PAGE_BYTES;
        Arena unadvised = arena_reserve_small(BUSTER_LANE_TEST_LARGE_ARENA, unadvised_small);
        const bool unadvised_pushed = unadvised.base != 0 && arena_push(&unadvised, unadvised_small + 1, 1) == unadvised.base;
        lane_test_expect(&tally, unadvised_pushed, "an unadvised arena with 8 MB of base pages couldn't be pushed past them");
        if (unadvised_pushed)
        {
            const bool head = lane_test_vm_flag((uintptr_t)unadvised.base, "nh", &found) && found &&
                              lane_test_vm_flag((uintptr_t)unadvised.base + unadvised_small - 1, "nh", &found) && found;
            const bool head_capable = lane_test_huge_capable((uintptr_t)unadvised.base + unadvised_small / 2, &found) || !found;
            const bool tail_refused = lane_test_vm_flag((uintptr_t)unadvised.base + unadvised_small, "nh", &found) || !found;
            lane_test_expect(&tally, head && !head_capable && !tail_refused && unadvised.huge,
                             "an unadvised arena's base pages may take huge pages, or its huge pages may not");
        }
        arena_release(&unadvised);
        ArenaTable unadvised_tables[] = {
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES / 2 },
            { .bytes = 64, .small = BUSTER_ARENA_SMALL_BYTES },
            { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
        };
        Arena unadvised_arena = arena_reserve_tables(unadvised_tables, BUSTER_ARRAY_LENGTH(unadvised_tables));
        lane_test_expect(&tally, unadvised_arena.base != 0, "an unadvised arena of tables couldn't be reserved");
        if (unadvised_arena.base != 0)
        {
            const uintptr_t first = (uintptr_t)unadvised_tables[0].base;
            const uintptr_t last = (uintptr_t)unadvised_tables[2].base;
            const bool first_head = lane_test_vm_flag(first, "nh", &found) && found;
            const bool first_tail = lane_test_huge_capable(first + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found &&
                                    !lane_test_vm_flag(first + unadvised_tables[0].bytes - 1, "hg", &found) && found;
            const bool middle = !lane_test_huge_capable((uintptr_t)unadvised_tables[1].base, &found) && found;
            const bool last_head = lane_test_vm_flag(last, "nh", &found) && found && lane_test_vm_flag(last + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES - 1, "nh", &found) && found;
            const bool last_tail = lane_test_huge_capable(last + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found &&
                                   !lane_test_vm_flag(last + unadvised_tables[2].bytes - 1, "hg", &found) && found;
            lane_test_expect(&tally, first_head && first_tail && middle && last_head && last_tail,
                             "an unadvised arena of tables' pages aren't an advised one's, or are advised huge");
        }
        arena_release(&unadvised_arena);
        arena_pages_unadvised = was_unadvised;
        arena_pool = unadvised_pool;
    }

    // An arena of tables (arena_reserve_tables, #1128): each table zero, writable, on a page and apart from the others, in
    // the pages an arena of its own would have: base pages alone for a small table, advised against huge pages; base pages
    // to a huge-page boundary then huge pages for a larger one, with 2 MB or more of base pages advised against them. In a
    // pool it serves only a reservation of the same tables, which takes it zero again and with its advice; neither another
    // layout, nor the same tables under a units lane's floor, nor an ordinary reservation of its size.
    ArenaTable tables[] = {
        { .bytes = 3 * BUSTER_ARENA_PAGE_BYTES + 5, .small = BUSTER_ARENA_SMALL_BYTES },
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = BUSTER_ARENA_HUGE_PAGE_BYTES / 2 },
        { .bytes = 64, .small = BUSTER_ARENA_SMALL_BYTES },
        { .bytes = 3 * BUSTER_ARENA_HUGE_PAGE_BYTES, .small = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES },
    };
    const uint32_t table_count = BUSTER_ARRAY_LENGTH(tables);
    Arena held = arena_reserve_tables(tables, table_count);
    bool apart = held.base != 0 && held.length == held.capacity;
    for (uint32_t i = 0; apart && i < table_count; i += 1)
    {
        uint8_t* bytes = tables[i].base;
        apart = bytes != 0 && (uintptr_t)bytes % BUSTER_ARENA_PAGE_BYTES == 0 && bytes >= held.base && bytes + tables[i].bytes <= held.base + held.capacity &&
                (i == 0 || (uint8_t*)tables[i - 1].base + tables[i - 1].bytes <= bytes) && bytes[0] == 0 && bytes[tables[i].bytes - 1] == 0;
        if (apart)
        {
            memset(bytes, 0xff, tables[i].bytes);
        }
    }
    lane_test_expect(&tally, apart, "an arena of tables' tables aren't zero, writable and apart");
    uint8_t* const split = tables[1].base;
    uint8_t* const wide_table = tables[3].base;
    if (apart)
    {
        const bool small_tables = !lane_test_huge_capable((uintptr_t)tables[0].base, &found) && found && !lane_test_huge_capable((uintptr_t)tables[2].base, &found) && found;
        const bool split_head = ((uintptr_t)split + BUSTER_ARENA_HUGE_PAGE_BYTES / 2) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0 && !lane_test_vm_flag((uintptr_t)split, "hg", &found) && found;
        const bool split_tail = lane_test_huge_capable((uintptr_t)split + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found &&
                                lane_test_vm_flag((uintptr_t)split + tables[1].bytes - 1, "hg", &found) && found;
        const bool wide_head = lane_test_vm_flag((uintptr_t)wide_table, "nh", &found) && found &&
                               lane_test_vm_flag((uintptr_t)wide_table + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES - 1, "nh", &found) && found;
        const bool wide_tail = ((uintptr_t)wide_table + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0 &&
                               lane_test_huge_capable((uintptr_t)wide_table + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES, &found) && found;
        lane_test_expect(&tally, small_tables && split_head && split_tail && wide_head && wide_tail, "an arena of tables' pages aren't each table's own arena's");
    }
    arena_pool = &pool;
    const uint8_t* const held_base = held.base;
    arena_release(&held);
    Arena plain = arena_reserve(held_base != 0 ? (uint64_t)(wide_table - held_base) + tables[3].bytes : BUSTER_ARENA_HUGE_PAGE_BYTES);
    lane_test_expect(&tally, held_base != 0 && pool.count == 1 && plain.base != 0 && plain.base != held_base, "an ordinary reservation took an arena of tables");
    held = arena_reserve_tables(tables, table_count);
    bool reused = held.base == held_base && held_base != 0 && tables[1].base == split && tables[3].base == wide_table && pool.count == 0;
    for (uint32_t i = 0; reused && i < table_count; i += 1)
    {
        const uint8_t* bytes = tables[i].base;
        reused = bytes[0] == 0 && bytes[tables[i].bytes - 1] == 0;
    }
    reused = reused && lane_test_vm_flag((uintptr_t)split + tables[1].bytes - 1, "hg", &found) && found && lane_test_vm_flag((uintptr_t)wide_table, "nh", &found) && found;
    lane_test_expect(&tally, reused, "a pooled arena of tables wasn't taken again, zero and with its advice");
    arena_release(&held);
    tables[0].bytes += BUSTER_ARENA_PAGE_BYTES;
    Arena other = arena_reserve_tables(tables, table_count);
    tables[0].bytes -= BUSTER_ARENA_PAGE_BYTES;
    const uint64_t saved_floor = arena_small_floor;
    arena_small_floor = 16ull << 20;
    Arena floored = arena_reserve_tables(tables, table_count);
    const bool floored_base = floored.base != 0 && !lane_test_huge_capable((uintptr_t)tables[1].base + BUSTER_ARENA_HUGE_PAGE_BYTES / 2, &found) && found;
    arena_small_floor = saved_floor;
    lane_test_expect(&tally, other.base != 0 && other.base != held_base && floored.base != 0 && floored.base != held_base && floored_base && pool.count == 1,
                     "an arena of tables served another layout, or the floor's");
    Arena* const tables_held[] = { &plain, &other, &floored };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(tables_held); i += 1)
    {
        arena_release(tables_held[i]);
    }
    arena_pool = saved_pool;
    arena_pool_release(&pool);
    // An arena of tables maps no more than its tables did as arenas of their own (arena_mapping_bytes each), but for a
    // page with one table, which a finite RLIMIT_AS bounds (#1203's review: the preprocessor's tables and token columns,
    // grouped, outgrew what a 512 MB limit left a unit's replay for its expansion history). Laid out for sets of 1 to 8
    // tables of a page to 64 MB, of each base-page size the callers ask for: each table in its own pages, in order, and
    // its huge pages, past its base pages, on a huge-page boundary where the arena's base is at the layout's phase.
    uint64_t state = 0x9e3779b97f4a7c15ull;
    bool bounded = true;
    for (uint32_t set = 0; bounded && set < 4096; set += 1)
    {
        ArenaTable laid[8];
        const uint32_t laid_count = 1 + (uint32_t)(lane_test_random(&state) % BUSTER_ARRAY_LENGTH(laid));
        const uint64_t smalls_asked[] = { BUSTER_ARENA_SMALL_BYTES, 4 * BUSTER_ARENA_SMALL_BYTES, BUSTER_ARENA_HUGE_PAGE_BYTES / 2, 2 * BUSTER_ARENA_HUGE_PAGE_BYTES };
        uint64_t separate = 0;
        for (uint32_t i = 0; i < laid_count; i += 1)
        {
            const uint64_t random = lane_test_random(&state);
            laid[i] = (ArenaTable){
                .bytes = 1 + (random >> 8) % ((BUSTER_ARENA_PAGE_BYTES << (random % 15)) + 64),
                .small = smalls_asked[(random >> 4) % BUSTER_ARRAY_LENGTH(smalls_asked)],
            };
            separate += arena_mapping_bytes(laid[i].bytes);
        }
        uint64_t starts[8];
        uint64_t smalls[8];
        uint64_t ends[8];
        uint64_t phase = 0;
        bool huge = false;
        uint64_t layout = 0;
        const uint64_t span = arena_tables_layout(laid, laid_count, starts, smalls, ends, &phase, &huge, &layout);
        bounded = arena_tables_mapping_bytes(span, huge) <= separate + (laid_count == 1 ? BUSTER_ARENA_PAGE_BYTES : 0) && phase < BUSTER_ARENA_HUGE_PAGE_BYTES &&
                  starts[0] == 0 && ends[laid_count - 1] == span;
        for (uint32_t i = 0; bounded && i < laid_count; i += 1)
        {
            const uint64_t pages = (laid[i].bytes + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
            bounded = ends[i] - starts[i] == pages && starts[i] % BUSTER_ARENA_PAGE_BYTES == 0 && (i == 0 || starts[i] >= ends[i - 1]) && smalls[i] <= ends[i] &&
                      (smalls[i] == ends[i] || (phase + smalls[i]) % BUSTER_ARENA_HUGE_PAGE_BYTES == 0);
        }
    }
    lane_test_expect(&tally, bounded, "an arena of tables mapped more than its tables' own arenas, or laid them out wrong");
    // A mapping of tables refused for its size (#1203's review), in a child whose address space may grow 32 MB past what
    // it has: tables of 8 MB map; tables of 48 MB can't, which leaves every table null and records the failure without
    // switching the thread to compact reservations; and tables of 80 MB, past BUSTER_ARENA_COMPACT_BYTES, switch it, so
    // that pp_initialize retries with smaller tables. A sanitizer build injects the refusal instead
    // (arena_test_reservation_allowed), which never switches it, as an arena's injected failure doesn't.
    fflush(stdout);
    const pid_t refusing = fork();
    if (refusing == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        uint64_t pages = 0;
        FILE* statm = fopen("/proc/self/statm", "r");
        const bool sized = statm != NULL && fscanf(statm, "%llu", (unsigned long long*)&pages) == 1;
        if (statm != NULL)
        {
            fclose(statm);
        }
#if BUSTER_SANITIZER_RESOURCES
        lane_test_resources.arena_limited = true;
        lane_test_resources.arena_limit = 32ull << 20;
        const bool limited = sized;
#else
        struct rlimit space;
        bool limited = sized && getrlimit(RLIMIT_AS, &space) == 0;
        space.rlim_cur = pages * BUSTER_ARENA_PAGE_BYTES + (32ull << 20);
        limited = limited && space.rlim_cur <= space.rlim_max && setrlimit(RLIMIT_AS, &space) == 0;
#endif
        ArenaTable fits[] = { { .bytes = 4ull << 20, .small = BUSTER_ARENA_SMALL_BYTES }, { .bytes = 4ull << 20, .small = BUSTER_ARENA_SMALL_BYTES } };
        Arena fitted = limited ? arena_reserve_tables(fits, BUSTER_ARRAY_LENGTH(fits)) : (Arena){ 0 };
        const bool mapped = fitted.base != 0 && fits[1].base != 0 && !arena_compact;
        arena_release(&fitted);
        ArenaTable under[] = { { .bytes = 24ull << 20, .small = BUSTER_ARENA_SMALL_BYTES }, { .bytes = 24ull << 20, .small = BUSTER_ARENA_SMALL_BYTES } };
        const Arena refused_under = mapped ? arena_reserve_tables(under, BUSTER_ARRAY_LENGTH(under)) : (Arena){ .base = (uint8_t*)1 };
        const bool kept = refused_under.base == 0 && under[0].base == 0 && under[1].base == 0 && arena_failure.bytes >= (48ull << 20) && !arena_compact;
        ArenaTable over[] = { { .bytes = 40ull << 20, .small = BUSTER_ARENA_SMALL_BYTES }, { .bytes = 40ull << 20, .small = BUSTER_ARENA_SMALL_BYTES } };
        const Arena refused_over = kept ? arena_reserve_tables(over, BUSTER_ARRAY_LENGTH(over)) : (Arena){ .base = (uint8_t*)1 };
        const bool switched = refused_over.base == 0 && over[0].base == 0 && over[1].base == 0 && arena_compact == !BUSTER_SANITIZER_RESOURCES;
        _exit(switched ? 0 : 1);
    }
    int refusing_status = 0;
    const bool refusals_waited = refusing > 0 && waitpid(refusing, &refusing_status, 0) == refusing;
    lane_test_expect(&tally, refusals_waited && WIFEXITED(refusing_status) && WEXITSTATUS(refusing_status) == 0,
                     "an arena of tables refused for its size didn't fail cleanly, or switched to compact reservations wrongly");
#if !BUSTER_SANITIZER_RESOURCES
    // Tables larger than a host's RAM and swap (#1521), 2 TiB, in a child: heuristic overcommit refused their commit as
    // one request before their mapping was MAP_NORESERVE, as it refused the preprocessor's 10 GB on a host of 8 GB, which
    // then took every later arena of the thread to 64 MB. Where commit charge isn't bounded (arena_commit_unbounded) they
    // commit, writable at both ends and uncharged ("nr" in VmFlags); where it is, a refusal leaves both bases null and
    // sets arena_commit_refused. Neither switches the thread to compact reservations. An address space too small for
    // the mapping skips the check. A sanitizer build, whose runtime lays out the address space itself, leaves it out.
    fflush(stdout);
    const pid_t uncharged = fork();
    if (uncharged == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        arena_commit_refused = false;
        arena_failure = (ArenaFailure){ 0 };
        const bool unbounded = arena_commit_unbounded();
        ArenaTable large[] = {
            { .bytes = 1ull << 40, .small = 1ull << 40 },
            { .bytes = 1ull << 40, .small = 1ull << 40 },
        };
        Arena committed = arena_reserve_tables(large, BUSTER_ARRAY_LENGTH(large));
        const bool mapped = committed.base != 0 || arena_failure.commit;
        bool valid = !mapped;
        if (committed.base != 0)
        {
            uint8_t* first = large[0].base;
            uint8_t* last = (uint8_t*)large[1].base + large[1].bytes - 1;
            first[0] = 0x5a;
            last[0] = 0xa5;
            bool found = false;
            const bool flagged = lane_test_vm_flag((uintptr_t)first, "nr", &found) && found;
            valid = first[0] == 0x5a && last[0] == 0xa5 && !arena_compact && !arena_commit_refused && (flagged || !unbounded);
        }
        else if (mapped)
        {
            valid = !unbounded && large[0].base == 0 && large[1].base == 0 && arena_commit_refused && !arena_compact;
        }
        arena_release(&committed);
        _exit(valid ? 0 : 1);
    }
    int uncharged_status = 0;
    const bool uncharged_waited = uncharged > 0 && waitpid(uncharged, &uncharged_status, 0) == uncharged;
    lane_test_expect(&tally, uncharged_waited && WIFEXITED(uncharged_status) && WEXITSTATUS(uncharged_status) == 0,
                     "tables past the host's memory were refused where commit charge isn't bounded, or a refusal switched the thread");
    // A refused commit (#1521), in a child whose RLIMIT_DATA admits 64 MB more than its data has: tables of 96 MB are
    // refused whole, which sets arena_commit_refused and leaves arena_compact as it was; so is an ordinary arena's push of
    // 96 MB, which leaves the arena as it was. A reservation of 64 GiB after them keeps its capacity, and pushes within
    // the limit, while arena_capacity_shift gives the compact shape to the tables committed whole.
    fflush(stdout);
    const pid_t bounded_commit = fork();
    if (bounded_commit == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        arena_commit_refused = false;
        arena_failure = (ArenaFailure){ 0 };
        uint64_t data = 0;
        FILE* status = fopen("/proc/self/status", "r");
        char line[256];
        while (status != NULL && data == 0 && fgets(line, sizeof(line), status) != NULL)
        {
            unsigned long long kilobytes = 0;
            data = sscanf(line, "VmData: %llu kB", &kilobytes) == 1 ? (uint64_t)kilobytes << 10 : 0;
        }
        if (status != NULL)
        {
            fclose(status);
        }
        struct rlimit limit;
        bool valid = data != 0 && getrlimit(RLIMIT_DATA, &limit) == 0;
        limit.rlim_cur = (rlim_t)(data + (64ull << 20));
        valid = valid && limit.rlim_cur <= limit.rlim_max && setrlimit(RLIMIT_DATA, &limit) == 0;
        const uint32_t full_shift = arena_capacity_shift(1ull << 30);
        ArenaTable over[] = {
            { .bytes = 48ull << 20, .small = 48ull << 20 },
            { .bytes = 48ull << 20, .small = 48ull << 20 },
        };
        Arena refused_tables = valid ? arena_reserve_tables(over, BUSTER_ARRAY_LENGTH(over)) : (Arena){ .base = (uint8_t*)1 };
        valid = valid && refused_tables.base == 0 && over[0].base == 0 && over[1].base == 0 && arena_failure.commit && arena_commit_refused && !arena_compact;
        arena_commit_refused = false;
        Arena ordinary = arena_reserve(64ull << 30);
        const Arena before = ordinary;
        valid = valid && ordinary.capacity == (64ull << 30) && arena_push(&ordinary, 96ull << 20, 64) == 0 && ordinary.length == before.length &&
                ordinary.peak == before.peak && arena_commit_refused && !arena_compact;
        Arena later = arena_reserve(64ull << 30);
        uint8_t* pushed = arena_push(&later, 16ull << 20, 64);
        valid = valid && later.capacity == (64ull << 30) && pushed != 0 && arena_reservation_limit() > BUSTER_ARENA_COMPACT_BYTES;
        if (pushed != 0)
        {
            pushed[(16ull << 20) - 1] = 1;
        }
        valid = valid && full_shift == 0 && arena_capacity_shift(1ull << 30) == 5;
        arena_release(&later);
        arena_release(&ordinary);
        _exit(valid ? 0 : 1);
    }
    int bounded_status = 0;
    const bool bounded_waited = bounded_commit > 0 && waitpid(bounded_commit, &bounded_status, 0) == bounded_commit;
    lane_test_expect(&tally, bounded_waited && WIFEXITED(bounded_status) && WEXITSTATUS(bounded_status) == 0,
                     "a refused commit switched the thread to compact reservations, or didn't shrink the tables committed whole");
#endif
    ArenaTable none[] = { { .bytes = 0, .small = 0, .base = (void*)1 } };
    const Arena refused = arena_reserve_tables(none, 1);
    const Arena empty_tables = arena_reserve_tables(tables, 0);
    lane_test_expect(&tally, refused.base == 0 && none[0].base == 0 && empty_tables.base == 0, "an arena of tables reserved a table of no bytes, or no tables");

    // The limits a compile fixes for its process (arena_limits_fix, #652), in a child: before it fixes them, each
    // reservation's share follows RLIMIT_AS as it is lowered; after, it stays the share of the limit it fixed while the
    // limit goes back to what it was. Only the shares are read, so that a sanitizer build, whose address space is past
    // any such limit already, checks them too.
    fflush(stdout);
    const pid_t fixing = fork();
    if (fixing == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        struct rlimit space;
        bool limited = getrlimit(RLIMIT_AS, &space) == 0;
        const struct rlimit before = space;
        const uint64_t lowered = space.rlim_max != RLIM_INFINITY && space.rlim_max < (128ull << 30) ? (uint64_t)space.rlim_max : 128ull << 30;
        const uint64_t share = (lowered / BUSTER_ARENA_LIMIT_SHARE) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        space.rlim_cur = lowered;
        limited = limited && setrlimit(RLIMIT_AS, &space) == 0;
        const bool followed = limited && arena_reservation_limit() == share;
        arena_limits_fix();
        const bool restored = setrlimit(RLIMIT_AS, &before) == 0;
        const bool changed = (uint64_t)before.rlim_cur == lowered || arena_address_share() != arena_limits.address_share;
        const bool kept = restored && changed && arena_limits.fixed && arena_reservation_limit() == share;
        _exit(followed && kept ? 0 : 1);
    }
    int fixing_status = 0;
    const bool fixing_waited = fixing > 0 && waitpid(fixing, &fixing_status, 0) == fixing;
    lane_test_expect(&tally, fixing_waited && WIFEXITED(fixing_status) && WEXITSTATUS(fixing_status) == 0,
                     "a reservation's share didn't follow RLIMIT_AS before the limits were fixed, or changed after");
    lane_test_expect(&tally, !arena_limits.fixed, "the tests' process has its limits fixed");

#if BUSTER_ARENA_GROWTH
    // Growing reservations (#1118), in a child whose RLIMIT_AS admits 256 MiB past what it maps: a 64 GiB reservation,
    // past its share, grows in a slot of its own, its base fixed, to 96 MiB and past; a copy of it grows it further, which
    // the arena then finds rather than mapping over; a push past the limit is refused as a reservation (ENOMEM) and leaves
    // the arena and its bytes as they were; its release frees its slot. A reservation within its share doesn't grow.
    fflush(stdout);
    const pid_t growing = fork();
    if (growing == 0)
    {
        arena_pool = 0;
        arena_compact = false;
        arena_failure = (ArenaFailure){ 0 };
        uint64_t pages = 0;
        FILE* statm = fopen("/proc/self/statm", "r");
        bool valid = statm != NULL && fscanf(statm, "%llu", (unsigned long long*)&pages) == 1;
        if (statm != NULL)
        {
            fclose(statm);
        }
        struct rlimit space;
        valid = valid && getrlimit(RLIMIT_AS, &space) == 0;
        space.rlim_cur = pages * BUSTER_ARENA_PAGE_BYTES + (256ull << 20);
        valid = valid && (space.rlim_max == RLIM_INFINITY || space.rlim_cur <= space.rlim_max) && setrlimit(RLIMIT_AS, &space) == 0;
        Arena arena = valid ? arena_reserve(64ull << 30) : (Arena){ 0 };
        uint8_t* const base = arena.base;
        const uintptr_t mapping = (uintptr_t)arena.base - arena.mapping_offset;
        const uint32_t slot = arena_slot_of((const uint8_t*)mapping);
        valid = valid && arena.grows && mapping >= BUSTER_ARENA_SLOT_REGION && slot < BUSTER_ARENA_SLOT_COUNT && arena.capacity > arena_reservation_limit() &&
                arena.capacity <= BUSTER_ARENA_GROWTH_CAPACITY;
        uint8_t* first = valid ? arena_push(&arena, 1, 1) : 0;
        uint8_t* large = first != 0 ? arena_push(&arena, 96ull << 20, 64) : 0;
        valid = valid && large != 0 && arena.base == base;
        if (large != 0)
        {
            first[0] = 0x5a;
            large[0] = 0xa5;
            large[(96ull << 20) - 1] = 0x3c;
        }
        Arena copy = arena;
        uint8_t* copied = valid ? arena_push(&copy, 32ull << 20, 64) : 0;
        uint8_t* after = copied != 0 ? arena_push(&arena, 48ull << 20, 64) : 0;
        valid = valid && after == copied && arena.committed >= copy.committed;
        if (after != 0)
        {
            after[(48ull << 20) - 1] = 0x77;
        }
        const Arena before = arena;
        arena_failure = (ArenaFailure){ 0 };
        const uint8_t* refused = valid ? arena_push(&arena, 512ull << 20, 64) : (uint8_t*)1;
        valid = valid && refused == 0 && arena.length == before.length && arena.peak == before.peak && arena_failure.error == ENOMEM && !arena_failure.commit &&
                first[0] == 0x5a && large[0] == 0xa5 && large[(96ull << 20) - 1] == 0x3c && after[(48ull << 20) - 1] == 0x77;
        arena_release(&arena);
        valid = valid && __atomic_load_n(&arena_slots.bytes[slot], __ATOMIC_RELAXED) == 0;
        Arena within = arena_reserve(1ull << 20);
        valid = valid && within.base != 0 && !within.grows;
        arena_release(&within);
        _exit(valid ? 0 : 1);
    }
    int growing_status = 0;
    const bool growing_waited = growing > 0 && waitpid(growing, &growing_status, 0) == growing;
    lane_test_expect(&tally, growing_waited && WIFEXITED(growing_status) && WEXITSTATUS(growing_status) == 0,
                     "an arena past its share of RLIMIT_AS didn't grow in place, or a refusal changed it");
#endif

    // The executable's .bss in base pages (arena_static_base_pages): a static of this file's there, and its last page. The
    // static is page-aligned so that its page is a whole page of .bss whatever the linker's layout; the advice leaves out
    // .bss's first page when that holds .data's last bytes.
    static uint8_t bss_probe[64] __attribute__((aligned(BUSTER_ARENA_PAGE_BYTES)));
    extern char _end[];
    arena_static_base_pages();
    const bool probe_advised = lane_test_vm_flag((uintptr_t)bss_probe, "nh", &found) && found;
    const bool end_advised = lane_test_vm_flag((uintptr_t)_end - 1, "nh", &found) && found;
    lane_test_expect(&tally, probe_advised && end_advised && bss_probe[0] == 0, "the executable's .bss may take huge pages");

#if defined(BUSTER_UNIT) && BUSTER_UNIT == BUSTER_UNIT_DRIVER
    // The small state of a compile (#2886) must share a base page and remain inside the bounds the advice covers.
    // The marks are absent when another linker places the subsection or the build is dynamic.
    extern char buster_start_data_begin[] __attribute__((weak));
    extern char buster_start_data_end[] __attribute__((weak));
    extern char __bss_start[];
    const uintptr_t start_data_begin = (uintptr_t)buster_start_data_begin;
    const uintptr_t start_data_end = (uintptr_t)buster_start_data_end;
    if (start_data_begin != 0)
    {
        const struct
        {
            const void* address;
            uint64_t bytes;
        } objects[] = {
            { &arena_pages_busy, sizeof(arena_pages_busy) },
            { &arena_pages_medium, sizeof(arena_pages_medium) },
            { &arena_medium_splits, sizeof(arena_medium_splits) },
            { &arena_executable_huge_pages, sizeof(arena_executable_huge_pages) },
            { &arena_stack_base_pages, sizeof(arena_stack_base_pages) },
            { &arena_pages_unadvised, sizeof(arena_pages_unadvised) },
            { &arena_warm, sizeof(arena_warm) },
            { &arena_limits, sizeof(arena_limits) },
            { &arena_regions, sizeof(arena_regions) },
            { &lane_exit_caller, sizeof(lane_exit_caller) },
            { &lane_exit_executable, sizeof(lane_exit_executable) },
        };
        bool packed = start_data_begin >= (uintptr_t)__bss_start && start_data_end <= (uintptr_t)_end && start_data_end > start_data_begin &&
                      (start_data_begin & (BUSTER_ARENA_PAGE_BYTES - 1)) == 0 && start_data_end - start_data_begin <= BUSTER_ARENA_PAGE_BYTES;
        for (uint32_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i += 1)
        {
            const uintptr_t address = (uintptr_t)objects[i].address;
            packed &= address >= start_data_begin && address <= start_data_end && objects[i].bytes <= start_data_end - address &&
                      (address & (BUSTER_LANE_CACHE_LINE_BYTES - 1)) == 0;
        }
        const bool start_data_advised = lane_test_vm_flag(start_data_begin, "nh", &found) && found;
        lane_test_expect(&tally, packed, "the compile's small writable state is not together in one page of .bss");
        lane_test_expect(&tally, start_data_advised, "the compile's small writable state's page may take huge pages");
    }
#endif

    printf("arenas: %lu checks, %lu failed\n", (unsigned long)tally.checks, (unsigned long)tally.failures);
    arena_pages_busy = started_busy;
    arena_pages_medium = started_medium;
    return tally.failures == 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// The lanes' side of the checks

// Where lane `lane` of `lanes` writes its part of `count` items, for lane_range (pattern -1) or a cost pattern.
static uint64_t lane_test_part(int32_t pattern, uint64_t count, uint64_t lane, uint64_t lanes)
{
    return ((uint64_t)(pattern + 1) * (BUSTER_LANE_TEST_MAX_RANGE + 1) + count) * lanes + lane;
}

static void lane_test_ranges(LaneTest* test)
{
    const uint64_t lanes = lane_count();
    const uint64_t index = lane_index();
    for (uint64_t count = 0; count <= BUSTER_LANE_TEST_MAX_RANGE; count += 1)
    {
        test->parts[lane_test_part(-1, count, index, lanes)] = lane_range(count);
        for (int32_t pattern = 0; pattern < BUSTER_LANE_TEST_COST_PATTERNS; pattern += 1)
        {
            test->parts[lane_test_part(pattern, count, index, lanes)] = lane_range_by_cost(test->cost_prefix[pattern], count);
        }
    }
}

// The value lane `lane` writes in round `round`: different for every round and lane.
static uint64_t lane_test_value(uint64_t round, uint64_t lane)
{
    return lane_test_mix(round * BUSTER_LANE_TEST_MAX_LANES + lane + 1);
}

static void lane_test_stall(uint64_t nanoseconds)
{
    const struct timespec duration = {
        .tv_sec = 0,
        .tv_nsec = (long)nanoseconds,
    };
    nanosleep(&duration, 0);
}

// Written by lane 0 only after a completed sync and broadcast; sampled by the watchdog's signal handler. The word
// uses lock-free machine atomics so the handler can exchange it safely even if it interrupts a lane's update.
static _Alignas(64) uint32_t lane_test_progress;

static uint64_t lane_test_syncs(LaneTest* test)
{
    const uint32_t lanes = lane_count();
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    for (uint64_t round = 0; round < test->rounds; round += 1)
    {
        // A slot is written again two rounds later, after the broadcast in between has made sure that every lane has
        // read it. The stalls take turns: long to the sync, long to the broadcast, short to the sync, short to the
        // broadcast.
        const uint64_t stall = round / BUSTER_LANE_TEST_STALL_INTERVAL;
        const bool late = lanes > 1 && round % BUSTER_LANE_TEST_STALL_INTERVAL == BUSTER_LANE_TEST_STALL_INTERVAL / 2 && index == stall % lanes;
        const uint64_t stall_nanoseconds = stall % 4 < 2 ? BUSTER_LANE_TEST_STALL_NANOSECONDS : BUSTER_LANE_TEST_SHORT_STALL_NANOSECONDS;
        if (late && stall % 2 == 0)
        {
            lane_test_stall(stall_nanoseconds);
        }
        test->slots[round % 2][index] = lane_test_value(round, index);
        lane_sync();
        for (uint32_t lane = 0; lane < lanes; lane += 1)
        {
            failures += test->slots[round % 2][lane] != lane_test_value(round, lane) ? 1 : 0;
        }
        if (late && stall % 2 == 1)
        {
            lane_test_stall(stall_nanoseconds);
        }
        // The other lanes offer values of their own, which the broadcast must ignore.
        const uint32_t source = (uint32_t)(round % lanes);
        const uint64_t expected = ~lane_test_value(round, source);
        failures += lane_broadcast(index == source ? expected : lane_test_value(round, index), source) != expected ? 1 : 0;
        if (index == 0)
        {
            __atomic_store_n(&lane_test_progress, 1, __ATOMIC_RELAXED);
        }
    }
    // Broadcasts back to back, with nothing between them but the next broadcast: each source offers its value while
    // slower lanes may still be reading the last one.
    for (uint64_t round = 0; round < test->rounds; round += 1)
    {
        const uint32_t source = (uint32_t)((round * 7 + 3) % lanes);
        failures += lane_broadcast(lane_test_value(round, index), source) != lane_test_value(round, source) ? 1 : 0;
        if (index == 0)
        {
            __atomic_store_n(&lane_test_progress, 1, __ATOMIC_RELAXED);
        }
    }
    // Narrow tasks spread over the lanes, each result broadcast from the lane that ran its task.
    for (uint64_t task = 0; task < 3 * BUSTER_LANE_TEST_MAX_LANES; task += 1)
    {
        const uint32_t owner = lane_from_task_index(task);
        const uint64_t result = index == owner ? lane_test_value(task, owner) : 0;
        failures += owner != task % lanes || lane_broadcast(result, owner) != lane_test_value(task, owner) ? 1 : 0;
    }
    return failures;
}

// The shared-CPU check's lanes: each reads its group's flag, and lane 0 stalls before their sync, so that every other lane
// waits for it (lane_wait), long enough that a lane of a group that shares CPUs must have slept.
static uint64_t lane_test_shared(LaneTest* test)
{
    const uint32_t index = lane_index();
    const Lane lane = thread_context.lane;
    test->shares[index] = lane.group != 0 && __atomic_load_n(&lane.group->shares_cpus, __ATOMIC_RELAXED);
    if (index == 0 && lane.count > 1)
    {
        lane_test_stall(BUSTER_LANE_TEST_SHORT_STALL_NANOSECONDS);
    }
    lane_sync();
    return 0;
}

static uint64_t lane_test_alone(void)
{
    const uint32_t lanes = lane_count();
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    if (index == lanes - 1)
    {
        const Lane group = lane_alone();
        lane_sync();
        const Range64 range = lane_range(10);
        const uint64_t cost_prefix[3] = { 1, 5, 6 };
        const Range64 by_cost = lane_range_by_cost(cost_prefix, 3);
        failures += lane_index() != 0 || lane_count() != 1 || range.begin != 0 || range.end != 10 || by_cost.begin != 0 || by_cost.end != 3 ? 1 : 0;
        failures += lane_broadcast(12345, 0) != 12345 ? 1 : 0;
        // A lane of one takes from its own counter, which resets itself after each loop: twice 0 to 4, then 5.
        for (uint32_t loop = 0; loop < 2; loop += 1)
        {
            uint64_t taken = 0;
            uint64_t next = lane_take(5);
            while (next < 5)
            {
                failures += next != taken ? 1 : 0;
                taken += 1;
                next = lane_take(5);
            }
            failures += taken != 5 || next != 5 ? 1 : 0;
        }
        uint64_t boundaries[2] = { 0 };
        uint32_t order[1] = { 1 };
        const uint64_t parts = lane_parts_by_cost(cost_prefix, 3, boundaries, order);
        failures += parts != 1 || boundaries[0] != 0 || boundaries[1] != 3 || order[0] != 0 || lane_take(parts) != 0 || lane_take(parts) != 1 ? 1 : 0;
        lane_restore(group);
        failures += lane_index() != index || lane_count() != lanes ? 1 : 0;
    }
    // Had the lone lane arrived at the group's syncs, these would get the wrong values or never finish.
    for (uint64_t round = 0; round < 100; round += 1)
    {
        const uint32_t source = (uint32_t)(round % lanes);
        failures += lane_broadcast(lane_test_value(round, index), source) != lane_test_value(round, source) ? 1 : 0;
    }
    return failures;
}

// Advance: the lanes but lane 0 (all of them, with one) each advance one word BUSTER_LANE_TEST_ADVANCES times with
// lane_advance, pausing together now and then, while lane 0 waits on it with lane_wait until it holds every advance: each
// value lane 0 sees must be even and larger than the one before, and none may be lost.
static uint64_t lane_test_advance(LaneTest* test)
{
    const uint32_t lanes = lane_count();
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    if (index == 0)
    {
        test->advanced = 0;
    }
    lane_sync();
    const uint32_t total = 2 * BUSTER_LANE_TEST_ADVANCES * (lanes > 1 ? lanes - 1 : 1);
    for (uint32_t a = 0; (lanes == 1 || index != 0) && a < BUSTER_LANE_TEST_ADVANCES; a += 1)
    {
        lane_advance(&test->advanced);
        if (a % BUSTER_LANE_TEST_ADVANCE_PAUSE_INTERVAL == BUSTER_LANE_TEST_ADVANCE_PAUSE_INTERVAL - 1)
        {
            const struct timespec pause = { .tv_sec = 0, .tv_nsec = BUSTER_LANE_TEST_STALL_NANOSECONDS };
            nanosleep(&pause, NULL);
        }
    }
    uint32_t seen = __atomic_load_n(&test->advanced, __ATOMIC_ACQUIRE) & ~1u;
    while (index == 0 && seen != total && failures == 0)
    {
        const uint32_t next = lane_wait(&test->advanced, seen);
        failures += (next & 1u) != 0 || next <= seen || next > total ? 1 : 0;
        seen = next;
    }
    lane_sync();
    failures += (__atomic_load_n(&test->advanced, __ATOMIC_ACQUIRE) & ~1u) != total ? 1 : 0;
    return failures;
}

static uint64_t lane_test_scratch(LaneTest* test)
{
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    Scratch outer = scratch_begin(0);
    uint8_t* a = arena_push(outer.arena, 1000, 64);
    Scratch inner = scratch_begin(outer.arena);
    uint8_t* b = arena_push(inner.arena, 3000, 4096);
    failures += a == 0 || b == 0 || inner.arena == outer.arena ? 1 : 0;
    if (a != 0 && b != 0)
    {
        memset(a, (int)index, 1000);
        memset(b, (int)index + 1, 3000);
        failures += a[999] != (uint8_t)index || b[2999] != (uint8_t)(index + 1) ? 1 : 0;
    }
    test->scratch_bases[index][0] = outer.arena->base;
    test->scratch_bases[index][1] = inner.arena->base;
    scratch_end(inner);
    failures += inner.arena->length != inner.length ? 1 : 0;
    // A conflict with the inner arena gets the outer one, whose next push follows a's.
    Scratch again = scratch_begin(inner.arena);
    const uint8_t* c = arena_push(again.arena, 1, 1);
    failures += again.arena != outer.arena || c != a + 1000 ? 1 : 0;
    scratch_end(again);
    scratch_end(outer);
    failures += outer.arena->length != outer.length ? 1 : 0;
    // A lane's thread releases its arenas when it ends, so no lane may end before every lane has reserved its own.
    lane_sync();
    return failures;
}

// The partition of a hash: its top bits. The tables use its low bits.
static uint32_t lane_test_partition(uint64_t hash)
{
    return (uint32_t)(hash >> (64 - BUSTER_LANE_TEST_PARTITION_BITS));
}

// The slot of `hash` in an open-addressing table of `capacity` entries (a power of two), each 0 for an empty slot or 1
// plus the position in `records` of its key's winner so far: the slot that holds the hash, or the empty one it goes in.
static uint64_t lane_test_find(const uint32_t* table, uint64_t capacity, const LaneTestRecord* records, uint64_t hash)
{
    uint64_t slot = hash & (capacity - 1);
    while (table[slot] != 0 && records[table[slot] - 1].hash != hash)
    {
        slot = (slot + 1) & (capacity - 1);
    }
    return slot;
}

// Resolves `count` records in input order: each key's winner is its record of lowest precedence, the earliest of them on
// a tie. Writes winners[input] for each record, whose inputs are below winner_count unless a broken sync let records go
// missing. Returns false if the table doesn't fit in scratch memory or an input is out of range.
static bool lane_test_resolve(const LaneTestRecord* records, uint64_t count, uint32_t* winners, uint64_t winner_count)
{
    bool result = true;
    Scratch scratch = scratch_begin(0);
    uint64_t capacity = 16;
    while (capacity < 2 * count)
    {
        capacity *= 2;
    }
    uint32_t* table = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, capacity);
    if (table != 0)
    {
        memset(table, 0, capacity * sizeof(uint32_t));
        for (uint64_t i = 0; i < count; i += 1)
        {
            const uint64_t slot = lane_test_find(table, capacity, records, records[i].hash);
            if (table[slot] == 0 || records[i].precedence < records[table[slot] - 1].precedence)
            {
                table[slot] = (uint32_t)(i + 1);
            }
        }
        for (uint64_t i = 0; i < count; i += 1)
        {
            if (records[i].input < winner_count)
            {
                winners[records[i].input] = records[table[lane_test_find(table, capacity, records, records[i].hash)] - 1].input;
            }
            result = result && records[i].input < winner_count;
        }
    }
    scratch_end(scratch);
    return result && table != 0;
}

// The design's exchange (docs/object-writer-and-linker.md, "Lanes", rule 4): count, place, fill, then resolve by
// partition.
static uint64_t lane_test_exchange(LaneTest* test)
{
    const uint32_t lanes = lane_count();
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    // Count this lane's records per partition.
    const Range64 records = lane_range(test->record_count);
    uint32_t* counts = test->counts + index * BUSTER_LANE_TEST_PARTITIONS;
    memset(counts, 0, BUSTER_LANE_TEST_PARTITIONS * sizeof(uint32_t));
    for (uint64_t i = records.begin; i < records.end; i += 1)
    {
        counts[lane_test_partition(test->records[i].hash)] += 1;
    }
    lane_sync();
    // Place: every lane works out for itself where each partition starts, and where its own segment of each starts,
    // after the earlier partitions and after the earlier lanes' segments of the same partition.
    uint64_t partition_begin[BUSTER_LANE_TEST_PARTITIONS + 1];
    uint64_t next[BUSTER_LANE_TEST_PARTITIONS];
    uint64_t offset = 0;
    for (uint32_t partition = 0; partition < BUSTER_LANE_TEST_PARTITIONS; partition += 1)
    {
        partition_begin[partition] = offset;
        for (uint32_t lane = 0; lane < lanes; lane += 1)
        {
            if (lane == index)
            {
                next[partition] = offset;
            }
            offset += test->counts[lane * BUSTER_LANE_TEST_PARTITIONS + partition];
        }
    }
    partition_begin[BUSTER_LANE_TEST_PARTITIONS] = offset;
    // Fill this lane's segments with its records, in input order. Had a sync let a lane read counts that weren't all
    // written, the places could be anywhere: they are checked, so that the check fails rather than crashes.
    for (uint64_t i = records.begin; i < records.end; i += 1)
    {
        const LaneTestRecord record = test->records[i];
        const uint32_t partition = lane_test_partition(record.hash);
        if (next[partition] < test->record_count)
        {
            test->exchanged[next[partition]] = record;
        }
        failures += next[partition] < test->record_count ? 0 : 1;
        next[partition] += 1;
    }
    lane_sync();
    // Resolve a range of partitions, whose records come from every lane in input order.
    const Range64 partitions = lane_range(BUSTER_LANE_TEST_PARTITIONS);
    const bool placed = offset == test->record_count;
    for (uint64_t partition = partitions.begin; placed && partition < partitions.end; partition += 1)
    {
        const uint64_t begin = partition_begin[partition];
        failures += lane_test_resolve(test->exchanged + begin, partition_begin[partition + 1] - begin, test->winners, test->record_count) ? 0 : 1;
    }
    failures += placed ? 0 : 1;
    return failures;
}

// The parts check's cost of a part, and its bucket: the leading zeros of its cost, 64 without one.
static uint64_t lane_test_part_cost(const uint64_t* cost_prefix, const uint64_t* boundaries, uint64_t part)
{
    const uint64_t begin = boundaries[part];
    const uint64_t end = boundaries[part + 1];
    return end == begin ? 0 : cost_prefix[end - 1] - (begin == 0 ? 0 : cost_prefix[begin - 1]);
}

static uint32_t lane_test_cost_bucket(const uint64_t* cost_prefix, const uint64_t* boundaries, uint64_t part)
{
    const uint64_t cost = lane_test_part_cost(cost_prefix, boundaries, part);
    return cost == 0 ? 64 : (uint32_t)__builtin_clzll(cost);
}

// An order's failures: the parts that exist, the costliest first (the first of them on a tie), then the others by
// bucket, then by index.
static uint64_t lane_test_order_failures(const uint64_t* cost_prefix, const uint64_t* boundaries, uint64_t parts, const uint32_t* order)
{
    uint64_t failures = 0;
    bool in_range = true;
    uint64_t costliest = 0;
    for (uint64_t taken_index = 0; taken_index < parts; taken_index += 1)
    {
        in_range = in_range && order[taken_index] < parts;
        const uint64_t cost = lane_test_part_cost(cost_prefix, boundaries, taken_index);
        costliest = cost > lane_test_part_cost(cost_prefix, boundaries, costliest) ? taken_index : costliest;
    }
    failures += in_range && (parts == 0 || order[0] == costliest) ? 0 : 1;
    for (uint64_t taken_index = 2; in_range && taken_index < parts; taken_index += 1)
    {
        const uint32_t previous = lane_test_cost_bucket(cost_prefix, boundaries, order[taken_index - 1]);
        const uint32_t current = lane_test_cost_bucket(cost_prefix, boundaries, order[taken_index]);
        failures += previous > current || (previous == current && order[taken_index - 1] >= order[taken_index]) ? 1 : 0;
    }
    return failures;
}

// parts_by_cost's checks of one input, by lane 0 alone: for the group's lane count, the group's boundaries and order
// (`boundaries` and `order`, from lane_parts_by_cost); and for others, as many parts as a group of them would cut (of
// BUSTER_LANE_MAX_COUNT lanes for more), range_part_by_cost's boundaries, and an order of every part once by
// lane_parts_by_cost's rules.
static uint64_t lane_test_check_parts_alone(const uint64_t* cost_prefix, uint64_t count, uint64_t parts, const uint64_t* boundaries, const uint32_t* order)
{
    uint64_t failures = 0;
    Scratch scratch = scratch_begin(0);
    uint64_t* alone_boundaries = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, BUSTER_LANE_MAX_PARTS + 1);
    uint32_t* alone_order = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, BUSTER_LANE_MAX_PARTS);
    uint8_t* seen = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, BUSTER_LANE_MAX_PARTS);
    const uint32_t lane_counts[] = { lane_count(), 1, 2, 3, 5, 8, 64, BUSTER_LANE_MAX_COUNT, BUSTER_LANE_MAX_COUNT + 1 };
    for (uint32_t l = 0; alone_boundaries != 0 && alone_order != 0 && seen != 0 && l < BUSTER_ARRAY_LENGTH(lane_counts); l += 1)
    {
        const uint64_t lanes = lane_counts[l] < BUSTER_LANE_MAX_COUNT ? lane_counts[l] : BUSTER_LANE_MAX_COUNT;
        const uint64_t most = lanes == 1 ? 1 : BUSTER_LANE_PARTS_PER_LANE * lanes;
        const uint64_t expected = count < most ? count : most;
        const uint64_t made = parts_by_cost(cost_prefix, count, lane_counts[l], alone_boundaries, alone_order);
        failures += made != expected ? 1 : 0;
        if (made == expected)
        {
            memset(seen, 0, made);
            for (uint64_t part = 0; part < made; part += 1)
            {
                failures += alone_boundaries[part] != range_part_by_cost(cost_prefix, count, part, made).begin ? 1 : 0;
                failures += alone_order[part] < made && seen[alone_order[part]] == 0 ? 0 : 1;
                seen[alone_order[part] < made ? alone_order[part] : 0] = 1;
            }
            failures += alone_boundaries[made] != count ? 1 : 0;
            failures += lane_test_order_failures(cost_prefix, alone_boundaries, made, alone_order);
            // The group's own lane count: the very parts and order the lanes made together.
            failures += l == 0 && (made != parts || memcmp(alone_boundaries, boundaries, (made + 1) * sizeof(uint64_t)) != 0 ||
                                   memcmp(alone_order, order, made * sizeof(uint32_t)) != 0) ? 1 : 0;
        }
    }
    failures += alone_boundaries != 0 && alone_order != 0 && seen != 0 ? 0 : 1;
    scratch_end(scratch);
    return failures;
}

// Lane 0's checks of one input's loop: the output, every part taken once, the boundaries, every lane's order, and
// parts_by_cost's for the same input.
static uint64_t lane_test_check_part_loop(LaneTest* test, const uint64_t* cost_prefix, uint64_t count, uint64_t parts, uint64_t input, uint64_t bytes)
{
    const uint32_t lanes = lane_count();
    uint64_t failures = 0;
    const uint64_t reference_bytes = test->part_output_offsets[input + 1] - test->part_output_offsets[input];
    failures += bytes != reference_bytes || memcmp(test->part_output, test->part_references + test->part_output_offsets[input], reference_bytes) != 0 ? 1 : 0;
    uint64_t taken = 0;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        taken += test->part_taken[lane];
    }
    failures += taken != parts || parts != (lanes == 1 ? (count < 1 ? count : 1) : (count < BUSTER_LANE_PARTS_PER_LANE * lanes ? count : BUSTER_LANE_PARTS_PER_LANE * lanes)) ? 1 : 0;
    for (uint64_t part = 0; part < parts; part += 1)
    {
        failures += test->part_takers[part] == 0 ? 1 : 0;
        test->part_takers[part] = 0;
        failures += test->part_boundaries[part] != range_part_by_cost(cost_prefix, count, part, parts).begin ? 1 : 0;
    }
    failures += test->part_boundaries[parts] != count ? 1 : 0;
    // The order: parts that exist, the costliest first (the first of them on a tie), then the others by bucket, then by
    // index; and the same for every lane.
    const uint32_t* order = test->part_orders[0];
    failures += lane_test_order_failures(cost_prefix, test->part_boundaries, parts, order);
    for (uint32_t lane = 1; lane < lanes; lane += 1)
    {
        failures += memcmp(test->part_orders[lane], order, parts * sizeof(uint32_t)) != 0 ? 1 : 0;
    }
    failures += lane_test_check_parts_alone(cost_prefix, count, parts, test->part_boundaries, order);
    return failures;
}

// Count, place and fill by part, for every input in turn (docs/object-writer-and-linker.md, "Lanes", rules 1 and 3).
static uint64_t lane_test_parts(LaneTest* test)
{
    const uint32_t lanes = lane_count();
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    Scratch scratch = scratch_begin(0);
    uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, BUSTER_LANE_MAX_PARTS);
    uint32_t* mine = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, BUSTER_LANE_MAX_PARTS);
    uint64_t* offsets = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, BUSTER_LANE_MAX_PARTS);
    test->part_orders[index] = order;
    for (uint64_t input = 0; input < BUSTER_LANE_TEST_PART_INPUT_COUNT; input += 1)
    {
        const uint64_t count = lane_test_part_inputs[input].count;
        const uint64_t* cost_prefix = test->part_prefixes + test->part_prefix_offsets[input];
        const uint64_t parts = lane_parts_by_cost(cost_prefix, count, test->part_boundaries, order);
        // One lane comes late to the loop, so the others take its parts: by turns for long enough to sleep, and briefly.
        if (lanes > 1 && index == input % lanes)
        {
            lane_test_stall(input % 3 == 0 ? BUSTER_LANE_TEST_STALL_NANOSECONDS : BUSTER_LANE_TEST_SHORT_STALL_NANOSECONDS);
        }
        // Count.
        uint64_t taken = 0;
        for (uint64_t next = lane_take(parts); next < parts; next = lane_take(parts))
        {
            const uint32_t part = order[next];
            uint64_t bytes = 0;
            for (uint64_t item = test->part_boundaries[part]; item < test->part_boundaries[part + 1]; item += 1)
            {
                bytes += lane_test_output_bytes(item);
            }
            test->part_bytes[part] = bytes;
            test->part_takers[part] = index + 1;
            mine[taken] = part;
            taken += 1;
        }
        test->part_taken[index] = taken;
        lane_sync();
        // Place: every lane adds up every part's bytes for itself.
        uint64_t total = 0;
        for (uint64_t part = 0; part < parts; part += 1)
        {
            offsets[part] = total;
            total += test->part_bytes[part];
        }
        // Fill the parts this lane took.
        for (uint64_t i = 0; i < taken; i += 1)
        {
            const uint32_t part = mine[i];
            uint64_t offset = offsets[part];
            for (uint64_t item = test->part_boundaries[part]; item < test->part_boundaries[part + 1]; item += 1)
            {
                for (uint64_t byte = 0; byte < lane_test_output_bytes(item); byte += 1)
                {
                    test->part_output[offset] = lane_test_output_byte(item, byte);
                    offset += 1;
                }
            }
        }
        lane_sync();
        if (index == 0)
        {
            failures += lane_test_check_part_loop(test, cost_prefix, count, parts, input, total);
        }
        lane_sync();
    }
    scratch_end(scratch);
    return failures;
}

// The entry point of the checks' lanes.
static void lane_test_main(void* argument)
{
    LaneTest* test = argument;
    const uint64_t sleeps = thread_context.sleeps;
    uint64_t failures = 0;
    switch (test->check)
    {
        case LANE_TEST_RANGES: lane_test_ranges(test); break;
        case LANE_TEST_SYNCS: failures = lane_test_syncs(test); break;
        case LANE_TEST_ALONE: failures = lane_test_alone(); break;
        case LANE_TEST_SCRATCH: failures = lane_test_scratch(test); break;
        case LANE_TEST_EXCHANGE: failures = lane_test_exchange(test); break;
        case LANE_TEST_PARTS: failures = lane_test_parts(test); break;
        case LANE_TEST_ADVANCE: failures = lane_test_advance(test); break;
        case LANE_TEST_SHARED: failures = lane_test_shared(test); break;
    }
    test->failures[lane_index()] = failures;
    test->sleeps[lane_index()] = thread_context.sleeps - sleeps;
}

// ---------------------------------------------------------------------------------------------------------------------
// Verification

// The check and lane count the watchdog names if a group doesn't finish.
// One atomic value selects an immutable diagnostic and the progress policy. The handler cannot race a message being
// formatted for the next group, even if a previous alarm was already pending when it was canceled.
static uint32_t lane_test_watch_state;
_Static_assert(sizeof(uint32_t) == sizeof(unsigned int) && __GCC_ATOMIC_INT_LOCK_FREE == 2, "the watchdog needs lock-free atomics");

static void lane_test_watch(uint32_t check, uint32_t lanes, bool progress)
{
    __atomic_store_n(&lane_test_progress, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&lane_test_watch_state, (check << 8) | lanes | (progress ? 0x10000u : 0), __ATOMIC_RELAXED);
}

// Called only after all of the watched group's workers have joined. Block delivery to the sole remaining thread,
// cancel the timer, and consume any process-pending alarm before a new group can install its watchdog state. This
// also cancels a timer that a handler rearmed immediately before the block.
static bool lane_test_unwatch(void)
{
    sigset_t mask;
    sigset_t previous;
    sigemptyset(&mask);
    sigaddset(&mask, SIGALRM);
    bool result = pthread_sigmask(SIG_BLOCK, &mask, &previous) == 0;
    alarm(0);
    if (result)
    {
        const struct timespec now = { 0 };
        int signal_number;
        do
        {
            signal_number = sigtimedwait(&mask, 0, &now);
        }
        while (signal_number == SIGALRM || (signal_number < 0 && errno == EINTR));
        result = signal_number < 0 && errno == EAGAIN;
        result = pthread_sigmask(SIG_SETMASK, &previous, 0) == 0 && result;
    }
    return result;
}

static void lane_test_report_hang(int signal_number)
{
    BUSTER_UNUSED(signal_number);
    static const char* const names[] = { "ranges", "syncs", "alone", "scratch", "exchange", "parts", "advance", "shared CPUs", "team lifetime", "sessions" };
    static const uint8_t lengths[] = { 6, 5, 5, 7, 8, 5, 7, 11, 13, 8 };
    static const char digits[] = "012345678";
    static const char middle[] = " on ";
    static const char elapsed[] = " lanes didn't finish in " BUSTER_LANE_TEST_STRINGIFY(BUSTER_LANE_TEST_TIMEOUT_SECONDS) " s\n";
    static const char stalled[] = " lanes made no progress during the last " BUSTER_LANE_TEST_STRINGIFY(BUSTER_LANE_TEST_TIMEOUT_SECONDS) " s\n";
    const uint32_t state = __atomic_load_n(&lane_test_watch_state, __ATOMIC_RELAXED);
    const uint32_t check = (state >> 8) & 0xffu;
    const uint32_t lanes = state & 0xffu;
    const bool progress = (state & 0x10000u) != 0;
    if (progress && __atomic_exchange_n(&lane_test_progress, 0, __ATOMIC_RELAXED) != 0)
    {
        alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
    }
    else
    {
        if (check < BUSTER_ARRAY_LENGTH(names) && lanes < sizeof(digits) - 1)
        {
            (void)write(STDOUT_FILENO, names[check], lengths[check]);
            (void)write(STDOUT_FILENO, middle, sizeof(middle) - 1);
            (void)write(STDOUT_FILENO, &digits[lanes], 1);
            (void)write(STDOUT_FILENO, progress ? stalled : elapsed, progress ? sizeof(stalled) - 1 : sizeof(elapsed) - 1);
        }
        _exit(1);
    }
}

// Runs a check on a group of `lanes` lanes, under the watchdog. Returns the failures the lanes counted, and their sleeps
// in *sleeps; if the group couldn't be started, one failure.
static uint64_t lane_test_run(LaneTest* test, LaneTestCheck check, uint32_t lanes, uint64_t* sleeps)
{
    test->check = check;
    memset(test->failures, 0, sizeof(test->failures));
    memset(test->sleeps, 0, sizeof(test->sleeps));
    lane_test_watch(check, lanes, check == LANE_TEST_SYNCS);
    alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
    const bool started = lane_run(lanes, lane_test_main, test, 0);
    const bool unwatched = lane_test_unwatch();
    uint64_t result = (started ? 0 : 1) + (unwatched ? 0 : 1);
    *sleeps = 0;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        result += test->failures[lane];
        *sleeps += test->sleeps[lane];
    }
    if (!started)
    {
        printf("  %s: a group of %u lanes couldn't be started\n", lane_test_check_names[check], lanes);
    }
    if (!unwatched)
    {
        printf("  %s: couldn't stop the watchdog\n", lane_test_check_names[check]);
    }
    return result;
}

// Exercise the alarm paths without waiting for the real deadline. A child with a completed round must return from its
// first alarm, but if nothing else completes, its next alarm must terminate it. The pipe proves the first alarm returned.
static bool lane_test_watchdog(void)
{
    bool passed = true;
    lane_test_watch(LANE_TEST_SYNCS, 2, false);
    alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
    for (uint32_t scenario = 0; scenario < 4; scenario += 1)
    {
        int marker[2];
        const bool piped = pipe(marker) == 0;
        const pid_t child = piped ? fork() : -1;
        if (child == 0)
        {
            close(marker[0]);
            const int sink = open("/dev/null", O_WRONLY);
            if (sink < 0 || dup2(sink, STDOUT_FILENO) < 0)
            {
                _exit(3);
            }
            close(sink);
            lane_test_watch(LANE_TEST_SYNCS, 2, true);
            alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
            if (scenario == 3)
            {
                sigset_t mask;
                sigset_t previous;
                sigset_t pending;
                sigemptyset(&mask);
                sigaddset(&mask, SIGALRM);
                const bool blocked = pthread_sigmask(SIG_BLOCK, &mask, &previous) == 0;
                const bool raised = blocked && raise(SIGALRM) == 0;
                const bool drained = raised && lane_test_unwatch();
                const bool empty = drained && sigpending(&pending) == 0 && sigismember(&pending, SIGALRM) == 0;
                if (!empty || pthread_sigmask(SIG_SETMASK, &previous, 0) != 0)
                {
                    _exit(3);
                }
                const char byte = 1;
                _exit(write(marker[1], &byte, 1) == 1 ? 2 : 3);
            }
            __atomic_store_n(&lane_test_progress, scenario != 0, __ATOMIC_RELAXED);
            raise(SIGALRM);
            const char byte = 1;
            if (write(marker[1], &byte, 1) != 1)
            {
                _exit(3);
            }
            if (scenario == 2)
            {
                raise(SIGALRM);
            }
            _exit(2);
        }
        if (piped)
        {
            close(marker[1]);
        }
        char byte = 0;
        const ssize_t bytes = piped ? read(marker[0], &byte, 1) : -1;
        if (piped)
        {
            close(marker[0]);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child;
        passed = waited && WIFEXITED(status) && WEXITSTATUS(status) == (scenario == 1 || scenario == 3 ? 2 : 1) &&
                 bytes == (scenario == 0 ? 0 : 1) && passed;
    }
    passed = lane_test_unwatch() && passed;
    printf("watchdog: progress and stalled rounds %s\n", passed ? "passed" : "failed");
    return passed;
}

// The lane that lane_range_by_cost must give item i, with total cost `total` (not 0): the first k whose share's end,
// total * (k + 1) / lanes, is at or past the item's midpoint (P[i - 1] + P[i]) / 2.
static uint64_t lane_test_cost_lane(const uint64_t* cost_prefix, uint64_t i, uint64_t total, uint64_t lanes)
{
    const unsigned __int128 scaled = ((unsigned __int128)(i == 0 ? 0 : cost_prefix[i - 1]) + cost_prefix[i]) * lanes;
    const unsigned __int128 twice_total = (unsigned __int128)total * 2;
    const uint64_t ceiling = (uint64_t)((scaled + twice_total - 1) / twice_total);
    return ceiling == 0 ? 0 : ceiling - 1;
}

// Checks the lanes' parts of `count` items: they cover [0, count) in lane order, and each has the length lane_range
// gives it or, with a cost prefix that has a cost, the items whose midpoints its share holds, which keeps its cost
// within the largest item's of an equal share.
static bool lane_test_check_parts(const Range64* parts, uint64_t lanes, uint64_t count, const uint64_t* cost_prefix)
{
    const uint64_t total = cost_prefix != 0 && count != 0 ? cost_prefix[count - 1] : 0;
    uint64_t largest = 0;
    for (uint64_t i = 0; i < count && total != 0; i += 1)
    {
        const uint64_t cost = cost_prefix[i] - (i == 0 ? 0 : cost_prefix[i - 1]);
        largest = cost > largest ? cost : largest;
    }
    bool result = true;
    uint64_t next = 0;
    for (uint64_t lane = 0; lane < lanes; lane += 1)
    {
        const Range64 part = parts[lane];
        result = result && part.begin == next && part.end >= part.begin && part.end <= count;
        if (result && total == 0)
        {
            result = part.end - part.begin == count / lanes + (lane < count % lanes ? 1 : 0);
        }
        for (uint64_t i = part.begin; result && total != 0 && i < part.end; i += 1)
        {
            result = lane_test_cost_lane(cost_prefix, i, total, lanes) == lane;
        }
        if (result && total != 0)
        {
            const uint64_t cost = (part.end == 0 ? 0 : cost_prefix[part.end - 1]) - (part.begin == 0 ? 0 : cost_prefix[part.begin - 1]);
            const unsigned __int128 scaled = (unsigned __int128)cost * lanes;
            const unsigned __int128 slack = (unsigned __int128)largest * lanes;
            result = scaled <= total + slack && scaled + slack >= total;
        }
        next = part.end;
    }
    return result && next == count;
}

static uint64_t lane_test_check_ranges(const LaneTest* test, uint32_t lanes, uint64_t* checked)
{
    uint64_t failures = 0;
    *checked = 0;
    for (int32_t pattern = -1; pattern < BUSTER_LANE_TEST_COST_PATTERNS; pattern += 1)
    {
        for (uint64_t count = 0; count <= BUSTER_LANE_TEST_MAX_RANGE; count += 1)
        {
            const Range64* parts = test->parts + lane_test_part(pattern, count, 0, lanes);
            const bool good = lane_test_check_parts(parts, lanes, count, pattern < 0 ? 0 : test->cost_prefix[pattern]);
            if (!good && failures < BUSTER_LANE_TEST_REPORTED)
            {
                printf("  ranges: %s of %lu items on %u lanes:", pattern < 0 ? "by count" : "by cost", (unsigned long)count, lanes);
                for (uint32_t lane = 0; lane < lanes; lane += 1)
                {
                    printf(" [%lu, %lu)", (unsigned long)parts[lane].begin, (unsigned long)parts[lane].end);
                }
                if (pattern >= 0)
                {
                    printf(" (cost pattern %d)", pattern);
                }
                printf("\n");
            }
            failures += good ? 0 : 1;
            *checked += 1;
        }
    }
    return failures;
}

// range_part and range_part_by_cost with more parts than lanes, on the calling thread: lane_test_part_counts parts of
// each of lane_test_part_range_counts items, without cost and with each cost pattern.
static uint64_t lane_test_part_ranges(const LaneTest* test, uint64_t* checked)
{
    uint64_t failures = 0;
    *checked = 0;
    Scratch scratch = scratch_begin(0);
    Range64* parts = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, Range64, 1001);
    for (uint64_t p = 0; parts != 0 && p < BUSTER_ARRAY_LENGTH(lane_test_part_counts); p += 1)
    {
        const uint64_t part_count = lane_test_part_counts[p];
        for (int32_t pattern = -1; pattern < BUSTER_LANE_TEST_COST_PATTERNS; pattern += 1)
        {
            for (uint64_t c = 0; c < BUSTER_ARRAY_LENGTH(lane_test_part_range_counts); c += 1)
            {
                const uint64_t count = lane_test_part_range_counts[c];
                for (uint64_t part = 0; part < part_count; part += 1)
                {
                    parts[part] = pattern < 0 ? range_part(count, part, part_count) : range_part_by_cost(test->cost_prefix[pattern], count, part, part_count);
                }
                const bool good = lane_test_check_parts(parts, part_count, count, pattern < 0 ? 0 : test->cost_prefix[pattern]);
                if (!good && failures < BUSTER_LANE_TEST_REPORTED)
                {
                    printf("  parts: %lu items in %lu parts %s are wrong\n", (unsigned long)count, (unsigned long)part_count, pattern < 0 ? "by count" : "by cost");
                }
                failures += good ? 0 : 1;
                *checked += 1;
            }
        }
    }
    scratch_end(scratch);
    return failures + (parts == 0 ? 1 : 0);
}

// Whether every lane's scratch arenas are distinct and reserved.
static bool lane_test_check_scratch(const LaneTest* test, uint32_t lanes)
{
    bool result = true;
    for (uint32_t i = 0; i < lanes * BUSTER_SCRATCH_ARENA_COUNT; i += 1)
    {
        const uint8_t* base = test->scratch_bases[i / BUSTER_SCRATCH_ARENA_COUNT][i % BUSTER_SCRATCH_ARENA_COUNT];
        result = result && base != 0;
        for (uint32_t j = 0; j < i; j += 1)
        {
            result = result && base != test->scratch_bases[j / BUSTER_SCRATCH_ARENA_COUNT][j % BUSTER_SCRATCH_ARENA_COUNT];
        }
    }
    return result;
}

// The sequential reference of the exchange: the records partitioned by a stable counting sort, and resolved all at once.
static bool lane_test_reference(const LaneTestRecord* records, uint64_t count, LaneTestRecord* exchanged, uint32_t* winners)
{
    uint64_t next[BUSTER_LANE_TEST_PARTITIONS] = { 0 };
    for (uint64_t i = 0; i < count; i += 1)
    {
        next[lane_test_partition(records[i].hash)] += 1;
    }
    uint64_t offset = 0;
    for (uint32_t partition = 0; partition < BUSTER_LANE_TEST_PARTITIONS; partition += 1)
    {
        const uint64_t partition_count = next[partition];
        next[partition] = offset;
        offset += partition_count;
    }
    for (uint64_t i = 0; i < count; i += 1)
    {
        const uint32_t partition = lane_test_partition(records[i].hash);
        exchanged[next[partition]] = records[i];
        next[partition] += 1;
    }
    return lane_test_resolve(records, count, winners, count);
}

static bool lane_test_parse_u64(const char* text, uint64_t* value)
{
    char* end = 0;
    const unsigned long long parsed = strtoull(text, &end, 10);
    const bool result = text[0] >= '0' && text[0] <= '9' && end != text && *end == 0;
    *value = result ? (uint64_t)parsed : 0;
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// A command's team, kept across many operations

typedef struct LaneTeamTest LaneTeamTest;
struct LaneTeamTest
{
    uint32_t lanes;
    uint64_t round;
    pid_t caller;
    const uint32_t* cpus;
    pid_t identities[BUSTER_LANE_TEST_MAX_LANES];
    pid_t observed[BUSTER_LANE_TEST_MAX_LANES];
    uint64_t called[BUSTER_LANE_TEST_MAX_LANES];
    uint64_t inputs[BUSTER_LANE_TEST_MAX_LANES];
    uint64_t outputs[BUSTER_LANE_TEST_MAX_LANES];
    uint64_t failures[BUSTER_LANE_TEST_MAX_LANES];
    const uint8_t* scratch_bases[BUSTER_LANE_TEST_MAX_LANES][BUSTER_SCRATCH_ARENA_COUNT];
    uint32_t parts[BUSTER_LANE_TEST_TEAM_PARTS];
    uint32_t forbidden_calls;
    uint32_t invalid_indices;
    // Whether the team keeps its workers' scratch arenas (lane_team_keep_scratch).
    bool keep;
};

// A refused operation must not enter even its calling lane. Atomic so a broken refusal reports duplicated work
// without a data race in the test itself.
static void lane_test_team_forbidden(void* argument)
{
    LaneTeamTest* test = argument;
    __atomic_add_fetch(&test->forbidden_calls, 1, __ATOMIC_RELAXED);
}

static void lane_test_team_main(void* argument)
{
    LaneTeamTest* test = argument;
    const uint32_t index = lane_index();
    const uint32_t lanes = lane_count();
    if (index >= BUSTER_LANE_TEST_MAX_LANES)
    {
        __atomic_add_fetch(&test->invalid_indices, 1, __ATOMIC_RELAXED);
    }
    else
    {
        uint64_t failures = lanes != test->lanes || index >= test->lanes ? 1 : 0;
        test->called[index] += 1;
        test->observed[index] = (pid_t)syscall(SYS_gettid);
        failures += (index == 0) != (test->observed[index] == test->caller) ? 1 : 0;
        if (test->cpus != 0)
        {
            uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
            failures += syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask) <= 0 ? 1 : 0;
            for (uint32_t word = 0; word < BUSTER_LANE_CPU_MASK_WORDS; word += 1)
            {
                const uint64_t expected = word == test->cpus[index] / 64 ? 1ull << (test->cpus[index] % 64) : 0;
                failures += mask[word] != expected ? 1 : 0;
            }
        }
        for (uint32_t i = 0; i < BUSTER_LANE_TEST_MAX_LANES; i += 1)
        {
            failures += test->inputs[i] != lane_test_value(test->round, i) ? 1 : 0;
        }
        // Leave the workers' allocations live at return, to require cleanup before their next operation. The
        // calling lane instead preserves a scratch allocation owned by the command around all its operations, and a
        // team that keeps its workers' arenas gives each worker those of its last operation, emptied.
        for (uint32_t i = 0; index != 0 && i < BUSTER_SCRATCH_ARENA_COUNT; i += 1)
        {
            const uint8_t* kept = test->keep ? test->scratch_bases[index][i] : 0;
            failures += thread_context.scratch[i].base != kept || thread_context.scratch[i].length != 0 ? 1 : 0;
        }
        Scratch first = scratch_begin(0);
        Scratch second = scratch_begin(first.arena);
        uint64_t* first_value = BUSTER_ARENA_PUSH_ARRAY(first.arena, uint64_t, 1);
        uint64_t* second_value = BUSTER_ARENA_PUSH_ARRAY(second.arena, uint64_t, 1);
        failures += first_value == 0 || second_value == 0 ? 1 : 0;
        if (first_value != 0 && second_value != 0)
        {
            *first_value = test->inputs[index];
            *second_value = ~test->inputs[index];
        }
        test->scratch_bases[index][0] = first.arena->base;
        test->scratch_bases[index][1] = second.arena->base;
        if (lanes > 1 && test->round % 64 == 7 && index == test->round % lanes)
        {
            lane_test_stall(BUSTER_LANE_TEST_STALL_NANOSECONDS);
        }
        test->outputs[index] = ~test->inputs[index];
        lane_sync();
        for (uint32_t i = 0; i < lanes && i < BUSTER_LANE_TEST_MAX_LANES; i += 1)
        {
            failures += test->outputs[i] != ~lane_test_value(test->round, i) ? 1 : 0;
            for (uint32_t arena = 0; arena < BUSTER_SCRATCH_ARENA_COUNT; arena += 1)
            {
                failures += test->scratch_bases[i][arena] == 0 ? 1 : 0;
                for (uint32_t earlier = 0; earlier < i * BUSTER_SCRATCH_ARENA_COUNT + arena; earlier += 1)
                {
                    failures += test->scratch_bases[i][arena] == test->scratch_bases[earlier / BUSTER_SCRATCH_ARENA_COUNT][earlier % BUSTER_SCRATCH_ARENA_COUNT] ? 1 : 0;
                }
            }
        }
        const uint32_t source = (uint32_t)(test->round % lanes);
        failures += lane_broadcast(test->outputs[index], source) != ~lane_test_value(test->round, source) ? 1 : 0;
        for (uint64_t part = lane_take(BUSTER_LANE_TEST_TEAM_PARTS); part < BUSTER_LANE_TEST_TEAM_PARTS; part = lane_take(BUSTER_LANE_TEST_TEAM_PARTS))
        {
            __atomic_add_fetch(&test->parts[part], 1, __ATOMIC_RELAXED);
        }
        lane_sync();
        if (index == 0)
        {
            for (uint32_t part = 0; part < BUSTER_LANE_TEST_TEAM_PARTS; part += 1)
            {
                failures += test->parts[part] != 1 ? 1 : 0;
            }
        }
        if (test->round < 2)
        {
            failures += lane_run(1, lane_test_team_forbidden, test, 0) ? 1 : 0;
            const Lane previous = lane_alone();
            failures += lane_run(1, lane_test_team_forbidden, test, 0) ? 1 : 0;
            LaneTeam nested = { 0 };
            const bool started = lane_team_start(&nested, 1, 0);
            failures += started ? 1 : 0;
            lane_team_stop(&nested);
            lane_restore(previous);
        }
        if (first_value != 0 && second_value != 0)
        {
            failures += *first_value != test->inputs[index] || *second_value != ~test->inputs[index] ? 1 : 0;
        }
        if (index == 0)
        {
            scratch_end(second);
            scratch_end(first);
        }
        test->failures[index] = failures;
    }
}

// The kernel's flag on a task that has begun to exit (PF_EXITING in include/linux/sched.h), in its /proc stat's flags.
#define BUSTER_LANE_TEST_TASK_EXITING 0x4u
// The threads lane_test_thread_counts starts and joins, each followed by a count.
#define BUSTER_LANE_TEST_JOINS 512

// The flags of a task's /proc stat text of `length` bytes: the seventh field past the closing parenthesis of its
// command, which may itself hold spaces and parentheses (state, ppid, pgrp, session, tty_nr, tpgid, flags). False for a
// text that stops short of a digit of it.
static bool lane_test_stat_flags(const char* text, uint64_t length, uint64_t* flags)
{
    uint64_t end = length;
    for (uint64_t i = 0; i < length; i += 1)
    {
        end = text[i] == ')' ? i : end;
    }
    uint64_t position = end < length ? end + 1 : length;
    uint32_t spaces = 0;
    while (position < length && spaces < 7)
    {
        spaces += text[position] == ' ' ? 1 : 0;
        position += 1;
    }
    uint64_t value = 0;
    uint32_t digits = 0;
    while (spaces == 7 && digits < 20 && position + digits < length && text[position + digits] >= '0' && text[position + digits] <= '9')
    {
        value = value * 10 + (uint64_t)(text[position + digits] - '0');
        digits += 1;
    }
    *flags = value;
    return digits != 0;
}

// Whether /proc/self/task's entry `name` is a thread that has begun to exit, or is gone. The kernel flags a thread
// exiting (BUSTER_LANE_TEST_TASK_EXITING) before it wakes the thread that joins it, and lists it in /proc/self/task until
// it releases it, which can come after pthread_join has returned: a count taken then, as a check's first is after an
// earlier check joined its lanes, would take the thread for a live one.
static bool lane_test_task_exiting(const char* name)
{
    char path[64];
    char text[512];
    const int length = snprintf(path, sizeof(path), "/proc/self/task/%s/stat", name);
    const int file = length > 0 && (size_t)length < sizeof(path) ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    const ssize_t bytes = file >= 0 ? read(file, text, sizeof(text)) : -1;
    if (file >= 0)
    {
        close(file);
    }
    uint64_t flags = 0;
    const bool read_flags = bytes > 0 && lane_test_stat_flags(text, (uint64_t)bytes, &flags);
    return !read_flags || (flags & BUSTER_LANE_TEST_TASK_EXITING) != 0;
}

// Counts this process's threads, including the calling one, but not those that have begun to exit
// (lane_test_task_exiting). The one-lane check must not create an idle worker.
static uint32_t lane_test_thread_count(void)
{
    DIR* directory = opendir("/proc/self/task");
    uint32_t result = directory != 0 ? 0 : UINT32_MAX;
    if (directory != 0)
    {
        struct dirent* entry;
        while ((entry = readdir(directory)) != 0)
        {
            result += entry->d_name[0] >= '0' && entry->d_name[0] <= '9' && !lane_test_task_exiting(entry->d_name) ? 1 : 0;
        }
        closedir(directory);
    }
    return result;
}

static void* lane_test_nothing(void* argument)
{
    return argument;
}

// The seconds of `path`'s last change, or -1 where it can't be read.
static int64_t lane_test_changed(const char* path)
{
    struct stat status;
    return lstat(path, &status) == 0 ? (int64_t)status.st_mtim.tv_sec : -1;
}

// The exit helper's look at the executable's pages (#2873, lane_exit_look) and the probe that decides it
// (lane_exit_probe): the segments it takes from program headers (read-only ones as far from their place in the file as
// a multiple of 2 MB, by their whole 2 MB ranges; none that is writable, apart by another distance, or shorter than a
// range; and none where the image is loaded a page off); the pages it counts of a scan's regions, by range, a region
// across two ranges, one past the segment's end, and a region mapped by a huge page as its range's bit; the ranges it
// asks for by their pages; the placed code past a probe's range; the processes that look whatever their probe says,
// about one in 64 of consecutive IDs, of every other and of every fourth; and the look itself, on a file of this
// test's mapped at a 2 MB boundary: 80 pages read in its first range and one in its second. Whatever the kernel
// answers, a range with fewer pages mapped than are worth a huge page stays as it was mapped; where the kernel
// collapsed the first, a huge page must map it when read again; the second range, asked for as placed code past a
// probe in the first, likewise; and a look with its probe in a range a huge page maps already is granted. Then the
// probe's two questions of a page of the second range that no read touched: the kernel's answer says it is mapped where
// a huge page maps the range and only there, and a read of it takes fewer ticks than BUSTER_LANE_EXIT_FAULT_TICKS where
// it is mapped (the least of eight pages' reads, as an interrupt can land in one) and no fewer where the read faults,
// as the read of the file's last page, past its ranges, always does. A kernel without the scan (before 6.7) or without
// huge pages for a file's pages refuses, which the test passes over: it says which happened, and the ticks its reads
// took.
static uint64_t lane_test_exit_executable(void)
{
    uint64_t failures = 0;
    const Elf64_Phdr headers[] = {
        {
            .p_type = PT_PHDR,
            .p_offset = 0x40,
            .p_vaddr = 0x200040,
            .p_filesz = 0x230,
        },
        {
            .p_type = PT_LOAD,
            .p_flags = PF_R,
            .p_vaddr = 0x200000,
            .p_filesz = 0xb517c4,
        },
        {
            .p_type = PT_LOAD,
            .p_flags = PF_R | PF_X,
            .p_offset = 0xc00000,
            .p_vaddr = 0x1000000,
            .p_filesz = 0x24a3c40,
        },
        {
            .p_type = PT_LOAD,
            .p_flags = PF_R | PF_W,
            .p_offset = 0x30a3c40,
            .p_vaddr = 0x36a3c40,
            .p_filesz = 0xc66f98,
        },
        {
            .p_type = PT_LOAD,
            .p_flags = PF_R,
            .p_offset = 0x4000000,
            .p_vaddr = 0x5001000,
            .p_filesz = 0x800000,
        },
        {
            .p_type = PT_LOAD,
            .p_flags = PF_R,
            .p_offset = 0x5000000,
            .p_vaddr = 0x6000000,
            .p_filesz = 0x1ff000,
        },
        {
            .p_type = PT_LOAD,
            .p_flags = PF_R,
            .p_offset = 0x6100000,
            .p_vaddr = 0x7100000,
            .p_filesz = 0x500000,
        },
        {
            .p_type = PT_GNU_STACK,
            .p_flags = PF_R | PF_W,
        },
    };
    LaneExitSegment segments[BUSTER_LANE_EXIT_SEGMENTS];
    const uint32_t found = lane_exit_segments(headers, BUSTER_ARRAY_LENGTH(headers), 0, segments);
    const bool taken = found == 3 && segments[0].begin == 0x200000 && segments[0].end == 0xc00000 && segments[1].begin == 0x1000000 && segments[1].end == 0x3400000 &&
                       segments[2].begin == 0x7200000 && segments[2].end == 0x7600000;
    const bool moved = lane_exit_segments(headers, BUSTER_ARRAY_LENGTH(headers), 0x400000, segments) == 3 && segments[0].begin == 0x600000 && segments[0].end == 0x1000000;
    // Loaded 0x1ff000 further, only the segment that is a page more from its place in the file is a multiple of 2 MB from it.
    const bool off = lane_exit_segments(headers, BUSTER_ARRAY_LENGTH(headers), 0x1ff000, segments) == 1 && segments[0].begin == 0x5200000 && segments[0].end == 0x5a00000 &&
                     lane_exit_segments(headers, BUSTER_ARRAY_LENGTH(headers), 0x1000, segments) == 0;
    // More read-only segments than the helper looks at: the first of them.
    Elf64_Phdr many[BUSTER_LANE_EXIT_SEGMENTS + 2];
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(many); i += 1)
    {
        many[i] = (Elf64_Phdr){
            .p_type = PT_LOAD,
            .p_flags = PF_R,
            .p_offset = (uint64_t)i << 24,
            .p_vaddr = (uint64_t)i << 24,
            .p_filesz = 0x400000,
        };
    }
    const bool bounded = lane_exit_segments(many, BUSTER_ARRAY_LENGTH(many), 0, segments) == BUSTER_LANE_EXIT_SEGMENTS && segments[BUSTER_LANE_EXIT_SEGMENTS - 1].begin == (BUSTER_LANE_EXIT_SEGMENTS - 1) << 24;
    if (!taken || !moved || !off || !bounded)
    {
        failures += 1;
        printf("  exit helper: the executable's segments weren't the read-only ones' whole 2 MB ranges (%d %d %d %d)\n", taken, moved, off, bounded);
    }
    const LaneExitSegment counted = {
        .begin = 0x200000,
        .end = 0xa00000,
    };
    const LaneExitRegion regions[] = {
        { .start = 0x100000, .end = 0x200000, .categories = BUSTER_LANE_EXIT_PAGE_PRESENT },
        { .start = 0x200000, .end = 0x210000, .categories = BUSTER_LANE_EXIT_PAGE_PRESENT },
        { .start = 0x3f0000, .end = 0x410000, .categories = BUSTER_LANE_EXIT_PAGE_PRESENT },
        { .start = 0x600000, .end = 0x800000, .categories = BUSTER_LANE_EXIT_PAGE_PRESENT | BUSTER_LANE_EXIT_PAGE_HUGE },
        { .start = 0x7ff000, .end = 0xa10000, .categories = BUSTER_LANE_EXIT_PAGE_PRESENT },
        { .start = 0xb00000, .end = 0xb10000, .categories = BUSTER_LANE_EXIT_PAGE_PRESENT },
    };
    uint16_t pages[BUSTER_LANE_EXIT_RANGES] = { 0 };
    uint64_t huge = 0;
    lane_exit_count(regions, BUSTER_ARRAY_LENGTH(regions), counted, pages, &huge);
    if (pages[0] != 32 || pages[1] != 16 || pages[2] != 1 || pages[3] != 512 || pages[4] != 0 || huge != 4)
    {
        failures += 1;
        printf("  exit helper: a scan's regions counted %u, %u, %u, %u and %u pages by range, not 32, 16, 1, 512 and 0, or the ranges by huge pages are %llx, not 4\n", pages[0],
               pages[1], pages[2], pages[3], pages[4], (unsigned long long)huge);
    }
    // The ranges asked for by their pages: the fourth, with 512 of 4 KB, and a fifth with 70, not the first, with 32, nor
    // the third, which a huge page maps; and of the first four ranges alone, the fourth.
    pages[4] = 70;
    const uint64_t used = lane_exit_asked(pages, 5);
    const uint64_t used_four = lane_exit_asked(pages, 4);
    if (used != 0x18 || used_four != 0x8)
    {
        failures += 1;
        printf("  exit helper: the ranges asked for were %llx and %llx, not 18 and 8\n", (unsigned long long)used, (unsigned long long)used_four);
    }
    // The placed code past a probe's range: to the end of the range its end is in; none where it ends in the probe's
    // range, or the probe is in another segment; and no further than the segment.
    const LaneExitSegment code = {
        .begin = 0x1000000,
        .end = 0x3400000,
    };
    const LaneExitSegment past = lane_exit_placed(code, 0x1000000, 0x1701b35);
    const LaneExitSegment within = lane_exit_placed(code, 0x1000000, 0x1100000);
    const LaneExitSegment elsewhere = lane_exit_placed(code, 0x800000, 0x1701b35);
    const LaneExitSegment beyond = lane_exit_placed(code, 0x3000000, 0x3900000);
    const LaneExitSegment whole = lane_exit_placed(code, 0x1200000, 0x1600000);
    if (past.begin != 0x1200000 || past.end != 0x1800000 || within.begin != within.end || elsewhere.begin != elsewhere.end || beyond.begin != 0x3200000 || beyond.end != 0x3400000 ||
        whole.begin != 0x1400000 || whole.end != 0x1600000)
    {
        failures += 1;
        printf("  exit helper: the placed code past a probe's range was %llx to %llx, %llx to %llx, %llx to %llx, %llx to %llx and %llx to %llx\n", (unsigned long long)past.begin,
               (unsigned long long)past.end, (unsigned long long)within.begin, (unsigned long long)within.end, (unsigned long long)elsewhere.begin, (unsigned long long)elsewhere.end,
               (unsigned long long)beyond.begin, (unsigned long long)beyond.end, (unsigned long long)whole.begin, (unsigned long long)whole.end);
    }
    // The processes that look whatever their probe says: about one in 64 of 65,536 IDs in a row (1,024), of every
    // other ID and of every fourth, which a count by the ID's remainder would give all or none of.
    for (uint64_t step = 1; step <= 4; step *= 2)
    {
        uint64_t sampled = 0;
        for (uint64_t process = 1; process <= 65536 * step; process += step)
        {
            sampled += lane_exit_sampled(process) ? 1 : 0;
        }
        if (sampled < 896 || sampled > 1152)
        {
            failures += 1;
            printf("  exit helper: %llu of 65536 process IDs %llu apart look whatever their probe says, not about 1024\n", (unsigned long long)sampled, (unsigned long long)step);
        }
    }
    // The look itself: a file of two ranges and a page, mapped read-only at a 2 MB boundary as an executable's segment is.
    const uint64_t bytes = 2 * BUSTER_ARENA_HUGE_PAGE_BYTES + BUSTER_ARENA_PAGE_BYTES;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/buster-test-lanes-exit-XXXXXX", oracle_temporary_directory());
    const int file = mkstemp(path);
    uint8_t* reserved = mmap(0, bytes + BUSTER_ARENA_HUGE_PAGE_BYTES, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool written = file != -1 && reserved != MAP_FAILED;
    uint8_t block[BUSTER_ARENA_PAGE_BYTES];
    for (uint64_t at = 0; written && at < bytes; at += sizeof(block))
    {
        memset(block, (int)(at / sizeof(block) % 251) + 1, sizeof(block));
        written = write(file, block, sizeof(block)) == (ssize_t)sizeof(block);
    }
    // Clean pages of a file no one has open for writing: the kernel collapses none that still wait to be written, and
    // none of a file that may be.
    written = written && fsync(file) == 0;
    if (file != -1)
    {
        close(file);
    }
    const int reading = written ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    uint8_t* aligned = (uint8_t*)(((uintptr_t)reserved + BUSTER_ARENA_HUGE_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_HUGE_PAGE_BYTES - 1));
    const uint8_t* mapping = reading != -1 ? mmap(aligned, bytes, PROT_READ, MAP_PRIVATE | MAP_FIXED, reading, 0) : MAP_FAILED;
    if (reading != -1)
    {
        close(reading);
    }
    const int pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    if (mapping != MAP_FAILED && pagemap != -1)
    {
        // 80 pages of the first range read, each a few pages on from the last, and one of the second: what the kernel maps
        // around each is its own choice, so the test reads what the look will find before it looks.
        uint64_t sum = 0;
        for (uint64_t page = 0; page < 80; page += 1)
        {
            sum += mapping[page * 6 * BUSTER_ARENA_PAGE_BYTES];
        }
        sum += mapping[BUSTER_ARENA_HUGE_PAGE_BYTES + 3 * 16 * BUSTER_ARENA_PAGE_BYTES];
        const LaneExitSegment segment = {
            .begin = (uint64_t)(uintptr_t)mapping,
            .end = (uint64_t)(uintptr_t)mapping + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES,
        };
        // Zeroed: the kernel fills them through a raw system call, which a sanitizer doesn't see write them.
        LaneExitRegion found_regions[BUSTER_LANE_EXIT_REGIONS] = { 0 };
        // What three scans find: the ranges as read, after a look that asks by the pages mapped, and after the asking for
        // the second range as placed code past a probe in the first.
        uint16_t found_pages[3][BUSTER_LANE_EXIT_RANGES] = { 0 };
        uint64_t found_huge[3] = { 0, 0, 0 };
        long scanned[3] = { 0, 0, 0 };
        bool asked[2] = { false, false };
        const LaneExitExecutable placing = {
            .segments = { segment },
            .count = 1,
            .probe = segment.begin,
            .placed_end = segment.end,
        };
        // A whole look at the file as placed code past a probe in its first range, within a refusal's hold (#4388,
        // lane_exit_look_at): it asks for nothing, so two scans around it find the same. Its now is the note's own
        // second: a file's time can be finer than time()'s, and a second ahead of it.
        char refusals[PATH_MAX];
        snprintf(refusals, sizeof(refusals), "%s.refusals", path);
        lane_exit_refusal_note(refusals);
        uint16_t held_pages[2][BUSTER_LANE_EXIT_RANGES] = { 0 };
        uint64_t held_huge[2] = { 0, 0 };
        long held_scanned[2] = { -1, -1 };
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            LaneExitScan scan = {
                .size = sizeof(scan),
                .start = segment.begin,
                .end = segment.end,
                .vector = (uint64_t)(uintptr_t)found_regions,
                .vector_length = BUSTER_LANE_EXIT_REGIONS,
                .category_mask = BUSTER_LANE_EXIT_PAGE_PRESENT,
                .return_mask = BUSTER_LANE_EXIT_PAGE_PRESENT | BUSTER_LANE_EXIT_PAGE_HUGE,
            };
            held_scanned[pass] = syscall(SYS_ioctl, pagemap, BUSTER_LANE_EXIT_PAGEMAP_SCAN, &scan);
            if (held_scanned[pass] >= 0)
            {
                lane_exit_count(found_regions, (uint64_t)held_scanned[pass], segment, held_pages[pass], &held_huge[pass]);
            }
            if (pass == 0)
            {
                lane_exit_look_at(&placing, refusals, lane_test_changed(refusals));
            }
        }
        unlink(refusals);
        const bool untouched_by_held = held_scanned[0] < 0 || held_scanned[1] < 0 ||
                                       (held_huge[0] == held_huge[1] && held_pages[0][0] == held_pages[1][0] && held_pages[0][1] == held_pages[1][1]);
        if (!untouched_by_held)
        {
            failures += 1;
            printf("  exit helper: a look within a refusal's hold changed the file's mapping: %u and %u pages of 4 KB, then %u and %u (by huge pages: %llx, then %llx)\n",
                   held_pages[0][0], held_pages[0][1], held_pages[1][0], held_pages[1][1], (unsigned long long)held_huge[0], (unsigned long long)held_huge[1]);
        }
        for (uint32_t pass = 0; pass < 3; pass += 1)
        {
            LaneExitScan scan = {
                .size = sizeof(scan),
                .start = segment.begin,
                .end = segment.end,
                .vector = (uint64_t)(uintptr_t)found_regions,
                .vector_length = BUSTER_LANE_EXIT_REGIONS,
                .category_mask = BUSTER_LANE_EXIT_PAGE_PRESENT,
                .return_mask = BUSTER_LANE_EXIT_PAGE_PRESENT | BUSTER_LANE_EXIT_PAGE_HUGE,
            };
            scanned[pass] = syscall(SYS_ioctl, pagemap, BUSTER_LANE_EXIT_PAGEMAP_SCAN, &scan);
            if (scanned[pass] >= 0)
            {
                lane_exit_count(found_regions, (uint64_t)scanned[pass], segment, found_pages[pass], &found_huge[pass]);
            }
            if (pass == 0)
            {
                asked[0] = lane_exit_collapse_segment(pagemap, segment, 0) == 0;
            }
            else if (pass == 1)
            {
                asked[1] = lane_exit_collapse_placed(&placing) == 0;
            }
            // Read again: a range the kernel collapsed is mapped by the next fault.
            sum += mapping[0];
            sum += mapping[BUSTER_ARENA_HUGE_PAGE_BYTES + 3 * 16 * BUSTER_ARENA_PAGE_BYTES];
        }
        const bool scans = scanned[0] >= 0 && scanned[1] >= 0 && scanned[2] >= 0;
        const bool hot = scans && found_pages[0][0] >= BUSTER_LANE_EXIT_HOT_PAGES;
        const bool cold = scans && found_pages[0][1] < BUSTER_LANE_EXIT_HOT_PAGES;
        // Read back as written, whatever the pages are mapped by.
        const bool same = mapping[0] == 1 && mapping[BUSTER_ARENA_HUGE_PAGE_BYTES - 1] == (BUSTER_ARENA_HUGE_PAGE_BYTES / BUSTER_ARENA_PAGE_BYTES - 1) % 251 + 1 && sum != 0;
        // The first look leaves the second range as it was mapped, and where the kernel collapsed the first, a huge page
        // maps it since; the second range, asked for as placed code, likewise.
        const bool kept = !cold || (found_pages[1][1] == found_pages[0][1] && (found_huge[1] & 2) == 0);
        const bool mapped = !(asked[0] && hot) || (found_huge[1] & 1) != 0;
        const bool placed = !(asked[1] && cold) || (found_huge[2] & 2) != 0;
        // A look whose probe is in the first range asks for that range last, whatever is mapped of it: granted where a
        // huge page maps it already.
        const bool last = !(asked[0] && hot && (found_huge[2] & 1) != 0) || lane_exit_collapse_segment(pagemap, segment, segment.begin) == 0;
        // The probe's two questions, of pages of the second range that no read touched, while the kernel maps no more
        // around a read than its window: the kernel's answer, and the ticks of a read, the least of eight pages'.
        const char* untouched = (const char*)mapping + BUSTER_ARENA_HUGE_PAGE_BYTES + 300 * BUSTER_ARENA_PAGE_BYTES;
        const bool windowed = scans && cold && found_pages[0][1] <= 64;
        const bool huge_second = (found_huge[2] & 2) != 0;
        const bool answered = lane_exit_mapped(untouched);
        uint64_t ticks = UINT64_MAX;
        uint64_t first_ticks = 0;
        for (uint64_t read = 0; read < 8; read += 1)
        {
            const uint64_t took = lane_exit_touch(untouched + read * BUSTER_LANE_EXIT_WINDOW_BYTES);
            first_ticks = read == 0 ? took : first_ticks;
            ticks = took < ticks ? took : ticks;
        }
        // Where a huge page maps the range, no read faults; where none does, each read is of a window of its own, and
        // faults.
        const bool probed = !windowed || (answered == huge_second && (huge_second ? ticks < BUSTER_LANE_EXIT_FAULT_TICKS : ticks >= BUSTER_LANE_EXIT_FAULT_TICKS));
        // The file's last page, past its two ranges, which no huge page can map and nothing has read: its read faults,
        // whatever the kernel did with the ranges.
        const uint64_t fault_ticks = lane_exit_touch((const char*)mapping + 2 * BUSTER_ARENA_HUGE_PAGE_BYTES);
        const bool faulted = fault_ticks >= BUSTER_LANE_EXIT_FAULT_TICKS;
        if (!same || !kept || !mapped || !placed || !last || !probed || !faulted)
        {
            failures += 1;
            printf("  exit helper: the looks at a mapped file found %u and %u pages of 4 KB in its ranges, then %u and %u, then %u and %u (asked: %d %d, by huge pages: %llx %llx, "
                   "the last range granted: %d, an untouched page mapped: %d, its reads' least ticks %llu, a faulting read's %llu, bytes the same: %d)\n",
                   found_pages[0][0], found_pages[0][1], found_pages[1][0], found_pages[1][1], found_pages[2][0], found_pages[2][1], asked[0], asked[1],
                   (unsigned long long)found_huge[1], (unsigned long long)found_huge[2], last, answered, (unsigned long long)ticks, (unsigned long long)fault_ticks, same);
        }
        printf("  exit helper: a file's range of %u pages in %s: %s; an untouched page: %s, read in %llu ticks at first and %llu at least; a read that faults: %llu ticks\n",
               found_pages[0][0], oracle_temporary_directory(),
               !scans ? "the kernel has no PAGEMAP_SCAN" : !hot ? "too few to ask for" : asked[0] ? "collapsed, and mapped by a huge page since" : "the kernel refused to collapse it",
               answered ? "mapped" : "not mapped", (unsigned long long)first_ticks, (unsigned long long)ticks, (unsigned long long)fault_ticks);
    }
    else
    {
        failures += 1;
        printf("  exit helper: a file couldn't be written and mapped in %s, or /proc/self/pagemap opened\n", oracle_temporary_directory());
    }
    if (pagemap != -1)
    {
        close(pagemap);
    }
    if (reserved != MAP_FAILED)
    {
        munmap(reserved, bytes + BUSTER_ARENA_HUGE_PAGE_BYTES);
    }
    if (file != -1)
    {
        unlink(path);
    }
    return failures;
}

// The exit helper's memory of a refusal for want of memory (#4388): the refusals' file's name for the least, a middle
// and the greatest user number (lane_exit_refusal_path); a file that doesn't exist, which holds no look off; one noted
// (lane_exit_refusal_note), which holds the looks off from its change to BUSTER_LANE_EXIT_REFUSAL_SECONDS later and
// not after, nor before it (a clock set back); a note of a file changed long ago, which it changes to now; and a note
// through a link, which changes nothing (lane_exit_refusal_recent).
static uint64_t lane_test_exit_refusals(void)
{
    uint64_t failures = 0;
    char named[3][BUSTER_LANE_EXIT_REFUSALS_BYTES];
    lane_exit_refusal_path(named[0], 0);
    lane_exit_refusal_path(named[1], 1000);
    lane_exit_refusal_path(named[2], UINT32_MAX);
    if (strcmp(named[0], BUSTER_LANE_EXIT_REFUSALS "0") != 0 || strcmp(named[1], BUSTER_LANE_EXIT_REFUSALS "1000") != 0 ||
        strcmp(named[2], BUSTER_LANE_EXIT_REFUSALS "4294967295") != 0)
    {
        failures += 1;
        printf("  exit helper: the refusals' files were named %s, %s and %s\n", named[0], named[1], named[2]);
    }
    char path[PATH_MAX];
    char target[PATH_MAX];
    char link[PATH_MAX];
    snprintf(path, sizeof(path), "%s/buster-test-lanes-refusals-%d", oracle_temporary_directory(), (int)getpid());
    snprintf(target, sizeof(target), "%s.target", path);
    snprintf(link, sizeof(link), "%s.link", path);
    unlink(path);
    unlink(target);
    unlink(link);
    const int64_t now = (int64_t)time(0);
    const bool none = !lane_exit_refusal_recent(path, now) && lane_test_changed(path) == -1;
    lane_exit_refusal_note(path);
    const int64_t noted = lane_test_changed(path);
    const bool held = noted >= now && lane_exit_refusal_recent(path, noted) && lane_exit_refusal_recent(path, noted + BUSTER_LANE_EXIT_REFUSAL_SECONDS - 1);
    const bool ended = !lane_exit_refusal_recent(path, noted + BUSTER_LANE_EXIT_REFUSAL_SECONDS) && !lane_exit_refusal_recent(path, noted - 1);
    // A file changed an hour ago holds nothing off, and a note changes it to now.
    const struct timespec old[2] = {
        { .tv_sec = now - 3600 },
        { .tv_sec = now - 3600 },
    };
    const bool aged = utimensat(AT_FDCWD, path, old, 0) == 0 && !lane_exit_refusal_recent(path, now);
    lane_exit_refusal_note(path);
    const bool renewed = aged && lane_test_changed(path) >= now && lane_exit_refusal_recent(path, lane_test_changed(path));
    // A link in the file's place: the note neither follows it nor replaces it.
    const int made = open(target, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    if (made >= 0)
    {
        close(made);
    }
    const bool linked = made >= 0 && utimensat(AT_FDCWD, target, old, 0) == 0 && symlink(target, link) == 0;
    lane_exit_refusal_note(link);
    struct stat status;
    const bool unfollowed = linked && lane_test_changed(target) == now - 3600 && lstat(link, &status) == 0 && S_ISLNK(status.st_mode);
    if (!none || !held || !ended || !renewed || !unfollowed)
    {
        failures += 1;
        printf("  exit helper: a refusal's note in %s held the looks off wrongly (none %d, held %d, ended %d, renewed %d, through a link %d)\n", oracle_temporary_directory(), none,
               held, ended, renewed, unfollowed);
    }
    unlink(path);
    unlink(target);
    unlink(link);
    return failures;
}

// Thread counts (lane_test_thread_count): stat texts' flags, read past commands with spaces and parentheses, and refused
// where a text stops short of them; this thread, read as live; and BUSTER_LANE_TEST_JOINS threads started and joined,
// each followed by a count that must be the one before them all. On a 4-CPU cloud VM, a count that listed every thread
// of /proc/self/task took the joined thread for a live one in about 1% of counts.
static uint64_t lane_test_thread_counts(void)
{
    static const struct
    {
        const char* text;
        bool read;
        uint64_t flags;
    } stats[] = {
        { "1234 (compiler) S 1 1234 1234 34816 1234 4194560 113 0 0 0", true, 4194560 },
        { "77 (a) b (c)) R 1 2 3 0 -1 4194372 5", true, 4194372 },
        { "5 () D 0 0 0 0 -1 4 0", true, 4 },
        { "9 (x) S 1 2 3 4 5 ", false, 0 },
        { "9 (x) S 1 2 3 4 5", false, 0 },
        { "9 x S 1 2 3 4 5 6 7", false, 0 },
        { "", false, 0 },
    };
    uint64_t failures = 0;
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(stats); i += 1)
    {
        uint64_t flags = UINT64_MAX;
        const bool read = lane_test_stat_flags(stats[i].text, strlen(stats[i].text), &flags);
        failures += read != stats[i].read || (read && flags != stats[i].flags) ? 1 : 0;
    }
    char name[32];
    snprintf(name, sizeof(name), "%ld", (long)syscall(SYS_gettid));
    failures += lane_test_task_exiting(name) ? 1 : 0;
    // ThreadSanitizer starts a thread of its own with the process's first other thread: one started and joined first
    // leaves the detector's running before the count the others are compared with, which is taken just after a join.
    pthread_t first;
    if (pthread_create(&first, 0, lane_test_nothing, 0) == 0)
    {
        pthread_join(first, 0);
    }
    const uint32_t before = lane_test_thread_count();
    failures += before == UINT32_MAX ? 1 : 0;
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < BUSTER_LANE_TEST_JOINS; i += 1)
    {
        pthread_t thread;
        const bool created = pthread_create(&thread, 0, lane_test_nothing, 0) == 0;
        if (created)
        {
            pthread_join(thread, 0);
        }
        wrong += !created || lane_test_thread_count() != before ? 1 : 0;
    }
    failures += wrong;
    printf("thread counts: %u stat texts, this thread live, %u threads each counted after its join, %lu wrong\n", (unsigned)BUSTER_ARRAY_LENGTH(stats),
           BUSTER_LANE_TEST_JOINS, (unsigned long)failures);
    return failures;
}

// lane_test_thread_count leaves out a thread that has begun to exit, as every thread a join has returned for has. The
// retries, bounded apart from the operation watchdog, leave room for a thread that ends without a join.
static bool lane_test_threads_stopped(uint32_t expected)
{
    uint32_t count = lane_test_thread_count();
    for (uint32_t attempt = 0; count != expected && count != UINT32_MAX && attempt < 100; attempt += 1)
    {
        lane_test_stall(BUSTER_LANE_TEST_SHORT_STALL_NANOSECONDS);
        count = lane_test_thread_count();
    }
    return count == expected;
}

static uint64_t lane_test_team_operation(LaneTeamTest* test, uint32_t lanes, uint64_t round, const uint32_t* cpus)
{
    test->lanes = lanes;
    test->round = round;
    test->cpus = cpus;
    memset(test->called, 0, sizeof(test->called));
    memset(test->observed, 0, sizeof(test->observed));
    memset(test->outputs, 0, sizeof(test->outputs));
    memset(test->failures, 0, sizeof(test->failures));
    memset(test->parts, 0, sizeof(test->parts));
    for (uint32_t i = 0; i < BUSTER_LANE_TEST_MAX_LANES; i += 1)
    {
        test->inputs[i] = lane_test_value(round, i);
    }
    const Lane previous = thread_context.lane;
    const uint64_t previous_taken = thread_context.taken;
    thread_context.taken = 47;
    const bool ran = lane_run(lanes, lane_test_team_main, test, cpus);
    uint64_t failures = ran ? 0 : 1;
    failures += thread_context.lane.index != previous.index || thread_context.lane.count != previous.count || thread_context.lane.group != previous.group ? 1 : 0;
    failures += thread_context.taken != 47 ? 1 : 0;
    thread_context.taken = previous_taken;
    for (uint32_t i = 0; i < BUSTER_LANE_TEST_MAX_LANES; i += 1)
    {
        const bool active = i < lanes;
        failures += test->called[i] != (active ? 1u : 0u) ? 1 : 0;
        failures += test->failures[i];
        if (active)
        {
            failures += test->outputs[i] != ~test->inputs[i] || test->observed[i] == 0 ? 1 : 0;
            failures += test->identities[i] != 0 && test->identities[i] != test->observed[i] ? 1 : 0;
            test->identities[i] = test->observed[i];
            for (uint32_t earlier = 0; earlier < i; earlier += 1)
            {
                failures += test->observed[i] == test->observed[earlier] ? 1 : 0;
            }
        }
    }
    failures += test->forbidden_calls != 0 || test->invalid_indices != 0 ? 1 : 0;
    return failures;
}

// Pinning failure is startup failure too: the caller's mask and the number of live threads must both be restored.
// With a valid mask, both the calling lane and its workers are pinned only for their specified lifetime.
static uint64_t lane_test_team_affinity(LaneTeam* team, uint32_t threads_before)
{
    uint64_t before[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    uint64_t after[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool saved = syscall(SYS_sched_getaffinity, 0, sizeof(before), before) > 0;
    uint64_t failures = saved ? 0 : 1;
    if (saved)
    {
        const uint32_t invalid = BUSTER_LANE_CPU_MASK_WORDS * 64;
        uint32_t valid = 0;
        while (valid < invalid && (before[valid / 64] & (1ull << (valid % 64))) == 0)
        {
            valid += 1;
        }
        const uint32_t bad_caller[] = { invalid };
        const bool caller_started = lane_team_start(team, 1, bad_caller);
        failures += caller_started ? 1 : 0;
        lane_team_stop(team);
        const uint32_t bad_worker[] = { valid, invalid };
        const bool worker_started = lane_team_start(team, 2, bad_worker);
        failures += worker_started ? 1 : 0;
        lane_team_stop(team);
        failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
        bool restored = syscall(SYS_sched_getaffinity, 0, sizeof(after), after) > 0 && memcmp(before, after, sizeof(before)) == 0;
        failures += restored ? 0 : 1;

        // Use one allowed CPU for both lanes, so the test also works in a one-CPU affinity set.
        const uint32_t cpus[] = { valid, valid };
        const bool started = lane_team_start(team, 2, cpus);
        failures += started ? 0 : 1;
        if (started)
        {
            LaneTeamTest test = {
                .caller = (pid_t)syscall(SYS_gettid),
            };
            failures += lane_run(1, lane_test_team_forbidden, &test, 0) ? 1 : 0;
            failures += lane_run(1, lane_test_team_forbidden, &test, bad_caller) ? 1 : 0;
            failures += lane_test_team_operation(&test, 2, BUSTER_LANE_TEST_TEAM_ROUNDS + 1, cpus);
            failures += lane_test_team_operation(&test, 1, BUSTER_LANE_TEST_TEAM_ROUNDS + 2, cpus);
            failures += lane_test_team_operation(&test, 2, BUSTER_LANE_TEST_TEAM_ROUNDS + 3, cpus);
            failures += test.forbidden_calls != 0 ? 1 : 0;
            memset(after, 0, sizeof(after));
            restored = syscall(SYS_sched_getaffinity, 0, sizeof(after), after) > 0 && memcmp(before, after, sizeof(before)) == 0;
            failures += restored ? 0 : 1;
        }
        lane_team_stop(team);
        failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
        memset(after, 0, sizeof(after));
        restored = syscall(SYS_sched_getaffinity, 0, sizeof(after), after) > 0 && memcmp(before, after, sizeof(before)) == 0;
        failures += restored ? 0 : 1;
    }
    return failures;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// A team that keeps its workers' scratch arenas (lane_team_keep_scratch, #501): across operations of changing lane
// counts each worker finds the arenas of its last operation, emptied (lane_test_team_main), and once the team has
// stopped, the arenas are unmapped: mincore refuses each one's first page.
static uint64_t lane_test_team_keep(uint32_t threads_before)
{
    static const uint32_t counts[] = { 8, 2, 8, 1, 3, 8 };
    LaneTeam team = { 0 };
    LaneTeamTest test = {
        .caller = (pid_t)syscall(SYS_gettid),
        .keep = true,
    };
    const bool started = lane_team_start(&team, BUSTER_LANE_TEST_MAX_LANES, 0);
    uint64_t failures = started ? 0 : 1;
    if (started)
    {
        lane_team_keep_scratch(&team);
        for (uint32_t round = 0; round < BUSTER_ARRAY_LENGTH(counts); round += 1)
        {
            failures += lane_test_team_operation(&test, counts[round], BUSTER_LANE_TEST_TEAM_ROUNDS + 4 + round, 0);
        }
    }
    lane_team_stop(&team);
    failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
    for (uint32_t index = 1; index < BUSTER_LANE_TEST_MAX_LANES; index += 1)
    {
        for (uint32_t i = 0; i < BUSTER_SCRATCH_ARENA_COUNT; i += 1)
        {
            unsigned char vector = 0;
            const uint8_t* base = test.scratch_bases[index][i];
            failures += base == 0 || mincore((void*)base, BUSTER_ARENA_PAGE_BYTES, &vector) == 0 || errno != ENOMEM ? 1 : 0;
        }
    }
    return failures;
}

static uint64_t lane_test_teams(void)
{
    lane_test_watch(BUSTER_ARRAY_LENGTH(lane_test_check_names), BUSTER_LANE_TEST_MAX_LANES, false);
    alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
#if __has_feature(thread_sanitizer)
    // ThreadSanitizer starts a thread of its own with the process's first other thread, which the counts below would
    // take for a lane's: one started and joined first leaves the detector's running before them.
    pthread_t first;
    if (pthread_create(&first, 0, lane_test_nothing, 0) == 0)
    {
        pthread_join(first, 0);
    }
#endif
    const uint32_t threads_before = lane_test_thread_count();
    const Lane previous = thread_context.lane;
    Scratch retained = scratch_begin(0);
    uint64_t* retained_value = BUSTER_ARENA_PUSH_ARRAY(retained.arena, uint64_t, 1);
    uint64_t failures = retained_value == 0 || threads_before == UINT32_MAX ? 1 : 0;
    if (retained_value != 0)
    {
        *retained_value = BUSTER_LANE_TEST_GOLDEN_RATIO;
    }
    LaneTeam team = { 0 };
    LaneTeamTest test = {
        .caller = (pid_t)syscall(SYS_gettid),
    };
    const bool zero_started = lane_team_start(&team, 0, 0);
    failures += zero_started ? 1 : 0;
    lane_team_stop(&team);
    const bool oversized_started = lane_team_start(&team, BUSTER_LANE_MAX_COUNT + 1, 0);
    failures += oversized_started ? 1 : 0;
    lane_team_stop(&team);
    const bool single_started = lane_team_start(&team, 1, 0);
    failures += single_started ? 0 : 1;
    if (single_started)
    {
        failures += lane_test_thread_count() != threads_before ? 1 : 0;
        failures += lane_test_team_operation(&test, 1, 0, 0);
        failures += lane_test_team_operation(&test, 1, 1, 0);
    }
    lane_team_stop(&team);
    failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
    const bool started = lane_team_start(&team, BUSTER_LANE_TEST_MAX_LANES, 0);
    failures += started ? 0 : 1;
    if (started)
    {
        failures += lane_test_thread_count() != threads_before + BUSTER_LANE_TEST_MAX_LANES - 1 ? 1 : 0;
        LaneTeam second = { 0 };
        const bool second_started = lane_team_start(&second, 1, 0);
        failures += second_started ? 1 : 0;
        lane_team_stop(&second);
        failures += lane_run(0, lane_test_team_forbidden, &test, 0) ? 1 : 0;
        failures += lane_run(BUSTER_LANE_TEST_MAX_LANES + 1, lane_test_team_forbidden, &test, 0) ? 1 : 0;
        failures += lane_run(1, 0, &test, 0) ? 1 : 0;
        const uint32_t cpus[BUSTER_LANE_TEST_MAX_LANES] = { 0 };
        failures += lane_run(1, lane_test_team_forbidden, &test, cpus) ? 1 : 0;
        static const uint32_t first_counts[] = { 1, 8, 2, 8 };
        for (uint64_t round = 0; round < BUSTER_LANE_TEST_TEAM_ROUNDS; round += 1)
        {
            const uint32_t lanes = round < BUSTER_ARRAY_LENGTH(first_counts) ? first_counts[round] : lane_test_counts[(round * 7) % BUSTER_ARRAY_LENGTH(lane_test_counts)];
            failures += lane_test_team_operation(&test, lanes, round, 0);
            failures += retained_value == 0 || *retained_value != BUSTER_LANE_TEST_GOLDEN_RATIO ? 1 : 0;
            if (round % 64 == 31)
            {
                lane_test_stall(BUSTER_LANE_TEST_STALL_NANOSECONDS);
            }
        }
        // Only the calling thread survives fork. The child must refuse the inherited team and forget it on stop,
        // without waiting for any of the parent's worker identities.
        fflush(stdout);
        const pid_t child = fork();
        if (child == 0)
        {
            alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
            const bool ran = lane_run(1, lane_test_team_forbidden, &test, 0);
            lane_team_stop(&team);
            _exit(ran || test.forbidden_calls != 0 ? 1 : 0);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child;
        failures += waited && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
        failures += lane_test_team_operation(&test, BUSTER_LANE_TEST_MAX_LANES, BUSTER_LANE_TEST_TEAM_ROUNDS, 0);
    }
    lane_team_stop(&team);
    lane_team_stop(&team);
    failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
    failures += lane_test_team_affinity(&team, threads_before);
    failures += lane_test_team_keep(threads_before);
    failures += thread_context.lane.index != previous.index || thread_context.lane.count != previous.count || thread_context.lane.group != previous.group ? 1 : 0;
    failures += retained_value == 0 || *retained_value != BUSTER_LANE_TEST_GOLDEN_RATIO ? 1 : 0;
    failures += test.forbidden_calls != 0 || test.invalid_indices != 0 ? 1 : 0;
    scratch_end(retained);
    failures += lane_test_unwatch() ? 0 : 1;
    printf("teams: %u operations with changing lane counts, %lu wrong\n", BUSTER_LANE_TEST_TEAM_ROUNDS + 12, (unsigned long)failures);
    return failures;
}

// The parts a session check's narrowed lanes take.
#define BUSTER_LANE_TEST_SESSION_PARTS 29
#endif
// /proc/cpuinfo's cores (#905), an oracle of lane_cores' that doesn't read sysfs' sibling lists, for this file's tests
// and the drivers' (test-check-lanes, test-foreign, test-parallel). A line's key is what comes before its colon, but
// blanks, and only the processor, physical id and core id lines' values are read (#933's review: the flags line's
// digits, read as one number, overflowed a signed one): each value is one decimal below UINT32_MAX, between blanks, so
// that no package and core pack into the sentinel, UINT64_MAX. Whether `line` (`length` bytes) is `key`'s.
static bool lane_test_cpuinfo_key(const char* line, size_t length, const char* key)
{
    const size_t key_length = strlen(key);
    const char* colon = memchr(line, ':', length);
    bool matches = colon != 0 && (size_t)(colon - line) >= key_length && memcmp(line, key, key_length) == 0;
    for (const char* c = line + key_length; matches && c < colon; c += 1)
    {
        matches = *c == ' ' || *c == '\t';
    }
    return matches;
}

// The value of a line (`length` bytes) that lane_test_cpuinfo_key matched, or -1 where it isn't one decimal below
// UINT32_MAX between blanks; the conversion stops before its value could pass the bound.
static int64_t lane_test_cpuinfo_value(const char* line, size_t length)
{
    const char* end = line + length;
    const char* colon = memchr(line, ':', length);
    const char* c = colon != 0 ? colon + 1 : end;
    while (c < end && (*c == ' ' || *c == '\t'))
    {
        c += 1;
    }
    uint64_t value = 0;
    bool valid = c < end && *c >= '0' && *c <= '9';
    while (valid && c < end && *c >= '0' && *c <= '9')
    {
        const uint64_t digit = (uint64_t)(*c - '0');
        valid = value <= (UINT32_MAX - 1 - digit) / 10;
        value = valid ? value * 10 + digit : value;
        c += 1;
    }
    while (c < end && (*c == ' ' || *c == '\t' || *c == '\n'))
    {
        c += 1;
    }
    return valid && c == end ? (int64_t)value : -1;
}

// lane_test_cpuinfo's reading of `file` (null for none): each processor's physical id and core id as one number,
// package << 32 | core, in `cores` (BUSTER_LANE_CPU_MASK_WORDS * 64 entries, UINT64_MAX for a processor it doesn't list
// with both). A processor line starts a processor and forgets the package, and a line of one of the three keys whose
// value doesn't read leaves its field unknown. Returns how many processors it lists with both.
static uint32_t lane_test_cpuinfo_read(FILE* file, uint64_t* cores)
{
    const uint32_t room = BUSTER_LANE_CPU_MASK_WORDS * 64;
    for (uint32_t cpu = 0; cpu < room; cpu += 1)
    {
        cores[cpu] = UINT64_MAX;
    }
    char* line = 0;
    size_t size = 0;
    int64_t processor = -1;
    int64_t package = -1;
    uint32_t listed = 0;
    ssize_t length = file != 0 ? getline(&line, &size, file) : -1;
    while (length > 0)
    {
        const bool processor_line = lane_test_cpuinfo_key(line, (size_t)length, "processor");
        const bool package_line = lane_test_cpuinfo_key(line, (size_t)length, "physical id");
        const bool core_line = lane_test_cpuinfo_key(line, (size_t)length, "core id");
        const int64_t value = processor_line || package_line || core_line ? lane_test_cpuinfo_value(line, (size_t)length) : -1;
        processor = processor_line ? value : processor;
        package = processor_line ? -1 : package_line ? value : package;
        if (core_line && processor >= 0 && processor < room && package >= 0 && value >= 0 && cores[processor] == UINT64_MAX)
        {
            cores[processor] = (uint64_t)package << 32 | (uint64_t)value;
            listed += 1;
        }
        length = getline(&line, &size, file);
    }
    free(line);
    return listed;
}

// /proc/cpuinfo's cores, by lane_test_cpuinfo_read.
static uint32_t lane_test_cpuinfo(uint64_t* cores)
{
    FILE* file = fopen("/proc/cpuinfo", "r");
    const uint32_t listed = lane_test_cpuinfo_read(file, cores);
    if (file != 0)
    {
        fclose(file);
    }
    return listed;
}

// The distinct cores of the CPUs in `mask` (BUSTER_LANE_CPU_MASK_WORDS words) by lane_test_cpuinfo's `cores`, and in
// *unlisted how many of those CPUs it doesn't list, for which it is no oracle.
static uint32_t lane_test_cpuinfo_cores(const uint64_t* cores, const uint64_t* mask, uint32_t* unlisted)
{
    uint32_t distinct = 0;
    *unlisted = 0;
    for (uint32_t cpu = 0; cpu < BUSTER_LANE_CPU_MASK_WORDS * 64; cpu += 1)
    {
        if (((mask[cpu / 64] >> (cpu % 64)) & 1) != 0)
        {
            bool seen = false;
            for (uint32_t earlier = 0; earlier < cpu; earlier += 1)
            {
                seen = seen || (((mask[earlier / 64] >> (earlier % 64)) & 1) != 0 && cores[earlier] == cores[cpu]);
            }
            distinct += cores[cpu] != UINT64_MAX && !seen ? 1 : 0;
            *unlisted += cores[cpu] == UINT64_MAX ? 1 : 0;
        }
    }
    return distinct;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
_Static_assert(BUSTER_LANE_CPU_MASK_WORDS * 64 == 1024, "lane_test_cpuinfo_controls' texts name the room's last processor and the next");
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// lane_test_cpuinfo_read on texts of /proc/cpuinfo's shape, read through fmemopen (#933's review). First four
// processors' blocks of every line a Zen 5's has, each flags line 1,024 names with digits: two packages, processors 0
// and 2 one core's siblings. Then texts of one processor each, which must give it its entry or none:
//   - blanks around the colon and none, a last line without its newline, and leading zeros;
//   - the room's last processor and the next, and the largest package and core and the next of each;
//   - numbers past 64 bits, and values that aren't one decimal (a sign, letters, a fraction, two numbers, none);
//   - keys that only start like the three, or that start with them, and a line without a colon;
//   - a processor line that doesn't read, which mustn't leave its core to the processor before;
//   - a processor without a package, a core before any processor, and a processor listed twice.
static uint64_t lane_test_cpuinfo_controls(void)
{
    uint64_t failures = 0;
    uint64_t* cores = malloc(BUSTER_LANE_CPU_MASK_WORDS * 64 * sizeof(uint64_t));
    char* text = 0;
    size_t text_length = 0;
    FILE* stream = cores != 0 ? open_memstream(&text, &text_length) : 0;
    static const char* const names[] = { "fpu", "sse4_1", "sse4_2", "x2apic", "3dnowprefetch", "avx2", "avx512f", "avx512dq",
                                          "avx512_bf16", "avx512_vp2intersect", "avx_vnni", "f16c", "x86_64", "v_vmsave_vmload", "perfctr_core", "cpb" };
    static const uint32_t packages[] = { 0, 0, 0, 1 };
    static const uint32_t core_ids[] = { 0, 1, 0, 0 };
    for (uint32_t processor = 0; stream != 0 && processor < BUSTER_ARRAY_LENGTH(packages); processor += 1)
    {
        fprintf(stream, "processor\t: %u\nvendor_id\t: AuthenticAMD\ncpu family\t: 26\nmodel\t\t: 68\nmodel name\t: AMD Ryzen 7 9700X 8-Core Processor\n", processor);
        fprintf(stream, "stepping\t: 0\nmicrocode\t: 0xb404023\ncpu MHz\t\t: 4950.000\ncache size\t: 1024 KB\nphysical id\t: %u\nsiblings\t: 16\n", packages[processor]);
        fprintf(stream, "core id\t\t: %u\ncpu cores\t: 8\napicid\t\t: 15\ninitial apicid\t: 15\nfpu\t\t: yes\ncpuid level\t: 16\nflags\t\t:", core_ids[processor]);
        for (uint32_t i = 0; i < 64 * BUSTER_ARRAY_LENGTH(names); i += 1)
        {
            fprintf(stream, " %s", names[i % BUSTER_ARRAY_LENGTH(names)]);
        }
        fprintf(stream, "\nbugs\t\t: sysret_ss_attrs spectre_v1 spectre_v2 spec_store_bypass srso\nbogomips\t: 7586.11\nTLB size\t: 3072 4K pages\n");
        fprintf(stream, "clflush size\t: 64\naddress sizes\t: 48 bits physical, 48 bits virtual\npower management: ts ttp tm hwpstate cpb eff_freq_ro [13] [14]\n\n");
    }
    const bool written = stream != 0 && fclose(stream) == 0;
    FILE* blocks = written ? fmemopen(text, text_length, "r") : 0;
    const uint32_t blocks_listed = blocks != 0 ? lane_test_cpuinfo_read(blocks, cores) : 0;
    const uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0x1f };
    uint32_t unlisted = 0;
    const uint32_t distinct = blocks != 0 ? lane_test_cpuinfo_cores(cores, mask, &unlisted) : 0;
    failures += blocks != 0 && blocks_listed == 4 && cores[0] == 0 && cores[1] == 1 && cores[2] == 0 && cores[3] == UINT64_C(1) << 32 && cores[4] == UINT64_MAX ? 0 : 1;
    failures += blocks != 0 && distinct == 3 && unlisted == 1 ? 0 : 1;
    if (blocks != 0)
    {
        fclose(blocks);
    }
    free(text);
    typedef struct LaneTestCpuinfo LaneTestCpuinfo;
    struct LaneTestCpuinfo
    {
        const char* text;
        // The processor the text names, the entry it must get (UINT64_MAX for none) and the processors it lists.
        uint32_t processor;
        uint64_t entry;
        uint32_t listed;
    };
    static const LaneTestCpuinfo cases[] = {
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 2\n", 3, UINT64_C(1) << 32 | 2, 1 },
        { "processor: 3\nphysical id:1\t\ncore id   :  2 \n", 3, UINT64_C(1) << 32 | 2, 1 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 2", 3, UINT64_C(1) << 32 | 2, 1 },
        { "processor\t: 003\nphysical id\t: 01\ncore id\t\t: 0002\n", 3, UINT64_C(1) << 32 | 2, 1 },
        { "processor\t: 1023\nphysical id\t: 4294967294\ncore id\t\t: 4294967294\n", 1023, UINT64_C(0xfffffffefffffffe), 1 },
        { "processor\t: 1024\nphysical id\t: 0\ncore id\t\t: 0\n", 0, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 4294967295\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 4294967295\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 18446744073709551616\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 999999999999999999999999999999999999\n", 3, UINT64_MAX, 0 },
        { "processor\t: 99999999999999999999\nphysical id\t: 1\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: -2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: +2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 2x\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 0x2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: one\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3.5\nphysical id\t: 1\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 2 3\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t:\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: \n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore idx\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncpu core id\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\n core id\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\nCore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore  id\t: 2\n", 3, UINT64_MAX, 0 },
        { "processors\t: 3\nphysical id\t: 1\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical ids\t: 1\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t 3\nphysical id\t: 1\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\nprocessor\t: x\ncore id\t\t: 2\n", 3, UINT64_MAX, 0 },
        { "processor\t: 2\nphysical id\t: 1\ncore id\t\t: 0\nprocessor\t: 3\ncore id\t\t: 2\n", 2, UINT64_C(1) << 32, 1 },
        { "core id\t\t: 2\nprocessor\t: 3\nphysical id\t: 1\n", 3, UINT64_MAX, 0 },
        { "processor\t: 3\nphysical id\t: 1\ncore id\t\t: 2\nprocessor\t: 3\nphysical id\t: 0\ncore id\t\t: 0\n", 3, UINT64_C(1) << 32 | 2, 1 },
    };
    for (uint32_t i = 0; cores != 0 && i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        char buffer[256];
        const size_t length = strlen(cases[i].text);
        memcpy(buffer, cases[i].text, length);
        FILE* file = fmemopen(buffer, length, "r");
        const uint32_t listed = file != 0 ? lane_test_cpuinfo_read(file, cores) : UINT32_MAX;
        bool right = listed == cases[i].listed;
        for (uint32_t cpu = 0; cpu < BUSTER_LANE_CPU_MASK_WORDS * 64; cpu += 1)
        {
            right = right && cores[cpu] == (cpu == cases[i].processor ? cases[i].entry : UINT64_MAX);
        }
        if (!right)
        {
            fprintf(stderr, "cpuinfo: text %u read wrong (it listed %u)\n", i, listed);
        }
        failures += right ? 0 : 1;
        if (file != 0)
        {
            fclose(file);
        }
    }
    failures += cores != 0 ? 0 : 1;
    free(cores);
    printf("cpuinfo: four processors with 1,024 flags each and %u texts of one, %lu wrong\n", (uint32_t)BUSTER_ARRAY_LENGTH(cases), (unsigned long)failures);
    return failures;
}
#endif
// The cores of the CPUs this process may run on by /proc/cpuinfo (lane_test_cpuinfo), or 0 where it doesn't list every
// one of them.
static BUSTER_MAYBE_UNUSED uint32_t lane_test_process_cores(void)
{
    uint64_t* cores = malloc(BUSTER_LANE_CPU_MASK_WORDS * 64 * sizeof(uint64_t));
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool known = cores != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask) > 0;
    uint32_t unlisted = 0;
    const uint32_t distinct = known && lane_test_cpuinfo(cores) != 0 ? lane_test_cpuinfo_cores(cores, mask, &unlisted) : 0;
    free(cores);
    return unlisted == 0 ? distinct : 0;
}

// Among the CPUs this process may run on, by /proc/cpuinfo (lane_test_cpuinfo), which must list each: a core's two
// siblings, into `siblings`, and the first of them with a CPU of another core, into `apart` (BUSTER_LANE_CPU_MASK_WORDS
// words each). Returns whether it found both.
static BUSTER_MAYBE_UNUSED bool lane_test_sibling_masks(uint64_t* siblings, uint64_t* apart)
{
    uint64_t* ids = malloc(BUSTER_LANE_CPU_MASK_WORDS * 64 * sizeof(uint64_t));
    uint64_t allowed[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool known = ids != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(allowed), allowed) > 0 && lane_test_cpuinfo(ids) != 0;
    uint32_t unlisted = 0;
    const bool listed = known && lane_test_cpuinfo_cores(ids, allowed, &unlisted) != 0 && unlisted == 0;
    uint32_t first = UINT32_MAX;
    uint32_t sibling = UINT32_MAX;
    uint32_t other = UINT32_MAX;
    for (uint32_t a = 0; listed && first == UINT32_MAX && a < BUSTER_LANE_CPU_MASK_WORDS * 64; a += 1)
    {
        for (uint32_t b = a + 1; ((allowed[a / 64] >> (a % 64)) & 1) != 0 && first == UINT32_MAX && b < BUSTER_LANE_CPU_MASK_WORDS * 64; b += 1)
        {
            const bool both = ((allowed[b / 64] >> (b % 64)) & 1) != 0 && ids[a] == ids[b];
            first = both ? a : first;
            sibling = both ? b : sibling;
        }
    }
    for (uint32_t c = 0; first != UINT32_MAX && other == UINT32_MAX && c < BUSTER_LANE_CPU_MASK_WORDS * 64; c += 1)
    {
        other = ((allowed[c / 64] >> (c % 64)) & 1) != 0 && ids[c] != ids[first] ? c : other;
    }
    const bool found = first != UINT32_MAX && other != UINT32_MAX;
    memset(siblings, 0, BUSTER_LANE_CPU_MASK_WORDS * sizeof(uint64_t));
    memset(apart, 0, BUSTER_LANE_CPU_MASK_WORDS * sizeof(uint64_t));
    if (found)
    {
        siblings[first / 64] |= UINT64_C(1) << (first % 64);
        siblings[sibling / 64] |= UINT64_C(1) << (sibling % 64);
        apart[first / 64] |= UINT64_C(1) << (first % 64);
        apart[other / 64] |= UINT64_C(1) << (other % 64);
    }
    free(ids);
    return found;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Writes CPU `cpu`'s sibling list, `length` bytes at `list`, in a test topology under `root`, where lane_cores reads it
// in sysfs (cpuN/topology/core_cpus_list). Returns whether it could.
static bool lane_test_topology_write(const char* root, uint32_t cpu, const char* list, uint64_t length)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/cpu%u", root, cpu);
    bool written = mkdir(path, 0700) == 0 || errno == EEXIST;
    snprintf(path, sizeof(path), "%s/cpu%u/topology", root, cpu);
    written = written && (mkdir(path, 0700) == 0 || errno == EEXIST);
    snprintf(path, sizeof(path), "%s/cpu%u/topology/core_cpus_list", root, cpu);
    const int fd = written ? open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
    written = fd >= 0 && write(fd, list, length) == (ssize_t)length;
    if (fd >= 0)
    {
        close(fd);
    }
    return written;
}

// Removes a test topology under `root`: its CPUs' lists and directories, below `cpus`, then the root.
static void lane_test_topology_remove(const char* root, uint32_t cpus)
{
    char path[PATH_MAX];
    for (uint32_t cpu = 0; cpu < cpus; cpu += 1)
    {
        snprintf(path, sizeof(path), "%s/cpu%u/topology/core_cpus_list", root, cpu);
        unlink(path);
        snprintf(path, sizeof(path), "%s/cpu%u/topology", root, cpu);
        rmdir(path);
        snprintf(path, sizeof(path), "%s/cpu%u", root, cpu);
        rmdir(path);
    }
    rmdir(root);
}

// A new directory for a test topology, under $TMPDIR (or /tmp), into `root`. Returns whether it could make it.
static bool lane_test_topology_root(char* root, uint64_t size)
{
    const char* temporary = oracle_temporary_directory();
    snprintf(root, size, "%s/buster-test-lanes-XXXXXX", temporary);
    return mkdtemp(root) != 0;
}

// A test topology under `root` of the CPUs in `allowed` (BUSTER_LANE_CPU_MASK_WORDS words): their siblings in groups of
// `size`, in order, or with `size` 0 all of them one core. Returns its cores, or 0 if it couldn't write it, and in *end
// the CPU past the last.
static uint32_t lane_test_topology_process(const char* root, const uint64_t* allowed, uint32_t size, uint32_t* end)
{
    uint32_t cpus[BUSTER_LANE_CPU_MASK_WORDS * 64];
    uint32_t count = 0;
    for (uint32_t cpu = 0; cpu < BUSTER_LANE_CPU_MASK_WORDS * 64; cpu += 1)
    {
        if (((allowed[cpu / 64] >> (cpu % 64)) & 1) != 0)
        {
            cpus[count] = cpu;
            count += 1;
        }
    }
    *end = count != 0 ? cpus[count - 1] + 1 : 0;
    bool written = count != 0;
    char list[128];
    for (uint32_t i = 0; written && i < count; i += 1)
    {
        int length = size == 0 ? snprintf(list, sizeof(list), "%u-%u", cpus[0], cpus[count - 1]) : 0;
        const uint32_t first = size != 0 ? i - i % size : 0;
        for (uint32_t sibling = first; size != 0 && sibling < first + size && sibling < count; sibling += 1)
        {
            length += snprintf(list + length, sizeof(list) - (uint64_t)length, sibling == first ? "%u" : ",%u", cpus[sibling]);
        }
        written = lane_test_topology_write(root, cpus[i], list, (uint64_t)length);
    }
    return written ? (size == 0 ? 1 : (count + size - 1) / size) : 0;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// lane_cores and lane_core_count (#905): see the file's comment.
static uint64_t lane_test_cores(void)
{
    uint64_t failures = 0;
    char root[PATH_MAX];
    bool made = lane_test_topology_root(root, sizeof(root));
    // The topology: SMT siblings n and n + 8 (as Linux numbers AMD's), adjacent pairs (as Intel's), single threads (as
    // efficient cores), CPUs without a list, lists that don't parse or leave their CPU out, one longer than the read's
    // buffer, one with a newline, one whose sibling's list doesn't parse and must be skipped, and siblings past a mask's
    // first words.
    char list[700];
    for (uint32_t cpu = 0; made && cpu < 48; cpu += 1)
    {
        const int length = cpu < 16 ? snprintf(list, sizeof(list), "%u,%u", cpu % 8, cpu % 8 + 8) :
                           cpu < 32 ? snprintf(list, sizeof(list), "%u-%u", cpu & ~1u, (cpu & ~1u) + 1) :
                                      snprintf(list, sizeof(list), "%u", cpu);
        made = lane_test_topology_write(root, cpu, list, (uint64_t)length);
    }
    typedef struct LaneTestCoresList LaneTestCoresList;
    struct LaneTestCoresList
    {
        uint32_t cpu;
        const char* list;
    };
    static const LaneTestCoresList lists[] = {
        { 50, "50-" },
        { 51, "x" },
        { 52, "" },
        { 53, "52-53,99999999999" },
        { 60, "61" },
        { 61, "60-61" },
        { 62, "63-62" },
        { 63, "62,63x" },
        { 64, "64,65\n" },
        { 65, "64-65\n" },
        { 70, "70,71" },
        { 71, "garbage" },
        { 81, "81" },
        { 130, "130,194" },
        { 194, "130,194" },
    };
    for (uint32_t i = 0; made && i < BUSTER_ARRAY_LENGTH(lists); i += 1)
    {
        made = lane_test_topology_write(root, lists[i].cpu, lists[i].list, strlen(lists[i].list));
    }
    uint64_t used = 0;
    while (used + 3 < 600)
    {
        memcpy(list + used, "80,", 3);
        used += 3;
    }
    memcpy(list + used, "80", 2);
    made = made && lane_test_topology_write(root, 80, list, used + 2);
    failures += made ? 0 : 1;
    typedef struct LaneTestCores LaneTestCores;
    struct LaneTestCores
    {
        uint64_t mask[4];
        uint32_t words;
        uint32_t expected;
    };
    static const LaneTestCores cases[] = {
        { { 0xffff }, 1, 8 },
        { { 0xf }, 1, 4 },
        { { 0x101 }, 1, 1 },
        { { 0x100 }, 1, 1 },
        { { 0x300 }, 1, 2 },
        { { 0xf0f }, 1, 4 },
        { { 0xffff0000 }, 1, 8 },
        { { UINT64_C(1) << 17 }, 1, 1 },
        { { UINT64_C(0xffffffffffff) }, 1, 32 },
        { { UINT64_C(3) << 48 }, 1, 2 },
        { { UINT64_C(7) << 50 }, 1, 3 },
        { { UINT64_C(3) << 52 }, 1, 2 },
        { { UINT64_C(1) << 53 }, 1, 1 },
        { { UINT64_C(3) << 60 }, 1, 2 },
        { { UINT64_C(3) << 62 }, 1, 2 },
        { { 0, 3 }, 2, 1 },
        { { 0, UINT64_C(3) << 6 }, 2, 1 },
        { { 0, UINT64_C(1) << 7 }, 2, 1 },
        { { 0, UINT64_C(3) << 16 }, 2, 2 },
        { { 0, 0, UINT64_C(1) << 2, UINT64_C(1) << 2 }, 4, 1 },
        { { 0, 0, UINT64_C(1) << 2 }, 3, 1 },
        { { 0 }, 4, 1 },
    };
    for (uint32_t i = 0; made && i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        const uint32_t cores = lane_cores(root, cases[i].mask, cases[i].words);
        if (cores != cases[i].expected)
        {
            printf("  cores: case %u counted %u cores, %u expected\n", i, cores, cases[i].expected);
            failures += 1;
        }
    }
    // Without a topology, each CPU is a core of its own.
    static const uint64_t four[1] = { 0xf };
    failures += lane_cores("/nonexistent-buster-topology", four, 1) == 4 ? 0 : 1;
    if (made)
    {
        lane_test_topology_remove(root, 195);
    }
    // This process's CPUs: sysfs' cores against /proc/cpuinfo's, which must list each of them; then a core's two siblings
    // alone, one core, and with a CPU of another core, two, where the process has them.
    const uint32_t expected = lane_test_process_cores();
    const uint32_t counted = lane_core_count();
    failures += expected != 0 && counted != expected ? 1 : 0;
    uint64_t allowed[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    uint64_t siblings[BUSTER_LANE_CPU_MASK_WORDS];
    uint64_t apart[BUSTER_LANE_CPU_MASK_WORDS];
    const bool paired = syscall(SYS_sched_getaffinity, 0, sizeof(allowed), allowed) > 0 && lane_test_sibling_masks(siblings, apart);
    if (paired)
    {
        failures += syscall(SYS_sched_setaffinity, 0, sizeof(siblings), siblings) == 0 && lane_core_count() == 1 ? 0 : 1;
        failures += syscall(SYS_sched_setaffinity, 0, sizeof(apart), apart) == 0 && lane_core_count() == 2 ? 0 : 1;
        failures += syscall(SYS_sched_setaffinity, 0, sizeof(allowed), allowed) == 0 ? 0 : 1;
    }
    const char* oracle = expected != 0 ? "/proc/cpuinfo's too" : "unchecked: /proc/cpuinfo doesn't list them";
    const char* restricted = paired ? "a core's two siblings and two cores' CPUs" : "no core with two of its CPUs";
    printf("cores: %u masks of a test topology, this process's %u cores (%s), %s, %lu wrong\n", (uint32_t)BUSTER_ARRAY_LENGTH(cases) + 1, counted, oracle,
           restricted, (unsigned long)failures);
    return failures;
}

// The CPUs this thread may run on, counted here from its affinity mask: an answer to lane_cpu_count's of its own, so
// that a group's answer is checked against a count that doesn't come from it.
static uint32_t lane_test_cpu_count(void)
{
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const long written = syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask);
    const uint32_t words = written > 0 ? (uint32_t)((uint64_t)written / 8) : 0;
    uint32_t result = 0;
    for (uint32_t word = 0; word < words && word < BUSTER_LANE_CPU_MASK_WORDS; word += 1)
    {
        for (uint32_t bit = 0; bit < 64; bit += 1)
        {
            result += (mask[word] & (UINT64_C(1) << bit)) != 0 ? 1u : 0u;
        }
    }
    return result != 0 ? result : 1;
}

static void lane_test_shared_fail(uint64_t* failures, bool condition, const char* what)
{
    *failures += condition ? 0 : 1;
    if (!condition)
    {
        printf("  shared CPUs: %s\n", what);
    }
}

// A group shares CPUs when it has more lanes than the process's and pins no CPU of its own (lane_group_shares_cpus), and
// each lane of such a group then sleeps at once rather than hold the CPU a lane that hasn't arrived needs: a wait in
// mwaitx, or the spin that takes its place in a build without it, would cost every sync a timeslice. Two lanes on one
// CPU, which this thread's mask is cut to here, share it, and lane 0 stalls before their sync: the lane that waited must
// have slept. Two lanes on the process's own CPUs, where it has more than one, share none.
static uint64_t lane_test_shared_cpus(void)
{
    uint64_t failures = 0;
    const uint32_t cpus = lane_test_cpu_count();
    lane_test_shared_fail(&failures, !lane_group_shares_cpus(0, false) && !lane_group_shares_cpus(1, false), "a group of one lane shares CPUs");
    lane_test_shared_fail(&failures, !lane_group_shares_cpus(cpus, false), "a group of the process's CPUs, and no more, shares them");
    lane_test_shared_fail(&failures, !lane_group_shares_cpus(cpus + 1, true) && !lane_group_shares_cpus(2, true), "a group pinned to CPUs shares them");
    if (cpus < BUSTER_LANE_MAX_COUNT)
    {
        lane_test_shared_fail(&failures, lane_group_shares_cpus(cpus + 1, false), "a group of more lanes than the process's CPUs doesn't share them");
    }
    uint64_t allowed[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    uint64_t one[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool saved = syscall(SYS_sched_getaffinity, 0, sizeof(allowed), allowed) > 0;
    uint32_t cpu = 0;
    while (saved && cpu < BUSTER_LANE_CPU_MASK_WORDS * 64 && (allowed[cpu / 64] & (UINT64_C(1) << (cpu % 64))) == 0)
    {
        cpu += 1;
    }
    if (cpu < BUSTER_LANE_CPU_MASK_WORDS * 64)
    {
        one[cpu / 64] = UINT64_C(1) << (cpu % 64);
    }
    const bool cut = saved && cpu < BUSTER_LANE_CPU_MASK_WORDS * 64 && syscall(SYS_sched_setaffinity, 0, sizeof(one), one) == 0;
    lane_test_shared_fail(&failures, cut, "this thread's CPUs couldn't be cut to one");
    if (cut)
    {
        LaneTest shared = { 0 };
        uint64_t sleeps = 0;
        failures += lane_test_run(&shared, LANE_TEST_SHARED, 2, &sleeps);
        lane_test_shared_fail(&failures, shared.shares[0] && shared.shares[1], "two lanes on one CPU didn't read their group as sharing it");
        // The lane that waited must have slept on its futex, in either build: with mwaitx, a wait in it would hold the
        // CPU the stalling lane needs until the timer, and without it the pause spin would.
        lane_test_shared_fail(&failures, sleeps != 0, "a lane that waited on a shared CPU didn't sleep");
    }
    const bool restored = cut && syscall(SYS_sched_setaffinity, 0, sizeof(allowed), allowed) == 0;
    lane_test_shared_fail(&failures, restored, "this thread's CPUs couldn't be restored");
    if (cpus > 1)
    {
        LaneTest apart = { 0 };
        uint64_t sleeps = 0;
        failures += lane_test_run(&apart, LANE_TEST_SHARED, 2, &sleeps);
        lane_test_shared_fail(&failures, !apart.shares[0] && !apart.shares[1], "two lanes on the process's CPUs read their group as sharing them");
    }
    printf("shared CPUs: %u CPUs, a group of one more than them, pinned and unpinned, a group of two cut to one CPU%s, %lu wrong\n", cpus,
           cpus > 1 ? " and of two on them" : "", (unsigned long)failures);
    return failures;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// What a session's lanes share (#905): the lanes it should run, what each lane saw and did, and the failures each
// counted.
typedef struct LaneSessionTest LaneSessionTest;
struct LaneSessionTest
{
    pid_t caller;
    uint32_t expected;
    // The lanes the session asks for (lane_session_asked).
    uint32_t asked;
    uint32_t calls[BUSTER_LANE_TEST_MAX_LANES];
    pid_t threads[BUSTER_LANE_TEST_MAX_LANES];
    uint64_t failures[BUSTER_LANE_TEST_MAX_LANES];
    // A flow of rounds (LaneFlow), lane 0's, which the others follow, and each lane's calls of each of its two kinds.
    LaneFlow flow;
    uint32_t round_calls[2][BUSTER_LANE_TEST_MAX_LANES];
    uint32_t parts[BUSTER_LANE_TEST_SESSION_PARTS];
    uint32_t forbidden_calls;
    // Whether lane 0 forks a child in the flow.
    bool forks;
    // Whether the lanes of a narrowed group or a round must read their group as sharing the CPUs they run on
    // (LaneGroup.shares_cpus), as the session's lanes do: true for a session of more lanes than the CPUs it may run on.
    bool shares_cpus;
    // An on-demand session's (BUSTER_LANE_SESSION_ON_DEMAND, lane_test_session_demand_flow): its capacity, the threads
    // the process had created as it started, and whether lane 0 starts its lanes before it settles.
    uint32_t capacity;
    uint64_t threads_before;
    bool starts;
};

// The thread that handled the sessions check's signal.
static volatile sig_atomic_t lane_test_signalled;

static void lane_test_session_signal(int signal_number)
{
    BUSTER_UNUSED(signal_number);
    lane_test_signalled = (sig_atomic_t)syscall(SYS_gettid);
}

static void lane_test_session_forbidden(void* argument)
{
    LaneSessionTest* test = argument;
    __atomic_add_fetch(&test->forbidden_calls, 1, __ATOMIC_RELAXED);
}

// A flow or an operation that each of its lanes counts itself in.
static void lane_test_session_count(void* argument)
{
    LaneSessionTest* test = argument;
    if (lane_index() < BUSTER_LANE_TEST_MAX_LANES)
    {
        test->calls[lane_index()] += 1;
    }
}

// An operation on a lane alone: it must run there, as lane 0 of 1.
static void lane_test_session_alone(void* argument)
{
    uint32_t* calls = argument;
    *calls += lane_count() == 1 && lane_index() == 0 ? 1 : 100;
}

// A flow's round of `kind` (1 or 2): each of its lanes counts itself, and they sync and broadcast in their own group; a
// nested run of a round of several lanes is refused.
static void lane_test_session_round(LaneSessionTest* test, uint32_t kind)
{
    const uint32_t index = lane_index();
    test->round_calls[kind - 1][index < BUSTER_LANE_TEST_MAX_LANES ? index : 0] += 1;
    lane_sync();
    const uint32_t lanes = lane_count();
    uint64_t failures = lane_broadcast(index + kind, lanes - 1) != lanes - 1 + kind ? 1 : 0;
    // The group a round narrows from the session's must read whether its lanes share CPUs as the session's do.
    const LaneGroup* group = thread_context.lane.group;
    failures += group != 0 && __atomic_load_n(&group->shares_cpus, __ATOMIC_RELAXED) != test->shares_cpus ? 1 : 0;
    failures += lanes > 1 && lane_run(2, lane_test_session_forbidden, test, 0) ? 1 : 0;
    test->failures[index < BUSTER_LANE_TEST_MAX_LANES ? index : 0] += failures;
}

// A narrowing of every lane of the current group to `lanes` of them: the narrowed lanes sync, broadcast and take every
// part once in their own group, and the others don't enter; then every lane has its lane back.
static uint64_t lane_test_session_narrow(LaneSessionTest* test, uint32_t lanes)
{
    const Lane outer = thread_context.lane;
    const uint32_t expected = lanes == 0 ? 1 : lanes < outer.count ? lanes : outer.count;
    uint64_t failures = 0;
    if (lane_narrow(lanes))
    {
        failures += lane_count() != expected || lane_index() != outer.index ? 1 : 0;
        // A narrowed group of several lanes shares the CPUs its session's lanes do.
        const LaneGroup* group = thread_context.lane.group;
        failures += group != 0 && __atomic_load_n(&group->shares_cpus, __ATOMIC_RELAXED) != test->shares_cpus ? 1 : 0;
        lane_sync();
        failures += lane_broadcast(lane_index() * 3, expected - 1) != (expected - 1) * 3 ? 1 : 0;
        for (uint64_t part = lane_take(BUSTER_LANE_TEST_SESSION_PARTS); part < BUSTER_LANE_TEST_SESSION_PARTS; part = lane_take(BUSTER_LANE_TEST_SESSION_PARTS))
        {
            __atomic_add_fetch(&test->parts[part], 1, __ATOMIC_RELAXED);
        }
    }
    else
    {
        failures += outer.index < expected ? 1 : 0;
    }
    lane_widen();
    failures += thread_context.lane.index != outer.index || thread_context.lane.count != outer.count || thread_context.lane.group != outer.group ? 1 : 0;
    // The narrowed lanes took every part once: lane 0 checks once every lane is past them, and clears them before the
    // next narrowing.
    lane_park();
    if (lane_index() == 0)
    {
        for (uint32_t part = 0; part < BUSTER_LANE_TEST_SESSION_PARTS; part += 1)
        {
            failures += test->parts[part] != 1 ? 1 : 0;
            test->parts[part] = 0;
        }
    }
    lane_park();
    return failures;
}

// A lazy session's flow whose lane 0 begins a flow of rounds before it settles (lane_flow_begin keeps its group with the
// capacity's count, as the C driver's lane 0 does): its rounds run on the lanes the session settled at, with one per
// core fewer, each once, and lane 0 is a lane of them again at the flow's end (lane_flow_group).
static void lane_test_session_early_flow(void* argument)
{
    LaneSessionTest* test = argument;
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    if (index == 0)
    {
        lane_flow_begin(&test->flow);
        failures += lane_flow_lanes(&test->flow) != test->expected ? 1 : 0;
        memset(test->round_calls, 0, sizeof(test->round_calls));
        lane_flow_round_begin(&test->flow, 1, test, BUSTER_LANE_TEST_MAX_LANES + 9);
        lane_test_session_round(test, 1);
        lane_flow_round_end(&test->flow);
        for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
        {
            failures += test->round_calls[0][lane] != (lane < test->expected ? 1u : 0u) ? 1 : 0;
        }
        lane_flow_end(&test->flow);
    }
    else
    {
        void* operation = NULL;
        for (uint32_t kind = lane_flow_next(&test->flow, &operation); kind != 0; kind = lane_flow_next(&test->flow, &operation))
        {
            if (operation != NULL)
            {
                lane_test_session_round(operation, kind);
            }
            lane_widen();
        }
    }
    failures += lane_count() != test->expected || lane_session_asked() != test->asked ? 1 : 0;
    if (index < BUSTER_LANE_TEST_MAX_LANES)
    {
        test->calls[index] += 1;
        test->failures[index] += failures;
    }
}

// An on-demand session's flow (BUSTER_LANE_SESSION_ON_DEMAND, #1444): lane 0 runs on the capacity with no lane created,
// begins a flow of rounds and, where the test says, starts its lanes (lane_session_start, twice: the second does
// nothing), after which its two rounds run on the lanes the session settles at; where it doesn't, its first round
// settles the session on lane 0 alone, which asks for one lane, and both rounds run there. A start after the session
// settled does nothing. The others, which exist only once lane 0 starts them, follow its rounds.
static void lane_test_session_demand_flow(void* argument)
{
    LaneSessionTest* test = argument;
    const uint32_t index = lane_index();
    uint64_t failures = 0;
    if (index == 0)
    {
        failures += lane_count() != test->capacity || lane_process.threads_created != test->threads_before ? 1 : 0;
        lane_flow_begin(&test->flow);
        if (test->starts)
        {
            lane_session_start();
            lane_session_start();
        }
        memset(test->round_calls, 0, sizeof(test->round_calls));
        for (uint32_t kind = 1; kind <= 2; kind += 1)
        {
            lane_flow_round_begin(&test->flow, kind, test, BUSTER_LANE_TEST_MAX_LANES + 9);
            lane_test_session_round(test, kind);
            lane_flow_round_end(&test->flow);
            lane_session_start();
        }
        for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
        {
            const uint32_t once = lane < test->expected ? 1u : 0u;
            failures += test->round_calls[0][lane] != once || test->round_calls[1][lane] != once ? 1 : 0;
        }
        lane_flow_end(&test->flow);
        // No lane started after the session settled.
        failures += !test->starts && lane_process.threads_created != test->threads_before ? 1 : 0;
    }
    else
    {
        void* operation = NULL;
        for (uint32_t kind = lane_flow_next(&test->flow, &operation); kind != 0; kind = lane_flow_next(&test->flow, &operation))
        {
            if (operation != NULL)
            {
                lane_test_session_round(operation, kind);
            }
            lane_widen();
        }
    }
    failures += lane_count() != test->expected || lane_session_asked() != test->asked ? 1 : 0;
    if (index < BUSTER_LANE_TEST_MAX_LANES)
    {
        test->calls[index] += 1;
        test->failures[index] += failures;
    }
}

// A session's flow (see the file's comment), which every lane runs.
static void lane_test_session_main(void* argument)
{
    LaneSessionTest* test = argument;
    // A lazy session's lane 0 learns how its lanes started before it counts on them; the others exist only once they did.
    lane_session_settle();
    const uint32_t index = lane_index();
    const uint32_t lanes = lane_count();
    uint64_t failures = lanes != test->expected || index >= lanes || lane_session_current() == 0 || lane_session_asked() != test->asked ? 1 : 0;
    if (index < BUSTER_LANE_TEST_MAX_LANES)
    {
        test->calls[index] += 1;
        test->threads[index] = (pid_t)syscall(SYS_gettid);
        failures += (index == 0) != (test->threads[index] == test->caller) ? 1 : 0;
    }
    sigset_t mask;
    failures += pthread_sigmask(SIG_SETMASK, 0, &mask) != 0 ? 1 : 0;
    failures += index != 0 && (sigismember(&mask, SIGUSR1) != 1 || sigismember(&mask, SIGTERM) != 1 || sigismember(&mask, SIGSEGV) != 0) ? 1 : 0;
    failures += index == 0 && sigismember(&mask, SIGUSR1) != 0 ? 1 : 0;
    lane_park();
    // A signal sent to the process, while the other lanes are parked: lane 0 alone takes it.
    if (index == 0)
    {
        lane_test_signalled = 0;
        failures += kill(getpid(), SIGUSR1) != 0 || lane_test_signalled != test->threads[0] ? 1 : 0;
    }
    lane_park();
    for (uint32_t source = 0; source < lanes; source += 1)
    {
        failures += lane_park_broadcast(index * 11 + 5, source) != source * 11 + 5 ? 1 : 0;
    }
    static const uint32_t narrowings[] = { 1, 2, 3, BUSTER_LANE_TEST_MAX_LANES, BUSTER_LANE_TEST_MAX_LANES + 5, 0 };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(narrowings); i += 1)
    {
        failures += lane_test_session_narrow(test, narrowings[i]);
    }
    if (lane_narrow(lanes))
    {
        failures += lane_test_session_narrow(test, 2);
    }
    lane_widen();
    // lane_run from a group of several that serves nothing is refused; on a lane alone, it runs there. A team, a cold
    // group of several and a session of its own would create threads: refused.
    failures += lanes > 1 && lane_run(2, lane_test_session_forbidden, test, 0) ? 1 : 0;
    const Lane group = lane_alone();
    uint32_t alone_calls = 0;
    failures += lane_run(4, lane_test_session_alone, &alone_calls, 0) && alone_calls == 1 ? 0 : 1;
    LaneTeam team = { 0 };
    failures += lane_team_start(&team, 2, 0) ? 1 : 0;
    lane_team_stop(&team);
    failures += lane_run_cold(2, lane_test_session_forbidden, test, 0) ? 1 : 0;
    LaneSession nested;
    failures += lane_session_run(&nested, 2, 0, lane_test_session_forbidden, test, 0) != 0 ? 1 : 0;
    lane_restore(group);
    // A flow of rounds (LaneFlow): lane 0 runs rounds of 1, 3, every lane and more lanes than the session has, of each of
    // two kinds, its part itself; the others run each by its kind on its lanes; each round's lanes run it once, and lane
    // 0 is a lane of the session's group again at the end.
    static const uint32_t rounds[] = { 1, 3, BUSTER_LANE_TEST_MAX_LANES, BUSTER_LANE_TEST_MAX_LANES + 9 };
    if (index == 0)
    {
        lane_flow_begin(&test->flow);
        failures += lane_count() != 1 || lane_flow_lanes(&test->flow) != lanes ? 1 : 0;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(rounds); i += 1)
        {
            const uint32_t round_lanes = rounds[i] < lanes ? rounds[i] : lanes;
            for (uint32_t kind = 1; kind <= 2; kind += 1)
            {
                memset(test->round_calls, 0, sizeof(test->round_calls));
                lane_flow_round_begin(&test->flow, kind, test, rounds[i]);
                lane_test_session_round(test, kind);
                lane_flow_round_end(&test->flow);
                for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
                {
                    failures += test->round_calls[kind - 1][lane] != (lane < round_lanes ? 1u : 0u) || test->round_calls[2 - kind][lane] != 0 ? 1 : 0;
                }
                failures += lane_count() != 1 ? 1 : 0;
            }
        }
        lane_flow_end(&test->flow);
        failures += lane_count() != lanes || lane_index() != 0 ? 1 : 0;
    }
    else
    {
        void* argument = NULL;
        for (uint32_t kind = lane_flow_next(&test->flow, &argument); kind != 0; kind = lane_flow_next(&test->flow, &argument))
        {
            if (argument != NULL)
            {
                lane_test_session_round(argument, kind);
            }
            lane_widen();
        }
        failures += lane_count() != lanes ? 1 : 0;
    }
    // A child forked from lane 0 while the others park: it forgets the session, is one lane, and may start a cold group
    // of its own, which no session forbids there.
    if (index == 0 && test->forks)
    {
        fflush(stdout);
        const pid_t child = fork();
        if (child == 0)
        {
            alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
            const bool forgot = lane_session_current() == 0 && lane_count() == 1 && lane_index() == 0;
#if __has_feature(thread_sanitizer)
            // ThreadSanitizer kills a child that starts a thread after a fork from several, as this one was forked: its
            // group is of one there.
            const uint32_t own_lanes = 1;
#else
            const uint32_t own_lanes = 2;
#endif
            LaneSessionTest own = { 0 };
            const bool ran = lane_run(own_lanes, lane_test_session_count, &own, 0) && own.calls[0] == 1 && own.calls[1] == own_lanes - 1;
            _exit(forgot && ran ? 0 : 1);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child;
        failures += waited && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
    }
    lane_park();
    if (index < BUSTER_LANE_TEST_MAX_LANES)
    {
        test->failures[index] += failures;
    }
}
#endif
#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Unwinding (#652): see the file's comment. Each count is volatile, so that its call isn't a tail call, which would leave
// its caller's frame out.
static __attribute__((noinline)) uint32_t lane_test_unwind_inner(void)
{
    void* frames[BUSTER_LANE_TEST_UNWIND_FRAMES];
    volatile uint32_t count = (uint32_t)backtrace(frames, BUSTER_LANE_TEST_UNWIND_FRAMES);
    return count;
}

static __attribute__((noinline)) uint32_t lane_test_unwind_outer(void)
{
    volatile uint32_t count = lane_test_unwind_inner();
    return count;
}

// A thread that forced unwinding ends: pthread_exit's where it `exits`, or else pthread_cancel's once it is `waiting` at
// its cancellation point; `cleaned` once the cleanup handler its first frame pushed has run.
typedef struct LaneTestForced LaneTestForced;
struct LaneTestForced
{
    bool exits;
    uint32_t waiting;
    uint32_t cleaned;
};

static void lane_test_forced_cleanup(void* argument)
{
    LaneTestForced* forced = argument;
    __atomic_store_n(&forced->cleaned, 1, __ATOMIC_RELEASE);
}

// The thread's third frame below its handler's: pthread_exit, or pause, a cancellation point, until it is cancelled.
static __attribute__((noinline)) void lane_test_forced_end(LaneTestForced* forced)
{
    if (forced->exits)
    {
        pthread_exit((void*)(uintptr_t)BUSTER_LANE_TEST_UNWIND_EXIT);
    }
    __atomic_store_n(&forced->waiting, 1, __ATOMIC_RELEASE);
    while (true)
    {
        pause();
    }
}

static __attribute__((noinline)) void lane_test_forced_middle(LaneTestForced* forced)
{
    lane_test_forced_end(forced);
    __asm__ volatile("" : : "r"(forced) : "memory");
}

static __attribute__((noinline)) void lane_test_forced_outer(LaneTestForced* forced)
{
    lane_test_forced_middle(forced);
    __asm__ volatile("" : : "r"(forced) : "memory");
}

static void* lane_test_forced_main(void* argument)
{
    LaneTestForced* forced = argument;
    pthread_cleanup_push(lane_test_forced_cleanup, forced);
    lane_test_forced_outer(forced);
    pthread_cleanup_pop(0);
    return 0;
}

// A thread ended by forced unwinding (pthread_exit's where `exits`, or else pthread_cancel's): whether its handler ran and
// it joined with its value, BUSTER_LANE_TEST_UNWIND_EXIT or PTHREAD_CANCELED.
static bool lane_test_forced(bool exits)
{
    LaneTestForced forced = { .exits = exits };
    pthread_t thread;
    const bool started = pthread_create(&thread, 0, lane_test_forced_main, &forced) == 0;
    while (started && !exits && __atomic_load_n(&forced.waiting, __ATOMIC_ACQUIRE) == 0)
    {
        sched_yield();
    }
    const bool cancelled = started && (exits || pthread_cancel(thread) == 0);
    void* value = 0;
    const bool joined = cancelled && pthread_join(thread, &value) == 0;
    const void* const expected = exits ? (void*)(uintptr_t)BUSTER_LANE_TEST_UNWIND_EXIT : PTHREAD_CANCELED;
    const bool result = joined && value == expected && __atomic_load_n(&forced.cleaned, __ATOMIC_ACQUIRE) == 1;
    printf("unwinding: a thread %s three frames below its cleanup handler: %s\n", exits ? "calling pthread_exit" : "cancelled in pause",
           result ? "the handler ran, and it joined with its value" : "FAILED");
    return result;
}

static bool lane_test_unwinds(void)
{
    const uint32_t frames = lane_test_unwind_outer();
    printf("unwinding: backtrace walked %u frames, of at least %u\n", frames, BUSTER_LANE_TEST_UNWIND_LEAST);
    bool result = frames >= BUSTER_LANE_TEST_UNWIND_LEAST;
    result = lane_test_forced(false) && result;
    result = lane_test_forced(true) && result;
    return result;
}
#endif
#else
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
static bool lane_test_unwinds(void)
{
    return true;
}
#endif
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Sessions (#905): see the file's comment.
static uint64_t lane_test_sessions(void)
{
    lane_test_watch(BUSTER_ARRAY_LENGTH(lane_test_check_names) + 1, BUSTER_LANE_TEST_MAX_LANES, false);
    alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
    struct sigaction action = { .sa_handler = lane_test_session_signal };
    struct sigaction previous_action;
    const bool handled = sigaction(SIGUSR1, &action, &previous_action) == 0;
    uint64_t failures = handled ? 0 : 1;
    const uint32_t threads_before = lane_test_thread_count();
    const pid_t caller = (pid_t)syscall(SYS_gettid);
    static LaneSession session;
    // Each capacity eagerly, then lazily (lane 1 creating the lanes after it).
    static const uint32_t capacities[] = { 1, 2, 3, BUSTER_LANE_TEST_MAX_LANES, 1, 3, BUSTER_LANE_TEST_MAX_LANES };
    for (uint32_t i = 0; handled && i < BUSTER_ARRAY_LENGTH(capacities); i += 1)
    {
        LaneSessionTest test = {
            .caller = caller,
            .expected = capacities[i],
            .asked = capacities[i],
            .forks = i == 2,
            .shares_cpus = lane_group_shares_cpus(capacities[i], false),
        };
        const uint64_t created = lane_process.threads_created;
        const uint32_t flags = i >= 4 ? BUSTER_LANE_SESSION_LAZY : 0;
        const uint32_t ran = lane_session_run(&session, capacities[i], 0, lane_test_session_main, &test, flags);
        failures += ran != capacities[i] || lane_process.threads_created != created + capacities[i] - 1 ? 1 : 0;
        for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
        {
            failures += test.calls[lane] != (lane < capacities[i] ? 1u : 0u) || test.failures[lane] != 0 ? 1 : 0;
            for (uint32_t earlier = 0; lane < capacities[i] && earlier < lane; earlier += 1)
            {
                failures += test.threads[lane] == test.threads[earlier] ? 1 : 0;
            }
        }
        failures += test.forbidden_calls != 0 || lane_session_current() != 0 ? 1 : 0;
        failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
    }
    // Sessions whose third lane fails to start, eagerly and lazily, and a lazy one whose lane 1 does: the lanes created are
    // joined, and the flow runs on lane 0 alone.
    static const uint32_t failing[] = { 3, 3, 1 };
    for (uint32_t i = 0; handled && i < BUSTER_ARRAY_LENGTH(failing); i += 1)
    {
        LaneSessionTest failed = {
            .caller = caller,
            .expected = 1,
            .asked = BUSTER_LANE_TEST_MAX_LANES,
        };
        const uint64_t created = lane_process.threads_created;
        lane_process.fail_at = failing[i];
        const uint32_t ran = lane_session_run(&session, BUSTER_LANE_TEST_MAX_LANES, 0, lane_test_session_main, &failed, i == 0 ? 0 : BUSTER_LANE_SESSION_LAZY);
        lane_process.fail_at = UINT32_MAX;
        failures += ran != 1 || lane_process.threads_created != created + failing[i] - 1 || failed.calls[0] != 1 || failed.failures[0] != 0 ? 1 : 0;
        for (uint32_t lane = 1; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
        {
            failures += failed.calls[lane] != 0 ? 1 : 0;
        }
        failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
    }
    // Strict startup must not execute the callback after a worker creation or caller pin failure.
    if (handled)
    {
        LaneSessionTest failed = { .caller = caller, .expected = 1, .asked = 2 };
        lane_process.fail_at = 1;
        const uint32_t ran = lane_session_run(&session, 2, NULL, lane_test_session_main, &failed, BUSTER_LANE_SESSION_REQUIRE_START);
        lane_process.fail_at = UINT32_MAX;
        failures += ran != 0 || failed.calls[0] != 0 || !lane_test_threads_stopped(threads_before) ? 1 : 0;
        const uint32_t bad_cpu[] = { BUSTER_LANE_CPU_MASK_WORDS * 64 };
        const uint32_t bad = lane_session_run(&session, 1, bad_cpu, lane_test_session_main, &failed, BUSTER_LANE_SESSION_REQUIRE_START);
        failures += bad != 0 || failed.calls[0] != 0 ? 1 : 0;
        uint64_t before[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
        uint64_t after[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
        unsigned current_cpu = UINT_MAX;
        const bool known = syscall(SYS_sched_getaffinity, 0, sizeof(before), before) > 0 && syscall(SYS_getcpu, &current_cpu, NULL, NULL) == 0 &&
                           current_cpu < BUSTER_LANE_CPU_MASK_WORDS * 64;
        const uint32_t bad_worker[] = { current_cpu, BUSTER_LANE_CPU_MASK_WORDS * 64 };
        const uint32_t worker = known ? lane_session_run(&session, 2, bad_worker, lane_test_session_main, &failed, BUSTER_LANE_SESSION_REQUIRE_START) : 1;
        const bool restored = syscall(SYS_sched_getaffinity, 0, sizeof(after), after) > 0 && memcmp(before, after, sizeof(before)) == 0;
        failures += worker != 0 || failed.calls[0] != 0 || failed.calls[1] != 0 || !restored || !lane_test_threads_stopped(threads_before) ? 1 : 0;
    }
    // On-demand sessions (BUSTER_LANE_SESSION_ON_DEMAND, #1444) of 3 and 8 lanes: one whose lane 0 starts its lanes, each
    // lane running the flow once and its rounds on every lane, and one whose lane 0 settles first, which creates no thread
    // and runs its flow on lane 0 alone, asking for one lane; then ones whose lane 1, and whose third lane, fail to start
    // as lane 0 starts them: the lanes created joined, the flow on lane 0 alone, asking for the capacity.
    static const uint32_t demand[] = { 3, BUSTER_LANE_TEST_MAX_LANES };
    static const uint32_t demand_failing[] = { 1, 3 };
    for (uint32_t i = 0; handled && i < 2 * BUSTER_ARRAY_LENGTH(demand) + BUSTER_ARRAY_LENGTH(demand_failing); i += 1)
    {
        const bool failing_start = i >= 2 * BUSTER_ARRAY_LENGTH(demand);
        const uint32_t capacity = failing_start ? BUSTER_LANE_TEST_MAX_LANES : demand[i / 2];
        const bool starts = failing_start || i % 2 == 0;
        const uint32_t fail_at = failing_start ? demand_failing[i - 2 * BUSTER_ARRAY_LENGTH(demand)] : UINT32_MAX;
        const uint32_t expected = starts && !failing_start ? capacity : 1;
        LaneSessionTest test = {
            .caller = caller,
            .expected = expected,
            .asked = starts ? capacity : 1,
            .shares_cpus = lane_group_shares_cpus(expected, false),
            .capacity = capacity,
            .threads_before = lane_process.threads_created,
            .starts = starts,
        };
        lane_process.fail_at = fail_at;
        const uint32_t flags = BUSTER_LANE_SESSION_LAZY | BUSTER_LANE_SESSION_ON_DEMAND;
        const uint32_t ran = lane_session_run(&session, capacity, 0, lane_test_session_demand_flow, &test, flags);
        lane_process.fail_at = UINT32_MAX;
        const uint64_t threads = failing_start ? fail_at - 1 : starts ? capacity - 1 : 0;
        failures += ran != expected || lane_process.threads_created != test.threads_before + threads ? 1 : 0;
        for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
        {
            failures += test.calls[lane] != (lane < expected ? 1u : 0u) || test.failures[lane] != 0 ? 1 : 0;
        }
        failures += lane_session_current() != 0 ? 1 : 0;
        failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
    }
    // Sessions of a lane per core at most (BUSTER_LANE_SESSION_PER_CORE), eager, lazy, lazy with a flow begun before lane
    // 0 settles and on demand, its lanes started in such a flow, of 2 and 8 lanes, on test topologies of this process's
    // CPUs in pairs, in fours and all in one core: as many lanes as the capacity and the cores allow, asked for as many,
    // and a lazy session's lane 1 created even where it runs on one.
    uint64_t allowed[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    const bool known = syscall(SYS_sched_getaffinity, 0, sizeof(allowed), allowed) > 0;
    failures += known ? 0 : 1;
    static const uint32_t sizes[] = { 2, 4, 0 };
    for (uint32_t s = 0; handled && known && s < BUSTER_ARRAY_LENGTH(sizes); s += 1)
    {
        char root[PATH_MAX];
        uint32_t end = 0;
        const bool rooted = lane_test_topology_root(root, sizeof(root));
        const uint32_t cores = rooted ? lane_test_topology_process(root, allowed, sizes[s], &end) : 0;
        failures += cores != 0 ? 0 : 1;
        lane_process.topology = root;
        static const uint32_t per_core[] = { 2, BUSTER_LANE_TEST_MAX_LANES };
        for (uint32_t i = 0; cores != 0 && i < 4 * BUSTER_ARRAY_LENGTH(per_core); i += 1)
        {
            const uint32_t capacity = per_core[i / 4];
            const bool lazy = i % 4 != 0;
            const bool early = i % 4 == 2;
            const bool on_demand = i % 4 == 3;
            const uint32_t expected = cores < capacity ? cores : capacity;
            LaneSessionTest test = {
                .caller = caller,
                .expected = expected,
                .asked = expected,
                .shares_cpus = lane_group_shares_cpus(expected, false),
                .capacity = capacity,
                .threads_before = lane_process.threads_created,
                .starts = true,
            };
            const uint64_t created = lane_process.threads_created;
            const uint32_t flags = BUSTER_LANE_SESSION_PER_CORE | (lazy ? BUSTER_LANE_SESSION_LAZY : 0) | (on_demand ? BUSTER_LANE_SESSION_ON_DEMAND : 0);
            void (*flow)(void* argument) = on_demand ? lane_test_session_demand_flow : early ? lane_test_session_early_flow : lane_test_session_main;
            const uint32_t ran = lane_session_run(&session, capacity, 0, flow, &test, flags);
            const uint64_t threads = lazy && expected == 1 ? 1 : expected - 1;
            failures += ran != expected || lane_process.threads_created != created + threads ? 1 : 0;
            for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
            {
                failures += test.calls[lane] != (lane < expected ? 1u : 0u) || test.failures[lane] != 0 ? 1 : 0;
            }
            failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
        }
        lane_process.topology = 0;
        if (rooted)
        {
            lane_test_topology_remove(root, end);
        }
    }
    // A lazy session of three lanes on one CPU, whose flow of rounds begins before lane 0 settles: lane 0 begins the flow
    // as a group of one (lane_flow_begin), so the session settles its answer with no group of its own, and each round's
    // narrowed group must still read that its lanes share the CPU. Three lanes make the session lazy (lane.c: more than
    // two), which the run must confirm, and this thread's mask is cut to one CPU while it runs.
    uint64_t one[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    uint32_t cpu = 0;
    while (known && cpu < BUSTER_LANE_CPU_MASK_WORDS * 64 && (allowed[cpu / 64] & (UINT64_C(1) << (cpu % 64))) == 0)
    {
        cpu += 1;
    }
    if (cpu < BUSTER_LANE_CPU_MASK_WORDS * 64)
    {
        one[cpu / 64] = UINT64_C(1) << (cpu % 64);
    }
    const bool cut = known && cpu < BUSTER_LANE_CPU_MASK_WORDS * 64 && syscall(SYS_sched_setaffinity, 0, sizeof(one), one) == 0;
    failures += cut ? 0 : 1;
    if (cut)
    {
        LaneSessionTest test = {
            .caller = caller,
            .expected = 3,
            .asked = 3,
            .shares_cpus = true,
        };
        const uint64_t created = lane_process.threads_created;
        const uint32_t ran = lane_session_run(&session, 3, 0, lane_test_session_early_flow, &test, BUSTER_LANE_SESSION_LAZY);
        // A session of three lanes is lazy, and lazy is the shape that settles without lane 0 in its group: a session that
        // wasn't would pass the rounds' check without reaching the session's answer.
        failures += ran != 3 || lane_process.threads_created != created + 2 || !session.lazy ? 1 : 0;
        for (uint32_t lane = 0; lane < BUSTER_LANE_TEST_MAX_LANES; lane += 1)
        {
            failures += test.calls[lane] != (lane < 3 ? 1u : 0u) || test.failures[lane] != 0 ? 1 : 0;
        }
        failures += lane_test_threads_stopped(threads_before) ? 0 : 1;
        failures += syscall(SYS_sched_setaffinity, 0, sizeof(allowed), allowed) == 0 ? 0 : 1;
    }
    // In a child, a session that leaves its lanes parked at its end, for the child's exit to end; a sanitizer build joins
    // them.
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        alarm(BUSTER_LANE_TEST_TIMEOUT_SECONDS);
        static LaneSession parked;
        LaneSessionTest test = { 0 };
        const uint32_t before = lane_test_thread_count();
        const uint32_t lanes = lane_session_run(&parked, 4, 0, lane_test_session_count, &test, BUSTER_LANE_SESSION_PARK_AT_END);
        const bool joined = BUSTER_SANITIZER_RESOURCES != 0;
        const bool kept = joined ? lane_test_threads_stopped(before) : lane_test_thread_count() == before + 3;
        _exit(lanes == 4 && kept && test.calls[0] == 1 ? 0 : 1);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child;
    failures += waited && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
    if (handled)
    {
        sigaction(SIGUSR1, &previous_action, 0);
    }
    failures += lane_test_unwatch() ? 0 : 1;
    printf("sessions: sessions of 1, 2, 3 and %u lanes, eager and lazy, three whose lanes didn't start, four on demand, started and not, and two whose lanes "
           "didn't start on demand, twenty-four of a lane per core on three topologies, one of three lanes on one CPU whose flow began before lane 0 settled "
           "and one parked at its end, %lu wrong\n",
           BUSTER_LANE_TEST_MAX_LANES, (unsigned long)failures);
    return failures;
}

static int run_lane_tests(int argc, char** argv)
{
    uint64_t rounds = BUSTER_LANE_TEST_DEFAULT_ROUNDS;
    uint64_t seed = 1;
    bool valid = true;
    for (int i = 0; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--rounds") == 0 && i + 1 < argc)
        {
            valid = valid && lane_test_parse_u64(argv[i + 1], &rounds);
            i += 1;
        }
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
        {
            valid = valid && lane_test_parse_u64(argv[i + 1], &seed);
            i += 1;
        }
        else
        {
            valid = false;
        }
    }

    // Everything the checks use, from one arena: the parts of every count for the largest group, the cost prefixes, the
    // records with their references, for every record count one after another, and the parts check's inputs, references
    // and outputs.
    uint64_t total_records = 0;
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(lane_test_record_counts); i += 1)
    {
        total_records += lane_test_record_counts[i];
    }
    uint64_t total_part_items = 0;
    uint64_t most_part_items = 0;
    for (uint64_t i = 0; i < BUSTER_LANE_TEST_PART_INPUT_COUNT; i += 1)
    {
        total_part_items += lane_test_part_inputs[i].count;
        most_part_items = lane_test_part_inputs[i].count > most_part_items ? lane_test_part_inputs[i].count : most_part_items;
    }
    Arena memory = arena_reserve(1ull << 30);
    LaneTest* test = BUSTER_ARENA_PUSH_ARRAY(&memory, LaneTest, 1);
    Range64* parts = BUSTER_ARENA_PUSH_ARRAY(&memory, Range64, (BUSTER_LANE_TEST_COST_PATTERNS + 1) * (BUSTER_LANE_TEST_MAX_RANGE + 1) * BUSTER_LANE_TEST_MAX_LANES);
    uint64_t* cost_prefixes = BUSTER_ARENA_PUSH_ARRAY(&memory, uint64_t, BUSTER_LANE_TEST_COST_PATTERNS * BUSTER_LANE_TEST_MAX_RANGE);
    LaneTestRecord* records = BUSTER_ARENA_PUSH_ARRAY(&memory, LaneTestRecord, total_records);
    LaneTestRecord* reference_exchanged = BUSTER_ARENA_PUSH_ARRAY(&memory, LaneTestRecord, total_records);
    uint32_t* reference_winners = BUSTER_ARENA_PUSH_ARRAY(&memory, uint32_t, total_records);
    LaneTestRecord* exchanged = BUSTER_ARENA_PUSH_ARRAY(&memory, LaneTestRecord, total_records);
    uint32_t* winners = BUSTER_ARENA_PUSH_ARRAY(&memory, uint32_t, total_records);
    // Each item has at most 4 bytes of output.
    uint64_t* part_prefixes = BUSTER_ARENA_PUSH_ARRAY(&memory, uint64_t, total_part_items);
    uint8_t* part_references = BUSTER_ARENA_PUSH_ARRAY(&memory, uint8_t, 4 * total_part_items);
    uint8_t* part_output = BUSTER_ARENA_PUSH_ARRAY(&memory, uint8_t, 4 * most_part_items);
    uint64_t* part_boundaries = BUSTER_ARENA_PUSH_ARRAY(&memory, uint64_t, BUSTER_LANE_MAX_PARTS + 1);
    uint64_t* part_bytes = BUSTER_ARENA_PUSH_ARRAY(&memory, uint64_t, BUSTER_LANE_MAX_PARTS);
    uint32_t* part_takers = BUSTER_ARENA_PUSH_ARRAY(&memory, uint32_t, BUSTER_LANE_MAX_PARTS);
    struct sigaction action = { .sa_handler = lane_test_report_hang };
    int result = 1;
    if (!valid)
    {
        fprintf(stderr, "usage: test-lanes [--rounds N] [--seed N]\n");
    }
    else if (test == 0 || parts == 0 || cost_prefixes == 0 || records == 0 || reference_exchanged == 0 || reference_winners == 0 || exchanged == 0 || winners == 0 ||
             part_prefixes == 0 || part_references == 0 || part_output == 0 || part_boundaries == 0 || part_bytes == 0 || part_takers == 0)
    {
        fprintf(stderr, "out of memory\n");
    }
    else if (sigaction(SIGALRM, &action, 0) != 0)
    {
        fprintf(stderr, "the watchdog's signal handler couldn't be installed\n");
    }
    else
    {
        bool passed = lane_test_watchdog();
        passed = lane_test_arenas() && passed;
        passed = lane_test_exit_executable() == 0 && passed;
        passed = lane_test_exit_refusals() == 0 && passed;
        passed = lane_test_thread_counts() == 0 && passed;
        passed = lane_test_teams() == 0 && passed;
        passed = lane_test_cpuinfo_controls() == 0 && passed;
        passed = lane_test_cores() == 0 && passed;
        passed = lane_test_shared_cpus() == 0 && passed;
        passed = lane_test_sessions() == 0 && passed;
        passed = lane_test_unwinds() && passed;
        fflush(stdout);

        uint64_t state = seed * BUSTER_LANE_TEST_GOLDEN_RATIO + 1;
        memset(test, 0, sizeof(*test));
        test->parts = parts;
        test->rounds = rounds;
        for (uint32_t pattern = 0; pattern < BUSTER_LANE_TEST_COST_PATTERNS; pattern += 1)
        {
            uint64_t* prefix = cost_prefixes + pattern * BUSTER_LANE_TEST_MAX_RANGE;
            uint64_t sum = 0;
            for (uint64_t i = 0; i < BUSTER_LANE_TEST_MAX_RANGE; i += 1)
            {
                sum += lane_test_cost(&state, pattern, i);
                prefix[i] = sum;
            }
            test->cost_prefix[pattern] = prefix;
        }
        uint64_t offset = 0;
        for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(lane_test_record_counts); i += 1)
        {
            const uint64_t count = lane_test_record_counts[i];
            lane_test_make_records(&state, records + offset, count);
            passed = lane_test_reference(records + offset, count, reference_exchanged + offset, reference_winners + offset) && passed;
            offset += count;
        }
        // The parts check's inputs: each input's cost prefix, and its output in item order.
        uint64_t prefix_offset = 0;
        uint64_t output_offset = 0;
        for (uint64_t i = 0; i < BUSTER_LANE_TEST_PART_INPUT_COUNT; i += 1)
        {
            test->part_prefix_offsets[i] = prefix_offset;
            test->part_output_offsets[i] = output_offset;
            uint64_t sum = 0;
            for (uint64_t item = 0; item < lane_test_part_inputs[i].count; item += 1)
            {
                sum += lane_test_cost(&state, lane_test_part_inputs[i].pattern, item);
                part_prefixes[prefix_offset + item] = sum;
                for (uint64_t byte = 0; byte < lane_test_output_bytes(item); byte += 1)
                {
                    part_references[output_offset] = lane_test_output_byte(item, byte);
                    output_offset += 1;
                }
            }
            prefix_offset += lane_test_part_inputs[i].count;
        }
        test->part_output_offsets[BUSTER_LANE_TEST_PART_INPUT_COUNT] = output_offset;
        test->part_prefixes = part_prefixes;
        test->part_references = part_references;
        test->part_output = part_output;
        test->part_boundaries = part_boundaries;
        test->part_bytes = part_bytes;
        test->part_takers = part_takers;
        memset(part_takers, 0, BUSTER_LANE_MAX_PARTS * sizeof(uint32_t));
        uint64_t part_ranges_checked = 0;
        const uint64_t part_ranges_wrong = lane_test_part_ranges(test, &part_ranges_checked);
        printf("part ranges: %lu checked, %lu wrong\n", (unsigned long)part_ranges_checked, (unsigned long)part_ranges_wrong);
        passed = passed && part_ranges_wrong == 0;

        for (uint64_t c = 0; c < BUSTER_ARRAY_LENGTH(lane_test_counts); c += 1)
        {
            const uint32_t lanes = lane_test_counts[c];
            uint64_t sleeps = 0;
            uint64_t checked = 0;
            uint64_t ranges_wrong = lane_test_run(test, LANE_TEST_RANGES, lanes, &sleeps);
            ranges_wrong += lane_test_check_ranges(test, lanes, &checked);

            uint64_t sync_sleeps = 0;
            const uint64_t syncs_wrong = lane_test_run(test, LANE_TEST_SYNCS, lanes, &sync_sleeps);
            // With more than one lane, the late lanes must have put the others to sleep (if there were enough rounds for one).
            const bool slept = lanes == 1 ? sync_sleeps == 0 : sync_sleeps > 0 || rounds <= BUSTER_LANE_TEST_STALL_INTERVAL / 2;

            const uint64_t alone_wrong = lane_test_run(test, LANE_TEST_ALONE, lanes, &sleeps);

            memset(test->scratch_bases, 0, sizeof(test->scratch_bases));
            uint64_t scratch_wrong = lane_test_run(test, LANE_TEST_SCRATCH, lanes, &sleeps);
            scratch_wrong += lane_test_check_scratch(test, lanes) ? 0 : 1;

            uint64_t exchange_differ = 0;
            offset = 0;
            for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(lane_test_record_counts); i += 1)
            {
                const uint64_t count = lane_test_record_counts[i];
                test->records = records + offset;
                test->record_count = count;
                test->exchanged = exchanged;
                test->winners = winners;
                memset(exchanged, 0xff, count * sizeof(LaneTestRecord));
                memset(winners, 0xff, count * sizeof(uint32_t));
                const uint64_t failures = lane_test_run(test, LANE_TEST_EXCHANGE, lanes, &sleeps);
                const bool same_exchanged = memcmp(exchanged, reference_exchanged + offset, count * sizeof(LaneTestRecord)) == 0;
                const bool same_winners = memcmp(winners, reference_winners + offset, count * sizeof(uint32_t)) == 0;
                if ((failures != 0 || !same_exchanged || !same_winners) && exchange_differ < BUSTER_LANE_TEST_REPORTED)
                {
                    printf("  exchange: %lu records on %u lanes: %lu failures,%s%s\n", (unsigned long)count, lanes, (unsigned long)failures,
                           same_exchanged ? "" : " the partitioned records differ,", same_winners ? "" : " the winners differ");
                }
                exchange_differ += failures != 0 || !same_exchanged || !same_winners ? 1 : 0;
                offset += count;
            }

            const uint64_t parts_wrong = lane_test_run(test, LANE_TEST_PARTS, lanes, &sleeps);
            // The advancers' pauses make lane 0 sleep on the word with more than one lane.
            uint64_t advance_sleeps = 0;
            const uint64_t advance_wrong = lane_test_run(test, LANE_TEST_ADVANCE, lanes, &advance_sleeps);
            const bool advance_slept = lanes == 1 ? advance_sleeps == 0 : advance_sleeps > 0;

            printf("%u lane%s ranges %lu checked, %lu wrong; syncs %lu rounds, %lu sleeps, %lu wrong; alone %lu wrong; scratch %lu wrong; exchange %lu inputs, %lu differ; "
                   "parts %lu inputs, %lu wrong; advance %lu sleeps, %lu wrong\n",
                   lanes, lanes == 1 ? ": " : "s:", (unsigned long)checked, (unsigned long)ranges_wrong, (unsigned long)rounds, (unsigned long)sync_sleeps,
                   (unsigned long)syncs_wrong, (unsigned long)alone_wrong, (unsigned long)scratch_wrong, (unsigned long)BUSTER_ARRAY_LENGTH(lane_test_record_counts),
                   (unsigned long)exchange_differ, (unsigned long)BUSTER_LANE_TEST_PART_INPUT_COUNT, (unsigned long)parts_wrong, (unsigned long)advance_sleeps,
                   (unsigned long)advance_wrong);
            if (!slept)
            {
                printf("  syncs: %lu sleeps on %u lanes, where the late lanes should have made the others sleep only with more than one\n", (unsigned long)sync_sleeps, lanes);
            }
            if (!advance_slept)
            {
                printf("  advance: %lu sleeps on %u lanes, where the advancers' pauses should have made lane 0 sleep only with more than one\n",
                       (unsigned long)advance_sleeps, lanes);
            }
            fflush(stdout);
            passed = passed && ranges_wrong == 0 && syncs_wrong == 0 && slept && alone_wrong == 0 && scratch_wrong == 0 && exchange_differ == 0 && parts_wrong == 0 &&
                     advance_wrong == 0 && advance_slept;
        }
        result = passed ? 0 : 1;
    }
    arena_release(&memory);
    return result;
}
#endif
