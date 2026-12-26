// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A tool's temporary directory that goes with the tool. A tool removes its own when it ends, but not when a signal ends it, a
// `timeout` or a gate that failed beside it, and /dev/shm is memory: the 9700X's filled with 11 GB in a day (#2029).
//
// wf_scratch_watch starts a process that waits for the tool to end and then removes the directory, unless wf_scratch_done has
// said that the tool did. wf_gates, whose guard waits for its end anyway, uses wf_scratch_remove alone. The includer defines
// _GNU_SOURCE.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int wf_scratch_remove_entry(const char* path, const struct stat* st, int kind, struct FTW* at)
{
    (void)st;
    (void)kind;
    (void)at;
    (void)remove(path);
    return 0;
}

// Removes DIRECTORY and all in it, again for up to ten seconds while a process that is still ending writes there.
static void wf_scratch_remove(const char* directory)
{
    const struct timespec pause = { .tv_nsec = 50000000 };
    struct stat st;
    for (int i = 0; i < 200 && lstat(directory, &st) == 0; i += 1)
    {
        if (i > 0)
        {
            (void)nanosleep(&pause, NULL);
        }
        (void)nftw(directory, wf_scratch_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    }
}

// Has DIRECTORY removed once this process and the workers that it forks have ended. Returns what wf_scratch_done takes, or -1 if
// it can't, and then only the caller removes the directory. The watcher is no child of the caller, which may wait for any child.
__attribute__((unused)) static int wf_scratch_watch(const char* directory)
{
    int ends[2] = { -1, -1 };
    if (pipe2(ends, O_CLOEXEC) == 0)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            // Out of the caller's session, so that what ends its process group doesn't end this.
            (void)setsid();
            if (fork() == 0)
            {
                (void)signal(SIGINT, SIG_IGN);
                (void)signal(SIGTERM, SIG_IGN);
                (void)signal(SIGHUP, SIG_IGN);
                // Whoever reads the caller's output, or waits for a lock that it holds, doesn't wait for this process.
                (void)dup2(ends[0], 0);
                (void)close_range(1u, ~0u, 0);
                char byte;
                ssize_t n;
                do
                {
                    n = read(0, &byte, 1u);
                } while (n < 0 && errno == EINTR);
                if (n == 0)
                {
                    wf_scratch_remove(directory);
                }
            }
            _exit(0);
        }
        while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR)
        {
        }
        (void)close(ends[0]);
        if (pid < 0)
        {
            (void)close(ends[1]);
            ends[1] = -1;
        }
    }
    return ends[1];
}

// The caller has removed the directory itself: its name may be another's from here on.
__attribute__((unused)) static void wf_scratch_done(int watch)
{
    if (watch >= 0)
    {
        const char byte = 0;
        (void)!write(watch, &byte, 1u);
        (void)close(watch);
    }
}
