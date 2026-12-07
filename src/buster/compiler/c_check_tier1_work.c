// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4400 (#4336's step 0). What each part of Tier 1's pipeline costs a function, in the user-mode instructions its
// compiling thread retires: --tier1-work's totals and --tier1-function-work's line a function. A profile of the whole
// compile grouped by symbol cannot say what one half costs on the functions another half takes, which is what #4336's
// gate C1 divides by.
//
// - CheckTier1Counter: one hardware instruction counter of one thread, read from its page without a system call where
//   the kernel allows (check_tier1_counter_read). A lane owns one and opens it on the thread that compiles
//   (check_tier1_work_begin): the thread is checked at each body, since a run's last pass takes bodies on another.
// - CheckTier1Work: one body's instructions by CheckTier1WorkPart. check_tier1_work_enter gives the instructions since
//   the last call to the part that was current, and makes another current; a nested part (the unit stage, or a summary
//   built while a caller expands) restores its caller's as it leaves. A summary's instructions go to the body it is of,
//   whichever lane built it and for whichever caller (check_tier1_work_leave_to), so that a body's line is what the
//   pipeline spent on that body: another lane may be counting that body's own compile, so those adds are atomic.
//
// Nothing here runs without the options: a lane whose `work` is null reads no counter.
#ifndef BUSTER_C_CHECK_TIER1_WORK_INCLUDED
#define BUSTER_C_CHECK_TIER1_WORK_INCLUDED

#include <linux/perf_event.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <x86intrin.h>

typedef enum CheckTier1WorkPart
{
    // The unit stage (check_tier1_inline_stage), on the lane that claims it.
    CHECK_TIER1_WORK_UNIT,
    // This body's summary (check_tier1_inline_build), by the lane that built it: its lowering, its calls' expansion
    // and its passes.
    CHECK_TIER1_WORK_SUMMARY,
    // Admission and the lowering to the IR.
    CHECK_TIER1_WORK_LOWER,
    // The calls' expansion, SROA and the solver before promotion.
    CHECK_TIER1_WORK_EXPAND,
    // Promotion to the optimizer's verified result (check_tier1_passes, check_tier1_finish_own).
    CHECK_TIER1_WORK_PASSES,
    // The selection plan.
    CHECK_TIER1_WORK_SELECT,
    // Liveness, allocation and emission (tier1_emit_function_cfg).
    CHECK_TIER1_WORK_EMIT,
    // The copies into the output, the frame's events, scheduling and -g's rows.
    CHECK_TIER1_WORK_PUBLISH,
    CHECK_TIER1_WORK_COUNT
} CheckTier1WorkPart;

static const char* const check_tier1_work_names[CHECK_TIER1_WORK_COUNT] = {
    "unit",
    "summaries",
    "lower",
    "expand",
    "passes",
    "select",
    "emit",
    "publish",
};

// The parts #4336's front half replaces (sweep 1's) and those its back half does (sweeps 2 and 3's).
#define BUSTER_CHECK_TIER1_WORK_FRONT ((1u << CHECK_TIER1_WORK_UNIT) | (1u << CHECK_TIER1_WORK_SUMMARY) | (1u << CHECK_TIER1_WORK_LOWER) | (1u << CHECK_TIER1_WORK_EXPAND) | (1u << CHECK_TIER1_WORK_PASSES))
#define BUSTER_CHECK_TIER1_WORK_BACK ((1u << CHECK_TIER1_WORK_SELECT) | (1u << CHECK_TIER1_WORK_EMIT) | (1u << CHECK_TIER1_WORK_PUBLISH))

typedef struct CheckTier1Work CheckTier1Work;
struct CheckTier1Work
{
    uint64_t instructions[CHECK_TIER1_WORK_COUNT];
    // The optimized function's instructions, as selection read them; 0 where the body never reached selection.
    uint32_t rows;
    // Whether a read failed while this body or its summary was counted: its line and the totals say so.
    uint32_t failed;
};

typedef struct CheckTier1Counter CheckTier1Counter;
struct CheckTier1Counter
{
    volatile struct perf_event_mmap_page* page;
    uint64_t page_size;
    // The descriptor plus one, so that a zeroed lane holds none.
    int descriptor;
    // The thread it counts (gettid).
    int32_t thread;
    bool failed;
};

static void check_tier1_counter_close(CheckTier1Counter* counter)
{
    if (counter->page != NULL)
    {
        munmap((void*)counter->page, counter->page_size);
    }
    if (counter->descriptor != 0)
    {
        close(counter->descriptor - 1);
    }
    *counter = (CheckTier1Counter){ 0 };
}

// The calling thread's counter, opened where `counter` has none or another thread's. Returns whether it counts.
static bool check_tier1_counter_open(CheckTier1Counter* counter)
{
    const int32_t thread = (int32_t)syscall(SYS_gettid);
    if (counter->descriptor == 0 || counter->thread != thread)
    {
        check_tier1_counter_close(counter);
        const struct perf_event_attr attribute = {
            .size = sizeof(attribute),
            .type = PERF_TYPE_HARDWARE,
            .config = PERF_COUNT_HW_INSTRUCTIONS,
            .exclude_kernel = 1,
            .exclude_hv = 1,
        };
        const int descriptor = (int)syscall(SYS_perf_event_open, &attribute, 0, -1, -1, PERF_FLAG_FD_CLOEXEC);
        counter->thread = thread;
        counter->failed = descriptor < 0;
        if (descriptor >= 0)
        {
            counter->descriptor = descriptor + 1;
            counter->page_size = (uint64_t)sysconf(_SC_PAGESIZE);
            void* page = mmap(NULL, counter->page_size, PROT_READ, MAP_SHARED, descriptor, 0);
            counter->page = page != MAP_FAILED ? page : NULL;
        }
    }
    return !counter->failed;
}

// The counter's value: from its page under the page's sequence lock, as linux/perf_event.h describes, where the kernel
// lets user code read the counter; else by read(). An event that isn't on the hardware at the moment (index 0) has its
// whole count in the page's offset.
static uint64_t check_tier1_counter_read(CheckTier1Counter* counter)
{
    uint64_t result = 0;
    volatile struct perf_event_mmap_page* page = counter->page;
    if (page != NULL && page->cap_user_rdpmc)
    {
        uint32_t sequence;
        do
        {
            sequence = page->lock;
            __atomic_signal_fence(__ATOMIC_SEQ_CST);
            const uint32_t index = page->index;
            const uint32_t shift = 64u - page->pmc_width;
            const uint64_t offset = (uint64_t)page->offset;
            const uint64_t raw = index != 0 ? __rdpmc((int)index - 1) : 0;
            result = index != 0 ? offset + (uint64_t)((int64_t)(raw << shift) >> shift) : offset;
            __atomic_signal_fence(__ATOMIC_SEQ_CST);
        } while ((sequence & 1u) != 0 || sequence != page->lock);
    }
    else if (counter->descriptor == 0 || read(counter->descriptor - 1, &result, sizeof(result)) != (ssize_t)sizeof(result))
    {
        counter->failed = true;
        result = 0;
    }
    return result;
}

// A lane's counting of the body it compiles: the run's counts by body and this body's among them, where the instructions
// go (null: nothing is counted), the part that is current and the counter's value when it became so.
typedef struct CheckTier1Working CheckTier1Working;
struct CheckTier1Working
{
    CheckTier1Counter counter;
    CheckTier1Work* bodies;
    CheckTier1Work* work;
    uint64_t last;
    CheckTier1WorkPart part;
};

// Make `part` current, giving the instructions since the last call to the part that was. Returns that part, which a
// nested part restores as it leaves.
static inline CheckTier1WorkPart check_tier1_work_enter(CheckTier1Working* working, CheckTier1WorkPart part)
{
    const CheckTier1WorkPart previous = working->part;
    CheckTier1Work* work = working->work;
    if (work != NULL)
    {
        const uint64_t now = check_tier1_counter_read(&working->counter);
        work->instructions[previous] += now - working->last;
        working->last = now;
        working->part = part;
    }
    return previous;
}

// Leave the current part for `part`, giving the instructions since the last call to `body`'s count of the current
// part instead of the counted body's: a summary's to the body it is of.
static inline void check_tier1_work_leave_to(CheckTier1Working* working, uint32_t body, CheckTier1WorkPart part)
{
    if (working->work != NULL)
    {
        CheckTier1Work* owner = &working->bodies[body];
        const uint64_t now = check_tier1_counter_read(&working->counter);
        __atomic_fetch_add(&owner->instructions[working->part], now - working->last, __ATOMIC_RELAXED);
        __atomic_fetch_or(&owner->failed, working->counter.failed ? 1u : 0u, __ATOMIC_RELAXED);
        working->last = now;
        working->part = part;
    }
}

// Start counting body `body` of the run's `bodies` on this thread, at CHECK_TIER1_WORK_LOWER, where `bodies` isn't null.
static void check_tier1_work_begin(CheckTier1Working* working, CheckTier1Work* bodies, uint32_t body)
{
    working->bodies = bodies;
    working->work = bodies != NULL ? &bodies[body] : NULL;
    if (bodies != NULL)
    {
        const bool counting = check_tier1_counter_open(&working->counter);
        working->last = counting ? check_tier1_counter_read(&working->counter) : 0;
        working->part = CHECK_TIER1_WORK_LOWER;
    }
}

// Stop: the instructions since the last call go to the current part.
static void check_tier1_work_end(CheckTier1Working* working)
{
    CheckTier1Work* work = working->work;
    if (work != NULL)
    {
        check_tier1_work_enter(working, working->part);
        __atomic_fetch_or(&work->failed, working->counter.failed ? 1u : 0u, __ATOMIC_RELAXED);
        working->work = NULL;
    }
}

#endif
