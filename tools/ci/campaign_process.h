// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// One bounded command for campaign.c. The single-threaded caller owns no other children. Like build-budget.c,
// the supervisor adopts escaped grandchildren and reaps every descendant before returning to the lock owner.
#ifndef BUSTER_CAMPAIGN_PROCESS_H
#define BUSTER_CAMPAIGN_PROCESS_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct CampaignProcessResult CampaignProcessResult;
struct CampaignProcessResult
{
    int status;
    bool timed_out;
    bool cancelled;
    bool descendants;
    bool cleanup;
    uint64_t elapsed_ns;
};

static volatile sig_atomic_t campaign_process_signal;
static volatile sig_atomic_t campaign_process_owner;

static void campaign_process_parent_exited(int number)
{
    (void)number;
    // Linux also sends the parent-death signal when the thread that forked us exits. The runner's process can still
    // own this step through another thread. Only loss of the parent process cancels the command.
    if (getppid() != campaign_process_owner)
    {
        const int error = errno;
        kill(getpid(), SIGTERM);
        errno = error;
    }
}

static bool campaign_process_watch_parent(pid_t owner)
{
    campaign_process_owner = owner;
    return owner > 1 && prctl(PR_SET_PDEATHSIG, SIGUSR1) == 0 && getppid() == owner;
}

static void campaign_process_interrupted(int number)
{
    if (campaign_process_signal == 0)
    {
        campaign_process_signal = number;
    }
}

static bool campaign_process_clock(uint64_t* value)
{
    struct timespec now = { 0 };
    bool valid = clock_gettime(CLOCK_MONOTONIC, &now) == 0 && now.tv_sec >= 0;
    if (valid)
    {
        *value = (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
    }
    return valid;
}

// Match only direct children, as build-budget.c does; some hosted kernels omit /proc/PID/task/TID/children.
// An owned child's PID cannot be reused until this thread reaps it. Repeated sweeps also reach descendants
// that created another process group or session, as their killed parents cause the subreaper to adopt them.
static bool campaign_process_children(int number, bool* present)
{
    DIR* directory = opendir("/proc");
    bool valid = directory != NULL;
    *present = false;
    if (directory != NULL)
    {
        struct dirent* entry = NULL;
        while ((entry = readdir(directory)) != NULL)
        {
            char* end = NULL;
            long child = strtol(entry->d_name, &end, 10);
            if (child > 0 && child <= INT_MAX && *end == 0)
            {
                char path[80];
                snprintf(path, sizeof(path), "/proc/%ld/status", child);
                FILE* file = fopen(path, "r");
                if (file != NULL)
                {
                    char line[256];
                    long parent = 0;
                    while (fgets(line, sizeof(line), file) != NULL)
                    {
                        if (sscanf(line, "PPid: %ld", &parent) == 1)
                        {
                            break;
                        }
                    }
                    fclose(file);
                    if (parent == (long)getpid())
                    {
                        *present = true;
                        if (number != 0 && kill((pid_t)child, number) != 0 && errno != ESRCH)
                        {
                            valid = false;
                        }
                    }
                }
            }
        }
        valid = closedir(directory) == 0 && valid;
    }
    return valid;
}

static CampaignProcessResult campaign_process_run(char** arguments, const char* log_path, uint64_t timeout_ms)
{
    CampaignProcessResult result = {
        .status = 125,
        .cleanup = true
    };
    const pid_t owner = getppid();
    uint64_t start = 0;
    bool present = false;
    bool valid = arguments != NULL && arguments[0] != NULL && log_path != NULL && timeout_ms > 0 && timeout_ms <= UINT64_MAX / UINT64_C(1000000);
    valid = valid && campaign_process_clock(&start) && campaign_process_children(0, &present) && !present;
    uint64_t budget = timeout_ms <= UINT64_MAX / UINT64_C(1000000) ? timeout_ms * UINT64_C(1000000) : 0;
    valid = valid && budget <= UINT64_MAX - start;
    int output = valid ? open(log_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600) : -1;
    if (output >= 0 && output <= STDERR_FILENO)
    {
        int duplicate = fcntl(output, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        close(output);
        output = duplicate;
    }
    valid = valid && output >= 0;
    const int signals[] = {
        SIGINT,
        SIGTERM,
        SIGHUP,
        SIGCHLD,
        SIGUSR1
    };
    struct sigaction original[sizeof(signals) / sizeof(*signals)];
    size_t installed = 0;
    int original_reaper = 0;
    int original_parent_signal = 0;
    sigset_t original_mask;
    bool saved_mask = false;
    bool saved_reaper = false;
    bool saved_parent_signal = false;
    const sig_atomic_t original_owner = campaign_process_owner;
    campaign_process_signal = 0;
    if (valid)
    {
        saved_mask = sigprocmask(SIG_SETMASK, NULL, &original_mask) == 0;
        saved_reaper = prctl(PR_GET_CHILD_SUBREAPER, &original_reaper) == 0;
        saved_parent_signal = prctl(PR_GET_PDEATHSIG, &original_parent_signal) == 0;
        valid = saved_mask && saved_reaper && saved_parent_signal && prctl(PR_SET_CHILD_SUBREAPER, 1) == 0;
    }
    for (size_t i = 0; valid && i < sizeof(signals) / sizeof(*signals); i += 1)
    {
        struct sigaction action = {
            .sa_handler = campaign_process_interrupted
        };
        if (signals[i] == SIGCHLD)
        {
            action.sa_handler = SIG_DFL;
        }
        else if (signals[i] == SIGUSR1)
        {
            action.sa_handler = campaign_process_parent_exited;
        }
        sigemptyset(&action.sa_mask);
        valid = sigaction(signals[i], &action, &original[i]) == 0;
        installed += valid;
    }
    if (valid)
    {
        sigset_t monitored;
        sigemptyset(&monitored);
        for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); i += 1)
        {
            sigaddset(&monitored, signals[i]);
        }
        valid = sigprocmask(SIG_UNBLOCK, &monitored, NULL) == 0 && campaign_process_watch_parent(owner);
        if (getppid() != owner)
        {
            campaign_process_signal = SIGTERM;
        }
    }
    pid_t leader = -1;
    if (valid && campaign_process_signal == 0)
    {
        leader = fork();
        if (leader == 0)
        {
            struct sigaction normal = {
                .sa_handler = SIG_DFL
            };
            sigemptyset(&normal.sa_mask);
            bool ready = true;
            for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); i += 1)
            {
                ready = sigaction(signals[i], &normal, NULL) == 0 && ready;
            }
            ready = ready && setpgid(0, 0) == 0 && dup2(output, STDOUT_FILENO) >= 0 && dup2(output, STDERR_FILENO) >= 0;
            if (output > STDERR_FILENO)
            {
                close(output);
            }
            if (!ready)
            {
                _exit(125);
            }
            execvp(arguments[0], arguments);
            perror("campaign: exec");
            _exit(127);
        }
        valid = leader > 0;
        if (valid)
        {
            // Both sides create the group, so cancellation cannot miss the fork-to-exec interval.
            int grouped = setpgid(leader, leader);
            valid = grouped == 0 || errno == EACCES || errno == ESRCH;
        }
    }
    result.status = valid ? 0 : 125;
    bool leader_live = leader > 0;
    bool children = leader_live;
    bool stopping = false;
    uint64_t stop_time = 0;
    result.cleanup = !children;
    while (children)
    {
        uint64_t now = start;
        if (!campaign_process_clock(&now) && result.status == 0)
        {
            result.status = 125;
        }
        if (campaign_process_signal != 0)
        {
            result.cancelled = true;
            result.status = 128 + campaign_process_signal;
        }
        else if (!stopping && now - start >= budget)
        {
            result.timed_out = true;
            result.status = 124;
        }
        if (result.status != 0 && !stopping)
        {
            stopping = true;
            stop_time = now;
        }
        if (stopping)
        {
            const int number = now - stop_time >= UINT64_C(1000000000) ? SIGKILL : SIGTERM;
            // Only signal the group while its unreaped leader still reserves this PID. Adopted children below
            // cover every remaining group after leader exit, without ever targeting a reused group ID.
            if (leader_live)
            {
                kill(-leader, number);
            }
            if (!campaign_process_children(number, &present))
            {
                valid = false;
            }
        }
        int status = 0;
        const pid_t child = waitpid(-1, &status, WNOHANG);
        if (child > 0)
        {
            if (child == leader)
            {
                leader_live = false;
                const int code = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 125;
                if (result.status == 0)
                {
                    result.status = code;
                }
            }
            else
            {
                result.descendants = true;
                if (result.status == 0)
                {
                    result.status = 125;
                }
            }
        }
        else if (child < 0 && errno == ECHILD)
        {
            children = false;
            result.cleanup = true;
        }
        else
        {
            if (child < 0 && errno != EINTR && result.status == 0)
            {
                result.status = 125;
            }
            if (child == 0 && !leader_live)
            {
                result.descendants = true;
                if (result.status == 0)
                {
                    result.status = 125;
                }
            }
            const struct timespec pause = {
                .tv_nsec = 10000000
            };
            nanosleep(&pause, NULL);
        }
    }
    uint64_t end = start;
    if (!campaign_process_clock(&end) && result.status == 0)
    {
        result.status = 125;
    }
    result.elapsed_ns = end - start;
    if (campaign_process_signal != 0)
    {
        result.cancelled = true;
        result.status = 128 + campaign_process_signal;
    }
    if (output >= 0)
    {
        const bool flushed = fsync(output) == 0;
        const bool closed = close(output) == 0;
        if ((!flushed || !closed) && result.status == 0)
        {
            result.status = 125;
        }
    }
    if (saved_parent_signal)
    {
        valid = prctl(PR_SET_PDEATHSIG, original_parent_signal) == 0 && valid;
    }
    if (saved_reaper)
    {
        valid = prctl(PR_SET_CHILD_SUBREAPER, original_reaper) == 0 && valid;
    }
    if (saved_mask)
    {
        valid = sigprocmask(SIG_SETMASK, &original_mask, NULL) == 0 && valid;
    }
    for (size_t i = 0; i < installed; i += 1)
    {
        valid = sigaction(signals[i], &original[i], NULL) == 0 && valid;
    }
    campaign_process_owner = original_owner;
    if (!valid && result.status == 0)
    {
        result.status = 125;
    }
    if (campaign_process_signal != 0)
    {
        result.cancelled = true;
        result.status = 128 + campaign_process_signal;
    }
    return result;
}

#endif
