// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Real subprocess fixtures for campaign_process.h, including escaped descendants and parent-death cancellation.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../../../buster/tools/ci/campaign_process.h"
#include <dirent.h>
#include <pthread.h>
#include <spawn.h>
#include <string.h>
#include <sys/stat.h>

static unsigned campaign_test_checks;
static unsigned campaign_test_failures;

static void campaign_test_expect(bool condition, const char* message)
{
    campaign_test_checks += 1;
    if (!condition)
    {
        campaign_test_failures += 1;
        fprintf(stderr, "FAIL: %s\n", message);
    }
}

static void campaign_test_pause(void)
{
    const struct timespec pause = {
        .tv_nsec = 10000000
    };
    nanosleep(&pause, NULL);
}

static uint64_t campaign_test_now(void)
{
    uint64_t now = 0;
    if (!campaign_process_clock(&now))
    {
        abort();
    }
    return now;
}

static bool campaign_test_write(int fd, const void* data, size_t count)
{
    const unsigned char* bytes = data;
    size_t written = 0;
    bool valid = true;
    while (valid && written < count)
    {
        const ssize_t result = write(fd, bytes + written, count - written);
        if (result > 0)
        {
            written += (size_t)result;
        }
        else
        {
            valid = result < 0 && errno == EINTR;
        }
    }
    return valid;
}

static bool campaign_test_read(int fd, void* data, size_t count)
{
    unsigned char* bytes = data;
    size_t received = 0;
    bool valid = true;
    while (valid && received < count)
    {
        const ssize_t result = read(fd, bytes + received, count - received);
        if (result > 0)
        {
            received += (size_t)result;
        }
        else
        {
            valid = result < 0 && errno == EINTR;
        }
    }
    return valid;
}

static int campaign_test_probe(const char* mode, const char* marker)
{
    int result = 0;
    if (strcmp(mode, "success") == 0)
    {
        fputs("standard output\n", stdout);
        fputs("standard error\n", stderr);
    }
    else if (strcmp(mode, "failure") == 0)
    {
        result = 7;
    }
    else if (strcmp(mode, "signal") == 0)
    {
        raise(SIGUSR1);
        result = 1;
    }
    else if (strcmp(mode, "hold") == 0)
    {
        for (;;)
        {
            pause();
        }
    }
    else if (strcmp(mode, "launcher-thread") == 0)
    {
        int ready = open(marker, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (ready < 0 || close(ready) != 0)
        {
            return 1;
        }
        while (access(marker, F_OK) == 0)
        {
            campaign_test_pause();
        }
    }
    else
    {
        int ready[2] = { -1, -1 };
        const bool escaped = strncmp(mode, "escape", 6) == 0;
        const bool orphan = strstr(mode, "orphan") != NULL;
        pid_t child = pipe(ready) == 0 ? fork() : -1;
        if (child == 0)
        {
            close(ready[0]);
            bool valid = !escaped || setsid() >= 0;
            valid = signal(SIGTERM, SIG_IGN) != SIG_ERR && valid;
            valid = signal(SIGINT, SIG_IGN) != SIG_ERR && valid;
            valid = signal(SIGHUP, SIG_IGN) != SIG_ERR && valid;
            FILE* file = valid ? fopen(marker, "w") : NULL;
            valid = file != NULL;
            if (file != NULL)
            {
                valid = fprintf(file, "%ld\n", (long)getpid()) > 0 && valid;
                valid = fclose(file) == 0 && valid;
            }
            const char byte = valid ? '1' : '0';
            valid = campaign_test_write(ready[1], &byte, 1) && valid;
            close(ready[1]);
            if (!valid)
            {
                _exit(1);
            }
            for (;;)
            {
                pause();
            }
        }
        else if (child > 0)
        {
            close(ready[1]);
            char byte = 0;
            const bool valid = campaign_test_read(ready[0], &byte, 1) && byte == '1';
            close(ready[0]);
            if (!valid)
            {
                kill(child, SIGKILL);
                waitpid(child, NULL, 0);
                result = 1;
            }
            else if (!orphan)
            {
                for (;;)
                {
                    pause();
                }
            }
        }
        else
        {
            result = 1;
        }
    }
    return result;
}

static pid_t campaign_test_marker(const char* path)
{
    FILE* file = fopen(path, "r");
    long child = 0;
    if (file != NULL)
    {
        if (fscanf(file, "%ld", &child) != 1 || child <= 0 || child > INT_MAX)
        {
            child = 0;
        }
        fclose(file);
    }
    return (pid_t)child;
}

static void campaign_test_gone(const char* path)
{
    const pid_t child = campaign_test_marker(path);
    campaign_test_expect(child > 0, "descendant wrote its identity");
    bool gone = child > 0 && kill(child, 0) < 0 && errno == ESRCH;
    campaign_test_expect(gone, "descendant is reaped before supervisor returns");
    if (child > 0 && !gone)
    {
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
    }
}

static CampaignProcessResult campaign_test_run(const char* binary, const char* directory, const char* mode, uint64_t budget)
{
    char log[4096];
    char marker[4096];
    snprintf(log, sizeof(log), "%s/%s.log", directory, mode);
    snprintf(marker, sizeof(marker), "%s/%s.pid", directory, mode);
    char* arguments[] = {
        (char*)binary,
        "--probe",
        (char*)mode,
        marker,
        NULL
    };
    CampaignProcessResult result = campaign_process_run(arguments, log, budget);
    campaign_test_expect(result.cleanup, "command returns only after all children are reaped");
    if (strstr(mode, "orphan") != NULL || strncmp(mode, "escape", 6) == 0)
    {
        campaign_test_gone(marker);
    }
    return result;
}

static void campaign_test_cancel(const char* binary, const char* directory, int number, bool parent_death)
{
    char log[4096];
    char marker[4096];
    snprintf(log, sizeof(log), "%s/cancel-%d-%d.log", directory, number, parent_death);
    snprintf(marker, sizeof(marker), "%s/cancel-%d-%d.pid", directory, number, parent_death);
    int result_channel[2] = { -1, -1 };
    int identity_channel[2] = { -1, -1 };
    bool valid = pipe2(result_channel, O_CLOEXEC) == 0 && pipe2(identity_channel, O_CLOEXEC) == 0;
    pid_t owner = valid ? fork() : -1;
    if (owner == 0)
    {
        close(result_channel[0]);
        close(identity_channel[0]);
        pid_t supervisor = parent_death ? fork() : 0;
        if (supervisor == 0)
        {
            pid_t self = getpid();
            bool announced = campaign_test_write(identity_channel[1], &self, sizeof(self));
            close(identity_channel[1]);
            char* arguments[] = {
                (char*)binary,
                "--probe",
                "escape",
                marker,
                NULL
            };
            if (!parent_death)
            {
                sigset_t blocked;
                sigemptyset(&blocked);
                sigaddset(&blocked, number);
                signal(number, SIG_IGN);
                sigprocmask(SIG_BLOCK, &blocked, NULL);
            }
            CampaignProcessResult result = campaign_process_run(arguments, log, 5000);
            if (!parent_death)
            {
                sigset_t restored;
                struct sigaction action;
                bool settings = sigprocmask(SIG_SETMASK, NULL, &restored) == 0 && sigismember(&restored, number) == 1;
                settings = sigaction(number, NULL, &action) == 0 && action.sa_handler == SIG_IGN && settings;
                if (!settings)
                {
                    result.status = 126;
                }
            }
            bool delivered = campaign_test_write(result_channel[1], &result, sizeof(result));
            close(result_channel[1]);
            _exit(announced && delivered ? 0 : 1);
        }
        close(result_channel[1]);
        close(identity_channel[1]);
        if (supervisor < 0)
        {
            _exit(1);
        }
        for (;;)
        {
            pause();
        }
    }
    if (result_channel[1] >= 0)
    {
        close(result_channel[1]);
    }
    if (identity_channel[1] >= 0)
    {
        close(identity_channel[1]);
    }
    pid_t supervisor = -1;
    valid = valid && owner > 0 && campaign_test_read(identity_channel[0], &supervisor, sizeof(supervisor));
    const uint64_t deadline = campaign_test_now() + UINT64_C(5000000000);
    while (valid && campaign_test_marker(marker) == 0 && campaign_test_now() < deadline)
    {
        campaign_test_pause();
    }
    valid = valid && campaign_test_marker(marker) > 0;
    campaign_test_expect(valid, "cancellation fixture launched its escaped descendant");
    if (owner > 0)
    {
        kill(parent_death ? owner : supervisor > 0 ? supervisor : owner, number);
    }
    CampaignProcessResult result = { 0 };
    bool received = valid && campaign_test_read(result_channel[0], &result, sizeof(result));
    campaign_test_expect(received && result.cancelled && !result.timed_out && result.cleanup && result.status == 128 + (parent_death ? SIGTERM : number), "cancellation is propagated after complete cleanup");
    int status = 0;
    if (owner > 0)
    {
        campaign_test_expect(waitpid(owner, &status, 0) == owner, "cancellation owner is reaped");
    }
    if (parent_death && supervisor > 0)
    {
        campaign_test_expect(waitpid(supervisor, &status, 0) == supervisor, "orphaned supervisor is reaped");
    }
    campaign_test_gone(marker);
    if (result_channel[0] >= 0)
    {
        close(result_channel[0]);
    }
    if (identity_channel[0] >= 0)
    {
        close(identity_channel[0]);
    }
}

static void campaign_test_cleanup(const char* directory)
{
    DIR* entries = opendir(directory);
    if (entries != NULL)
    {
        struct dirent* entry = NULL;
        while ((entry = readdir(entries)) != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[4096];
                int length = snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
                if (length > 0 && (size_t)length < sizeof(path))
                {
                    unlink(path);
                }
            }
        }
        closedir(entries);
        rmdir(directory);
    }
}

typedef struct CampaignTestLauncher CampaignTestLauncher;
struct CampaignTestLauncher
{
    char* arguments[4];
    const char* marker;
    pid_t supervisor;
};

static void* campaign_test_launch_from_thread(void* context)
{
    CampaignTestLauncher* launcher = context;
    if (posix_spawn(&launcher->supervisor, launcher->arguments[0], NULL, NULL, launcher->arguments, environ) != 0)
    {
        return NULL;
    }
    const uint64_t deadline = campaign_test_now() + UINT64_C(4000000000);
    while (access(launcher->marker, F_OK) != 0 && campaign_test_now() < deadline)
    {
        campaign_test_pause();
    }
    return NULL;
}

static void campaign_test_launcher_thread(char* binary, char* directory)
{
    char marker[4096];
    snprintf(marker, sizeof(marker), "%s/launcher-thread.pid", directory);
    CampaignTestLauncher launcher = {
        .arguments = {binary, "--thread-supervisor", directory, NULL},
        .marker = marker,
        .supervisor = -1
    };
    pthread_t thread;
    const bool joined = pthread_create(&thread, NULL, campaign_test_launch_from_thread, &launcher) == 0 && pthread_join(thread, NULL) == 0;
    const bool released = joined && unlink(marker) == 0;
    int status = 0;
    const bool reaped = launcher.supervisor > 0 && waitpid(launcher.supervisor, &status, 0) == launcher.supervisor;
    campaign_test_expect(released && reaped && WIFEXITED(status) && WEXITSTATUS(status) == 0,
                         "a launcher thread can retire while its process still owns the measurement");
}

int main(int argc, char** argv)
{
    int result = 1;
    if (argc == 4 && strcmp(argv[1], "--probe") == 0)
    {
        result = campaign_test_probe(argv[2], argv[3]);
    }
    else if (argc == 3 && strcmp(argv[1], "--thread-supervisor") == 0)
    {
        const CampaignProcessResult run = campaign_test_run(argv[0], argv[2], "launcher-thread", 5000);
        result = run.status == 0 && !run.cancelled && run.cleanup ? 0 : 1;
    }
    else if (argc == 1)
    {
        char binary[4096];
        char directory[] = "/tmp/buster-campaign-process-XXXXXX";
        bool valid = realpath(argv[0], binary) != NULL && mkdtemp(directory) != NULL && prctl(PR_SET_CHILD_SUBREAPER, 1) == 0;
        campaign_test_expect(valid, "process fixture setup");
        if (valid)
        {
            CampaignProcessResult run = campaign_test_run(binary, directory, "success", 5000);
            campaign_test_expect(run.status == 0 && !run.cancelled && !run.timed_out && !run.descendants && run.elapsed_ns > 0, "clean command success");
            char path[4096];
            snprintf(path, sizeof(path), "%s/success.log", directory);
            FILE* file = fopen(path, "r");
            char bytes[128] = { 0 };
            size_t count = file != NULL ? fread(bytes, 1, sizeof(bytes) - 1, file) : 0;
            if (file != NULL)
            {
                fclose(file);
            }
            campaign_test_expect(count > 0 && strstr(bytes, "standard output") != NULL && strstr(bytes, "standard error") != NULL, "stdout and stderr retained in raw log");
            run = campaign_test_run(binary, directory, "success", 5000);
            campaign_test_expect(run.status == 125, "an existing raw log cannot be overwritten");
            char symlink_path[4096];
            snprintf(symlink_path, sizeof(symlink_path), "%s/symlink.log", directory);
            bool linked = symlink(path, symlink_path) == 0;
            char* probe[] = {
                binary,
                "--probe",
                "success",
                path,
                NULL
            };
            run = campaign_process_run(probe, symlink_path, 5000);
            campaign_test_expect(linked && run.status == 125 && run.cleanup, "log symlinks are refused");
            run = campaign_test_run(binary, directory, "failure", 5000);
            campaign_test_expect(run.status == 7 && !run.timed_out && !run.cancelled, "failed command preserves exit status");
            run = campaign_test_run(binary, directory, "signal", 5000);
            campaign_test_expect(run.status == 128 + SIGUSR1 && !run.cancelled, "signalled command preserves status");
            run = campaign_test_run(binary, directory, "hold", 80);
            campaign_test_expect(run.status == 124 && run.timed_out && !run.cancelled && run.elapsed_ns >= UINT64_C(80000000), "command deadline interrupts measurement");
            run = campaign_test_run(binary, directory, "escape", 80);
            campaign_test_expect(run.status == 124 && run.timed_out && run.descendants, "timeout kills an escaped termination-ignoring descendant");
            run = campaign_test_run(binary, directory, "orphan", 5000);
            campaign_test_expect(run.status == 125 && run.descendants && !run.timed_out, "successful leader cannot leave background children");
            run = campaign_test_run(binary, directory, "escape-orphan", 5000);
            campaign_test_expect(run.status == 125 && run.descendants && !run.timed_out, "successful leader cannot leave escaped descendants");
            campaign_test_cancel(binary, directory, SIGINT, false);
            campaign_test_cancel(binary, directory, SIGTERM, false);
            campaign_test_cancel(binary, directory, SIGHUP, false);
            campaign_test_cancel(binary, directory, SIGKILL, true);
            campaign_test_launcher_thread(binary, directory);
            char* missing[] = {
                "/no-such-buster-campaign-command",
                NULL
            };
            snprintf(path, sizeof(path), "%s/missing.log", directory);
            run = campaign_process_run(missing, path, 5000);
            campaign_test_expect(run.status == 127 && run.cleanup, "missing command fails with complete cleanup");
            snprintf(path, sizeof(path), "%s/zero-budget.log", directory);
            run = campaign_process_run(missing, path, 0);
            campaign_test_expect(run.status == 125 && run.cleanup && access(path, F_OK) != 0, "zero deadline cannot launch a command");
            pid_t unrelated = fork();
            if (unrelated == 0)
            {
                for (;;)
                {
                    pause();
                }
            }
            snprintf(path, sizeof(path), "%s/unrelated.log", directory);
            run = campaign_process_run(missing, path, 5000);
            campaign_test_expect(unrelated > 0 && run.status == 125 && kill(unrelated, 0) == 0, "caller with unrelated children is refused without killing them");
            if (unrelated > 0)
            {
                kill(unrelated, SIGKILL);
                waitpid(unrelated, NULL, 0);
            }
            campaign_test_cleanup(directory);
        }
        printf("campaign process: %u checks, %u failures\n", campaign_test_checks, campaign_test_failures);
        result = campaign_test_failures == 0 ? 0 : 1;
    }
    return result;
}
