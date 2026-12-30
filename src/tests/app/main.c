// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of build/compiler as a program, for test-lanes. main.c includes this file in each of its units, after the base's tests:
//   - The state that the units share (docs/modules.md, "Programs that are still one file"): every unit finds each variable of os's, arena's and lane's
//     at the same address and reads what the unit before it wrote, and a second thread has thread-local state of its own.
//   - The start page (#2886), where the link script makes one: the small state of arena and exit_helper together in one base page of .bss.
//   - Unwinding (#652), in a static executable: backtrace from two of the test's calls deep walks them and every frame
//     below them to the process's start. glibc unwinds a thread for pthread_exit and pthread_cancel through libgcc,
//     which finds a static executable's frames through _dl_find_object, as its start doesn't register them (main.c's
//     __wrap___register_frame_info): so a thread three of the test's frames below the one that pushed its cleanup
//     handler is cancelled in pause, and another calls pthread_exit there; each must run its handler and join with its
//     value (PTHREAD_CANCELED, or the one it exits with).

#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
#include <tests/test.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <unistd.h>
#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
#include <execinfo.h>
#endif
#endif

// ---------------------------------------------------------------------------------------------------------------------
// The state that the units share

// 19 variables, and in a sanitizer build the tests' two switches. `thread_locals` of them come first.
#define BUSTER_MAIN_TEST_THREAD_LOCALS 6
#define BUSTER_MAIN_TEST_VARIABLES 21

typedef struct MainTestState MainTestState;
struct MainTestState
{
    const void* addresses[BUSTER_MAIN_TEST_VARIABLES];
    uint32_t count;
    // arena_small_floor and wf_libc_late_init as the unit found them, and what it wrote into the second one, a function of its own.
    uint64_t found;
    void (*found_init)(void);
    void (*init)(void);
};

static void main_test_init(void)
{
}

// Reads arena_small_floor and wf_libc_late_init, writes `value` and this unit's function there, and says where it has each variable. The function is never
// called: wf_libc_late, which would have it called, stays false.
static MainTestState main_test_state(uint64_t value)
{
    MainTestState result = {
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
        .found = arena_small_floor,
        .found_init = wf_libc_late_init,
        .init = main_test_init,
    };
    arena_small_floor = value;
    wf_libc_late_init = main_test_init;
    return result;
}

MainTestState main_test_state_link(uint64_t value);
MainTestState main_test_state_executable(uint64_t value);
MainTestState main_test_state_dynamic(uint64_t value);

#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
MainTestState main_test_state_link(uint64_t value)
{
    return main_test_state(value);
}
#elif BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
MainTestState main_test_state_executable(uint64_t value)
{
    return main_test_state(value);
}
#elif BUSTER_IN_UNIT(BUSTER_UNIT_DYNAMIC)
MainTestState main_test_state_dynamic(uint64_t value)
{
    return main_test_state(value);
}
#else
// One round over the units on this thread, which each write a number that the next one reads: this unit's own state after it.
static MainTestState main_test_units(void)
{
    const uint64_t kept = arena_small_floor;
    void (*const kept_init)(void) = wf_libc_late_init;
    const MainTestState own = main_test_state(4096);
    const MainTestState units[] = {
        main_test_state_link(2 * 4096),
        main_test_state_executable(3 * 4096),
        main_test_state_dynamic(4 * 4096),
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(units); i += 1)
    {
        BUSTER_CHECK(units[i].found == (i + 1) * 4096);
        BUSTER_CHECK(units[i].found_init == (i == 0 ? own.init : units[i - 1].init) && units[i].found_init != units[i].init);
        BUSTER_CHECK(units[i].count == own.count && memcmp(units[i].addresses, own.addresses, sizeof(own.addresses)) == 0);
    }
    BUSTER_CHECK(arena_small_floor == 4 * 4096 && wf_libc_late_init == units[BUSTER_ARRAY_LENGTH(units) - 1].init);
    arena_small_floor = kept;
    wf_libc_late_init = kept_init;
    return own;
}

static void* main_test_thread(void* argument)
{
    MainTestState* const state = argument;
    BUSTER_CHECK(arena_small_floor == 0 && thread_context.lane.count == 1);
    *state = main_test_units();
    return argument;
}

BUSTER_TEST(main_shared_state)
{
    const MainTestState here = main_test_units();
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
}

// ---------------------------------------------------------------------------------------------------------------------
// The start page

BUSTER_TEST(main_start_page)
{
    // The small state of a compile (#2886) must share a base page and remain inside the bounds the advice covers.
    // The marks are absent when another linker places the subsection or the build is dynamic.
    extern char _end[];
    extern char buster_start_data_begin[] __attribute__((weak));
    extern char buster_start_data_end[] __attribute__((weak));
    extern char __bss_start[];
    const uintptr_t start_data_begin = (uintptr_t)buster_start_data_begin;
    const uintptr_t start_data_end = (uintptr_t)buster_start_data_end;
    BUSTER_CHECK((start_data_begin != 0) == (start_data_end != 0));
    if (start_data_begin != 0)
    {
        arena_static_base_pages();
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
        bool found = false;
        const bool start_data_advised = lane_test_vm_flag(start_data_begin, "nh", &found) && found;
        // Together in one page of .bss.
        BUSTER_CHECK(packed);
        // Which may not take huge pages.
        BUSTER_CHECK(start_data_advised);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Unwinding

// Unwinding: the frames backtrace may return, and the least it must from lane_test_unwind_inner: that function, its
// caller, the test that calls that, main and the C library's three below main (__libc_start_call_main,
// __libc_start_main and _start). The frames between the test and main may be inlined.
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

BUSTER_TEST(main_unwinding)
{
    BUSTER_CHECK(lane_test_unwinds());
}
#endif
#endif
