// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests' process helpers: running a program with its output in files, for as long as BUSTER_TEST_RUN_SECONDS
// (test_run_status, test_run_environment and test_run), reading a file whole (test_read_file), and building the
// harness that loads a generated shared library and calls its entry (test_harness), and writing a file
// (test_write_file). They were the object writer's tests' until #5396 deleted the object writer; the linker's tests share
// them. main.c includes this file after test_paths.h.

#include "buster/compiler/test_paths.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

extern char** environ;
#define BUSTER_TEST_RUN_SECONDS 60
#define BUSTER_TEST_PATH_BYTES 4096

// Running programs
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_LINK || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// How a program run by test_run_status ended, so that a check can say which way it failed: the spawn's error
// (its file actions' or posix_spawnp's, after its retries; 0 once the program started), and, for a started program,
// waitpid's error (0 once it was reaped), whether it ran out of time (and was killed), and its wait status.
typedef struct TestRun TestRun;
struct TestRun
{
    int spawn_error;
    int wait_error;
    bool timed_out;
    int status;
};

// Runs `arguments` (a program on PATH and its arguments, null-terminated) with stdout and stderr in the files at
// `output_path` and `error_path`, using the null-terminated `environment`, for up to BUSTER_TEST_RUN_SECONDS,
// and returns its exit status: -1 if it couldn't start, was killed by a signal or ran out of time, which `run` tells
// apart. The arguments and environment are borrowed until this synchronous call returns.
static int test_run_status(char* const* arguments, const char* output_path, const char* error_path, char* const* environment, TestRun* run)
{
    int result = -1;
    run->wait_error = 0;
    run->timed_out = false;
    run->status = 0;
    posix_spawn_file_actions_t actions;
    run->spawn_error = posix_spawn_file_actions_init(&actions);
    if (run->spawn_error == 0)
    {
        pid_t child = 0;
        run->spawn_error = posix_spawn_file_actions_addopen(&actions, 1, output_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (run->spawn_error == 0)
        {
            run->spawn_error = posix_spawn_file_actions_addopen(&actions, 2, error_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        }
        const bool ready = run->spawn_error == 0;
        // A spawn starved of processes or memory by the commands running beside this one is retried for about ten
        // seconds. Any other spawn error is not: ETXTBSY, for one, is a writer that still holds the program open (a
        // linker that exited with its output open for writing, #5055), which a retry would hide. A started child's
        // own exit, signal or timeout is never retried either; `run` says which ended the run.
        bool spawned = false;
        for (uint32_t attempt = 0; ready && !spawned && attempt < 1000; attempt += 1)
        {
            const int error = posix_spawnp(&child, arguments[0], &actions, 0, arguments, environment);
            spawned = error == 0;
            run->spawn_error = error;
            if (!spawned && (error == EAGAIN || error == ENOMEM || error == EINTR) && attempt + 1 < 1000)
            {
                const struct timespec pause = {
                    .tv_sec = 0,
                    .tv_nsec = 10000000,
                };
                nanosleep(&pause, 0);
            }
            else if (!spawned)
            {
                attempt = 1000;
            }
        }
        if (spawned)
        {
            int status = 0;
            pid_t waited = 0;
            const struct timespec pause = {
                .tv_sec = 0,
                .tv_nsec = 1000000,
            };
            for (uint64_t milliseconds = 0; waited == 0 && milliseconds < 1000ull * BUSTER_TEST_RUN_SECONDS; milliseconds += 1)
            {
                waited = waitpid(child, &status, WNOHANG);
                if (waited < 0 && errno == EINTR)
                {
                    waited = 0;
                }
                else if (waited < 0)
                {
                    run->wait_error = errno;
                }
                if (waited == 0)
                {
                    nanosleep(&pause, 0);
                }
            }
            if (waited == 0)
            {
                kill(child, SIGKILL);
                waitpid(child, &status, 0);
                run->timed_out = true;
            }
            else if (waited == child && WIFEXITED(status))
            {
                result = WEXITSTATUS(status);
            }
            run->status = status;
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    return result;
}

// test_run_status's run, for a caller that needs only its exit status.
static int test_run_environment(char* const* arguments, const char* output_path, const char* error_path, char* const* environment)
{
    TestRun run;
    return test_run_status(arguments, output_path, error_path, environment, &run);
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_LINK || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
static int test_run(char* const* arguments, const char* output_path, const char* error_path)
{
    return test_run_environment(arguments, output_path, error_path, environ);
}
#endif
// A file's bytes, NUL-terminated, from `arena`; a null pointer if it can't be read.
static String8 test_read_file(Arena* arena, const char* path)
{
    String8 result = { 0 };
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat stats;
    if (fd != -1 && fstat(fd, &stats) == 0)
    {
        const uint64_t length = (uint64_t)stats.st_size;
        char* bytes = arena_push(arena, length + 1, 64);
        uint64_t read_bytes = 0;
        while (bytes != 0 && read_bytes < length)
        {
            const ssize_t count = read(fd, bytes + read_bytes, length - read_bytes);
            read_bytes += count > 0 ? (uint64_t)count : 0;
            bytes = count > 0 ? bytes : 0;
        }
        if (bytes != 0)
        {
            bytes[length] = 0;
            result.pointer = bytes;
            result.length = length;
        }
    }
    if (fd != -1)
    {
        close(fd);
    }
    return result;
}

// Writes `size` bytes to the file at `path`, created or truncated: whether every byte was written and the file closed.
static __attribute__((unused)) bool test_write_file(const char* path, const void* bytes, uint64_t size)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    uint64_t written = 0;
    bool result = fd != -1;
    while (result && written < size)
    {
        const ssize_t count = write(fd, (const uint8_t*)bytes + written, size - written);
        written += count > 0 ? (uint64_t)count : 0;
        result = count > 0 || (count < 0 && errno == EINTR);
    }
    result = fd != -1 && close(fd) == 0 && result;
    return result;
}

#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_LINK || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// What runs a shared library of test-link's (LinkProgramOptions.shared): a program that clang builds into `path`, which
// loads the library its first argument names (dlopen) and calls its buster_library_main with main's arguments,
// returning its status (99 if it can't). Whether clang built it.
static __attribute__((unused)) bool test_harness(const char* directory, char* path, uint64_t capacity, bool keep)
{
    static const char source[] = "#include <dlfcn.h>\n"
                                 "#include <stdio.h>\n"
                                 "int main(int argc, char** argv, char** envp)\n"
                                 "{\n"
                                 "    int result = 99;\n"
                                 "    void* library = argc >= 2 ? dlopen(argv[1], RTLD_NOW) : 0;\n"
                                 "    int (*entry)(int, char**, char**) = library != 0 ? (int (*)(int, char**, char**))dlsym(library, \"buster_library_main\") : 0;\n"
                                 "    if (entry != 0)\n"
                                 "    {\n"
                                 "        result = entry(argc, argv, envp);\n"
                                 "    }\n"
                                 "    else\n"
                                 "    {\n"
                                 "        fprintf(stderr, \"%s\\n\", dlerror());\n"
                                 "    }\n"
                                 "    return result;\n"
                                 "}\n";
    char source_path[BUSTER_TEST_PATH_BYTES];
    char output_path[BUSTER_TEST_PATH_BYTES];
    char error_path[BUSTER_TEST_PATH_BYTES];
    snprintf(source_path, sizeof(source_path), "%s/harness.c", directory);
    snprintf(output_path, sizeof(output_path), "%s/harness.out", directory);
    snprintf(error_path, sizeof(error_path), "%s/harness.err", directory);
    snprintf(path, capacity, "%s/harness", directory);
    FILE* file = fopen(source_path, "w");
    const bool written = file != 0 && fputs(source, file) >= 0;
    if (file != 0)
    {
        fclose(file);
    }
    char* arguments[] = { BUSTER_TEST_CC, "-O1", "-o", path, source_path, 0 };
    const bool built = written && test_run(arguments, output_path, error_path) == 0;
    if (!keep)
    {
        unlink(source_path);
        unlink(output_path);
        unlink(error_path);
    }
    return built;
}
#endif
