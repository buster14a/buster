// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The entry point of build/compiler: the linker's tests and benchmarks, and the tools that CI runs them through. Its commands go to other programs one step
// at a time (docs/structure.md, "The steps"), and Mod 7 deletes it. buster-ld is the linker that ships (app/ld.c).

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/arena_internal.h>
#include <buster/lane.h>
#include <buster/lane_internal.h>
#include <buster/exit_helper.h>
#include <buster/linker/driver.h>
#include <buster/tools/dev/benchmarks.h>
#include <buster/tools/dev/call_graph.h>
#include <buster/tools/dev/parallel.h>
#include <buster/tools/dev/profile.h>
#include <tests/linker/corpus.h>
#include <tests/linker/import.h>
#include <tests/linker/inflate.h>
#include <tests/linker/link.h>
#include <tests/linker/resolve.h>
#include <tests/linker/write.h>
#include <tests/linker/zstd.h>
#include <tests/test.h>
#include <tests/tools/dev/call_graph.h>
#include <tests/tools/dev/floors_input.h>
#include <tests/tools/dev/parallel.h>
#include <tests/tools/dev/profile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#if BUSTER_FUZZ_AVAILABLE
#include <tests/fuzz.h>
#endif

// The threads the process's lanes started (LaneProcess.threads_created), written at its exit to the file BUSTER_TEST_THREADS names, for the tests that
// count a command's threads (#652): a library preloaded into a dynamic executable counts its calls of pthread_create too, which a static one doesn't
// load.
static __attribute__((destructor)) void lane_threads_report(void)
{
    const char* path = getenv("BUSTER_TEST_THREADS");
    FILE* file = path != 0 ? fopen(path, "w") : 0;
    if (file != 0)
    {
        fprintf(file, "%llu\n", (unsigned long long)__atomic_load_n(&lane_process.threads_created, __ATOMIC_RELAXED));
        fclose(file);
    }
}

static int main_run_lanes(int argc, char** argv)
{
    return test_main("test-lanes", argc, argv);
}

// A command by its name. Most get the words behind it. Those with `has_name` get the name too, as a program's first argument.
typedef struct MainCommand MainCommand;
struct MainCommand
{
    const char* name;
    int (*arguments)(int argc, char** argv);
    int (*alone)(void); // instead, for one that takes no word
    bool has_name;
};

static const MainCommand main_commands[] = {
    { .name = "test-lanes", .arguments = main_run_lanes },
    { .name = "test-link", .arguments = run_link_tests },
    { .name = "test-import", .arguments = run_import_tests },
    { .name = "test-executable", .arguments = run_executable_tests },
    { .name = "test-inflate", .arguments = run_inflate_tests },
    { .name = "test-zstd", .arguments = run_zstd_tests },
    { .name = "test-foreign", .arguments = run_foreign_tests },
    { .name = "test-foreign-corpus", .arguments = run_foreign_corpus_tests },
    { .name = "test-floors-input", .alone = run_floors_input_tests },
    { .name = "benchmark-lanes", .arguments = run_lane_benchmark, .has_name = true },
    { .name = "benchmark-import", .arguments = run_import_benchmark, .has_name = true },
    { .name = "benchmark-executable", .arguments = run_executable_benchmark, .has_name = true },
    { .name = "benchmark-foreign", .arguments = run_foreign_benchmark, .has_name = true },
    { .name = "benchmark-link", .arguments = run_link_benchmark, .has_name = true },
    { .name = "benchmark-floors", .arguments = run_floors_benchmark, .has_name = true },
    { .name = "check-call-graph", .arguments = run_check_call_graph },
    { .name = "test-call-graph", .arguments = run_call_graph_tests },
    { .name = "ab", .arguments = run_profile_command, .has_name = true },
    { .name = "hot-loops", .arguments = run_profile_command, .has_name = true },
    { .name = "label-spills", .arguments = run_profile_command, .has_name = true },
    { .name = "spill-report", .arguments = run_profile_command, .has_name = true },
    { .name = "branch-misses", .arguments = run_profile_command, .has_name = true },
    { .name = "time-runs", .arguments = run_profile_command, .has_name = true },
    { .name = "start-order", .arguments = run_profile_command, .has_name = true },
    { .name = "start-trace", .arguments = run_profile_command, .has_name = true },
    { .name = "test-profile", .arguments = run_profile_tests },
    { .name = "parallel", .arguments = run_parallel_command, .has_name = true },
    { .name = "test-parallel", .arguments = run_parallel_tests },
};

#if BUSTER_FUZZ_AVAILABLE
extern int LLVMFuzzerRunDriver(int* argc, char*** argv, int (*callback)(const uint8_t*, size_t));
// Weak: present whenever LeakSanitizer is linked (the fuzz builds' combined `address` mode), null otherwise.
extern int __lsan_do_recoverable_leak_check(void) __attribute__((weak));
#endif

// What a command line that names no command gets.
// The usage: on standard output and status 0 when `--help` asks for it (the hosted product's install runs it to see that
// the executable starts on its runner), else on standard error and status 1.
static int main_usage(bool asked)
{
    fputs("usage: compiler COMMAND [ARGUMENT]...\n"
          "  link-foreign, parallel, check-call-graph,\n"
          "  test-* and benchmark-* (docs/commands/README.md lists them)\n",
          asked ? stdout : stderr);
    return asked ? 0 : 1;
}

static int main_driver(int argc, char** argv)
{
    // A link's .bss in base pages (arena_static_base_pages) before the process touches any of it (#1444): with
    // transparent huge pages `always`, a read of a 2 MB stretch of .bss maps the huge zero page, and a write to it, even
    // after the advice, then takes a huge page of its own. A test or benchmark keeps its .bss as the kernel gives it.
    const bool links = argc >= 2 && strcmp(argv[1], "link-foreign") == 0;
    if (links)
    {
        arena_static_base_pages();
    }
    // Base pages on a virtual machine, or as BUSTER_HUGE_PAGES says (#1109), before any arena is reserved; and a link's
    // of other compilers' objects unadvised (#4273), whose advised arenas' faults compacted the 9700X's memory for 18% of
    // a debug link's samples on one lane and 24% on eight.
    arena_page_policy(getenv("BUSTER_HUGE_PAGES"), links);
#if BUSTER_SANITIZER_RESOURCES
    const char* no_threads = getenv("BUSTER_TEST_NO_LANE_THREADS");
    lane_test_resources.no_threads = no_threads != 0 && strcmp(no_threads, "1") == 0;
#endif
    // A test's hook, in every build (#905): the session's lane of this index fails to start (LaneProcess.fail_at),
    // written only when it is set.
    const char* fail_at = getenv("BUSTER_TEST_LANE_FAIL_AT");
    if (fail_at != 0)
    {
        lane_process.fail_at = (uint32_t)strtoul(fail_at, 0, 10);
    }
    const MainCommand* command = 0;
    for (uint32_t i = 0; argc >= 2 && command == 0 && i < BUSTER_ARRAY_LENGTH(main_commands); i += 1)
    {
        command = strcmp(argv[1], main_commands[i].name) == 0 ? &main_commands[i] : 0;
    }
    int result = 0;
    if (links)
    {
        arena_limits_fix();
        result = run_foreign_link(argc - 2, argv + 2);
        lane_exit_helper_start();
    }
    else if (command != 0 && command->arguments != 0)
    {
        result = command->has_name ? command->arguments(argc - 1, argv + 1) : command->arguments(argc - 2, argv + 2);
    }
    else if (command != 0 && command->alone != 0 && argc == 2)
    {
        result = command->alone();
    }
    else
    {
        result = main_usage(argc == 2 && strcmp(argv[1], "--help") == 0);
    }
    return result;
}

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
// A static executable's start without registering its .eh_frame with libgcc's unwinder (#652). Where the unwinder is
// linked, which glibc's pthread_exit and pthread_cancel bring, crtbeginT.o's frame_dummy registers it, and libgcc 13
// and later then sorts its every FDE: 1.16 million of the 1.41 million instructions of an empty file's -fsyntax-only, and
// its 634 KB read at every start. The link wraps both functions (cmake/BusterSettings.cmake) into these, which do
// nothing: libgcc finds the frames through glibc's _dl_find_object without the registration, as a dynamic executable's
// crtbegin.o leaves it to, and test-lanes checks that backtrace walks them.
void __wrap___register_frame_info(const void* begin, void* object);
void* __wrap___deregister_frame_info(const void* begin);

void __wrap___register_frame_info(const void* begin, void* object)
{
    BUSTER_UNUSED(begin);
    BUSTER_UNUSED(object);
}

void* __wrap___deregister_frame_info(const void* begin)
{
    BUSTER_UNUSED(begin);
    return 0;
}
#endif

int main(int argc, char** argv)
{
    int result;
#if defined(RLIMIT_STACK)
    // Lane 0 runs on this thread (lane.c), and its tests take more than an 8 MB soft limit leaves under the
    // sanitizers: raise the soft limit toward 32 MB where the hard one allows. Best effort: the lanes' own threads
    // carry their stacks already (BUSTER_LANE_STACK_BYTES).
    {
        struct rlimit stack;
        if (getrlimit(RLIMIT_STACK, &stack) == 0 && stack.rlim_cur != RLIM_INFINITY &&
            stack.rlim_cur < (rlim_t)32 * 1024 * 1024)
        {
            stack.rlim_cur = stack.rlim_max == RLIM_INFINITY || stack.rlim_max >= (rlim_t)32 * 1024 * 1024 ? (rlim_t)32 * 1024 * 1024 : stack.rlim_max;
            (void)setrlimit(RLIMIT_STACK, &stack);
        }
    }
#endif
#if BUSTER_FUZZ_AVAILABLE
    // The no-main engine takes over before normal command dispatch. Keep its
    // signal handlers, argument parsing, crash artifacts and replay protocol.
    if (argc >= 2 && strcmp(argv[1], "--fuzz") == 0)
    {
        // LeakSanitizer probes ptrace once per process, before its first leak scan, by forking a child and waiting
        // for it; LLVM 23.1.4's wait neither retries EINTR nor checks its result. libFuzzer's -timeout arms a
        // repeating SIGALRM without SA_RESTART, so an alarm during that wait reads an uninitialized status as a
        // child killed by a signal and reports "ptrace appears to be blocked" (#2060). Scanning once here, before
        // the engine arms its timer, runs that probe with no timer to interrupt it. A leak it finds is still
        // reported and still fails the hosted audit.
        if (__lsan_do_recoverable_leak_check)
        {
            __lsan_do_recoverable_leak_check();
        }
        argv[1] = argv[0];
        argc -= 1;
        argv += 1;
        result = LLVMFuzzerRunDriver(&argc, &argv, buster_fuzz_test_input);
    }
    else
#endif
    {
        result = main_driver(argc, argv);
    }
    return result;
}
