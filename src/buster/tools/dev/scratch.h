// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A tool's temporary directory that goes with the tool. A tool removes its own when it ends, but not when a signal ends it, a
// `timeout` or a gate that failed beside it, and /dev/shm is memory: the 9700X's filled with 11 GB in a day (#2029).
//
// wf_scratch_watch starts a process that waits for the tool to end and then removes the directory; wf_scratch_end removes it at
// a normal end, and tells that process only once the directory is gone. The directory has to be one that the caller made for
// itself (mkdtemp). wf_gates, whose guard waits for its end anyway, uses wf_scratch_remove alone. The includer defines
// _GNU_SOURCE.
//
// What "the tool has ended" means: the watcher waits for the caller and for every process that the caller forked and that runs no
// other program. A program that the caller started doesn't hold it up: the directory goes from under one that still runs, whose
// next file there fails.
//
// The watcher is a child of the caller, and wf_scratch_end waits for its end once the directory is gone. So a run that ends normally and could
// remove its directory leaves no process behind, not even for a moment. If it couldn't, the watcher stays to try again. CI's supervisor counts each one that it has to reap itself, and takes no measurement from such a run
// (campaign_process.h). A caller mustn't wait for any child, only for its own by their numbers.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/socket.h>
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

// How often wf_scratch_remove tries, every 50 ms. The self-test's runs lower it to have a removal that doesn't end.
static int wf_scratch_tries = 200;

// Whether PATH is the directory whose stat was MADE when it was made, and not another one of that name.
static bool wf_scratch_is(const char* path, const struct stat* made)
{
    struct stat st;
    return lstat(path, &st) == 0 && st.st_dev == made->st_dev && st.st_ino == made->st_ino;
}

// Removes the directory MADE and all in it, and tries for ten seconds while a process that is still ending writes there. Whether
// it is gone from both of its names: DIRECTORY and DIRECTORY.removed, which it gets first, so that a program that still runs can't
// go on filling it. Whoever tries again, after a removal that didn't end or a process that died in it, finds it by either.
// Another directory of either name isn't touched; one that has the second leaves this one the first.
static bool wf_scratch_remove(const char* directory, const struct stat* made)
{
    const struct timespec pause = { .tv_nsec = 50000000 };
    char moved[PATH_MAX + 16];
    snprintf(moved, sizeof(moved), "%s.removed", directory);
    if (wf_scratch_is(directory, made))
    {
        (void)renameat2(AT_FDCWD, directory, AT_FDCWD, moved, RENAME_NOREPLACE);
    }
    const char* const path = wf_scratch_is(moved, made) ? moved : directory;
    for (int i = 0; i < wf_scratch_tries && wf_scratch_is(path, made); i += 1)
    {
        if (i > 0)
        {
            (void)nanosleep(&pause, NULL);
        }
        (void)nftw(path, wf_scratch_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    }
    return !wf_scratch_is(path, made);
}

typedef struct WfScratch WfScratch;
struct WfScratch
{
    struct stat made; // the directory
    int fd;           // to the watcher, or -1 without one
    pid_t watcher;    // a child of the caller
};

static void wf_scratch_reap(pid_t child)
{
    while (child > 0 && waitpid(child, NULL, 0) < 0 && errno == EINTR)
    {
    }
}

// The watcher, which says that it is there with its number, and removes DIRECTORY at the end of SOCKET unless a message comes.
static void wf_scratch_watcher(const char* directory, const struct stat* made, int socket)
{
    (void)signal(SIGINT, SIG_IGN);
    (void)signal(SIGTERM, SIG_IGN);
    (void)signal(SIGHUP, SIG_IGN);
    // Whoever reads the caller's output, or waits for a lock that it holds, doesn't wait for this process.
    const pid_t self = getpid();
    if (dup2(socket, 0) == 0 && close_range(1u, ~0u, 0) == 0 && send(0, &self, sizeof(self), MSG_NOSIGNAL) == (ssize_t)sizeof(self))
    {
        char byte;
        ssize_t n;
        do
        {
            n = recv(0, &byte, sizeof(byte), 0);
        } while (n < 0 && errno == EINTR);
        if (n <= 0)
        {
            (void)wf_scratch_remove(directory, made);
        }
    }
}

// Has DIRECTORY removed once this process has ended (see above). Without a watcher, which it says on stderr, only wf_scratch_end
// removes it. LOST is the self-test's: the watcher isn't started, as when its fork fails.
__attribute__((unused)) static WfScratch wf_scratch_watch(const char* directory, bool lost)
{
    WfScratch result = { .fd = -1, .watcher = -1 };
    int ends[2] = { -1, -1 };
    if (lstat(directory, &result.made) == 0 && socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends) == 0)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            // Out of the caller's session, so that what ends its process group doesn't end the watcher.
            (void)setsid();
            if (!lost)
            {
                wf_scratch_watcher(directory, &result.made, ends[0]);
            }
            _exit(0);
        }
        (void)close(ends[0]);
        // Its number, or the end if it isn't there.
        ssize_t n;
        do
        {
            n = recv(ends[1], &result.watcher, sizeof(result.watcher), 0);
        } while (n < 0 && errno == EINTR);
        if (n == (ssize_t)sizeof(result.watcher))
        {
            result.fd = ends[1];
        }
        else
        {
            result.watcher = -1;
            (void)close(ends[1]);
            wf_scratch_reap(pid);
        }
    }
    if (result.fd < 0)
    {
        fprintf(stderr, "can't start the process that removes %s if this one is killed\n", directory);
    }
    return result;
}

// Removes DIRECTORY, at the caller's normal end, and says on stderr if it can't: the watcher then tries again. One that has died
// meanwhile changes nothing. Whether the directory is gone.
__attribute__((unused)) static bool wf_scratch_end(WfScratch scratch, const char* directory)
{
    const bool gone = wf_scratch_remove(directory, &scratch.made);
    if (!gone)
    {
        fprintf(stderr, "can't remove %s\n", directory);
    }
    if (scratch.fd >= 0)
    {
        const char byte = 0;
        if (gone)
        {
            // Its name may be another's from here on.
            (void)send(scratch.fd, &byte, sizeof(byte), MSG_NOSIGNAL);
            wf_scratch_reap(scratch.watcher);
        }
        (void)close(scratch.fd);
    }
    return gone;
}
