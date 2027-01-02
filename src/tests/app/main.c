// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of build/compiler as a program, for test-lanes, beside the base's:
//   - The state of os, arena and lane: which of it each thread has for itself, that all threads share the rest, and what a new thread starts with.
//   - Unwinding (#652), in a static executable: backtrace from two of the test's calls deep walks them and every frame
//     below them to the process's start. glibc unwinds a thread for pthread_exit and pthread_cancel through libgcc,
//     which finds a static executable's frames through _dl_find_object, as its start doesn't register them (main.c's
//     __wrap___register_frame_info): so a thread three of the test's frames below the one that pushed its cleanup
//     handler is cancelled in pause, and another calls pthread_exit there; each must run its handler and join with its
//     value (PTHREAD_CANCELED, or the one it exits with).

#include <buster/base.h>
#include <buster/arena_internal.h>
#include <buster/lane_internal.h>
#include <buster/os.h>
#include <tests/test.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <unistd.h>
#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC && !defined(__FTLC__) // whose programs have no unwind tables
#include <execinfo.h>
#endif

// ---------------------------------------------------------------------------------------------------------------------
// The state of the base

// 19 variables, and in a sanitizer build the tests' two switches. `thread_locals` of them come first.
#define BUSTER_MAIN_TEST_THREAD_LOCALS 6
#define BUSTER_MAIN_TEST_VARIABLES 21

typedef struct MainTestState MainTestState;
struct MainTestState
{
    const void* addresses[BUSTER_MAIN_TEST_VARIABLES];
    uint32_t count;
};

// Where the calling thread has each variable.
static MainTestState main_test_state(void)
{
    return (MainTestState){
        .addresses = {
            &arena_small_floor,
            &arena_pool,
            &arena_compact,
            &arena_commit_refused,
            &arena_failure,
            &thread_context,
            &arena_pages_busy,
            &arena_pages_medium,
            &arena_medium_splits,
            &arena_executable_huge_pages,
            &arena_stack_base_pages,
            &arena_pages_unadvised,
            &arena_warm,
            &arena_limits,
            &arena_slots,
            &arena_regions,
            &lane_process,
            &wf_libc_late,
            &wf_libc_late_init,
#if BUSTER_SANITIZER_RESOURCES
            &arena_test_resources,
            &lane_test_resources,
#endif
        },
        .count = BUSTER_SANITIZER_RESOURCES ? 21 : 19,
    };
}

static void* main_test_thread(void* argument)
{
    MainTestState* const state = argument;
    BUSTER_CHECK(arena_small_floor == 0 && thread_context.lane.count == 1);
    *state = main_test_state();
    return argument;
}

BUSTER_TEST(main_shared_state)
{
    // What this thread writes into a variable of its own is not what a new one starts with.
    const uint64_t kept = arena_small_floor;
    arena_small_floor = 4096;
    const MainTestState here = main_test_state();
    MainTestState there = { 0 };
    pthread_t thread;
    if (BUSTER_CHECK(pthread_create(&thread, 0, main_test_thread, &there) == 0))
    {
        BUSTER_CHECK(pthread_join(thread, 0) == 0);
        BUSTER_CHECK(there.count == here.count);
        for (uint32_t i = 0; i < here.count; i += 1)
        {
            BUSTER_CHECK((there.addresses[i] == here.addresses[i]) == (i >= BUSTER_MAIN_TEST_THREAD_LOCALS));
        }
    }
    arena_small_floor = kept;
}

// ---------------------------------------------------------------------------------------------------------------------
// The own linker's data

// Zeros that build/compiler's link by buster-ld places by its script (cmake/OwnLinker.ld), where correctness.tests looks for them. In every other link they are
// in .bss like the rest.
__attribute__((used, section(".bss.buster_own"))) static _Alignas(64) uint8_t main_test_own_data[64];

// ---------------------------------------------------------------------------------------------------------------------
// Unwinding

// Unwinding: the frames backtrace may return, and the least it must from lane_test_unwind_inner: that function, its
// caller, the test that calls that, main and the C library's three below main (__libc_start_call_main,
// __libc_start_main and _start). The frames between the test and main may be inlined.
#define BUSTER_LANE_TEST_UNWIND_FRAMES 64
#define BUSTER_LANE_TEST_UNWIND_LEAST 7
// The value a thread that the unwinding check ends with pthread_exit exits with.
#define BUSTER_LANE_TEST_UNWIND_EXIT 42

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC && !defined(__FTLC__) // whose programs have no unwind tables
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

BUSTER_TEST(main_unwinding)
{
    BUSTER_CHECK(lane_test_unwinds());
}
#endif
