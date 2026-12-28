// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of build/compiler as a program:
//   - Unwinding (#652), in a static executable: backtrace from two of the test's calls deep walks them and every frame

#include <tests/test.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <unistd.h>
#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
#include <execinfo.h>
#endif

// Unwinding: the frames backtrace may return, and the least it must from lane_test_unwind_inner: that function, its
// caller, the frame that calls that (run_lane_tests, or the main_command it is inlined into), main and the C library's
// three below main (__libc_start_call_main, __libc_start_main and _start).
#define BUSTER_LANE_TEST_UNWIND_FRAMES 64
#define BUSTER_LANE_TEST_UNWIND_LEAST 7
// The value a thread that the unwinding check ends with pthread_exit exits with.
#define BUSTER_LANE_TEST_UNWIND_EXIT 42

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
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
#else
static bool lane_test_unwinds(void)
{
    return true;
}
#endif
