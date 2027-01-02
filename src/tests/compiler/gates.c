// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Single-command C verification gate runner for Wavefront Engine (M0+ milestones, #4961).
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../buster/tools/dev/driver_flags.h"
#include "../../buster/tools/dev/scratch.h"
#include "../../buster/compiler/opt/cli_objrecord.h" // SHA-256

typedef struct WfGateCfg WfGateCfg;
// The Zen 5 version's flags, cmake/BusterSettings.cmake's for BUSTER_HOST_ARCH=znver5 and vector (#5827);
// src/buster/tools/ci/changes.c's self-test keeps them in step.
#define BUSTER_WF_ZEN5_FLAGS "-march=x86-64-v4 -maes -mgfni -mvaes -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg -mavx512vnni -mtune=znver5"

struct WfGateCfg
{
    char repo[PATH_MAX];
    char corpus[PATH_MAX];
    char ctest[PATH_MAX];
    char lua_src[PATH_MAX];
    char lua_scripts[PATH_MAX];
    char libraries[PATH_MAX];
    char rad_root[PATH_MAX];
    char clang_bin[PATH_MAX];
    char tmp_dir[PATH_MAX];
    char wf_bin[PATH_MAX];
    char wf_cc_bin[PATH_MAX];
    char wf_opt_cc_bin[PATH_MAX];
    char wf_opt_san_bin[PATH_MAX];
    char wf_opt_test_bin[PATH_MAX];
    char wf_opt_test_san_bin[PATH_MAX];
    char wf_opt_b1_test_bin[PATH_MAX];
    char wf_opt_b1_test_san_bin[PATH_MAX];
    char wf_opt_b2_test_bin[PATH_MAX];
    char wf_opt_b2_test_san_bin[PATH_MAX];
    char wf_opt_corpus_test_bin[PATH_MAX];
    char wf_opt_corpus_test_san_bin[PATH_MAX];
    char wf_opt_enc_test_bin[PATH_MAX];
    char wf_opt_enc_test_san_bin[PATH_MAX];
    char wf_objcheck_bin[PATH_MAX];
    char wf_equiv_bin[PATH_MAX];
    // --parent-cc and --parent-opt: another revision's buster-cc and buster-opt, whose objects the objcheck gate compares
    // with this tree's (#6269), or this revision's of the other host version, which the versions gate compares. Empty without them.
    char parent_cc_bin[PATH_MAX];
    char parent_opt_bin[PATH_MAX];
    // Only objcheck may use same-code's candidate drivers in place of the ones the build gate makes (#7198).
    char candidate_cc_bin[PATH_MAX];
    char candidate_opt_bin[PATH_MAX];
    // For the number gate (#6274): its test as the host computes and in integer code, and buster-cc and buster-opt
    // with every constant computed in integer code, as objects and linked.
    char wf_number_test_bin[2][PATH_MAX];
    char wf_other_obj[2][PATH_MAX];
    char wf_other_bin[2][PATH_MAX];
    char wf_san_bin[PATH_MAX];
    // The C++ driver, for the cxx gate (#6135): with its own flags, and with ASan+UBSan; and its checker.
    char wf_cxx_bin[PATH_MAX];
    char wf_cxx_san_bin[PATH_MAX];
    char wf_cxx_check_bin[PATH_MAX];
    // The persistent compilation daemon and thin client (#7276 Phase 1): Release and ASan+UBSan+LSan.
    char wf_wfd_bin[PATH_MAX];
    char wf_wfc_bin[PATH_MAX];
    char wf_wfd_san_bin[PATH_MAX];
    char wf_wfc_san_bin[PATH_MAX];
    // The MemorySanitizer and ThreadSanitizer drivers of the msan and tsan gates (#5467), which only --only builds.
    char wf_msan_bin[PATH_MAX];
    char wf_tsan_bin[PATH_MAX];
    // The linker of the wavefront executables (#5398): buster-ld, built from this tree by the build gate (ld_build)
    // or given by --linker PATH, unless --linker clang links them with clang -no-pie as before.
    char ld_bin[PATH_MAX];
    bool ld_build;
    bool ld_clang;
    bool ld_lld;
    // With --other-arch, the engine's other host version (#6507): its target's flags, and its buster-cc and buster-opt, as objects and
    // linked, whose objects the equiv gate compares with those that it judges.
    char other_flag_text[1024];
    char* other_flags[32];
    uint32_t other_flag_count;
    char wf_version_obj[2][PATH_MAX];
    char wf_version_bin[2][PATH_MAX];
    // The host target the drivers and buster-ld build for (#5466): BUSTER_WF_ZEN5_FLAGS by default, --arch NAME
    // for build.sh's print-host-flags with BUSTER_HOST_ARCH=NAME (vector on CI's drawn AVX-512 runners), or --host-flags.
    char host_flag_text[1024];
    char* host_flags[32];
    uint32_t host_flag_count;
    bool host_v3;
    // buster-wf's, buster-cc's, buster-opt's and buster-cxx's own flags, from the tree's drivers.flags (#5964, #5965).
    char wf_flag_text[8192];
    char cc_flag_text[8192];
    char opt_flag_text[8192];
    char cxx_flag_text[8192];
    WfDriverFlags wf_flags;
    WfDriverFlags cc_flags;
    WfDriverFlags opt_flags;
    WfDriverFlags cxx_flags;
    // The RAD Debugger's tree, the directory holding src/ (rad_root's raddebugger/ on the 9700X, rad_root itself for
    // src/buster/tools/ci/fetch-pinned.c's checkout), and its include options: the 9700X's frozen headers under
    // rad_root/headers, or with --rad-system-headers (taken when rad_root/headers/gui is absent) this host's, as on a
    // hosted Ubuntu runner.
    char rad_tree[PATH_MAX];
    char rad_build[PATH_MAX];
    char rad_inc_text[2048];
    char* rad_inc[24];
    uint32_t rad_inc_count;
    bool rad_system_headers;
    bool require_qemu;
    const char* only;
    const char* except;
    bool own_tmp; // no --tmp: this run made the directory, under a name that nothing had
    bool keep_tmp;
};

static double wf_now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static bool wf_path_exists(const char* p)
{
    struct stat st;
    return p != NULL && p[0] != '\0' && stat(p, &st) == 0;
}

static bool wf_mkdir_p(const char* dir)
{
    bool result;
    bool done = false;
    char buf[PATH_MAX];
    const size_t n = strlen(dir);
    if (n == 0u || n >= sizeof(buf))
    {
        result = false;
    }
    else
    {
        memcpy(buf, dir, n + 1u);
        for (size_t i = 1u; i < n; i += 1u)
        {
            if (buf[i] == '/')
            {
                buf[i] = '\0';
                if (mkdir(buf, 0755) != 0 && errno != EEXIST)
                {
                    result = false;
                    done = true;
                    break;
                }
                buf[i] = '/';
            }
        }
        if (!done)
        {
            result = mkdir(buf, 0755) == 0 || errno == EEXIST;
        }
    }
    return result;
}

static bool wf_write_text(const char* path, const char* text)
{
    bool result;
    FILE* const fp = fopen(path, "wb");
    if (fp == NULL)
    {
        result = false;
    }
    else
    {
        const size_t len = strlen(text);
        const bool ok = fwrite(text, 1u, len, fp) == len;
        result = fclose(fp) == 0 && ok;
    }
    return result;
}

// Whether the file at PATH, read up to 64 KiB, holds NEEDLE.
static bool wf_file_has(const char* path, const char* needle)
{
    bool found = false;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        static char buf[65537];
        const size_t n = fread(buf, 1u, sizeof(buf) - 1u, fp);
        buf[n] = '\0';
        found = strstr(buf, needle) != NULL;
        fclose(fp);
    }
    return found;
}

static bool wf_files_equal(const char* a, const char* b)
{
    const int fa = open(a, O_RDONLY);
    const int fb = open(b, O_RDONLY);
    bool eq = false;
    if (fa >= 0 && fb >= 0)
    {
        struct stat sa;
        struct stat sb;
        if (fstat(fa, &sa) == 0 && fstat(fb, &sb) == 0 && sa.st_size == sb.st_size)
        {
            uint8_t ba[65536];
            uint8_t bb[65536];
            eq = true;
            off_t rem = sa.st_size;
            while (rem > 0 && eq)
            {
                const size_t chunk = (size_t)(rem < (off_t)sizeof(ba) ? rem : (off_t)sizeof(ba));
                const ssize_t ra = read(fa, ba, chunk);
                const ssize_t rb = read(fb, bb, chunk);
                if (ra != (ssize_t)chunk || rb != (ssize_t)chunk || memcmp(ba, bb, chunk) != 0)
                {
                    eq = false;
                }
                rem -= (off_t)chunk;
            }
        }
    }
    if (fa >= 0)
    {
        close(fa);
    }
    if (fb >= 0)
    {
        close(fb);
    }
    return eq;
}

// The commands started last with a time limit, by their process id, so that the wait for one that ran out of time says which
// and after how long (#6245). A later process may take a slot; the message is then without them.
#define BUSTER_WF_LIMIT_SLOTS 1024u
typedef struct WfProcLimit WfProcLimit;
struct WfProcLimit
{
    pid_t pid;
    uint32_t sec;
    double start;
    bool reaped;
    char command[200];
};
static WfProcLimit wf_proc_limits[BUSTER_WF_LIMIT_SLOTS];

// PID's entry, or else NULL: the first from its number's slot on, past the entries of other processes.
static WfProcLimit* wf_limit_find(pid_t pid)
{
    WfProcLimit* result = NULL;
    for (uint32_t i = 0u; i < BUSTER_WF_LIMIT_SLOTS && result == NULL; i += 1u)
    {
        WfProcLimit* const limit = &wf_proc_limits[((uint32_t)pid + i) % BUSTER_WF_LIMIT_SLOTS];
        result = limit->pid == pid ? limit : NULL;
    }
    return result;
}

// A process that has not been waited for keeps its entry, however many start and end meanwhile: with every entry held by one,
// the gates end here.
static void wf_limit_note(pid_t pid, char* const* argv, uint32_t timeout_sec)
{
    if (pid > 0)
    {
        WfProcLimit* limit = NULL;
        for (uint32_t i = 0u; i < BUSTER_WF_LIMIT_SLOTS && limit == NULL; i += 1u)
        {
            WfProcLimit* const slot = &wf_proc_limits[((uint32_t)pid + i) % BUSTER_WF_LIMIT_SLOTS];
            limit = slot->pid == 0 || slot->pid == pid || slot->reaped ? slot : NULL;
        }
        if (limit == NULL)
        {
            fprintf(stderr, "[time] FAIL: %u commands have not been waited for: no room for another's time limit\n", BUSTER_WF_LIMIT_SLOTS);
            exit(1);
        }
        const char* const slash = strrchr(argv[0], '/');
        limit->pid = pid;
        limit->reaped = false;
        limit->sec = timeout_sec;
        limit->start = wf_now_sec();
        size_t n = 0u;
        for (uint32_t i = 0u; argv[i] != NULL && n < sizeof(limit->command); i += 1u)
        {
            const char* const word = i == 0u && slash != NULL ? slash + 1 : argv[i];
            n += (size_t)snprintf(limit->command + n, sizeof(limit->command) - n, "%s%s", i != 0u ? " " : "", word);
        }
    }
}

// Whether PID, which SIGALRM has just ended, ran out of its time: not when it had no limit or had not reached it.
static bool wf_limit_reached(pid_t pid)
{
    const WfProcLimit* const limit = wf_limit_find(pid);
    return limit != NULL && limit->sec != 0u && wf_now_sec() - limit->start >= (double)limit->sec - 0.05;
}

// Says that SIGALRM ended PID, TIMED_OUT if as its time limit: its log is often empty, and the caller's message reads as a failed
// check.
static void wf_limit_report(pid_t pid, bool timed_out)
{
    const WfProcLimit* const limit = wf_limit_find(pid);
    if (timed_out)
    {
        fprintf(stderr, "[time] FAIL: ran out of time after %u s, before it could pass or fail: %s\n", limit->sec, limit->command);
    }
    else
    {
        fprintf(stderr, "[time] FAIL: ended by a SIGALRM that is not known to be its time limit's: %s\n", limit != NULL ? limit->command : "an earlier command");
    }
}

// The guard kills the process groups of the commands that still run once this process and its workers have ended, whatever ended
// them: Ctrl-C reaches only their own group, and nothing can be done after a SIGKILL (#6245). A command sends it its number and a
// pidfd of itself, and the wait for the command the number negated, before the number can be another's. A wf_gates that this one
// starts has a guard of its own.
static int wf_guard_fd = -1;
static pid_t wf_guard_pid = -1;
// What the guard shares: this run's own temporary directory, which it removes then as well, or an empty path.
typedef struct WfGuardDirectory WfGuardDirectory;
struct WfGuardDirectory
{
    struct stat made;
    char path[PATH_MAX];
};
static WfGuardDirectory* wf_guard_directory;

// Linux 6.9's: signals the process group that a pidfd's process leads or led. The pidfd stands for that process and not for its
// number, which may be another group's once init has reaped the leader.
#define BUSTER_WF_PIDFD_SIGNAL_GROUP 4u

typedef union WfGuardControl WfGuardControl;
union WfGuardControl
{
    struct cmsghdr header;
    char bytes[CMSG_SPACE(sizeof(int))];
};

// Sends NUMBER, with the descriptor FD if it is not negative. False if it can't.
static bool wf_guard_send(int32_t number, int fd)
{
    struct iovec part = { .iov_base = &number, .iov_len = sizeof(number) };
    WfGuardControl control = { 0 };
    struct msghdr message = { .msg_iov = &part, .msg_iovlen = 1u };
    if (fd >= 0)
    {
        message.msg_control = control.bytes;
        message.msg_controllen = sizeof(control.bytes);
        struct cmsghdr* const header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(header), &fd, sizeof(fd));
    }
    ssize_t n;
    do
    {
        n = sendmsg(wf_guard_fd, &message, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    return n == (ssize_t)sizeof(number);
}

// For a command, before it runs: puts its group, which it leads, in the guard's list.
static bool wf_guard_enter(void)
{
    const int self = (int)syscall(SYS_pidfd_open, getpid(), 0u);
    const bool ok = self >= 0 && wf_guard_send((int32_t)getpid(), self);
    if (self >= 0)
    {
        (void)close(self);
    }
    return ok;
}

static void wf_guard_run(int socket)
{
    static struct
    {
        int32_t number;
        int fd;
    } groups[4096];
    const uint32_t cap = sizeof(groups) / sizeof(groups[0]);
    uint32_t count = 0u;
    bool open = true;
    while (open)
    {
        int32_t number = 0;
        struct iovec part = { .iov_base = &number, .iov_len = sizeof(number) };
        WfGuardControl control = { 0 };
        struct msghdr message = { .msg_iov = &part, .msg_iovlen = 1u, .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes) };
        const ssize_t n = recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
        const struct cmsghdr* const header = n > 0 ? CMSG_FIRSTHDR(&message) : NULL;
        open = n > 0 || (n < 0 && errno == EINTR);
        if (header != NULL && header->cmsg_type == SCM_RIGHTS)
        {
            int fd = -1;
            memcpy(&fd, CMSG_DATA(header), sizeof(fd));
            if (count < cap)
            {
                groups[count].number = number;
                groups[count].fd = fd;
                count += 1u;
            }
            else
            {
                (void)close(fd);
            }
        }
        for (uint32_t i = 0u; n > 0 && number < 0 && i < count; i += 1u)
        {
            if (groups[i].number == -number)
            {
                (void)close(groups[i].fd);
                count -= 1u;
                groups[i] = groups[count];
                break;
            }
        }
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        (void)syscall(SYS_pidfd_send_signal, groups[i].fd, SIGKILL, NULL, BUSTER_WF_PIDFD_SIGNAL_GROUP);
    }
    if (wf_guard_directory->path[0] != '\0')
    {
        (void)wf_scratch_remove(wf_guard_directory->path, &wf_guard_directory->made);
    }
}

// Whether this kernel signals a process group through a pidfd; says so if it doesn't. Signal 0 reaches no one, and this process
// need not lead its group.
static bool wf_guard_supported(void)
{
    const int self = (int)syscall(SYS_pidfd_open, getpid(), 0u);
    const bool ok = self >= 0 && (syscall(SYS_pidfd_send_signal, self, 0, NULL, BUSTER_WF_PIDFD_SIGNAL_GROUP) == 0 || errno == ESRCH);
    if (!ok)
    {
        fprintf(stderr, "wf_gates: needs Linux 6.9 or later, whose pidfd_send_signal reaches a process group (PIDFD_SIGNAL_PROCESS_GROUP): %s\n", strerror(errno));
    }
    if (self >= 0)
    {
        (void)close(self);
    }
    return ok;
}

// Starts this process's guard, in a session of its own, so that what ends this process doesn't end it. False if it can't.
static bool wf_guard_start(void)
{
    int ends[2];
    void* const shared = mmap(NULL, sizeof(*wf_guard_directory), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    wf_guard_directory = shared != MAP_FAILED ? (WfGuardDirectory*)shared : NULL;
    bool ok = wf_guard_directory != NULL && socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends) == 0;
    if (ok)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            (void)setsid();
            (void)signal(SIGINT, SIG_IGN);
            (void)signal(SIGTERM, SIG_IGN);
            (void)signal(SIGHUP, SIG_IGN);
            (void)close(ends[1]);
            // Whoever reads this process's output doesn't wait for the guard.
            const int null = open("/dev/null", O_RDWR);
            for (int fd = 0; fd < 3 && null >= 0; fd += 1)
            {
                (void)dup2(null, fd);
            }
            wf_guard_run(ends[0]);
            _exit(0);
        }
        (void)close(ends[0]);
        wf_guard_fd = ends[1];
        wf_guard_pid = pid;
        ok = pid > 0;
    }
    if (!ok)
    {
        fprintf(stderr, "wf_gates: can't start the process that ends its commands with it: %s\n", strerror(errno));
    }
    return ok;
}

// Makes the directory that TEMPLATE, mkdtemp's, comes to name. If GUARDED, the guard removes it however this process ends, until
// its path there is emptied. Never one that was there before: an earlier run may have left its logs in it.
static bool wf_own_directory(char* template, bool guarded)
{
    const bool ok = mkdtemp(template) != NULL && (!guarded || lstat(template, &wf_guard_directory->made) == 0);
    if (ok && guarded)
    {
        snprintf(wf_guard_directory->path, sizeof(wf_guard_directory->path), "%s", template);
    }
    return ok;
}

// Ends the guard, which has nothing left to kill then, and reaps it.
static void wf_guard_stop(void)
{
    int status = 0;
    (void)close(wf_guard_fd);
    wf_guard_fd = -1;
    while (waitpid(wf_guard_pid, &status, 0) < 0 && errno == EINTR)
    {
    }
}

// fork for a worker of this process, which dies with it.
static pid_t wf_fork_worker(void)
{
    const pid_t self = getpid();
    const pid_t pid = fork();
    if (pid == 0 && (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != self))
    {
        _exit(126);
    }
    return pid;
}

// Starts ARGV in a process group of its own, which wf_wait_proc_end clears when a signal ends the command, whose alarm is not its
// children's, and the guard when this process ends first.
static pid_t wf_spawn_proc(
    char* const* argv, const char* cwd, const char* stdin_path,
    const char* stdout_path, const char* stderr_path,
    const char* const* env_kv, uint32_t env_cnt, uint32_t timeout_sec)
{
    const pid_t pid = wf_fork_worker();
    if (pid == 0)
    {
        (void)setpgid(0, 0);
        if (!wf_guard_enter())
        {
            _exit(126);
        }
        if (timeout_sec > 0u)
        {
            alarm(timeout_sec);
        }
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(126);
        }
        for (uint32_t i = 0u; i < env_cnt; i += 1u)
        {
            putenv((char*)env_kv[i]);
        }
        if (stdin_path != NULL)
        {
            const int fd = open(stdin_path, O_RDONLY);
            if (fd < 0)
            {
                _exit(126);
            }
            dup2(fd, STDIN_FILENO);
            close(fd);
        }
        if (stdout_path != NULL)
        {
            const int fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0)
            {
                _exit(126);
            }
            dup2(fd, STDOUT_FILENO);
            if (stderr_path != NULL && strcmp(stderr_path, stdout_path) == 0)
            {
                dup2(fd, STDERR_FILENO);
            }
            close(fd);
        }
        if (stderr_path != NULL && (stdout_path == NULL || strcmp(stderr_path, stdout_path) != 0))
        {
            const int fd = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0)
            {
                _exit(126);
            }
            dup2(fd, STDERR_FILENO);
            close(fd);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid > 0)
    {
        // Here too, so that the group exists before anything can want to end it.
        (void)setpgid(pid, pid);
    }
    wf_limit_note(pid, argv, timeout_sec);
    return pid;
}

// Kills what is left of PID's process group once a signal has ended PID, which is not reaped yet, so that its number is still its own.
static void wf_group_kill(pid_t pid)
{
    siginfo_t info = { 0 };
    int rc;
    do
    {
        rc = waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0 && info.si_code != CLD_EXITED)
    {
        (void)kill(-pid, SIGKILL);
    }
    (void)wf_guard_send(-(int32_t)pid, -1);
}

// A normal exit can have the same number as a signal. Only wait4 can tell which happened.
typedef enum WfProcAlarm WfProcAlarm;
enum WfProcAlarm
{
    WF_ALARM_NONE,
    WF_ALARM_UNEXPECTED,
    WF_ALARM_LIMIT,
};

// Waits for PID and returns its exit status, 128 + the signal that ended it, or -1. After a signal, nothing of its process group runs
// on. CPU_SEC, if present, gets the CPU time of the process and of the children it waited for. ALARM_KIND records a SIGALRM.
static int wf_wait_proc_end(pid_t pid, double* cpu_sec, WfProcAlarm* alarm_kind)
{
    struct rusage usage = { 0 };
    int result = -1;
    *alarm_kind = WF_ALARM_NONE;
    if (pid >= 0)
    {
        int status = 0;
        pid_t ended;
        wf_group_kill(pid);
        do
        {
            ended = wait4(pid, &status, 0, &usage);
        } while (ended < 0 && errno == EINTR);
        // Another failure leaves the entry: the process may still run.
        WfProcLimit* const limit = ended == pid || (ended < 0 && errno == ECHILD) ? wf_limit_find(pid) : NULL;
        if (ended == pid && WIFEXITED(status))
        {
            result = WEXITSTATUS(status);
        }
        else if (ended == pid && WIFSIGNALED(status))
        {
            result = 128 + WTERMSIG(status);
            if (WTERMSIG(status) == SIGALRM)
            {
                *alarm_kind = wf_limit_reached(pid) ? WF_ALARM_LIMIT : WF_ALARM_UNEXPECTED;
            }
            // The others were killed and are init's to reap: 2 s for that at most, as an init may not.
            const struct timespec pause = { .tv_nsec = 1000000 };
            for (uint32_t i = 0u; i < 2000u && kill(-pid, 0) == 0; i += 1u)
            {
                (void)nanosleep(&pause, NULL);
            }
        }
        if (limit != NULL)
        {
            limit->reaped = true;
        }
    }
    if (cpu_sec != NULL)
    {
        *cpu_sec = (double)(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + (double)(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) * 1e-6;
    }
    return result;
}

// As wf_wait_proc_end, and says so when a SIGALRM ended PID.
static int wf_wait_proc_cpu(pid_t pid, double* cpu_sec)
{
    WfProcAlarm alarm_kind;
    const int result = wf_wait_proc_end(pid, cpu_sec, &alarm_kind);
    if (alarm_kind != WF_ALARM_NONE)
    {
        wf_limit_report(pid, alarm_kind == WF_ALARM_LIMIT);
    }
    return result;
}

static int wf_wait_proc(pid_t pid)
{
    return wf_wait_proc_cpu(pid, NULL);
}

static int wf_run_proc(
    char* const* argv, const char* cwd, const char* stdin_path,
    const char* stdout_path, const char* stderr_path,
    const char* const* env_kv, uint32_t env_cnt, uint32_t timeout_sec)
{
    return wf_wait_proc(wf_spawn_proc(argv, cwd, stdin_path, stdout_path, stderr_path, env_kv, env_cnt, timeout_sec));
}

static void wf_print_file_tail(const char* path, size_t max_bytes)
{
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        fseek(fp, 0, SEEK_END);
        const long sz = ftell(fp);
        const long start = sz > (long)max_bytes ? (sz - (long)max_bytes) : 0;
        fseek(fp, start, SEEK_SET);
        char buf[4096];
        size_t n = 0u;
        while ((n = fread(buf, 1u, sizeof(buf), fp)) > 0u)
        {
            fwrite(buf, 1u, n, stderr);
        }
        fclose(fp);
    }
}

// Prints each line of the file that starts with `prefix`, after "  [self] " (the diagnostic pairs' advisory scores).
static void wf_print_file_lines(const char* path, const char* gate, const char* prefix)
{
    FILE* const fp = fopen(path, "r");
    if (fp != NULL)
    {
        char line[1024];
        while (fgets(line, sizeof(line), fp) != NULL)
        {
            if (strncmp(line, prefix, strlen(prefix)) == 0)
            {
                printf("  [%s] %s", gate, line);
            }
        }
        fclose(fp);
    }
}

static int wf_cmp_strptr(const void* a, const void* b)
{
    const char* const sa = *(const char* const*)a;
    const char* const sb = *(const char* const*)b;
    return strcmp(sa, sb);
}

static bool wf_copy_file(const char* src, const char* dst)
{
    bool result;
    const int fi = open(src, O_RDONLY);
    if (fi < 0)
    {
        result = false;
    }
    else
    {
        struct stat st;
        if (fstat(fi, &st) != 0)
        {
            close(fi);
            result = false;
        }
        else
        {
            const int fo = open(dst, O_WRONLY | O_CREAT | O_TRUNC, st.st_mode & 0777);
            if (fo < 0)
            {
                close(fi);
                result = false;
            }
            else
            {
                uint8_t buf[65536];
                bool ok = true;
                ssize_t r = 0;
                while ((r = read(fi, buf, sizeof(buf))) > 0)
                {
                    ssize_t w = 0;
                    while (w < r)
                    {
                        const ssize_t n = write(fo, buf + w, (size_t)(r - w));
                        if (n <= 0)
                        {
                            ok = false;
                            break;
                        }
                        w += n;
                    }
                    if (!ok)
                    {
                        break;
                    }
                }
                if (r < 0)
                {
                    ok = false;
                }
                close(fi);
                if (close(fo) != 0)
                {
                    ok = false;
                }
                result = ok;
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Linking the gates' executables (#5398)
// ---------------------------------------------------------------------------
// The arguments a link takes are clang's link arguments without the driver and -no-pie: objects, -l and -Wl,
// options, -o and the output. With buster-ld, clang -### -no-pie prints the GNU ld command its driver would run,
// which buster-ld runs instead. A later link whose arguments differ only in its inputs and output (c-testsuite's 220
// links, Lua's link orders) reuses that command with them substituted, so clang's driver runs once per link shape.
// An external link takes clang -no-pie whatever the linker: the clang -O0 references, so that the oracle does not
// depend on buster-ld, and the wavefront links that keep an external linker taking the engine's objects.
typedef struct WfLdShape WfLdShape;
struct WfLdShape
{
    char** args;
    uint32_t arg_count;
    char* line;
    char** tokens;
    uint32_t token_count;
};

#define BUSTER_WF_LD_SHAPES 8u
#define BUSTER_WF_LD_MAX_ARGS 1024u

// libatomic for the programs that need it, whose objects call __atomic_load and its like (#5754).
#define BUSTER_WF_LIBATOMIC "-Wl,--as-needed,-latomic"

static WfLdShape wf_ld_shapes[BUSTER_WF_LD_SHAPES];
static uint32_t wf_ld_shape_next;

// The one line of clang -###'s output whose first word is quoted: the link job's command (a source among the
// inputs would add a compile job, whose temporary object the command names). Its words are split in
// place, unquoted as clang's driver quotes them (a backslash escapes the next byte inside quotes).
static bool wf_ld_read_command(const char* path, WfLdShape* shape)
{
    bool result = false;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        char* line = NULL;
        size_t cap = 0u;
        char* last = NULL;
        uint32_t jobs = 0u;
        while (getline(&line, &cap, fp) >= 0)
        {
            const char* q = line;
            while (*q == ' ')
            {
                q += 1;
            }
            if (*q == '"')
            {
                free(last);
                last = strdup(q);
                jobs += 1u;
            }
        }
        free(line);
        fclose(fp);
        if (jobs > 1u)
        {
            fprintf(stderr, "link: clang -### ran %u jobs: a link takes objects and libraries alone\n", jobs);
            free(last);
            last = NULL;
        }
        char** const tokens = last != NULL ? malloc(BUSTER_WF_LD_MAX_ARGS * sizeof(char*)) : NULL;
        if (tokens != NULL)
        {
            uint32_t k = 0u;
            bool ok = true;
            char* r = last;
            while (ok)
            {
                while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r')
                {
                    r += 1;
                }
                if (*r == '\0')
                {
                    break;
                }
                char* const start = r;
                char* w = r;
                bool quoted = false;
                while (*r != '\0' && (quoted || (*r != ' ' && *r != '\t' && *r != '\n' && *r != '\r')))
                {
                    if (*r == '"')
                    {
                        quoted = !quoted;
                        r += 1;
                    }
                    else if (*r == '\\' && quoted && r[1] != '\0')
                    {
                        *w = r[1];
                        w += 1;
                        r += 2;
                    }
                    else
                    {
                        *w = *r;
                        w += 1;
                        r += 1;
                    }
                }
                const bool more = *r != '\0';
                *w = '\0';
                if (more)
                {
                    r += 1;
                }
                if (quoted || k == BUSTER_WF_LD_MAX_ARGS)
                {
                    ok = false;
                }
                else
                {
                    tokens[k] = start;
                    k += 1u;
                }
            }
            if (ok && k > 1u)
            {
                shape->line = last;
                shape->tokens = tokens;
                shape->token_count = k;
                result = true;
            }
            else
            {
                free(tokens);
            }
        }
        if (!result)
        {
            free(last);
        }
    }
    return result;
}

// Fills argv with the shape's command for args, the inputs and output that differ substituted, if args differ from
// the shape's only in words that are no options and that its command names.
static bool wf_ld_shape_apply(const WfLdShape* shape, const char* ld_bin, char* const* args, uint32_t n, char** argv)
{
    bool result = shape->args != NULL && shape->arg_count == n;
    uint32_t diff[BUSTER_WF_LD_MAX_ARGS];
    uint32_t found[BUSTER_WF_LD_MAX_ARGS];
    uint32_t diff_count = 0u;
    for (uint32_t i = 0u; i < n && result; i += 1u)
    {
        if (strcmp(shape->args[i], args[i]) != 0)
        {
            if (shape->args[i][0] == '-' || args[i][0] == '-')
            {
                result = false;
            }
            else
            {
                diff[diff_count] = i;
                found[diff_count] = 0u;
                diff_count += 1u;
            }
        }
    }
    if (result)
    {
        argv[0] = (char*)ld_bin;
        for (uint32_t t = 1u; t < shape->token_count; t += 1u)
        {
            argv[t] = shape->tokens[t];
            for (uint32_t d = 0u; d < diff_count; d += 1u)
            {
                if (strcmp(shape->tokens[t], shape->args[diff[d]]) == 0)
                {
                    argv[t] = args[diff[d]];
                    found[d] += 1u;
                    break;
                }
            }
        }
        argv[shape->token_count] = NULL;
        for (uint32_t d = 0u; d < diff_count; d += 1u)
        {
            if (found[d] == 0u)
            {
                result = false;
            }
        }
    }
    return result;
}

static bool wf_build_wait(const WfGateCfg* cfg, uint32_t i);

static bool wf_link(const WfGateCfg* cfg, char* const* args, bool external, const char* cwd, const char* log, uint32_t timeout_sec)
{
    bool result = false;
    uint32_t n = 0u;
    while (args[n] != NULL && n + 4u < BUSTER_WF_LD_MAX_ARGS)
    {
        n += 1u;
    }
    char* argv[BUSTER_WF_LD_MAX_ARGS + 1u];
    if (args[n] != NULL)
    {
        fprintf(stderr, "link: more than %u arguments\n", BUSTER_WF_LD_MAX_ARGS - 4u);
    }
    else if (cfg->ld_clang || external)
    {
        uint32_t dst = 0u;
        argv[dst++] = (char*)cfg->clang_bin;
        argv[dst++] = "-no-pie";
        if (cfg->ld_clang && cfg->ld_lld)
        {
            argv[dst++] = "-fuse-ld=lld";
        }
        for (uint32_t i = 0u; i <= n; i += 1u)
        {
            argv[dst + i] = args[i];
        }
        result = wf_run_proc(argv, cwd, NULL, log, log, NULL, 0u, timeout_sec) == 0;
    }
    else if (!wf_build_wait(cfg, 3u))
    {
        // buster-ld's compile, which the build gate left running, failed.
        result = false;
    }
    else
    {
        bool ready = false;
        for (uint32_t s = 0u; s < BUSTER_WF_LD_SHAPES && !ready; s += 1u)
        {
            ready = wf_ld_shape_apply(&wf_ld_shapes[s], cfg->ld_bin, args, n, argv);
        }
        if (!ready)
        {
            char shape_log[PATH_MAX + 32];
            // Gates run beside each other, each in a process with shapes of its own.
            snprintf(shape_log, sizeof(shape_log), "%s/ld_shape_%d.txt", cfg->tmp_dir, (int)getpid());
            argv[0] = (char*)cfg->clang_bin;
            argv[1] = "-###";
            argv[2] = "-no-pie";
            for (uint32_t i = 0u; i <= n; i += 1u)
            {
                argv[i + 3u] = args[i];
            }
            WfLdShape* const shape = &wf_ld_shapes[wf_ld_shape_next % BUSTER_WF_LD_SHAPES];
            WfLdShape fresh;
            memset(&fresh, 0, sizeof(fresh));
            if (wf_run_proc(argv, cwd, NULL, log, shape_log, NULL, 0u, timeout_sec) != 0 || !wf_ld_read_command(shape_log, &fresh))
            {
                fprintf(stderr, "link: no linker command from %s -### -no-pie (%s)\n", cfg->clang_bin, shape_log);
            }
            else
            {
                fresh.args = malloc((n + 1u) * sizeof(char*));
                for (uint32_t i = 0u; fresh.args != NULL && i < n; i += 1u)
                {
                    fresh.args[i] = strdup(args[i]);
                }
                fresh.arg_count = n;
                if (shape->args != NULL)
                {
                    for (uint32_t i = 0u; i < shape->arg_count; i += 1u)
                    {
                        free(shape->args[i]);
                    }
                    free(shape->args);
                    free(shape->tokens);
                    free(shape->line);
                }
                *shape = fresh;
                wf_ld_shape_next += 1u;
                ready = fresh.args != NULL && wf_ld_shape_apply(shape, cfg->ld_bin, args, n, argv);
            }
        }
        if (ready)
        {
            result = wf_run_proc(argv, cwd, NULL, log, log, NULL, 0u, timeout_sec) == 0;
        }
    }
    return result;
}

// Whether the comma-separated LIST, or none when NULL, holds the name.
static bool wf_list_holds(const char* list, const char* name)
{
    bool found = false;
    const size_t name_len = strlen(name);
    const char* p = list;
    while (!found && p != NULL && *p != '\0')
    {
        const char* const comma = strchr(p, ',');
        const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        found = len == name_len && memcmp(p, name, len) == 0;
        p = comma != NULL ? comma + 1 : NULL;
    }
    return found;
}

// Whether the gate runs: --only absent, `all`, or a list that holds it, and --except's list doesn't. The msan and tsan
// gates (#5467), the csmith gate (#5524), the equiv, kernels and versions gates (#6249, #6507), the number gate (#6274) and the gen gate
// (#5638) run only where the list names them: `all` is the sixteen gates every pull request runs, msan and tsan are the merge queue's
// items, equiv runs beside msan, and csmith, which needs Csmith, number, gen, which needs gcc, and kernels beside tsan. versions needs
// the other host version's drivers.
static bool wf_gate_selected(const WfGateCfg* cfg, const char* name)
{
    const bool explicit_only = wf_list_holds("msan,tsan,csmith,equiv,kernels,versions,number,gen", name);
    const bool every = cfg->only == NULL || strcmp(cfg->only, "all") == 0;
    return ((every && !explicit_only) || wf_list_holds(cfg->only, name)) && !wf_list_holds(cfg->except, name);
}

// Splits TEXT in place at spaces into at most MAX words of OUT; returns the count, or MAX + 1 when more remain.
static uint32_t wf_split_words(char* text, char** out, uint32_t max)
{
    uint32_t count = 0u;
    char* save = NULL;
    for (char* word = strtok_r(text, " \t\n", &save); word != NULL; word = strtok_r(NULL, " \t\n", &save))
    {
        if (count < max)
        {
            out[count] = word;
        }
        count += 1u;
    }
    return count <= max ? count : max + 1u;
}

// Runs ARGV and puts its standard output, newlines as spaces, NULs as spaces, in OUT. False when it fails or prints
// more than OUT holds.
static bool wf_capture(const WfGateCfg* cfg, char* const* argv, const char* const* env_kv, uint32_t env_cnt, char* out, size_t capacity)
{
    bool result = false;
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/capture.txt", cfg->tmp_dir);
    if (wf_run_proc(argv, cfg->repo, "/dev/null", path, NULL, env_kv, env_cnt, 300u) == 0)
    {
        FILE* const fp = fopen(path, "rb");
        if (fp != NULL)
        {
            const size_t n = fread(out, 1u, capacity, fp);
            if (n < capacity)
            {
                for (size_t i = 0u; i < n; i += 1u)
                {
                    out[i] = out[i] == '\0' || out[i] == '\n' ? ' ' : out[i];
                }
                out[n] = '\0';
                result = true;
            }
            fclose(fp);
        }
    }
    return result;
}

// Appends the host target's flags to AV at K; returns the new count.
static uint32_t wf_host_args(const WfGateCfg* cfg, char** av, uint32_t k)
{
    for (uint32_t i = 0u; i < cfg->host_flag_count; i += 1u)
    {
        av[k++] = cfg->host_flags[i];
    }
    return k;
}

// Appends LIST's flags to AV at K; returns the new count.
static uint32_t wf_flag_args(const WfFlagList* list, char** av, uint32_t k)
{
    for (uint32_t i = 0u; i < list->count; i += 1u)
    {
        av[k++] = list->items[i];
    }
    return k;
}

// A RAD Debugger unit's compile line after its compiler and leading options, from AV's K on: the Linux build's
// defines, the include options of cfg's layout, the unit (relative to the tree's build directory, the compiles'
// working directory) and its object, then NULL. Returns the count without the NULL.
static uint32_t wf_rad_args(const WfGateCfg* cfg, char** av, uint32_t k, const char* unit, const char* out)
{
    static const char* const defines[8] = {
        "-DBUILD_DEBUG=1", "-D_GNU_SOURCE", "-D_USE_MATH_DEFINES", "-Dstrdup=_strdup", "-Dgnu_printf=printf",
        "-DLNX_WM_ICON=1", "-DBUILD_GIT_HASH=\"5b0d5f6\"", "-DBUILD_GIT_HASH_FULL=5b0d5f67a46af5fffa52322e95a116dabf393103",
    };
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        av[k++] = (char*)defines[i];
    }
    for (uint32_t i = 0u; i < cfg->rad_inc_count; i += 1u)
    {
        av[k++] = cfg->rad_inc[i];
    }
    av[k++] = (char*)unit;
    av[k++] = "-o";
    av[k++] = (char*)out;
    av[k] = NULL;
    return k;
}

// The RAD Debugger's layout under rad_root (#5466): its tree, the build directory the compiles run in (created in a
// checkout that lacks one), and the include options. The 9700X's frozen headers are -nostdinc and its own directories;
// a host's system headers are -nostdinc too, with the same directories named explicitly for wavefront and clang alike:
// pkg-config's FreeType options, clang's resource directory, then glibc's multiarch and common directories, so that
// both compilers read the same headers whatever their default search.
static bool wf_rad_layout(WfGateCfg* cfg, bool force_system)
{
    bool result = true;
    char probe[PATH_MAX + 32];
    snprintf(probe, sizeof(probe), "%s/raddebugger/src", cfg->rad_root);
    if (wf_path_exists(probe))
    {
        snprintf(cfg->rad_tree, sizeof(cfg->rad_tree), "%s/raddebugger", cfg->rad_root);
    }
    else
    {
        snprintf(cfg->rad_tree, sizeof(cfg->rad_tree), "%s", cfg->rad_root);
    }
    snprintf(cfg->rad_build, sizeof(cfg->rad_build), "%s/build", cfg->rad_tree);
    snprintf(probe, sizeof(probe), "%s/headers/gui", cfg->rad_root);
    cfg->rad_system_headers = force_system || !wf_path_exists(probe);
    if (!cfg->rad_system_headers)
    {
        snprintf(cfg->rad_inc_text, sizeof(cfg->rad_inc_text),
                 "-nostdinc -I../src -I../local -I../../headers/gui/freetype2 -I../../headers/gui/libpng16 "
                 "-isystem ../../headers/gui -isystem ../../headers/clang -isystem ../../headers/system");
    }
    else
    {
        char freetype[512];
        char resource[PATH_MAX];
        char* av_pc[] = { "pkg-config", "--cflags", "freetype2", NULL };
        char* av_rd[] = { (char*)cfg->clang_bin, "-print-resource-dir", NULL };
        if (!wf_capture(cfg, av_pc, NULL, 0u, freetype, sizeof(freetype)))
        {
            fprintf(stderr, "fatal: the RAD Debugger's system headers need pkg-config's freetype2 (pkg-config, libfreetype-dev)\n");
            result = false;
        }
        else if (!wf_capture(cfg, av_rd, NULL, 0u, resource, sizeof(resource)))
        {
            fprintf(stderr, "fatal: %s -print-resource-dir failed\n", cfg->clang_bin);
            result = false;
        }
        else
        {
            char* const end = resource + strlen(resource);
            char* trim = end;
            while (trim > resource && trim[-1] == ' ')
            {
                trim -= 1;
            }
            *trim = '\0';
            snprintf(cfg->rad_inc_text, sizeof(cfg->rad_inc_text),
                     "-nostdinc -I../src -I../local %s -isystem %s/include -isystem /usr/include/x86_64-linux-gnu -isystem /usr/include",
                     freetype, resource);
        }
    }
    if (result)
    {
        cfg->rad_inc_count = wf_split_words(cfg->rad_inc_text, cfg->rad_inc, 24u);
        if (cfg->rad_inc_count > 24u)
        {
            fprintf(stderr, "fatal: more than 24 RAD include options: %s\n", cfg->rad_inc_text);
            result = false;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// The shipped executables ask the CPU which version of the engine it runs before any of the engine's code does
// (#5672, cpu.h), so the code that asks must be baseline x86-64 whatever the unit's -march: it may name no
// vector or mask register and no general-register instruction that x86-64-v2 or later added.
#define BUSTER_WF_HOST_START_FORBIDDEN \
    "'%[xyz]mm[0-9]|%k[0-7]|^(v[a-z0-9]+|popcnt|lzcnt|tzcnt|andn|bextr|blsi|blsr|blsmsk|bzhi|mulx|pdep|pext|rorx|sarx|shlx|shrx|movbe|crc32|adcx|adox) '"

// A static driver's object: its .text.buster_host_start and its main, which also may not call the unit's own
// AVX-512 memory and string functions. Writes what it finds to `report`.
static bool wf_host_start_baseline(const WfGateCfg* cfg, const char* name, const char* obj, const char* report, const char* log)
{
    char* argv_start[] = {
        "/bin/sh", "-c",
        "{ objdump -dr -j .text.buster_host_start \"$1\" && objdump -dr --disassemble=main \"$1\"; } > \"$2.dis\" || exit 1\n"
        "awk -F'\\t' 'NF >= 3 { print $3 }' \"$2.dis\" > \"$2.insn\"\n"
        "test -s \"$2.insn\" || { echo 'no code in .text.buster_host_start' > \"$2\"; exit 1; }\n"
        "grep -nE " BUSTER_WF_HOST_START_FORBIDDEN " \"$2.insn\" > \"$2\"\n"
        "grep -E 'R_X86_64_[A-Z0-9]+[[:space:]]+(memcpy|memmove|memset|memcmp|bcmp|strlen|memchr|strchr|strrchr|strcmp|strncmp|strstr)([-+]|$)' \"$2.dis\" >> \"$2\"\n"
        "test ! -s \"$2\"",
        "sh", (char*)obj, (char*)report, NULL,
    };
    const bool result = wf_run_proc(argv_start, cfg->repo, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!result)
    {
        fprintf(stderr, "[build] FAIL: %s's start code (.text.buster_host_start and main) isn't baseline x86-64 on general registers:\n", name);
        wf_print_file_tail(report, 4096u);
    }
    return result;
}

// A linked executable, whose sections no longer tell the start code apart: its entry and main (buster_ld_entry,
// buster_ld_start_c and main for buster-ld) and every cpu.h function left as a symbol, which between them must
// hold the CPUID that the check starts with.
static bool wf_host_start_linked(const WfGateCfg* cfg, const char* name, const char* exe, const char* report, const char* log)
{
    char* argv_start[] = {
        "/bin/sh", "-c",
        ": > \"$2.dis\"\n"
        "for s in $(nm --defined-only \"$1\" | awk '$2 ~ /^[tT]$/ && ($3 == \"main\" || $3 == \"buster_ld_entry\" || $3 == \"buster_ld_start_c\" || $3 ~ /^host_(tier|cpu)_/) { print $3 }' | sort -u); do\n"
        "    objdump -d --disassemble=\"$s\" \"$1\" >> \"$2.dis\" || exit 1\n"
        "done\n"
        "awk -F'\\t' 'NF >= 3 { print $3 }' \"$2.dis\" > \"$2.insn\"\n"
        "grep -q '^cpuid' \"$2.insn\" || { echo 'no CPUID in main or the cpu.h functions' > \"$2\"; exit 1; }\n"
        "grep -nE " BUSTER_WF_HOST_START_FORBIDDEN " \"$2.insn\" > \"$2\"\n"
        "test ! -s \"$2\"",
        "sh", (char*)exe, (char*)report, NULL,
    };
    const bool result = wf_run_proc(argv_start, cfg->repo, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!result)
    {
        fprintf(stderr, "[build] FAIL: %s's start code (buster-ld entry and main and cpu.h's functions) isn't baseline x86-64 on general registers:\n", name);
        wf_print_file_tail(report, 4096u);
    }
    return result;
}

// The features a CPU that cpu.h gives the Zen 5 version has, as GNU as names them (#5827): x86-64-v4 and
// isa.h's predicate. nocona is x86-64 with SSE3, CMPXCHG16B and MONITOR, which is taken away. IBT is here for
// ENDBR64 and NOTRACK alone, which every x86-64 CPU runs as no-ops. A feature may join this list only with the
// version's flags and the start check.
#define BUSTER_WF_HOST_ISA_AS \
    "nocona+nomonitor+ssse3+sse4.1+sse4.2+popcnt+lahf_sahf+xsave+avx+avx2+fma+f16c+movbe+bmi+bmi2+lzcnt+aes+avx512f+avx512cd+avx512dq+" \
    "avx512bw+avx512vl+gfni+vaes+avx512vbmi+avx512_vbmi2+avx512_vpopcntdq+avx512_bitalg+avx512_vnni+ibt"

// The features a CPU that cpu.h gives the x86-64-v3 with AES-NI version has (#6270): no AVX-512, VAES or GFNI.
#define BUSTER_WF_HOST_ISA_V3_AS \
    "nocona+nomonitor+ssse3+sse4.1+sse4.2+popcnt+lahf_sahf+xsave+avx+avx2+fma+f16c+movbe+bmi+bmi2+lzcnt+aes+ibt"

// A linked executable holds no instruction outside those features, so that a CPU the start check admits can't end in
// SIGILL. GNU as knows each instruction's feature and refuses one that -march doesn't name, so the disassembly's
// distinct instructions, with branch targets and no-op padding's prefixes taken off, are assembled again. glibc and
// libgcc, in the same static executable, ask the CPU themselves before their own such code (the RTM string functions,
// XSAVEC in the lazy binder, the shadow stack in the unwinder): their functions with any have names that start with an
// underscore, which C reserves for them and the engine's don't, but for the two __wrap_ functions.
// An object of known code goes through the same steps first (BUSTER_WF_HOST_ISA_PROBE), and exactly its out_ functions
// must be reported, or this check could pass whatever it was given. An as that fails in any other way than by refusing
// numbered lines fails the check too.
#define BUSTER_WF_HOST_ISA_PROBE \
    "out_sse4a: insertq $0,$8,%xmm0,%xmm1\n" \
    "out_vnni_vex: {vex} vpdpwssd %ymm0,%ymm1,%ymm2\n" \
    "out_ifma: vpmadd52luq %zmm0,%zmm1,%zmm2\n" \
    "out_monitorx: monitorx\n" \
    "out_mwaitx: mwaitx\n" \
    "out_prefetchw: prefetchw (%rax)\n" \
    "__wrap_out: insertq %xmm0,%xmm1\n" \
    "in_vnni_evex: {evex} vpdpwssd %ymm0,%ymm1,%ymm2\n" \
    "in_vnni_zmm: vpdpwssd %zmm0,%zmm1,%zmm2\n" \
    "in_branch: jne in_branch\n call out_sse4a\n nopw %cs:0x0(%rax,%rax,1)\n fisttpll (%rax)\n" \
    "__libc_own: xtest\n"

#define BUSTER_WF_HOST_ISA_V3_PROBE \
    "out_sse4a: insertq $0,$8,%xmm0,%xmm1\n" \
    "out_avx512f: vpaddd %zmm0,%zmm1,%zmm2\n" \
    "out_avx512vl: vpaddd %ymm0,%ymm1,%ymm2{%k1}\n" \
    "out_avx512vbmi: vpermb %zmm0,%zmm1,%zmm2\n" \
    "out_vaes: vaesenc %ymm0,%ymm1,%ymm2\n" \
    "out_kmov: kmovq %rax,%k1\n" \
    "out_prefetchw: prefetchw (%rax)\n" \
    "__wrap_out: vpaddd %zmm0,%zmm1,%zmm2\n" \
    "in_avx2: vpaddd %ymm0,%ymm1,%ymm2\n" \
    "in_aes: aesenc %xmm0,%xmm1\n" \
    "in_bmi2: pdep %rax,%rcx,%rdx\n" \
    "in_branch: jne in_branch\n call out_sse4a\n nopw %cs:0x0(%rax,%rax,1)\n fisttpll (%rax)\n" \
    "__libc_own: xtest\n"

static bool wf_host_isa_linked(const WfGateCfg* cfg, const char* name, const char* exe, const char* report, const char* log)
{
    const char* const as_march = cfg->host_v3 ? BUSTER_WF_HOST_ISA_V3_AS : BUSTER_WF_HOST_ISA_AS;
    const char* const probe = cfg->host_v3 ? BUSTER_WF_HOST_ISA_V3_PROBE : BUSTER_WF_HOST_ISA_PROBE;
    const char* const want = cfg->host_v3
                                 ? "__wrap_out out_avx512f out_avx512vbmi out_avx512vl out_kmov out_prefetchw out_sse4a out_vaes "
                                 : "__wrap_out out_ifma out_monitorx out_mwaitx out_prefetchw out_sse4a out_vnni_vex ";
    char* argv_isa[] = {
        "/bin/sh", "-c",
        "export LC_ALL=C\n"
        "as_march=$4\n"
        "scan()\n"
        "{\n"
        "objdump -d --no-show-raw-insn \"$1\" > \"$2.dis\" || return 1\n"
        "awk -F'\\t' -v source=\"$2.s\" '\n"
        "    /^[0-9a-f]+ <.*>:$/ { name = $0; sub(/^[^<]*</, \"\", name); sub(/>:$/, \"\", name); next }\n"
        "    NF >= 2 {\n"
        "        text = $2; sub(/[ ]*[#<].*$/, \"\", text); sub(/ +$/, \"\", text)\n"
        "        while (sub(/^(data16|cs|addr32) +/, \"\", text)) { }\n"
        "        if (text ~ /(^| )(j[a-z,]+|call[qw]?|loop[a-z]*|xbegin) +[0-9a-f]+$/) { sub(/[0-9a-f]+$/, \".\", text) }\n"
        "        if (text == \"\") { next }\n"
        "        if (!(text in line)) { line[text] = ++count; print text > source }\n"
        "        if (!((text, name) in seen)) { seen[text, name] = 1; print line[text] \"\\t\" name \"\\t\" text }\n"
        "    }\n"
        "' \"$2.dis\" > \"$2.functions\" || return 1\n"
        "test -s \"$2.functions\" || { echo 'no code' > \"$2\"; return 1; }\n"
        "as --64 -march=\"$as_march\" -o /dev/null \"$2.s\" 2> \"$2.as\"\n"
        "status=$?\n"
        "sed -n 's/^.*\\.s:\\([0-9][0-9]*\\): Error: .*$/\\1/p' \"$2.as\" | sort -u > \"$2.refused\"\n"
        "if grep -vE '(: |^)Assembler messages:$|\\.s:[0-9]+: (Error|Warning): ' \"$2.as\" > \"$2.other\" || { test \"$status\" -ne 0 && ! test -s \"$2.refused\"; }; then\n"
        "    { echo \"as ended with status $status, not by refusing instructions alone:\"; head -n 5 \"$2.other\"; } > \"$2\"; return 1\n"
        "fi\n"
        "awk -F'\\t' 'NR == FNR { refused[$1] = 1; next } ($1 in refused) && ($2 !~ /^_/ || $2 ~ /^__wrap_/) { print $2 \": \" $3 }' \"$2.refused\" \"$2.functions\" > \"$2\"\n"
        "}\n"
        "printf '%s' \"$3\" | as --64 -o \"$2.probe.o\" - && scan \"$2.probe.o\" \"$2.probe\" || { { echo 'the probe was not scanned'; cat \"$2.probe\"; } > \"$2\"; exit 1; }\n"
        "found=$(sed 's/:.*//' \"$2.probe\" | sort | tr '\\n' ' ')\n"
        "want=$5\n"
        "test \"$found\" = \"$want\" || { echo \"the probe reported '$found', not '$want'\" > \"$2\"; exit 1; }\n"
        "scan \"$1\" \"$2\" && test ! -s \"$2\"",
        "sh", (char*)exe, (char*)report, (char*)probe, (char*)as_march, (char*)want, NULL,
    };
    const bool result = wf_run_proc(argv_isa, cfg->repo, NULL, log, log, NULL, 0u, 60u) == 0;
    if (result)
    {
        printf("  [build] %s holds no instruction outside the features its start check asks for PASS\n", name);
    }
    else
    {
        fprintf(stderr, "[build] FAIL: %s holds instructions that cpu.h's start check doesn't ask the CPU for (#5827):\n", name);
        wf_print_file_tail(report, 4096u);
    }
    return result;
}

// The executable itself on CPUs that lack AVX-512: QEMU's Haswell (x86-64-v3 with AES-NI) and Nehalem
// (x86-64-v2) have no AVX-512, and its emulation raises SIGILL at any AVX-512 instruction. A Zen 5 executable
// refuses both with exit status 1 and its named message; a v3 executable runs on Haswell (plain and --host-tier=v3),
// refuses --host-tier=zen5 on Haswell, and refuses Nehalem with exit status 1. Where qemu-x86_64 isn't installed
// the run is skipped, and says so once, unless --require-qemu makes its absence a failure.
static bool wf_host_start_skip_noted;

static bool wf_host_start_emulated(const WfGateCfg* cfg, const char* name, const char* exe, const char* report, const char* log)
{
    const char* const script_zen5 =
        "command -v qemu-x86_64 > /dev/null || exit 77\n"
        ": > \"$2\"\n"
        "for row in 'Haswell:no x86-64-v3 version yet' 'Nehalem:needs an x86-64-v3 CPU'; do\n"
        "    cpu=${row%%:*}\n"
        "    status=0\n"
        "    qemu-x86_64 -cpu \"$cpu\" \"$1\" --version > /dev/null 2> \"$2.$cpu\" || status=$?\n"
        "    if [ \"$status\" -ne 1 ] || ! grep -qF -- \"${row#*:}\" \"$2.$cpu\"; then\n"
        "        echo \"-cpu $cpu: exit status $status, not 1 with its refusal: $(grep -v '^qemu-x86_64: warning' \"$2.$cpu\" | head -n 2)\" >> \"$2\"\n"
        "    fi\n"
        "done\n"
        "test ! -s \"$2\"";
    const char* const script_v3 =
        "command -v qemu-x86_64 > /dev/null || exit 77\n"
        "exe=$1\n"
        "report=$2\n"
        ": > \"$report\"\n"
        "printf 'int buster_v3_probe(int x) { return x + 1; }\\n' > \"$report.probe.c\"\n"
        "case \"$(basename \"$exe\")\" in\n"
        "    buster-cxx) mode=cxx ;;\n"
        "    buster-opt) mode=opt ;;\n"
        "    buster-ld*) mode=ld ;;\n"
        "    *) mode=cc ;;\n"
        "esac\n"
        "run_haswell()\n"
        "{\n"
        "    tag=$1; shift\n"
        "    rm -f \"$report.$tag.o\"\n"
        "    status=0\n"
        "    case \"$mode\" in\n"
        "        cxx) qemu-x86_64 -cpu Haswell \"$exe\" \"$@\" --tokens \"$report.probe.c\" > \"$report.$tag.o\" 2> \"$report.$tag.err\" || status=$? ;;\n"
        "        opt) qemu-x86_64 -cpu Haswell \"$exe\" \"$@\" -O2 -c \"$report.probe.c\" -o \"$report.$tag.o\" > /dev/null 2> \"$report.$tag.err\" || status=$? ;;\n"
        "        ld)  qemu-x86_64 -cpu Haswell \"$exe\" \"$@\" --version > \"$report.$tag.o\" 2> \"$report.$tag.err\" || status=$? ;;\n"
        "        *)   qemu-x86_64 -cpu Haswell \"$exe\" \"$@\" -c \"$report.probe.c\" -o \"$report.$tag.o\" > /dev/null 2> \"$report.$tag.err\" || status=$? ;;\n"
        "    esac\n"
        "    if [ \"$status\" -ne 0 ] || ! test -s \"$report.$tag.o\"; then\n"
        "        echo \"-cpu Haswell ($tag): exit status $status (or empty output): $(grep -v '^qemu-x86_64: warning' \"$report.$tag.err\" | head -n 2)\" >> \"$report\"\n"
        "    fi\n"
        "}\n"
        "run_haswell Haswell\n"
        "run_haswell Haswell.v3 --host-tier=v3\n"
        "if test -s \"$report.Haswell.o\" && test -s \"$report.Haswell.v3.o\" && ! cmp -s \"$report.Haswell.o\" \"$report.Haswell.v3.o\"; then\n"
        "    echo '-cpu Haswell: --host-tier=v3 output differs from plain' >> \"$report\"\n"
        "fi\n"
        "status=0\n"
        "qemu-x86_64 -cpu Haswell \"$exe\" --host-tier=zen5 --version > /dev/null 2> \"$report.Haswell.zen5\" || status=$?\n"
        "if [ \"$status\" -ne 1 ] || ! grep -qF -- '--host-tier=zen5 needs AVX-512' \"$report.Haswell.zen5\"; then\n"
        "    echo \"-cpu Haswell --host-tier=zen5: exit status $status, not 1 with its refusal: $(grep -v '^qemu-x86_64: warning' \"$report.Haswell.zen5\" | head -n 2)\" >> \"$report\"\n"
        "fi\n"
        "for row in 'plain:needs an x86-64-v3 CPU' 'v3:--host-tier=v3 needs an x86-64-v3 CPU'; do\n"
        "    rmode=${row%%:*}\n"
        "    status=0\n"
        "    if [ \"$rmode\" = plain ]; then\n"
        "        qemu-x86_64 -cpu Nehalem \"$exe\" --version > /dev/null 2> \"$report.Nehalem.$rmode\" || status=$?\n"
        "    else\n"
        "        qemu-x86_64 -cpu Nehalem \"$exe\" --host-tier=v3 --version > /dev/null 2> \"$report.Nehalem.$rmode\" || status=$?\n"
        "    fi\n"
        "    if [ \"$status\" -ne 1 ] || ! grep -qF -- \"${row#*:}\" \"$report.Nehalem.$rmode\"; then\n"
        "        echo \"-cpu Nehalem ($rmode): exit status $status, not 1 with its refusal: $(grep -v '^qemu-x86_64: warning' \"$report.Nehalem.$rmode\" | head -n 2)\" >> \"$report\"\n"
        "    fi\n"
        "done\n"
        "test ! -s \"$report\"";
    char* argv_run[] = {
        "/bin/sh", "-c",
        (char*)(cfg->host_v3 ? script_v3 : script_zen5),
        "sh", (char*)exe, (char*)report, NULL,
    };
    const int status = wf_run_proc(argv_run, cfg->repo, NULL, log, log, NULL, 0u, 120u);
    const bool result = status == 0 || (status == 77 && !cfg->require_qemu);
    if (status == 0)
    {
        if (cfg->host_v3)
        {
            printf("  [build] %s on CPUs without AVX-512 (qemu-x86_64 -cpu Haswell runs plain/--host-tier=v3, refuses --host-tier=zen5; -cpu Nehalem refused, exit 1) PASS\n", name);
        }
        else
        {
            printf("  [build] %s on CPUs without AVX-512 (qemu-x86_64 -cpu Haswell, -cpu Nehalem): each refused by name, exit status 1 PASS\n", name);
        }
    }
    else if (status == 77)
    {
        if (cfg->require_qemu)
        {
            fprintf(stderr, "[build] FAIL: %s wasn't run on a CPU without AVX-512: qemu-x86_64 isn't installed and --require-qemu was given\n", name);
        }
        else if (!wf_host_start_skip_noted)
        {
            printf("  [build] note: qemu-x86_64 isn't installed, so no executable's start was run on a CPU without AVX-512\n");
            wf_host_start_skip_noted = true;
        }
    }
    else
    {
        fprintf(stderr, "[build] FAIL: %s on a CPU without AVX-512 under qemu-x86_64:\n", name);
        wf_print_file_tail(report, 4096u);
    }
    return result;
}

// Gate 1: Build Release buster-wf, static buster-cc (no -lm), ASan+UBSan
// ---------------------------------------------------------------------------
// The build gate's compiles: buster-wf, buster-cc's object, the ASan+UBSan driver, buster-ld, the MSan and
// TSan drivers of the msan and tsan gates (#5467), the optimizing driver & unit test targets (#5522 Opt-1.1), the
// C++ driver's three programs (#6135), the equiv gate's checker (#6249), the ASan+UBSan optimizing driver (#6142), the number
// gate's two tests and two drivers (#6274), and the other host version's two drivers for the equiv gate (#6507).
#define BUSTER_WF_BUILD_COUNT 33u
// The number gate's four (tests/compiler/gates_number.c): its test, also under UBSan, and the two drivers with a long double
// of 64 bits.
#define BUSTER_WF_BUILD_NUMBER 23u
// The other host version's, which only a run with --other-arch builds.
#define BUSTER_WF_BUILD_VERSION 27u
// The persistent daemon and thin client (#7276 Phase 1): Release and ASan+UBSan+LSan.
#define BUSTER_WF_BUILD_DAEMON 29
static const char* const wf_build_names[BUSTER_WF_BUILD_COUNT] = {
    "buster-wf",
    "static buster-cc (no -lm)",
    "ASan+UBSan buster-wf-san",
    "buster-ld",
    "MSan buster-wf-msan",
    "TSan buster-wf-tsan",
    "static buster-opt (no -lm)",
    "wf_opt_test",
    "ASan+UBSan wf_opt_test_san",
    "wf_opt_enc_test",
    "ASan+UBSan wf_opt_enc_test_san",
    "wf_opt_b1_test",
    "ASan+UBSan wf_opt_b1_test_san",
    "wf_opt_b2_test",
    "ASan+UBSan wf_opt_b2_test_san",
    "wf_opt_corpus_test",
    "ASan+UBSan wf_opt_corpus_test_san",
    "wf_objcheck",
    "static buster-cxx (no -lm)",
    "ASan+UBSan buster-cxx-san",
    "wf_cxx_check",
    "wf_equiv",
    "ASan+UBSan buster-opt-san",
    "wf_number_test",
    "UBSan wf_number_test",
    "buster-cc, long double of 64 bits",
    "buster-opt, long double of 64 bits",
    "buster-cc, the other host version",
    "buster-opt, the other host version",
    "buster-wfd",
    "buster-wfc",
    "ASan+UBSan buster-wfd-san",
    "ASan+UBSan buster-wfc-san",
};
static const char* const wf_build_logs[BUSTER_WF_BUILD_COUNT] = {
    "build_wf.log",
    "build_cc.log",
    "build_san.log",
    "build_ld.log",
    "build_msan.log",
    "build_tsan.log",
    "build_opt_cc.log",
    "build_opt_test.log",
    "build_opt_test_san.log",
    "build_opt_enc_test.log",
    "build_opt_enc_test_san.log",
    "build_opt_b1_test.log",
    "build_opt_b1_test_san.log",
    "build_opt_b2_test.log",
    "build_opt_b2_test_san.log",
    "build_opt_corpus_test.log",
    "build_opt_corpus_test_san.log",
    "build_objcheck.log",
    "build_cxx.log",
    "build_cxx_san.log",
    "build_cxx_check.log",
    "build_equiv.log",
    "build_opt_san.log",
    "build_number_test.log",
    "build_number_test_ubsan.log",
    "build_cc_other.log",
    "build_opt_cc_other.log",
    "build_cc_version.log",
    "build_opt_cc_version.log",
    "build_wfd.log",
    "build_wfc.log",
    "build_wfd_san.log",
    "build_wfc_san.log",
};
// The gates that use each build. A run compiles only what its selected gates use, and everything but the MSan and TSan
// drivers when the build gate is selected alone (#5966).
#define BUSTER_WF_PROGRAM_GATES "self,tile,ctest,sqlite,lua,musl,rad,skip"
static const char* const wf_build_users[BUSTER_WF_BUILD_COUNT] = {
    BUSTER_WF_PROGRAM_GATES,
    BUSTER_WF_PROGRAM_GATES ",libraries,objcheck,tokfuzz,calls,tsan,csmith,equiv,kernels,versions,number,gen",
    "san",
    "self,ctest,sqlite,lua,musl,rad,libraries",
    "msan",
    "tsan",
    "self,ctest,sqlite,lua,musl,rad,libraries,objcheck,tokfuzz,calls,csmith,equiv,kernels,versions,number,gen",
    "opt",
    "san",
    "opt",
    "san",
    "opt,san",
    "san",
    "opt",
    "san",
    "opt,sqlite",
    "san",
    "self,objcheck,csmith",
    "cxx,versions",
    "cxx",
    "cxx",
    "equiv,kernels",
    "san",
    "number",
    "number",
    "number",
    "number",
    "equiv",
    "equiv",
    "self",
    "self",
    "san",
    "san",
};
static const char* const wf_gate_names[] = {
    "all", "build", "self", "tile", "ctest", "sqlite", "lua", "musl", "rad", "libraries", "skip", "tokfuzz", "objcheck", "opt", "san", "cxx", "calls", "msan", "tsan", "csmith", "equiv", "kernels", "versions", "number", "gen",
};
#define BUSTER_WF_GATE_NAMES (sizeof(wf_gate_names) / sizeof(wf_gate_names[0]))

// Whether build I is one the selected gates use. ALONE, if not NULL, gets whether no gate but build is selected.
static bool wf_build_wanted(const WfGateCfg* cfg, uint32_t i, bool* alone)
{
    bool others = false;
    bool used = false;
    // Only objcheck can take prebuilt buster-cc and buster-opt. Other gates still need their own builds.
    const bool supplied = cfg->candidate_cc_bin[0] != '\0' && (i == 1u || i == 6u);
    for (uint32_t g = 2u; g < BUSTER_WF_GATE_NAMES; g += 1u)
    {
        const bool selected = wf_gate_selected(cfg, wf_gate_names[g]);
        others = others || selected;
        used = used || (selected && (!supplied || strcmp(wf_gate_names[g], "objcheck") != 0) && wf_list_holds(wf_build_users[i], wf_gate_names[g]));
    }
    if (alone != NULL)
    {
        *alone = !others;
    }
    return (used || (!others && i != 4u && i != 5u)) && (i != 3u || cfg->ld_build) &&
           (i < BUSTER_WF_BUILD_VERSION || i >= BUSTER_WF_BUILD_DAEMON || cfg->other_flag_count != 0u);
}

static const char* wf_build_output(const WfGateCfg* cfg, uint32_t i)
{
    const char* const outputs[BUSTER_WF_BUILD_COUNT] = {
        cfg->wf_bin,
        cfg->wf_cc_bin,
        cfg->wf_san_bin,
        cfg->ld_bin,
        cfg->wf_msan_bin,
        cfg->wf_tsan_bin,
        cfg->wf_opt_cc_bin,
        cfg->wf_opt_test_bin,
        cfg->wf_opt_test_san_bin,
        cfg->wf_opt_enc_test_bin,
        cfg->wf_opt_enc_test_san_bin,
        cfg->wf_opt_b1_test_bin,
        cfg->wf_opt_b1_test_san_bin,
        cfg->wf_opt_b2_test_bin,
        cfg->wf_opt_b2_test_san_bin,
        cfg->wf_opt_corpus_test_bin,
        cfg->wf_opt_corpus_test_san_bin,
        cfg->wf_objcheck_bin,
        cfg->wf_cxx_bin,
        cfg->wf_cxx_san_bin,
        cfg->wf_cxx_check_bin,
        cfg->wf_equiv_bin,
        cfg->wf_opt_san_bin,
        cfg->wf_number_test_bin[0],
        cfg->wf_number_test_bin[1],
        cfg->wf_other_obj[0],
        cfg->wf_other_obj[1],
        cfg->wf_version_obj[0],
        cfg->wf_version_obj[1],
        cfg->wf_wfd_bin,
        cfg->wf_wfc_bin,
        cfg->wf_wfd_san_bin,
        cfg->wf_wfc_san_bin,
    };
    return outputs[i];
}

// The compiles the build gate leaves running for the gates that use them (#5466): every one but the four programs it
// links itself (buster-wf, buster-cc, buster-opt and buster-cxx). Each overlaps the gates before its first use, which waits
// for it; the build gate waits itself when it runs alone, and main waits for one that no gate waited for, or stops it
// after a failure.
static pid_t wf_build_pending[BUSTER_WF_BUILD_COUNT] = { [0 ... BUSTER_WF_BUILD_COUNT - 1u] = -1 };

// Each compile's start (wf_now_sec's), CPU seconds, and the seconds that GATE stood still for it,
// for the table at a run's end (#5966). GATE is NULL until a gate waited for it.
typedef struct WfBuildTime WfBuildTime;
struct WfBuildTime
{
    double start;
    double cpu;
    double waited;
    const char* gate;
};
static WfBuildTime wf_build_times[BUSTER_WF_BUILD_COUNT];
// What the SIGCHLD handler shares with the program, so lock-free atomics: each compile's end in CLOCK_MONOTONIC
// nanoseconds, 0 until it is seen, and its process, 0 until it is published.
static _Atomic uint64_t wf_build_ends[BUSTER_WF_BUILD_COUNT];
static _Atomic pid_t wf_build_pids[BUSTER_WF_BUILD_COUNT];
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2 && ATOMIC_LONG_LOCK_FREE == 2 && ATOMIC_INT_LOCK_FREE == 2, "a signal handler uses them");
static double wf_gates_start;
static const char* wf_gate_now = "build";

static uint64_t wf_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

// Stamps the published compiles that have ended; a stamp, once made, stays.
static void wf_build_stamp_ended(void)
{
    for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
    {
        siginfo_t info = { 0 };
        const pid_t pid = atomic_load(&wf_build_pids[i]);
        if (pid > 0 && atomic_load(&wf_build_ends[i]) == 0u &&
            waitid(P_PID, (id_t)pid, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid == pid)
        {
            uint64_t unset = 0u;
            (void)atomic_compare_exchange_strong(&wf_build_ends[i], &unset, wf_now_ns());
        }
    }
}

// SIGCHLD: a gate may wait for a compile long after it ended, so the wait's return is not its end.
static void wf_build_ended(int signal_number)
{
    (void)signal_number;
    const int saved = errno;
    wf_build_stamp_ended();
    errno = saved;
}

// Publishes PID as build I's compile. One that ended before this had its signal while the handler couldn't know it, so it
// is looked for here; one that ends later has its signal still to come.
static void wf_build_publish(uint32_t i, pid_t pid)
{
    atomic_store(&wf_build_pids[i], pid);
    wf_build_stamp_ended();
}

// Waits for PID, build I's compile, and records its times.
static int wf_build_reap(uint32_t i, pid_t pid)
{
    WfBuildTime* const t = &wf_build_times[i];
    const double from = wf_now_sec();
    const int result = wf_wait_proc_cpu(pid, &t->cpu);
    const double to = wf_now_sec();
    t->waited = to - from;
    t->gate = wf_gate_now;
    // The wait may take it before the signal's handler sees it; it ended just now then.
    uint64_t unset = 0u;
    (void)atomic_compare_exchange_strong(&wf_build_ends[i], &unset, wf_now_ns());
    return result;
}

// Whether a child that ends before it is published, and one that ends after, both have their end stamped when they are
// waited for later, not at that wait. It uses build 0's entries, before any compile starts, and clears them.
static bool wf_build_times_check(const WfGateCfg* cfg)
{
    bool ok = true;
    for (uint32_t late = 0u; late < 2u && ok; late += 1u)
    {
        char* av[] = { "/bin/sh", "-c", ":", NULL };
        siginfo_t info = { 0 };
        const pid_t pid = wf_spawn_proc(av, cfg->tmp_dir, NULL, NULL, NULL, NULL, 0u, 60u);
        if (late == 1u)
        {
            wf_build_publish(0u, pid);
        }
        ok = pid > 0;
        while (ok && waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT) != 0)
        {
            ok = errno == EINTR;
        }
        if (late == 0u)
        {
            wf_build_publish(0u, pid);
        }
        const struct timespec delay = { .tv_nsec = 10000000 };
        (void)nanosleep(&delay, NULL);
        const uint64_t before_wait = wf_now_ns();
        ok = ok && wf_build_reap(0u, pid) == 0 && atomic_load(&wf_build_ends[0]) < before_wait;
        atomic_store(&wf_build_pids[0], 0);
        atomic_store(&wf_build_ends[0], 0u);
        wf_build_times[0] = (WfBuildTime){ 0 };
    }
    if (!ok)
    {
        fprintf(stderr, "[build] FAIL: a compile's end is recorded when it is waited for, not when it ended\n");
    }
    return ok;
}

static void wf_build_print_times(void)
{
    double cpu = 0.0;
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
    {
        const WfBuildTime* const t = &wf_build_times[i];
        if (t->gate != NULL)
        {
            if (count == 0u)
            {
                printf("  [build] compiles (seconds; start and end from the first gate's start):\n");
                printf("  [build] %7s %7s %7s %7s  %-7s %s\n", "cpu", "start", "end", "waited", "by gate", "compile");
            }
            printf("  [build] %7.2f %7.2f %7.2f %7.2f  %-7s %s\n", t->cpu, t->start - wf_gates_start, (double)atomic_load(&wf_build_ends[i]) * 1e-9 - wf_gates_start,
                   t->waited, t->gate, wf_build_names[i]);
            cpu += t->cpu;
            count += 1u;
        }
    }
    if (count != 0u)
    {
        printf("  [build] %7.2f CPU seconds in %u compiles\n", cpu, count);
    }
}

// Waits for build I, if it is pending; false, after its log's tail, when it failed.
static bool wf_build_wait(const WfGateCfg* cfg, uint32_t i)
{
    bool result = true;
    if (wf_build_pending[i] >= 0)
    {
        const pid_t pid = wf_build_pending[i];
        wf_build_pending[i] = -1;
        if (wf_build_reap(i, pid) != 0)
        {
            char log[PATH_MAX + 32];
            snprintf(log, sizeof(log), "%s/%s", cfg->tmp_dir, wf_build_logs[i]);
            fprintf(stderr, "[build] FAIL: %s build failed:\n", wf_build_names[i]);
            wf_print_file_tail(log, 4096u);
            result = false;
        }
        else if (i == 3u)
        {
            // buster-ld's entry checks the CPU before glibc starts (#5672): the executable's start code is baseline,
            // and it refuses a CPU without AVX-512 by name.
            char log[PATH_MAX + 32];
            char report[PATH_MAX + 32];
            snprintf(log, sizeof(log), "%s/buster_ld_start.log", cfg->tmp_dir);
            snprintf(report, sizeof(report), "%s/buster_ld.start", cfg->tmp_dir);
            char isa[PATH_MAX + 32];
            snprintf(isa, sizeof(isa), "%s/buster_ld.isa", cfg->tmp_dir);
            result = wf_host_start_linked(cfg, "buster-ld", cfg->ld_bin, report, log) && wf_host_isa_linked(cfg, "buster-ld", cfg->ld_bin, isa, log) &&
                     wf_host_start_emulated(cfg, "buster-ld", cfg->ld_bin, report, log);
        }
    }
    return result;
}

// Whether FILE, compiled alone, includes under src/ nothing but the N files ALLOWED names, itself among them. NEVER, if
// not NULL, names two more it may not include, for a file whose other includes are its own business (N is 0 then). All are
// paths below src/buster/.
static bool wf_b2_includes(const WfGateCfg* cfg, const char* file, const char* const* allowed, uint32_t n, const char* const* never)
{
    char src[PATH_MAX], src_inc[PATH_MAX + 8], deps[PATH_MAX], log[PATH_MAX], root[PATH_MAX];
    const char* const base = strrchr(file, '/') + 1;
    const int root_length = snprintf(root, sizeof(root), "%s/src/buster/", cfg->repo);
    snprintf(src, sizeof(src), "%s%s", root, file);
    snprintf(src_inc, sizeof(src_inc), "-I%s/src", cfg->repo);
    snprintf(deps, sizeof(deps), "%s/%s.d", cfg->tmp_dir, base);
    snprintf(log, sizeof(log), "%s/%s.log", cfg->tmp_dir, base);
    char* av[64];
    uint32_t k = 0u;
    av[k++] = (char*)cfg->clang_bin;
    av[k++] = "-std=c17";
    k = wf_host_args(cfg, av, k);
    av[k++] = "-fno-strict-aliasing";
    av[k++] = "-Wall";
    av[k++] = "-Wextra";
    av[k++] = "-Werror";
    av[k++] = "-Wno-unused-function";
    av[k++] = "-Wno-pragma-once-outside-header";
    av[k++] = src_inc;
    av[k++] = "-fsyntax-only";
    av[k++] = "-MMD";
    av[k++] = "-MT";
    av[k++] = "deps";
    av[k++] = "-MF";
    av[k++] = deps;
    av[k++] = src;
    av[k] = NULL;
    bool ok = wf_run_proc(av, cfg->repo, NULL, log, log, NULL, 0u, 120u) == 0;
    char text[8192] = { 0 };
    size_t got = 0u;
    FILE* const fp = ok ? fopen(deps, "rb") : NULL;
    if (fp != NULL)
    {
        got = fread(text, 1u, sizeof(text) - 1u, fp);
        fclose(fp);
    }
    if (!ok || got == 0u || got == sizeof(text) - 1u)
    {
        fprintf(stderr, "[build] FAIL: %s does not compile alone, or its include list is empty or too long:\n", file);
        wf_print_file_tail(log, 4096u);
        ok = false;
    }
    char* rest = NULL;
    for (char* path = strtok_r(text, " \\\n", &rest); path != NULL && ok; path = strtok_r(NULL, " \\\n", &rest))
    {
        const char* const name = strncmp(path, root, (size_t)root_length) == 0 ? path + root_length : path;
        bool listed = n == 0u || strchr(path, '/') == NULL;
        for (uint32_t i = 0u; i < n && !listed; i += 1u)
        {
            listed = strcmp(name, allowed[i]) == 0;
        }
        if (!listed || (never != NULL && (strcmp(name, never[0]) == 0 || strcmp(name, never[1]) == 0)))
        {
            fprintf(stderr, "[build] FAIL: %s includes %s; what checks B2 and B2 itself share formats only (#5834, #5833)\n", file, path);
            ok = false;
        }
    }
    return ok;
}

// B2's checker (#5834) and the interpreter that runs its operations (#5833) must not share code with what they check:
// they compile from the IR, the IR's own interpreter and the B2 formats alone, and the producer includes neither. The IR's verifier,
// which its interpreter comes with, reads in the encoder's list which target has an operation on vectors
// (compiler/opt/x86_64/mop_vec.h), and both interpreters compute long double as compiler/number.c does.
static bool wf_b2_checker_alone(const WfGateCfg* cfg)
{
    static const char* const checker[6] = {
        "compiler/opt/b2_verify.c", "compiler/opt/x86_64/mop.h", "compiler/opt/ir.c", "compiler/opt/ir.h", "compiler/opt/x86_64/isa.h", "isa.h",
    };
    static const char* const runner[12] = {
        "compiler/opt/x86_64/b2_interp.c", "compiler/opt/x86_64/mop.h", "compiler/opt/interp.c", "compiler/opt/verify.c", "compiler/opt/ir.c", "compiler/opt/ir.h", "compiler/opt/x86_64/isa.h",
        "compiler/opt/x86_64/mop_vec.h", "compiler/number.c", "compiler/number.h", "base.h", "isa.h",
    };
    static const char* const never[2] = { "compiler/opt/b2_verify.c", "compiler/opt/x86_64/b2_interp.c" };
    return wf_b2_includes(cfg, checker[0], checker, 6u, NULL) && wf_b2_includes(cfg, runner[0], runner, 12u, NULL) &&
           wf_b2_includes(cfg, "compiler/opt/b2_soa.c", NULL, 0u, never);
}

// Links a static driver's object OBJ with LINK's arguments and checks it on both sides of the link. The driver compiles
// before glibc has initialised (app/cc_start.c), so its object may ask glibc only for the functions os.h
// gates, which src/buster/app/cc_glibc.allow lists (the analyze job reads it too, #5465): a call added without a
// gate fails here, not in someone's compile. FILE names the reports in the temporary directory.
static bool wf_static_driver(const WfGateCfg* cfg, const char* name, const char* file, char* obj, char* const* link, const char* bin, const char* log)
{
    char undefined[PATH_MAX + 32];
    char start[PATH_MAX + 32];
    char isa[PATH_MAX + 32];
    snprintf(undefined, sizeof(undefined), "%s/%s.undef", cfg->tmp_dir, file);
    snprintf(start, sizeof(start), "%s/%s.start", cfg->tmp_dir, file);
    snprintf(isa, sizeof(isa), "%s/%s.isa", cfg->tmp_dir, file);
    char* argv_undefined[] = {
        "/bin/sh", "-c",
        "nm -u \"$1\" | awk 'NR == FNR { if ($0 != \"\" && $0 !~ /^#/) allowed[$0] = 1; next } !($2 in allowed) { print $2 }' "
        "src/buster/app/cc_glibc.allow - > \"$2\"; test ! -s \"$2\"",
        "sh", obj, undefined, NULL,
    };
    bool result = false;
    if (wf_run_proc(argv_undefined, cfg->repo, NULL, log, log, NULL, 0u, 60u) != 0)
    {
        fprintf(stderr, "[build] FAIL: %s asks glibc for functions that os.h does not gate:\n", name);
        wf_print_file_tail(undefined, 4096u);
    }
    else if (!wf_host_start_baseline(cfg, name, obj, start, log))
    {
        // It has said why.
    }
    else if (wf_run_proc(link, cfg->repo, NULL, log, log, NULL, 0u, 180u) != 0)
    {
        fprintf(stderr, "[build] FAIL: static %s (no -lm) link failed:\n", name);
        wf_print_file_tail(log, 4096u);
    }
    else
    {
        result = wf_host_isa_linked(cfg, name, bin, isa, log) && wf_host_start_emulated(cfg, name, bin, start, log);
    }
    return result;
}

// B1's hot code in buster-opt's object OBJ has at most 24 KiB of the 32 that the L1 instruction cache holds, and no vzeroupper (#5601). It is the
// section .text.wf_opt_b1 and B1's two walks, wherever they are: an object that orders its functions by a file has them in sections of
// their own (BUSTER_WF_ORDERED), and the section alone would then say less than the truth (#7174). Files of known content go through the
// same steps first. Two are allowed, as large as the limit: one with a symbol called vzeroupper, and one with the walks outside. The
// others have to be refused, each in its own words: a byte more, inside and outside, the instruction, inside and outside, no such section, as
// after a change of its name, no walk, and a file that is no object.
#define BUSTER_WF_B1_HOT_LIMIT "24576"
static bool wf_b1_hot_code(const WfGateCfg* cfg, const char* obj, const char* log)
{
    char report[PATH_MAX + 32];
    snprintf(report, sizeof(report), "%s/wf_opt_cc.hot", cfg->tmp_dir);
    char* argv_hot[] = {
        "/bin/sh", "-c",
        "export LC_ALL=C\n"
        "walks='wf_sink_walk_expr wf_sink_walk_body'\n"
        "look()\n"
        "{\n"
        "objdump -h \"$1\" > \"$2.sections\" 2> /dev/null && objdump -t \"$1\" > \"$2.symbols\" 2> /dev/null || { echo \"objdump can't read its sections\"; return; }\n"
        "bytes=0\n"
        "for size in $(awk '$2 == \".text.wf_opt_b1\" { print $3 }' \"$2.sections\"); do bytes=$((bytes + 0x$size)); done\n"
        "if test \"$bytes\" -eq 0; then echo 'there is no .text.wf_opt_b1'; return; fi\n"
        "objdump -d --no-show-raw-insn -j .text.wf_opt_b1 \"$1\" > \"$2.dis\" || { echo \"objdump can't read its code\"; return; }\n"
        "for walk in $walks\n"
        "do\n"
        "place=$(awk -v name=\"$walk\" '$3 == \"F\" && $NF == name { print $4, $5 }' \"$2.symbols\")\n"
        "case \"$place\" in\n"
        "'') echo \"there is no $walk\"; return ;;\n"
        "'.text.wf_opt_b1 '*) ;;\n"
        "*) bytes=$((bytes + 0x${place#* }))\n"
        "objdump -d --no-show-raw-insn --disassemble=\"$walk\" \"$1\" >> \"$2.dis\" || { echo \"objdump can't read its code\"; return; } ;;\n"
        "esac\n"
        "done\n"
        "if test \"$bytes\" -gt " BUSTER_WF_B1_HOT_LIMIT "; then echo \"it has $bytes bytes\"\n"
        "elif awk -F'\\t' '$2 ~ /^vzeroupper/ { found = 1 } END { exit !found }' \"$2.dis\"; then echo 'it has a vzeroupper'\n"
        "else echo \"$bytes\"; fi\n"
        "}\n"
        "probe()\n"
        "{\n"
        "printf '%s\\n' \"$1\" | as --64 -o \"$2.probe.o\" - && look \"$2.probe.o\" \"$2.probe\"\n"
        "}\n"
        // A walk of BYTES bytes, whose first instruction is CODE.
        "walk()\n"
        "{\n"
        "echo \".type $1, @function; $1: $3; .skip $1 + $2 - ., 0x90; .size $1, $2\"\n"
        "}\n"
        "hot='.section .text.wf_opt_b1,\"ax\"'\n"
        "in=\"$(walk wf_sink_walk_expr 16 nop); $(walk wf_sink_walk_body 16 nop)\"\n"
        "out()\n"
        "{\n"
        "echo \".section .text.wf_sink_walk_expr,\\\"ax\\\"; $(walk wf_sink_walk_expr \"$1\" nop); .section .text.wf_sink_walk_body,\\\"ax\\\"; $(walk wf_sink_walk_body 16 \"$2\")\"\n"
        "}\n"
        "all()\n"
        "{\n"
        "echo 'no object' > \"$1.probe\"\n"
        "look \"$1.probe\" \"$1.probe\"\n"
        "probe \"$hot; $in; vzeroupper_: call vzeroupper_; .skip " BUSTER_WF_B1_HOT_LIMIT " - 37\" \"$1\"\n"
        "probe \"$hot; .skip " BUSTER_WF_B1_HOT_LIMIT " - 48; $(out 32 nop)\" \"$1\"\n"
        "probe \"$hot; $in; .skip " BUSTER_WF_B1_HOT_LIMIT " - 31\" \"$1\"\n"
        "probe \"$hot; .skip " BUSTER_WF_B1_HOT_LIMIT " - 48; $(out 33 nop)\" \"$1\"\n"
        "probe \"$hot; $in; vzeroupper\" \"$1\"\n"
        "probe \"$hot; ret; $(out 32 vzeroupper)\" \"$1\"\n"
        "probe \".text; $in\" \"$1\"\n"
        "probe \"$hot; $(walk wf_sink_walk_expr 16 nop)\" \"$1\"\n"
        "}\n"
        "found=$(all \"$2\")\n"
        "over=$((" BUSTER_WF_B1_HOT_LIMIT " + 1))\n"
        "want=\"objdump can't read its sections\n" BUSTER_WF_B1_HOT_LIMIT "\n" BUSTER_WF_B1_HOT_LIMIT "\nit has $over bytes\nit has $over bytes\nit has a vzeroupper\nit has a vzeroupper\nthere is no .text.wf_opt_b1\nthere is no wf_sink_walk_body\"\n"
        "test \"$found\" = \"$want\" || { echo \"the nine probes gave:\"; echo \"$found\"; } > \"$2\"\n"
        "test \"$found\" = \"$want\" || exit 1\n"
        "look \"$1\" \"$2\" > \"$2\"\n"
        "grep -qx '[0-9][0-9]*' \"$2\"",
        "sh", (char*)obj, report, NULL,
    };
    const bool result = wf_run_proc(argv_hot, cfg->repo, NULL, log, log, NULL, 0u, 60u) == 0;
    char bytes[32] = { 0 };
    FILE* const f = result ? fopen(report, "r") : NULL;
    if (f != NULL)
    {
        bytes[fread(bytes, 1u, sizeof(bytes) - 1u, f)] = '\0';
        fclose(f);
        printf("  [build] B1's hot code has %lu of its " BUSTER_WF_B1_HOT_LIMIT " bytes and no vzeroupper PASS\n", strtoul(bytes, NULL, 10));
    }
    else
    {
        fprintf(stderr, "[build] FAIL: B1's hot code (.text.wf_opt_b1 and B1's walks in buster-opt) may have " BUSTER_WF_B1_HOT_LIMIT " bytes and no vzeroupper:\n");
        wf_print_file_tail(report, 4096u);
    }
    return f != NULL;
}

static bool wf_gate_build(const WfGateCfg* cfg)
{
    bool result = true;
    char src_inc[PATH_MAX + 8];
    char drv_c[PATH_MAX];
    char cc_c[PATH_MAX];
    char opt_cc_c[PATH_MAX];
    char opt_test_c[PATH_MAX];
    char opt_b1_test_c[PATH_MAX];
    char opt_b2_test_c[PATH_MAX];
    char opt_corpus_test_c[PATH_MAX];
    char opt_enc_test_c[PATH_MAX];
    char objcheck_c[PATH_MAX];
    char ld_c[PATH_MAX + 64];
    char cc_obj[PATH_MAX];
    char opt_cc_obj[PATH_MAX];
    snprintf(src_inc, sizeof(src_inc), "-I%s/src", cfg->repo);
    snprintf(drv_c, sizeof(drv_c), "%s/src/tests/compiler/driver.c", cfg->repo);
    snprintf(cc_c, sizeof(cc_c), "%s/src/buster/app/cc.c", cfg->repo);
    snprintf(opt_cc_c, sizeof(opt_cc_c), "%s/src/buster/app/opt.c", cfg->repo);
    snprintf(opt_test_c, sizeof(opt_test_c), "%s/src/tests/compiler/opt/opt.c", cfg->repo);
    snprintf(opt_b1_test_c, sizeof(opt_b1_test_c), "%s/src/tests/compiler/opt/b1.c", cfg->repo);
    snprintf(opt_b2_test_c, sizeof(opt_b2_test_c), "%s/src/tests/compiler/opt/b2.c", cfg->repo);
    snprintf(opt_corpus_test_c, sizeof(opt_corpus_test_c), "%s/src/tests/compiler/opt/corpus.c", cfg->repo);
    snprintf(opt_enc_test_c, sizeof(opt_enc_test_c), "%s/src/tests/compiler/opt/x86_64/enc.c", cfg->repo);
    snprintf(objcheck_c, sizeof(objcheck_c), "%s/src/tests/compiler/objcheck.c", cfg->repo);
    snprintf(ld_c, sizeof(ld_c), "%s/src/buster/unity/buster-ld.c", cfg->repo);
    snprintf(cc_obj, sizeof(cc_obj), "%s/wf_cc.o", cfg->tmp_dir);
    snprintf(opt_cc_obj, sizeof(opt_cc_obj), "%s/wf_opt_cc.o", cfg->tmp_dir);

    // The compiles are independent, so they run at once (#5466): buster-wf, buster-cc's object (drivers.flags' two
    // lists as compile and link, so that the object can be looked at in between), the ASan+UBSan driver, whose
    // build also fails any compile with a branch to a label that is never placed (#4961), buster-ld, from this
    // tree with the build's production semantics (-fwrapv, unsigned char, no strict aliasing) so that it is never
    // stale (#5398), the MSan and TSan drivers when their gates run (#5467), and buster-opt + opt tests (#5522/#5523/#5524).
    // A row holds the host target's flags, a driver's two lists and 16 arguments more.
    char* av[BUSTER_WF_BUILD_COUNT][16u + sizeof(cfg->host_flags) / sizeof(cfg->host_flags[0]) + 2u * BUSTER_WF_DRIVER_FLAGS_MAX];
    uint32_t k = 0u;
    av[0][k++] = (char*)cfg->clang_bin;
    av[0][k++] = "-g";
    k = wf_host_args(cfg, av[0], k);
    k = wf_flag_args(&cfg->wf_flags.compile, av[0], k);
    av[0][k++] = src_inc;
    av[0][k++] = drv_c;
    av[0][k++] = "-o";
    av[0][k++] = (char*)cfg->wf_bin;
    k = wf_flag_args(&cfg->wf_flags.link, av[0], k);
    av[0][k] = NULL;
    k = 0u;
    av[1][k++] = (char*)cfg->clang_bin;
    k = wf_host_args(cfg, av[1], k);
    k = wf_flag_args(&cfg->cc_flags.compile, av[1], k);
    av[1][k++] = src_inc;
    av[1][k++] = "-c";
    av[1][k++] = cc_c;
    av[1][k++] = "-o";
    av[1][k++] = cc_obj;
    av[1][k] = NULL;
    k = 0u;
    av[2][k++] = (char*)cfg->clang_bin;
    // -O0, not -O1: 7.5 s, not 49 s, in a 4-CPU container, and the detectors lose nothing to optimization (#5466).
    av[2][k++] = "-O0";
    av[2][k++] = "-g";
    k = wf_host_args(cfg, av[2], k);
    av[2][k++] = "-fno-strict-aliasing";
    av[2][k++] = "-fsanitize=address,undefined";
    av[2][k++] = "-fno-omit-frame-pointer";
    av[2][k++] = "-DBUSTER_WF_CHECK_LABELS=1";
    av[2][k++] = "-DBUSTER_WF_CHECK_TABLES=1";
    av[2][k++] = "-Wall";
    av[2][k++] = "-Wextra";
    av[2][k++] = "-Werror";
    av[2][k++] = src_inc;
    av[2][k++] = drv_c;
    av[2][k++] = "-o";
    av[2][k++] = (char*)cfg->wf_san_bin;
    av[2][k++] = "-lm";
    av[2][k] = NULL;
    k = 0u;
    av[3][k++] = (char*)cfg->clang_bin;
    av[3][k++] = "-O3";
    k = wf_host_args(cfg, av[3], k);
    // CMake's static link (cmake/BusterSettings.cmake): the define gives app/ld.c the wrapped functions (#5964).
    av[3][k++] = "-DBUSTER_HOST_STATIC=1";
    av[3][k++] = "-static";
    av[3][k++] = "-Wl,--wrap=__register_frame_info,--wrap=__deregister_frame_info";
    av[3][k++] = "-Wl,-e,buster_ld_entry";
    av[3][k++] = "-fwrapv";
    av[3][k++] = "-funsigned-char";
    av[3][k++] = "-fno-strict-aliasing";
    av[3][k++] = "-fno-stack-protector";
    av[3][k++] = "-Wall";
    av[3][k++] = "-Werror";
    av[3][k++] = src_inc;
    av[3][k++] = ld_c;
    av[3][k++] = "-o";
    av[3][k++] = (char*)cfg->ld_bin;
    av[3][k++] = "-lm";
    av[3][k++] = "-ldl";
    av[3][k] = NULL;
    // The MSan and TSan drivers (#5467). MemorySanitizer's at -O1: 25 s to build and about 4 s for its gate's runs,
    // where -O0 took 8 s and 29 s, on a Ryzen 9 7940HS. ThreadSanitizer's at -O0: 2 s to build, and its runs take about
    // a second either way. MemorySanitizer tracks where each uninitialised value was made, through its stores too.
    for (uint32_t i = 4u; i < 6u; i += 1u)
    {
        k = 0u;
        av[i][k++] = (char*)cfg->clang_bin;
        av[i][k++] = i == 4u ? "-O1" : "-O0";
        av[i][k++] = "-g";
        k = wf_host_args(cfg, av[i], k);
        av[i][k++] = "-fno-strict-aliasing";
        av[i][k++] = i == 4u ? "-fsanitize=memory" : "-fsanitize=thread";
        if (i == 4u)
        {
            av[i][k++] = "-DBUSTER_WF_CHECK_TABLES=1";
            av[i][k++] = "-fsanitize-memory-track-origins=2";
        }
        av[i][k++] = "-fno-omit-frame-pointer";
        av[i][k++] = "-Wall";
        av[i][k++] = "-Wextra";
        av[i][k++] = "-Werror";
        av[i][k++] = src_inc;
        av[i][k++] = drv_c;
        av[i][k++] = "-o";
        av[i][k++] = i == 4u ? (char*)cfg->wf_msan_bin : (char*)cfg->wf_tsan_bin;
        av[i][k++] = "-lm";
        av[i][k] = NULL;
    }
    // Static optimizing driver object (buster-opt, #5522 Opt-1.1, drivers.flags #5965) and its Release / ASan+UBSan unit test binaries.
    k = 0u;
    av[6][k++] = (char*)cfg->clang_bin;
    k = wf_host_args(cfg, av[6], k);
    k = wf_flag_args(&cfg->opt_flags.compile, av[6], k);
    av[6][k++] = src_inc;
    av[6][k++] = "-c";
    av[6][k++] = opt_cc_c;
    av[6][k++] = "-o";
    av[6][k++] = opt_cc_obj;
    av[6][k] = NULL;
    k = 0u;
    av[7][k++] = (char*)cfg->clang_bin;
    av[7][k++] = "-std=c17";
    av[7][k++] = "-O3";
    k = wf_host_args(cfg, av[7], k);
    av[7][k++] = "-fno-strict-aliasing";
    av[7][k++] = "-Wall";
    av[7][k++] = "-Wextra";
    av[7][k++] = "-Werror";
    av[7][k++] = "-Wno-unused-function";
    av[7][k++] = src_inc;
    av[7][k++] = opt_test_c;
    av[7][k++] = "-o";
    av[7][k++] = (char*)cfg->wf_opt_test_bin;
    av[7][k++] = "-lm";
    av[7][k] = NULL;
    k = 0u;
    av[8][k++] = (char*)cfg->clang_bin;
    av[8][k++] = "-std=c17";
    av[8][k++] = "-O0";
    av[8][k++] = "-g";
    k = wf_host_args(cfg, av[8], k);
    av[8][k++] = "-fno-strict-aliasing";
    av[8][k++] = "-fsanitize=address,undefined";
    av[8][k++] = "-fno-omit-frame-pointer";
    av[8][k++] = "-DBUSTER_WF_CHECK_LABELS=1";
    av[8][k++] = "-Wall";
    av[8][k++] = "-Wextra";
    av[8][k++] = "-Werror";
    av[8][k++] = "-Wno-unused-function";
    av[8][k++] = src_inc;
    av[8][k++] = opt_test_c;
    av[8][k++] = "-o";
    av[8][k++] = (char*)cfg->wf_opt_test_san_bin;
    av[8][k++] = "-lm";
    av[8][k] = NULL;
    // M1b B1 C17-to-SSA-IR builder suite (#5523 Opt-2.2, Arm 2 compiler/lower.c reduction sink).
    k = 0u;
    av[11][k++] = (char*)cfg->clang_bin;
    av[11][k++] = "-std=c17";
    av[11][k++] = "-O3";
    k = wf_host_args(cfg, av[11], k);
    av[11][k++] = "-fno-strict-aliasing";
    av[11][k++] = "-Wall";
    av[11][k++] = "-Wextra";
    av[11][k++] = "-Werror";
    av[11][k++] = "-Wno-unused-function";
    av[11][k++] = src_inc;
    av[11][k++] = opt_b1_test_c;
    av[11][k++] = "-o";
    av[11][k++] = (char*)cfg->wf_opt_b1_test_bin;
    av[11][k++] = "-lm";
    av[11][k] = NULL;
    k = 0u;
    av[12][k++] = (char*)cfg->clang_bin;
    av[12][k++] = "-std=c17";
    av[12][k++] = "-O0";
    av[12][k++] = "-g";
    k = wf_host_args(cfg, av[12], k);
    av[12][k++] = "-fno-strict-aliasing";
    av[12][k++] = "-fsanitize=address,undefined";
    av[12][k++] = "-fno-omit-frame-pointer";
    av[12][k++] = "-DBUSTER_WF_CHECK_LABELS=1";
    av[12][k++] = "-Wall";
    av[12][k++] = "-Wextra";
    av[12][k++] = "-Werror";
    av[12][k++] = "-Wno-unused-function";
    av[12][k++] = src_inc;
    av[12][k++] = opt_b1_test_c;
    av[12][k++] = "-o";
    av[12][k++] = (char*)cfg->wf_opt_b1_test_san_bin;
    av[12][k++] = "-lm";
    av[12][k] = NULL;
    // M1b B2 winning AVX-512 Data-Parallel SoA Sweep 2 & 3 suite (#5523 Opt-2.3).
    k = 0u;
    av[13][k++] = (char*)cfg->clang_bin;
    av[13][k++] = "-std=c17";
    av[13][k++] = "-O3";
    k = wf_host_args(cfg, av[13], k);
    av[13][k++] = "-fno-strict-aliasing";
    av[13][k++] = "-Wall";
    av[13][k++] = "-Wextra";
    av[13][k++] = "-Werror";
    av[13][k++] = "-Wno-unused-function";
    av[13][k++] = src_inc;
    av[13][k++] = opt_b2_test_c;
    av[13][k++] = "-o";
    av[13][k++] = (char*)cfg->wf_opt_b2_test_bin;
    av[13][k++] = "-lm";
    av[13][k] = NULL;
    k = 0u;
    av[14][k++] = (char*)cfg->clang_bin;
    av[14][k++] = "-std=c17";
    // Under --arch v3, -O0 leaves isa.h's inline AVX2 helpers unoptimized under ASan+UBSan (126s on --exec);
    // -O1 keeps every ASan+UBSan+LSan check while cutting --exec to 50s (and overlaps its compile with opt).
    av[14][k++] = cfg->host_v3 ? "-O1" : "-O0";
    av[14][k++] = "-g";
    k = wf_host_args(cfg, av[14], k);
    av[14][k++] = "-fno-strict-aliasing";
    av[14][k++] = "-fsanitize=address,undefined";
    av[14][k++] = "-fno-omit-frame-pointer";
    av[14][k++] = "-Wall";
    av[14][k++] = "-Wextra";
    av[14][k++] = "-Werror";
    av[14][k++] = "-Wno-unused-function";
    av[14][k++] = src_inc;
    av[14][k++] = opt_b2_test_c;
    av[14][k++] = "-o";
    av[14][k++] = (char*)cfg->wf_opt_b2_test_san_bin;
    av[14][k++] = "-lm";
    av[14][k] = NULL;
    // The encoder corpus's checks (#5525 Opt-10.1).
    k = 0u;
    av[15][k++] = (char*)cfg->clang_bin;
    av[15][k++] = "-std=c17";
    av[15][k++] = "-O3";
    k = wf_host_args(cfg, av[15], k);
    av[15][k++] = "-fno-strict-aliasing";
    av[15][k++] = "-Wall";
    av[15][k++] = "-Wextra";
    av[15][k++] = "-Werror";
    av[15][k++] = "-Wno-unused-function";
    av[15][k++] = src_inc;
    av[15][k++] = opt_corpus_test_c;
    av[15][k++] = "-o";
    av[15][k++] = (char*)cfg->wf_opt_corpus_test_bin;
    av[15][k] = NULL;
    k = 0u;
    av[16][k++] = (char*)cfg->clang_bin;
    av[16][k++] = "-std=c17";
    av[16][k++] = "-O0";
    av[16][k++] = "-g";
    k = wf_host_args(cfg, av[16], k);
    av[16][k++] = "-fno-strict-aliasing";
    av[16][k++] = "-fsanitize=address,undefined";
    av[16][k++] = "-fno-omit-frame-pointer";
    av[16][k++] = "-Wall";
    av[16][k++] = "-Wextra";
    av[16][k++] = "-Werror";
    av[16][k++] = "-Wno-unused-function";
    av[16][k++] = src_inc;
    av[16][k++] = opt_corpus_test_c;
    av[16][k++] = "-o";
    av[16][k++] = (char*)cfg->wf_opt_corpus_test_san_bin;
    av[16][k] = NULL;
    // The encoder's (#5829, #5525), as the two before; under --arch v3, -O1 cuts --self-test from 206s to 10s under ASan+UBSan.
    for (uint32_t i = 9u; i < 11u; i += 1u)
    {
        k = 0u;
        while (av[i + 6u][k] != NULL)
        {
            av[i][k] = av[i + 6u][k];
            k += 1u;
        }
        av[i][k] = NULL;
        if (i == 10u && cfg->host_v3)
        {
            av[i][2u] = "-O1";
        }
        av[i][k - 3u] = opt_enc_test_c;
        av[i][k - 1u] = i == 9u ? (char*)cfg->wf_opt_enc_test_bin : (char*)cfg->wf_opt_enc_test_san_bin;
    }

    // The object checker (#5837), as wf_opt_corpus_test.
    k = 0u;
    while (av[15][k] != NULL)
    {
        av[17][k] = av[15][k];
        k += 1u;
    }
    av[17][k] = NULL;
    av[17][k - 3u] = objcheck_c;
    av[17][k - 1u] = (char*)cfg->wf_objcheck_bin;

    // The C++ driver's object, as buster-cc's; the same driver as the ASan+UBSan one above; and its checker (#6135).
    char cxx_c[PATH_MAX];
    char cxx_check_c[PATH_MAX];
    char cxx_obj[PATH_MAX];
    snprintf(cxx_c, sizeof(cxx_c), "%.3000s/src/buster/app/cxx.c", cfg->repo);
    snprintf(cxx_check_c, sizeof(cxx_check_c), "%.3000s/src/tests/compiler/cxx/check.c", cfg->repo);
    snprintf(cxx_obj, sizeof(cxx_obj), "%.3000s/wf_cxx.o", cfg->tmp_dir);
    k = 0u;
    av[18][k++] = (char*)cfg->clang_bin;
    k = wf_host_args(cfg, av[18], k);
    k = wf_flag_args(&cfg->cxx_flags.compile, av[18], k);
    av[18][k++] = src_inc;
    av[18][k++] = "-c";
    av[18][k++] = cxx_c;
    av[18][k++] = "-o";
    av[18][k++] = cxx_obj;
    av[18][k] = NULL;
    k = 0u;
    while (av[2][k] != NULL)
    {
        av[19][k] = av[2][k];
        k += 1u;
    }
    av[19][k] = NULL;
    av[19][k - 4u] = cxx_c;
    av[19][k - 2u] = (char*)cfg->wf_cxx_san_bin;
    k = 0u;
    av[20][k++] = (char*)cfg->clang_bin;
    av[20][k++] = "-std=gnu17";
    av[20][k++] = "-O2";
    av[20][k++] = "-Wall";
    av[20][k++] = "-Wextra";
    av[20][k++] = "-Werror";
    av[20][k++] = src_inc;
    av[20][k++] = cxx_check_c;
    av[20][k++] = "-o";
    av[20][k++] = (char*)cfg->wf_cxx_check_bin;
    av[20][k] = NULL;
    // The checker of the machine code (#6249), as wf_objcheck.
    char equiv_c[PATH_MAX];
    snprintf(equiv_c, sizeof(equiv_c), "%.3000s/src/tests/compiler/equiv.c", cfg->repo);
    k = 0u;
    while (av[15][k] != NULL)
    {
        av[21][k] = av[15][k];
        k += 1u;
    }
    av[21][k - 3u] = equiv_c;
    av[21][k - 1u] = (char*)cfg->wf_equiv_bin;
    av[21][k] = "-lm";
    av[21][k + 1u] = NULL;
    // ASan+UBSan+LSan optimizing driver for arena-reuse and teardown checks (#6142), and for tables that grow.
    k = 0u;
    while (av[2][k] != NULL)
    {
        av[22][k] = av[2][k];
        k += 1u;
    }
    av[22][k] = "-DBUSTER_WF_OPT_SMALL_TABLES=1"; // each of the module's tables moves again and again (#6396)
    av[22][k + 1u] = NULL;
    av[22][k - 4u] = opt_cc_c;
    av[22][k - 2u] = (char*)cfg->wf_opt_san_bin;

    // The number gate's (#6274). The other driver takes its own flags and then two more: a long double of 64
    // bits as on macOS and Windows, which the engine may not use, and -O0, which builds in 5 s and not in 25 s.
    char number_c[PATH_MAX];
    snprintf(number_c, sizeof(number_c), "%.3000s/src/tests/compiler/number.c", cfg->repo);
    for (uint32_t i = BUSTER_WF_BUILD_NUMBER; i < BUSTER_WF_BUILD_NUMBER + 2u; i += 1u)
    {
        k = 0u;
        av[i][k++] = (char*)cfg->clang_bin;
        av[i][k++] = "-std=c17";
        av[i][k++] = "-O2";
        av[i][k++] = "-fno-strict-aliasing";
        av[i][k++] = "-fsigned-char";
        av[i][k++] = "-ffp-contract=off";
        av[i][k++] = "-Wall";
        av[i][k++] = "-Wextra";
        av[i][k++] = "-Werror";
        if (i == BUSTER_WF_BUILD_NUMBER + 1u)
        {
            av[i][k++] = "-fsanitize=undefined";
            av[i][k++] = "-fno-sanitize-recover=undefined";
        }
        av[i][k++] = src_inc;
        av[i][k++] = number_c;
        av[i][k++] = "-o";
        av[i][k++] = (char*)cfg->wf_number_test_bin[i - BUSTER_WF_BUILD_NUMBER];
        av[i][k++] = "-lm";
        av[i][k] = NULL;
    }
    for (uint32_t i = BUSTER_WF_BUILD_NUMBER + 2u; i < BUSTER_WF_BUILD_NUMBER + 4u; i += 1u)
    {
        k = 0u;
        av[i][k++] = (char*)cfg->clang_bin;
        k = wf_host_args(cfg, av[i], k);
        k = wf_flag_args(i == BUSTER_WF_BUILD_NUMBER + 2u ? &cfg->cc_flags.compile : &cfg->opt_flags.compile, av[i], k);
        av[i][k++] = "-mlong-double-64";
        av[i][k++] = "-O0";
        av[i][k++] = src_inc;
        av[i][k++] = "-c";
        av[i][k++] = i == BUSTER_WF_BUILD_NUMBER + 2u ? cc_c : opt_cc_c;
        av[i][k++] = "-o";
        av[i][k++] = (char*)cfg->wf_other_obj[i - BUSTER_WF_BUILD_NUMBER - 2u];
        av[i][k] = NULL;
    }
    // As buster-cc's and buster-opt's own objects above, but for the target.
    for (uint32_t which = 0u; which < 2u; which += 1u)
    {
        char** const row = av[BUSTER_WF_BUILD_VERSION + which];
        k = 0u;
        row[k++] = (char*)cfg->clang_bin;
        for (uint32_t i = 0u; i < cfg->other_flag_count; i += 1u)
        {
            row[k++] = cfg->other_flags[i];
        }
        k = wf_flag_args(which == 0u ? &cfg->cc_flags.compile : &cfg->opt_flags.compile, row, k);
        row[k++] = src_inc;
        row[k++] = "-c";
        row[k++] = which == 0u ? cc_c : opt_cc_c;
        row[k++] = "-o";
        row[k++] = (char*)cfg->wf_version_obj[which];
        row[k] = NULL;
    }

    // Persistent compilation daemon (buster-wfd) and thin client (buster-wfc), Release and ASan+UBSan+LSan (#7276 Phase 1).
    char wfd_c[PATH_MAX];
    char wfc_c[PATH_MAX];
    snprintf(wfd_c, sizeof(wfd_c), "%.3000s/src/buster/app/wfd.c", cfg->repo);
    snprintf(wfc_c, sizeof(wfc_c), "%.3000s/src/buster/app/wfc.c", cfg->repo);
    k = 0;
    av[BUSTER_WF_BUILD_DAEMON][k++] = (char*)cfg->clang_bin;
    k = wf_host_args(cfg, av[BUSTER_WF_BUILD_DAEMON], k);
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-O3";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-fno-strict-aliasing";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-fsigned-char";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-ffp-contract=off";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-Wall";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-Wextra";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-Werror";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-fno-pie";
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-DBUSTER_WF_DAEMON=1";
    av[BUSTER_WF_BUILD_DAEMON][k++] = src_inc;
    av[BUSTER_WF_BUILD_DAEMON][k++] = wfd_c;
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-o";
    av[BUSTER_WF_BUILD_DAEMON][k++] = (char*)cfg->wf_wfd_bin;
    av[BUSTER_WF_BUILD_DAEMON][k++] = "-no-pie";
    av[BUSTER_WF_BUILD_DAEMON][k] = NULL;

    k = 0;
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = (char*)cfg->clang_bin;
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-Os";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-ffreestanding";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-fno-stack-protector";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-fno-asynchronous-unwind-tables";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-Wall";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-Wextra";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-Werror";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-nostdlib";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-static";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-Wl,--build-id=none";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = src_inc;
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = wfc_c;
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = "-o";
    av[BUSTER_WF_BUILD_DAEMON + 1][k++] = (char*)cfg->wf_wfc_bin;
    av[BUSTER_WF_BUILD_DAEMON + 1][k] = NULL;

    k = 0;
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = (char*)cfg->clang_bin;
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-O0";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-g";
    k = wf_host_args(cfg, av[BUSTER_WF_BUILD_DAEMON + 2], k);
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-fno-strict-aliasing";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-fsigned-char";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-ffp-contract=off";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-fsanitize=address,undefined";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-fno-omit-frame-pointer";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-Wall";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-Wextra";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-Werror";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-DBUSTER_WF_DAEMON=1";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = src_inc;
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = wfd_c;
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = "-o";
    av[BUSTER_WF_BUILD_DAEMON + 2][k++] = (char*)cfg->wf_wfd_san_bin;
    av[BUSTER_WF_BUILD_DAEMON + 2][k] = NULL;

    k = 0;
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = (char*)cfg->clang_bin;
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-O0";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-g";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-DBUSTER_WF_CLIENT_LIBC=1";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-fsanitize=address,undefined";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-fno-omit-frame-pointer";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-Wall";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-Wextra";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-Werror";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = src_inc;
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = wfc_c;
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = "-o";
    av[BUSTER_WF_BUILD_DAEMON + 3][k++] = (char*)cfg->wf_wfc_san_bin;
    av[BUSTER_WF_BUILD_DAEMON + 3][k] = NULL;

    // Build what the selected gates use (#5966). calls and self share the two static C drivers on w3.
    // The comparison on w1 needs both of them too.
    bool alone = false;
    bool want[BUSTER_WF_BUILD_COUNT];
    for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
    {
        want[i] = wf_build_wanted(cfg, i, &alone);
    }
    char log[BUSTER_WF_BUILD_COUNT][PATH_MAX + 32];
    pid_t pid[BUSTER_WF_BUILD_COUNT];
    struct sigaction on_child = { 0 };
    on_child.sa_handler = wf_build_ended;
    on_child.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    (void)sigaction(SIGCHLD, &on_child, NULL);
    result = wf_build_times_check(cfg);
    for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
    {
        snprintf(log[i], sizeof(log[i]), "%s/%s", cfg->tmp_dir, wf_build_logs[i]);
        wf_build_times[i].start = wf_now_sec();
        pid[i] = want[i] ? wf_spawn_proc(av[i], cfg->repo, NULL, log[i], log[i], NULL, 0u, 600u) : -1;
        wf_build_publish(i, pid[i]);
        if (want[i] && pid[i] < 0)
        {
            // Nothing is pending then, so no gate would wait for it.
            fprintf(stderr, "[build] FAIL: %s build could not start\n", wf_build_names[i]);
            result = false;
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
    {
        if (!want[i])
        {
            // Not built.
        }
        else if (i > 1u && i != 6u && i != 18u)
        {
            // The gate that uses it waits for it.
            wf_build_pending[i] = pid[i];
            if (alone && !wf_build_wait(cfg, i))
            {
                result = false;
            }
        }
        else if (pid[i] >= 0 && wf_build_reap(i, pid[i]) != 0)
        {
            fprintf(stderr, "[build] FAIL: %s build failed:\n", wf_build_names[i]);
            wf_print_file_tail(log[i], 4096u);
            result = false;
        }
    }
    if (want[13] && !wf_b2_checker_alone(cfg))
    {
        result = false;
    }
    char* cc_link[8u + BUSTER_WF_DRIVER_FLAGS_MAX] = { (char*)cfg->clang_bin, cc_obj, "-o", (char*)cfg->wf_cc_bin };
    cc_link[wf_flag_args(&cfg->cc_flags.link, cc_link, 4u)] = NULL;
    char* opt_link[8u + BUSTER_WF_DRIVER_FLAGS_MAX] = { (char*)cfg->clang_bin, opt_cc_obj, "-o", (char*)cfg->wf_opt_cc_bin };
    opt_link[wf_flag_args(&cfg->opt_flags.link, opt_link, 4u)] = NULL;
    char* cxx_link[8u + BUSTER_WF_DRIVER_FLAGS_MAX] = { (char*)cfg->clang_bin, cxx_obj, "-o", (char*)cfg->wf_cxx_bin };
    cxx_link[wf_flag_args(&cfg->cxx_flags.link, cxx_link, 4u)] = NULL;
    result = result && (!want[1] || wf_static_driver(cfg, "buster-cc", "wf_cc", cc_obj, cc_link, cfg->wf_cc_bin, log[1]));
    result = result && (!want[6] || wf_static_driver(cfg, "buster-opt", "wf_opt_cc", opt_cc_obj, opt_link, cfg->wf_opt_cc_bin, log[6])); // #5522 Opt-1.1
    result = result && (!want[6] || wf_b1_hot_code(cfg, opt_cc_obj, log[6]));
    result = result && (!want[18] || wf_static_driver(cfg, "buster-cxx", "wf_cxx", cxx_obj, cxx_link, cfg->wf_cxx_bin, log[18]));
    return result;
}

// ---------------------------------------------------------------------------
// Gate 2: Self-tests (--test: oracle + >65,536 FP / >131,072 data relocs + __LINE__ tile straddle)
// ---------------------------------------------------------------------------
// Whether the file holds `text` with its terminating NUL right after a NUL: a symbol name in an object's string table.
static bool wf_file_has_symbol_name(const char* path, const char* text)
{
    bool found = false;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        static char buf[1u << 20];
        const size_t n = fread(buf, 1u, sizeof(buf), fp);
        const size_t tl = strlen(text) + 1u;
        for (size_t i = 1u; i + tl <= n && !found; i += 1u)
        {
            found = buf[i - 1u] == '\0' && memcmp(buf + i, text, tl) == 0;
        }
        fclose(fp);
    }
    return found;
}

typedef struct WfIncludeCase WfIncludeCase;
struct WfIncludeCase
{
    const char* src;
    const char* dir_a;
    const char* dir_b;
    const char* error;
    const char* symbol;
    const char* absent_symbol;
    bool vs_clang; // clang must fail too, or compile and define the symbol
};

// An active #include or #include_next that finds no header exits nonzero, names the header and leaves no object at
// -o; a stale object there is removed or left untouched. Includes that resolve, __has_include and skipped groups
// compile as before (#5316, src/samples/compiler/include). An operand that is not a header name fails as under clang,
// and computed includes that name one still compile (#5347).
static bool wf_gate_self_include(const WfGateCfg* cfg)
{
    static const WfIncludeCase cases[] = {
        { "missing_angled.c", NULL, NULL, "'missing.h' file not found", NULL, NULL, false },
        { "missing_quoted.c", NULL, NULL, "'missing.h' file not found", NULL, NULL, false },
        { "config.c", NULL, NULL, "'config.h' file not found", NULL, NULL, false },
        { "config.c", "gen", NULL, NULL, "fast_path", "slow_path", false },
        { "probe.c", NULL, NULL, "'nonexistent_xyz.h' file not found", NULL, NULL, false },
        { "next.c", "next_a", NULL, "'nx.h' file not found", NULL, NULL, false },
        { "next.c", "next_a", "next_b", NULL, "second_nx", NULL, false },
        { "has_include.c", NULL, NULL, NULL, "no_header", "have_header", false },
        { "skipped.c", NULL, NULL, NULL, "skipped_ok", NULL, false },
        { "found.c", NULL, NULL, NULL, "found_ok", NULL, false },
        { "operand_none.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_next_none.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_quoted_empty.c", NULL, NULL, "empty filename", NULL, NULL, true },
        { "operand_angled_empty.c", NULL, NULL, "empty filename", NULL, NULL, true },
        { "operand_bare.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_quote_open.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_angle_open.c", ".", NULL, "expected '>'", NULL, NULL, true },
        { "operand_macro_nothing.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_macro_undefined.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_macro_number.c", NULL, NULL, "expected \"FILENAME\" or <FILENAME>", NULL, NULL, true },
        { "operand_macro_quoted_empty.c", NULL, NULL, "empty filename", NULL, NULL, true },
        { "operand_macro_angled_empty.c", NULL, NULL, "empty filename", NULL, NULL, true },
        { "operand_macro_angle_open.c", ".", NULL, "expected '>'", NULL, NULL, true },
        { "operand_skipped.c", NULL, NULL, NULL, "operand_skipped_ok", NULL, true },
        { "computed.c", ".", NULL, NULL, "second_nx", NULL, true },
    };
    const uint32_t case_count = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
    char dir[PATH_MAX];
    char obj[PATH_MAX];
    char log[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/src/samples/compiler/include", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/self-include.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/self-include.log", cfg->tmp_dir);
    bool ok = true;
    for (uint32_t ci = 0u; ci < case_count + 1u && ok; ci += 1u)
    {
        // The last pass repeats the first case over a stale object.
        const bool stale = ci == case_count;
        const WfIncludeCase* const c = &cases[stale ? 0u : ci];
        char src[PATH_MAX];
        char inc_a[PATH_MAX + 2];
        char inc_b[PATH_MAX + 2];
        snprintf(src, sizeof(src), "%s/%s", dir, c->src);
        snprintf(inc_a, sizeof(inc_a), "-I%s/%s", dir, c->dir_a != NULL ? c->dir_a : "");
        snprintf(inc_b, sizeof(inc_b), "-I%s/%s", dir, c->dir_b != NULL ? c->dir_b : "");
        char* argv[10];
        uint32_t k = 0u;
        argv[k++] = (char*)cfg->wf_cc_bin;
        argv[k++] = "-c";
        argv[k++] = src;
        argv[k++] = "-o";
        argv[k++] = obj;
        if (c->dir_a != NULL)
        {
            argv[k++] = inc_a;
        }
        if (c->dir_b != NULL)
        {
            argv[k++] = inc_b;
        }
        argv[k] = NULL;
        (void)unlink(obj);
        if (stale)
        {
            ok = wf_write_text(obj, "stale");
        }
        const int rc = ok ? wf_run_proc(argv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) : -1;
        if (c->error != NULL)
        {
            char text[4096];
            size_t n = 0u;
            FILE* const fp = fopen(log, "rb");
            if (fp != NULL)
            {
                n = fread(text, 1u, sizeof(text) - 1u, fp);
                fclose(fp);
            }
            text[n] = '\0';
            const char* const want = c->error;
            const bool named = strstr(text, want) != NULL;
            char left[8] = { 0 };
            FILE* const op = fopen(obj, "rb");
            if (op != NULL)
            {
                (void)fread(left, 1u, sizeof(left) - 1u, op);
                fclose(op);
            }
            const bool no_object = !wf_path_exists(obj) || (stale && strcmp(left, "stale") == 0);
            ok = ok && rc > 0 && named && no_object;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s%s: exit %d, %s, %s (want nonzero, \"%s\", no object)\n",
                        c->src, stale ? " over a stale object" : "", rc, named ? "named" : "not named",
                        wf_path_exists(obj) ? "object present" : "no object", want);
                wf_print_file_tail(log, 4096u);
            }
        }
        else
        {
            const bool has = wf_file_has_symbol_name(obj, c->symbol);
            const bool clean = c->absent_symbol == NULL || !wf_file_has_symbol_name(obj, c->absent_symbol);
            ok = rc == 0 && has && clean;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s %s: exit %d, %s %s, %s\n", c->src, c->dir_b != NULL ? c->dir_b : (c->dir_a != NULL ? c->dir_a : ""),
                        rc, c->symbol, has ? "defined" : "missing", clean ? "clean" : "the other branch is defined too");
                wf_print_file_tail(log, 4096u);
            }
        }
        if (ok && c->vs_clang && !stale)
        {
            // The same unit under clang: it fails where buster-cc must, and defines the symbol where it compiles.
            argv[0] = (char*)cfg->clang_bin;
            argv[2] = "-std=c17";
            argv[k++] = src;
            argv[k] = NULL;
            (void)unlink(obj);
            const int crc = wf_run_proc(argv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
            ok = c->error != NULL ? crc != 0 : (crc == 0 && wf_file_has_symbol_name(obj, c->symbol));
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s: clang exit %d, where buster-cc %s\n", c->src, crc, c->error != NULL ? "fails" : "compiles");
                wf_print_file_tail(log, 4096u);
            }
        }
    }
    (void)unlink(obj);
    return ok;
}

// End-to-end Option-A dispatch (buster-cc --wf-opt -> sibling buster-opt) & Fallback Compatibility Contract (#5522).
static bool wf_gate_self_opt(const WfGateCfg* cfg)
{
    char src[PATH_MAX];
    char obj[PATH_MAX];
    char dash_obj[PATH_MAX];
    char exe[PATH_MAX];
    char builtin_src[PATH_MAX];
    char builtin_obj[PATH_MAX];
    char manifest[PATH_MAX];
    char at_manifest[PATH_MAX + 2];
    char log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/self_opt_probe.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/self_opt_probe.o", cfg->tmp_dir);
    snprintf(dash_obj, sizeof(dash_obj), "%s/--wf-opt", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/self_opt_probe", cfg->tmp_dir);
    snprintf(builtin_src, sizeof(builtin_src), "%s/self_opt_builtin_probe.c", cfg->tmp_dir);
    snprintf(builtin_obj, sizeof(builtin_obj), "%s/self_opt_builtin_probe.o", cfg->tmp_dir);
    snprintf(manifest, sizeof(manifest), "%s/self_opt_manifest.txt", cfg->tmp_dir);
    snprintf(at_manifest, sizeof(at_manifest), "@%s", manifest);
    snprintf(log, sizeof(log), "%s/self_opt_probe.log", cfg->tmp_dir);
    bool ok = wf_write_text(src,
                            "int wf_opt_probe_fn(int x) { return x + 7; }\n"
                            "int main(void) { return wf_opt_probe_fn(35) == 42 ? 0 : 1; }\n");
    if (ok)
    {
        (void)unlink(obj);
        char* av_ok[] = { (char*)cfg->wf_cc_bin, "--wf-opt", "-O2", "-c", src, "-o", obj, NULL };
        const int rc = wf_run_proc(av_ok, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        if (rc != 0 || !wf_file_has_symbol_name(obj, "wf_opt_probe_fn"))
        {
            fprintf(stderr, "[self] FAIL: buster-cc --wf-opt -O2 dispatch failed (rc=%d):\n", rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    if (ok)
    {
        // First "--wf-opt" is -o's operand; second "--wf-opt" is the parsed opt-in flag.
        (void)unlink(dash_obj);
        char* av_dash[] = { (char*)cfg->wf_cc_bin, "-c", src, "-o", "--wf-opt", "--wf-opt", "-O2", NULL };
        const int rc = wf_run_proc(av_dash, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        if (rc != 0 || !wf_file_has_symbol_name(dash_obj, "wf_opt_probe_fn"))
        {
            fprintf(stderr, "[self] FAIL: buster-cc -c src -o --wf-opt --wf-opt -O2 dispatch failed (rc=%d):\n", rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    if (ok)
    {
        // #5567: a unit that compiles in fallback under -O2 -march=znver5 must also link and run.
        (void)unlink(obj);
        (void)unlink(exe);
        char* av_arch[] = {
            (char*)cfg->wf_cc_bin, "--wf-opt", "-O2", "-march=znver5", "-c", src, "-o", obj, NULL,
        };
        char* av_link[] = { (char*)cfg->clang_bin, obj, "-o", exe, NULL };
        char* av_run[] = { exe, NULL };
        const int rc_c = wf_run_proc(av_arch, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        if (rc_c != 0 || !wf_file_has_symbol_name(obj, "wf_opt_probe_fn"))
        {
            fprintf(stderr, "[self] FAIL: buster-cc --wf-opt -O2 -march=znver5 fallback compile failed (rc=%d):\n", rc_c);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else if (wf_run_proc(av_link, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 ||
                 wf_run_proc(av_run, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            fprintf(stderr, "[self] FAIL: buster-cc --wf-opt -O2 -march=znver5 fallback link/run failed:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    static const char* const neg_flags[4] = {
        "-fPIC", "-g", "-ffast-math", "-ffp-contract=fast",
    };
    for (uint32_t i = 0u; i < 4u && ok; i += 1u)
    {
        (void)unlink(obj);
        char* av_neg[] = { (char*)cfg->wf_cc_bin, "--wf-opt", "-O2", (char*)neg_flags[i], "-c", src, "-o", obj, NULL };
        const int rc = wf_run_proc(av_neg, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        if (rc == 0 || wf_path_exists(obj))
        {
            fprintf(stderr, "[self] FAIL: buster-cc --wf-opt -O2 %s must refuse fallback and leave no object (rc=%d)\n",
                    neg_flags[i], rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    if (ok)
    {
        // #5567: an unknown __builtin_* under -O2/-march must fail with a diagnostic naming it and leave no object.
        ok = wf_write_text(builtin_src, "int wf_opt_builtin_probe(int x) { return __builtin_popcountg(x); }\n");
    }
    if (ok)
    {
        (void)unlink(builtin_obj);
        char* av_builtin[] = {
            (char*)cfg->wf_cc_bin, "--wf-opt", "-O2", "-march=znver5", "-c", builtin_src, "-o", builtin_obj, NULL,
        };
        const int rc = wf_run_proc(av_builtin, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        char btext[2048];
        size_t bn = 0u;
        FILE* const bfp = fopen(log, "rb");
        if (bfp != NULL)
        {
            bn = fread(btext, 1u, sizeof(btext) - 1u, bfp);
            fclose(bfp);
        }
        btext[bn] = '\0';
        if (rc == 0 || wf_path_exists(builtin_obj) || strstr(btext, "__builtin_popcountg") == NULL ||
            strstr(btext, "unknown builtin") == NULL)
        {
            fprintf(stderr, "[self] FAIL: buster-cc --wf-opt -O2 -march=znver5 must refuse an unknown __builtin_* (rc=%d):\n", rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    if (ok)
    {
        char mtxt[PATH_MAX * 2 + 128];
        snprintf(mtxt, sizeof(mtxt), "#buster-wf-manifest-v1\njob j1\nsrc %s\nobj %s\ndep \ntarget \n", src, obj);
        ok = wf_write_text(manifest, mtxt);
    }
    for (uint32_t mi = 0u; mi < 3u && ok; mi += 1u)
    {
        (void)unlink(obj);
        char* av_m[7];
        uint32_t k = 0u;
        if (mi == 0u)
        {
            av_m[k++] = (char*)cfg->wf_cc_bin;
            av_m[k++] = "--wf-opt";
            av_m[k++] = "-O2";
            av_m[k++] = at_manifest;
        }
        else if (mi == 1u)
        {
            av_m[k++] = (char*)cfg->wf_cc_bin;
            av_m[k++] = "--wf-opt";
            av_m[k++] = "-O2";
            av_m[k++] = "--manifest";
            av_m[k++] = manifest;
        }
        else
        {
            av_m[k++] = (char*)cfg->wf_opt_cc_bin;
            av_m[k++] = "-O0";
            av_m[k++] = at_manifest;
        }
        av_m[k] = NULL;
        const int rc = wf_run_proc(av_m, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        char text[2048];
        size_t n = 0u;
        FILE* const fp = fopen(log, "rb");
        if (fp != NULL)
        {
            n = fread(text, 1u, sizeof(text) - 1u, fp);
            fclose(fp);
        }
        text[n] = '\0';
        if (rc == 0 || wf_path_exists(obj) || strstr(text, "batch manifest mode is not supported yet") == NULL)
        {
            fprintf(stderr, "[self] FAIL: buster-opt manifest case %u must exit nonzero with diagnostic (rc=%d):\n", mi, rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    (void)unlink(src);
    (void)unlink(obj);
    (void)unlink(dash_obj);
    (void)unlink(exe);
    (void)unlink(builtin_src);
    (void)unlink(builtin_obj);
    (void)unlink(manifest);
    return ok;
}

#include "gates_fixtures.c"
#include "gates_opt.c"
#include "gates_spmd.c"

// Old-style definitions' promoted float parameters on the optimizing driver's paths (#5882), folded NaNs (#6266), folded complex values and floating
// literals (#6274), the arithmetic of constants (#6202), the values of assignments and unary operators (#5853), and the alignments that declarations
// ask for (#6063, #6176). The value fixtures run buster-cc
// alone, so each unit here is built by buster-opt --wf-opt at -O0 and at -O2 too: every pairing of its
// objects with clang's, linked with clang's harness, must print what clang's objects print.
static bool wf_gate_self_opt_values(const WfGateCfg* cfg)
{
    static const char* const levels[2] = { "-O0", "-O2" };
    static const struct
    {
        const char* harness;
        const char* units[2];
        uint32_t unit_count;
    } sets[] = {
        { "kr_call_main", { "kr_call", NULL }, 1u },
        { "kr_declarator_main", { "kr_declarator_callee", "kr_declarator_caller" }, 2u },
        { "unity_main", { "unity", NULL }, 1u },
        { "nan_fold_main", { "nan_fold", NULL }, 1u },
        { "const_arith_main", { "const_arith", NULL }, 1u },
        { "value_type_main", { "value_type", NULL }, 1u },
        { "complex_fold_main", { "complex_fold", NULL }, 1u },
        { "float_once_main", { "float_once", NULL }, 1u },
        { "one_reader_main", { "one_reader", NULL }, 1u },
        { "own_align_main", { "own_align", NULL }, 1u },
        { "attr_place_main", { "attr_place", NULL }, 1u },
    };
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/self_opt_values.log", cfg->tmp_dir);
    bool ok = true;
    for (uint32_t si = 0u; si < sizeof(sets) / sizeof(sets[0]); si += 1u)
    {
        // Objects of column 0 are clang's; column 1 + level holds buster-opt's.
        char src[PATH_MAX];
        char main_obj[PATH_MAX];
        char obj[2][3][PATH_MAX];
        char exe[PATH_MAX];
        char ref[PATH_MAX];
        char out[PATH_MAX];
        const uint32_t unit_count = sets[si].unit_count;
        snprintf(src, sizeof(src), "%s/src/samples/compiler/values/%s.c", cfg->repo, sets[si].harness);
        snprintf(main_obj, sizeof(main_obj), "%s/self_opt_%s.o", cfg->tmp_dir, sets[si].harness);
        snprintf(exe, sizeof(exe), "%s/self_opt_%s", cfg->tmp_dir, sets[si].harness);
        snprintf(ref, sizeof(ref), "%s/self_opt_%s.ref", cfg->tmp_dir, sets[si].harness);
        snprintf(out, sizeof(out), "%s/self_opt_%s.txt", cfg->tmp_dir, sets[si].harness);
        char* av_main[] = { (char*)cfg->clang_bin, "-std=c17", "-w", "-c", src, "-o", main_obj, NULL };
        bool built = wf_run_proc(av_main, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
        for (uint32_t ui = 0u; ui < unit_count && built; ui += 1u)
        {
            snprintf(src, sizeof(src), "%s/src/samples/compiler/values/%s.c", cfg->repo, sets[si].units[ui]);
            for (uint32_t col = 0u; col < 3u && built; col += 1u)
            {
                snprintf(obj[ui][col], sizeof(obj[ui][col]), "%s/self_opt_%s_%u.o", cfg->tmp_dir, sets[si].units[ui], col);
                char* av_clang[] = { (char*)cfg->clang_bin, "-std=c17", "-w", "-c", src, "-o", obj[ui][col], NULL };
                char* av_opt[] = {
                    (char*)cfg->wf_opt_cc_bin, "--wf-opt", (char*)levels[col == 2u], "-std=c17", "-w", "-c", src, "-o", obj[ui][col], NULL,
                };
                built = wf_run_proc(col == 0u ? av_clang : av_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
            }
        }
        if (!built)
        {
            fprintf(stderr, "[self] FAIL: %s: a clang or buster-opt --wf-opt build failed:\n", sets[si].harness);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        // A pairing's bit ui says whether unit ui is buster-opt's; pairing 0, all clang's, gives the reference.
        bool ref_ok = built;
        for (uint32_t level = 0u; level < 2u && ref_ok; level += 1u)
        {
            for (uint32_t pairing = level == 0u ? 0u : 1u; pairing < (1u << unit_count) && ref_ok; pairing += 1u)
            {
                char* av_link[8];
                uint32_t k = 0u;
                av_link[k++] = (char*)cfg->clang_bin;
                av_link[k++] = main_obj;
                for (uint32_t ui = 0u; ui < unit_count; ui += 1u)
                {
                    av_link[k++] = obj[ui][((pairing >> ui) & 1u) != 0u ? 1u + level : 0u];
                }
                av_link[k++] = "-o";
                av_link[k++] = exe;
                av_link[k] = NULL;
                char* av_run[] = { exe, NULL };
                char* const txt = pairing == 0u ? ref : out;
                const bool ran = wf_run_proc(av_link, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                                 wf_run_proc(av_run, cfg->tmp_dir, NULL, txt, log, NULL, 0u, 30u) == 0;
                if (pairing == 0u)
                {
                    ref_ok = ran;
                }
                if (!ran)
                {
                    fprintf(stderr, "[self] FAIL: %s with buster-opt --wf-opt %s units (mask %u) does not link or run:\n",
                            sets[si].harness, levels[level], pairing);
                    wf_print_file_tail(log, 2048u);
                    ok = false;
                }
                else if (pairing != 0u && !wf_files_equal(ref, out))
                {
                    fprintf(stderr, "[self] FAIL: %s with buster-opt --wf-opt %s units (mask %u) differs from clang; clang printed:\n",
                            sets[si].harness, levels[level], pairing);
                    wf_print_file_tail(ref, 2048u);
                    fprintf(stderr, "buster-opt printed:\n");
                    wf_print_file_tail(out, 2048u);
                    ok = false;
                }
            }
        }
    }
    return ok;
}

static bool wf_b2_check_wfmop_hdr(const char* path, uint32_t want_funcs)
{
    bool ok = false;
    uint32_t hdr[10];
    size_t hlen = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        hlen = fread(hdr, 1u, sizeof(hdr), fp);
        fclose(fp);
    }
    if (hlen == sizeof(hdr) && memcmp(hdr, "WFMOMOP1", 8u) == 0 && hdr[2] == 2u && hdr[4] == want_funcs &&
        hdr[7] > 0u && hdr[8] > 0u)
    {
        ok = true;
    }
    return ok;
}

// T3.1 (#4969): the early-exit scan recognizer's verdict and predicate form for every loop of its fixture.
static bool wf_gate_opt_t3(const WfGateCfg* cfg)
{
    char src[PATH_MAX];
    char log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/t3/scans.c", cfg->repo);
    snprintf(log, sizeof(log), "%s/self_opt_t3.log", cfg->tmp_dir);
    char* av[] = { (char*)cfg->wf_opt_b1_test_bin, "--file", src, "--t3-expect", NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[opt] FAIL: wf_opt_b1_test --t3-expect on src/samples/compiler/opt/t3/scans.c:\n");
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// B2's checker rejects every seeded fault (#5834) in one IR dump: BIN is the test, plain or sanitized, and ALL asks for a
// site of every class, as only src/samples/compiler/opt/b2/faults.c promises. The report goes to LOG.
static pid_t wf_b2_faults_start(const WfGateCfg* cfg, const char* bin, const char* wfir, bool all, const char* log, const char* const* env, uint32_t env_count)
{
    char* av[] = { (char*)bin, "--dump", (char*)wfir, all ? "--every-fault" : "--faults", NULL };
    return wf_spawn_proc(av, cfg->tmp_dir, NULL, log, log, env, env_count, 120u);
}

static bool wf_b2_faults_wait(pid_t pid, const char* gate, const char* what, const char* log)
{
    const bool ok = wf_wait_proc(pid) == 0;
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: a seeded fault in B2's output for %s passes --verify, or has no site (#5834):\n", gate, what);
        wf_print_file_tail(log, 8192u);
    }
    return ok;
}

// B1's dump of src/samples/compiler/opt/b2/faults.c, which has every operation shape a fault class needs, into WFIR.
static bool wf_b2_faults_dump(const WfGateCfg* cfg, const char* gate, const char* wfir, const char* log)
{
    char src[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/b2/faults.c", cfg->repo);
    char* av[] = { (char*)cfg->wf_opt_b1_test_bin, "--file", src, "--dump-bin", (char*)wfir, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: wf_opt_b1_test on src/samples/compiler/opt/b2/faults.c:\n", gate);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

static bool wf_gate_opt_b2_faults(const WfGateCfg* cfg)
{
    char wfir[PATH_MAX], log[PATH_MAX];
    snprintf(wfir, sizeof(wfir), "%s/self_b2_faults.wfir", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/self_b2_faults.log", cfg->tmp_dir);
    bool ok = wf_b2_faults_dump(cfg, "opt", wfir, log);
    if (ok)
    {
        const pid_t pid = wf_b2_faults_start(cfg, cfg->wf_opt_b2_test_bin, wfir, true, log, NULL, 0u);
        ok = wf_b2_faults_wait(pid, "opt", "src/samples/compiler/opt/b2/faults.c", log);
    }
    return ok;
}

static bool wf_gate_opt_b2(const WfGateCfg* cfg)
{
    bool ok = true;
    char src[PATH_MAX], wfir[PATH_MAX], log[PATH_MAX];
    char mop_nv[PATH_MAX], mop_v[PATH_MAX], mop_one_nv[PATH_MAX], mop_one_v[PATH_MAX], mop_bad[PATH_MAX];
    snprintf(src, sizeof(src), "%s/self_opt_b2_cli.c", cfg->tmp_dir);
    snprintf(wfir, sizeof(wfir), "%s/self_opt_b2_cli.wfir", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/self_opt_b2_cli.log", cfg->tmp_dir);
    snprintf(mop_nv, sizeof(mop_nv), "%s/self_opt_b2_nv.wfmop", cfg->tmp_dir);
    snprintf(mop_v, sizeof(mop_v), "%s/self_opt_b2_v.wfmop", cfg->tmp_dir);
    snprintf(mop_one_nv, sizeof(mop_one_nv), "%s/self_opt_b2_one_nv.wfmop", cfg->tmp_dir);
    snprintf(mop_one_v, sizeof(mop_one_v), "%s/self_opt_b2_one_v.wfmop", cfg->tmp_dir);
    snprintf(mop_bad, sizeof(mop_bad), "%s/self_opt_b2_bad.wfmop", cfg->tmp_dir);

    if (!wf_write_text(src, "int b2_add(int a, int b) { return a + b; }\nint b2_sub(int a, int b) { return a - b; }\n"))
    {
        fprintf(stderr, "[opt] FAIL: cannot write %s\n", src);
        ok = false;
    }
    if (ok)
    {
        char* av_b1[] = { (char*)cfg->wf_opt_b1_test_bin, "--file", src, "--dump-bin", wfir, NULL };
        if (wf_run_proc(av_b1, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 || !wf_path_exists(wfir))
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b1_test failed to dump self_opt_b2_cli.wfir:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }

    // Incompatible --dump-mop flag combinations and unmatched --only-fn must fail nonzero with no file written.
    static const struct
    {
        const char* label;
        const char* expect_diag;
        const char* a0;
        const char* a1;
        const char* a2;
    } neg_cases[9] = {
        { "--load-only", "--dump-mop", "--load-only", NULL, NULL },
        { "--kernel live", "--dump-mop", "--kernel", "live", NULL },
        { "--kernel match", "--dump-mop", "--kernel", "match", NULL },
        { "--kernel live --verify", "--dump-mop", "--kernel", "live", "--verify" },
        { "--kernel match --verify", "--dump-mop", "--kernel", "match", "--verify" },
        { "--iters 2", "--dump-mop", "--iters", "2", NULL },
        { "--verify --iters 2", "--dump-mop", "--iters", "2", "--verify" },
        { "--only-fn missing", "--only-fn", "--only-fn", "b2_missing", NULL },
        { "--only-fn missing --verify", "--only-fn", "--only-fn", "b2_missing", "--verify" },
    };
    for (uint32_t ci = 0u; ok && ci < 9u; ci += 1u)
    {
        (void)unlink(mop_bad);
        char* av[12];
        uint32_t k = 0u;
        av[k++] = (char*)cfg->wf_opt_b2_test_bin;
        av[k++] = "--dump";
        av[k++] = wfir;
        av[k++] = (char*)neg_cases[ci].a0;
        if (neg_cases[ci].a1 != NULL)
        {
            av[k++] = (char*)neg_cases[ci].a1;
        }
        if (neg_cases[ci].a2 != NULL)
        {
            av[k++] = (char*)neg_cases[ci].a2;
        }
        av[k++] = "--dump-mop";
        av[k++] = mop_bad;
        av[k] = NULL;
        const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        char text[1024];
        size_t n = 0u;
        FILE* const fp = fopen(log, "rb");
        if (fp != NULL)
        {
            n = fread(text, 1u, sizeof(text) - 1u, fp);
            fclose(fp);
        }
        text[n] = '\0';
        if (rc == 0 || wf_path_exists(mop_bad) || strstr(text, neg_cases[ci].expect_diag) == NULL)
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --dump-mop with %s must exit nonzero with no file (rc=%d):\n",
                    neg_cases[ci].label, rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }

    // Valid full-module (2 fns) and named --only-fn (1 fn) exports must match between non-verifying and --verify paths.
    if (ok)
    {
        (void)unlink(mop_nv);
        (void)unlink(mop_v);
        (void)unlink(mop_one_nv);
        (void)unlink(mop_one_v);
        char* av_nv[] = { (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--dump-mop", mop_nv, "--quiet", NULL };
        char* av_v[] = { (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--verify", "--dump-mop", mop_v, "--quiet", NULL };
        char* av_one_nv[] = {
            (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--only-fn", "b2_add", "--dump-mop", mop_one_nv, "--quiet", NULL,
        };
        char* av_one_v[] = {
            (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--only-fn", "b2_add", "--verify", "--dump-mop", mop_one_v, "--quiet", NULL,
        };
        if (wf_run_proc(av_nv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 ||
            wf_run_proc(av_v, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test full-module --dump-mop export failed:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else if (!wf_b2_check_wfmop_hdr(mop_nv, 2u) || !wf_files_equal(mop_nv, mop_v))
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test full-module WFMOP1 bad header/func_count!=2 or nv!=verify\n");
            ok = false;
        }
        else if (wf_run_proc(av_one_nv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 ||
                 wf_run_proc(av_one_v, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --only-fn b2_add --dump-mop export failed:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else if (!wf_b2_check_wfmop_hdr(mop_one_nv, 1u) || !wf_files_equal(mop_one_nv, mop_one_v))
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --only-fn WFMOP1 bad header/func_count!=1 or nv!=verify\n");
            ok = false;
        }
    }

    // Flush/close write failures (small <4 KiB payload buffered by fwrite, failing at fclose on /dev/full) must exit nonzero.
    if (ok)
    {
        char* av_full_nv[] = { (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--dump-mop", "/dev/full", "--quiet", NULL };
        char* av_full_v[] = {
            (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--verify", "--dump-mop", "/dev/full", "--quiet", NULL,
        };
        for (uint32_t fi = 0u; ok && fi < 2u; fi += 1u)
        {
            const int rc = wf_run_proc(fi == 0u ? av_full_nv : av_full_v, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
            char text[1024];
            size_t n = 0u;
            FILE* const fp = fopen(log, "rb");
            if (fp != NULL)
            {
                n = fread(text, 1u, sizeof(text) - 1u, fp);
                fclose(fp);
            }
            text[n] = '\0';
            if (rc == 0 || strstr(text, "failed to write WFMOP1") == NULL)
            {
                fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --dump-mop /dev/full (mode=%u) must propagate fclose failure (rc=%d):\n",
                        fi, rc);
                wf_print_file_tail(log, 2048u);
                ok = false;
            }
        }
    }

    // Self-test covering t0 == t1 2-succ conditional PHI edge-ordinal preservation (ord01, ord10, 68-PHI wide) + WFMOP1.
    char mop_self[PATH_MAX];
    snprintf(mop_self, sizeof(mop_self), "%s/self_opt_b2_phi_edge.wfmop", cfg->tmp_dir);
    if (ok)
    {
        (void)unlink(mop_self);
        char* av_st[] = { (char*)cfg->wf_opt_b2_test_bin, "--self-test", "--dump-mop", mop_self, "--quiet", NULL };
        char* av_st_bad[] = { (char*)cfg->wf_opt_b2_test_bin, "--self-test", "--dump", wfir, "--quiet", NULL };
        if (wf_run_proc(av_st, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --self-test (t0==t1 PHI edge ordinals) failed:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else if (!wf_b2_check_wfmop_hdr(mop_self, 3u))
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --self-test WFMOP1 bad header or func_count!=3\n");
            ok = false;
        }
        else if (wf_run_proc(av_st_bad, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --self-test --dump must exit nonzero\n");
            ok = false;
        }
    }

    (void)unlink(src);
    (void)unlink(wfir);
    (void)unlink(mop_nv);
    (void)unlink(mop_v);
    (void)unlink(mop_one_nv);
    (void)unlink(mop_one_v);
    (void)unlink(mop_bad);
    (void)unlink(mop_self);
    return ok;
}

// #5488 regression: buffered TLS uses dedicated label_off marker slots reclaimed on drain and must not
// consume the 32,768 control-flow label budget, while control-flow label overflow must still be diagnosed.
// Records UNIT's -O0 machine ops (#5525) and encodes them again: the file must hold all that .text comes from.
static bool wf_gate_replay_mops(const WfGateCfg* cfg, const char* gate, const char* unit, char* const* flags, uint32_t flag_count, const char* object)
{
    char log[PATH_MAX], mops[PATH_MAX];
    snprintf(log, sizeof(log), "%s/%s_mops.log", cfg->tmp_dir, gate);
    snprintf(mops, sizeof(mops), "%s/%s.wfo0", cfg->tmp_dir, gate);
    char* av_dump[24];
    uint32_t k = 0u;
    av_dump[k++] = (char*)cfg->wf_bin;
    av_dump[k++] = "--dump-mops";
    av_dump[k++] = mops;
    for (uint32_t i = 0u; i < flag_count && k < 20u; i += 1u)
    {
        av_dump[k++] = flags[i];
    }
    av_dump[k++] = "-c";
    av_dump[k++] = (char*)unit;
    av_dump[k++] = "-o";
    av_dump[k++] = (char*)object;
    av_dump[k] = NULL;
    char* av_replay[] = { (char*)cfg->wf_bin, "--replay-mops", mops, NULL };
    const bool ok = wf_run_proc(av_dump, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0 &&
                    wf_run_proc(av_replay, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: buster-wf --dump-mops and --replay-mops of %s:\n", gate, unit);
        wf_print_file_tail(log, 4096u);
    }
    (void)unlink(mops);
    return ok;
}

// The encoder over the B2 stream of a dump of the binary IR, against LLVM (#5829).
static bool wf_gate_encode(const WfGateCfg* cfg, const char* gate, const char* wfir)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/%s_enc.log", cfg->tmp_dir, gate);
    char* av[] = { (char*)cfg->wf_opt_enc_test_bin, "--dump", (char*)wfir, "--check", "--clang", (char*)cfg->clang_bin, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: wf_opt_enc_test --check on %s:\n", gate, wfir);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// Runs wf_opt_corpus_test in MODE on one or two FILES (#5525): --decode an object, --compare two, --verify-enc a stream.
static bool wf_gate_corpus_check(const WfGateCfg* cfg, const char* gate, const char* mode, const char* file, const char* second)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/%s_corpus.log", cfg->tmp_dir, gate);
    char* av[] = { (char*)cfg->wf_opt_corpus_test_bin, "--clang", (char*)cfg->clang_bin, (char*)mode, (char*)file, (char*)second, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: wf_opt_corpus_test %s %s:\n", gate, mode, file);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

static bool wf_gate_self_tls_label_cap(const WfGateCfg* cfg)
{
    bool ok = true;
    char pos_c[PATH_MAX], pos_o[PATH_MAX], pos_exe[PATH_MAX], neg_c[PATH_MAX], neg_o[PATH_MAX], log[PATH_MAX];
    snprintf(pos_c, sizeof(pos_c), "%s/self_tls_lbl_pos.c", cfg->tmp_dir);
    snprintf(pos_o, sizeof(pos_o), "%s/self_tls_lbl_pos.o", cfg->tmp_dir);
    snprintf(pos_exe, sizeof(pos_exe), "%s/self_tls_lbl_pos", cfg->tmp_dir);
    snprintf(neg_c, sizeof(neg_c), "%s/self_tls_lbl_neg.c", cfg->tmp_dir);
    snprintf(neg_o, sizeof(neg_o), "%s/self_tls_lbl_neg.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/self_tls_lbl.log", cfg->tmp_dir);

    // 1. Positive: ~31,600 control-flow labels (15,800 ternary ops, 2 labels each, ~132K tokens < tile cap)
    //    + 2,000 TLS accesses (static + extern, crossing BUSTER_WF_MAX_RAW_RELOCS=512 three times) in one
    //    function: 31,600 + 2,000 = 33,600 > 32,768, so TLS must consume zero control-flow labels.
    FILE* fp = fopen(pos_c, "wb");
    if (fp == NULL)
    {
        fprintf(stderr, "[self] FAIL: cannot write %s\n", pos_c);
        ok = false;
    }
    else
    {
        fprintf(fp,
                "static _Thread_local int s_tls = 3;\n"
                "_Thread_local int e_tls = 5;\n"
                "int tls_lbl_stress(int x)\n{\n"
                "    int a = 0;\n");
        for (uint32_t i = 0u; i < 1000u; i += 1u)
        {
            fprintf(fp, "    a+=s_tls+e_tls;\n");
        }
        for (uint32_t i = 0u; i < 15800u; i += 1u)
        {
            fprintf(fp, "    a+=x?1:2;\n");
        }
        fprintf(fp,
                "    return a;\n"
                "}\n"
                "int main(void)\n{\n"
                "    const int r = tls_lbl_stress(1);\n"
                "    return r == (1000 * 8 + 15800) ? 0 : 1;\n"
                "}\n");
        if (fclose(fp) != 0)
        {
            fprintf(stderr, "[self] FAIL: failed closing %s\n", pos_c);
            ok = false;
        }
    }
    if (ok)
    {
        char* av_cc[] = { (char*)cfg->wf_cc_bin, "-c", "-w", pos_c, "-o", pos_o, NULL };
        char* av_ld[] = { (char*)cfg->clang_bin, pos_o, "-o", pos_exe, NULL };
        char* av_run[] = { pos_exe, NULL };
        if (wf_run_proc(av_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0)
        {
            fprintf(stderr, "[self] FAIL: #5488 TLS+label-capacity positive compile failed:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else if (wf_run_proc(av_ld, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0)
        {
            fprintf(stderr, "[self] FAIL: #5488 TLS+label-capacity positive link failed:\n");
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else if (wf_run_proc(av_run, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            fprintf(stderr, "[self] FAIL: #5488 TLS+label-capacity runtime checksum mismatch\n");
            ok = false;
        }
        else
        {
            // Its raw relocations are drained three times in a tile, which a replay must do too (#5525).
            char* const flags[] = { "-w" };
            ok = wf_gate_replay_mops(cfg, "self", pos_c, flags, 1u, pos_o);
        }
    }

    // 2. Negative: >32,768 control-flow labels (16,500 ternary ops = 33,000 labels) + TLS must still fail
    //    with "label capacity exceeded" rather than silently aliasing dedicated TLS marker slots.
    if (ok)
    {
        (void)unlink(neg_o);
        fp = fopen(neg_c, "wb");
        if (fp == NULL)
        {
            fprintf(stderr, "[self] FAIL: cannot write %s\n", neg_c);
            ok = false;
        }
        else
        {
            fprintf(fp,
                    "static _Thread_local int s_tls = 1;\n"
                    "int tls_lbl_ovf(int x)\n{\n"
                    "    int a = s_tls;\n");
            for (uint32_t i = 0u; i < 16500u; i += 1u)
            {
                fprintf(fp, "    a+=x?1:2;\n");
            }
            fprintf(fp, "    return a;\n}\n");
            if (fclose(fp) != 0)
            {
                ok = false;
            }
        }
    }
    if (ok)
    {
        char* av_neg[] = { (char*)cfg->wf_cc_bin, "-c", "-w", neg_c, "-o", neg_o, NULL };
        const int rc = wf_run_proc(av_neg, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u);
        char text[1024];
        size_t n = 0u;
        FILE* const lfp = fopen(log, "rb");
        if (lfp != NULL)
        {
            n = fread(text, 1u, sizeof(text) - 1u, lfp);
            fclose(lfp);
        }
        text[n] = '\0';
        if (rc == 0 || strstr(text, "label capacity exceeded") == NULL)
        {
            fprintf(stderr, "[self] FAIL: #5488 >32768 control-flow labels + TLS must fail with label capacity exceeded (rc=%d):\n", rc);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }

    (void)unlink(pos_c);
    (void)unlink(pos_o);
    (void)unlink(pos_exe);
    (void)unlink(neg_c);
    (void)unlink(neg_o);
    return ok;
}

// The process number in the file at PATH, or 0.
static int wf_read_pid(const char* path)
{
    int pid = 0;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        char line[32] = { 0 };
        // A whole line: its writer may not be done.
        if (fgets(line, sizeof(line), fp) != NULL && strchr(line, '\n') != NULL)
        {
            pid = atoi(line);
        }
        fclose(fp);
    }
    return pid;
}

// Whether process PID is gone, or dead and not reaped by this machine's init.
static bool wf_pid_ended(int pid)
{
    char path[64];
    char state = 'X';
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        (void)fscanf(fp, "%*d %*s %c", &state);
        fclose(fp);
    }
    return state == 'X' || state == 'Z';
}

// wf_gates --cancel-control DIR, which wf_gate_self_limit ends: a command whose child outlives it, the wait for them, and a
// temporary directory with a file in it, whose name DIR/own.path has.
static int wf_cancel_control(const char* dir)
{
    // A shell starts a background job with SIGINT ignored.
    (void)signal(SIGINT, SIG_DFL);
    (void)signal(SIGTERM, SIG_DFL);
    char own[PATH_MAX];
    snprintf(own, sizeof(own), "%.4000s/own_XXXXXX", dir);
    char* av[] = { "bash", "-c", "mkdir \"$1/inner\"; : > \"$1/inner/file\"; echo \"$1\" > own.path; sleep 60 & echo $! > limit.pid; wait", "bash", own, NULL };
    return wf_own_directory(own, true) ? wf_run_proc(av, dir, NULL, "/dev/null", "/dev/null", NULL, 0u, 60u) : 1;
}

// A command that reaches its time limit is known as such and leaves no child running, one that outlives it here; a SIGALRM of
// another kind is no time limit (#6245).
static bool wf_gate_self_limit(const WfGateCfg* cfg)
{
    static const struct
    {
        const char* script;
        uint32_t limit;
        WfProcAlarm alarm_kind;
    } cases[] = {
        { "sleep 60 & echo $! > limit.pid; wait", 1u, WF_ALARM_LIMIT },
        { "sleep 60 & echo $! > limit.pid; kill -ALRM $$", 60u, WF_ALARM_UNEXPECTED },
        { "sleep 60 & echo $! > limit.pid; kill -ALRM $$", 0u, WF_ALARM_UNEXPECTED },
        { "echo $$ > limit.pid; exit 142", 60u, WF_ALARM_NONE },
    };
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/limit.pid", cfg->tmp_dir);
    bool ok = true;
    // Two processes whose numbers share a slot, above any that Linux gives: each keeps its own limit.
    char* noted[] = { "noted", NULL };
    const pid_t first = (pid_t)(1u << 30);
    const pid_t second = first + (pid_t)BUSTER_WF_LIMIT_SLOTS;
    wf_limit_note(first, noted, 60u);
    wf_limit_note(second, noted, 30u);
    WfProcLimit* const a = wf_limit_find(first);
    WfProcLimit* const b = wf_limit_find(second);
    if (a == NULL || b == NULL || a->sec != 60u || b->sec != 30u)
    {
        fprintf(stderr, "[self] FAIL: a later process took the time limit of one that still runs\n");
        ok = false;
    }
    if (a != NULL && b != NULL)
    {
        // A third one takes the entry of the one that was waited for, past the one that still runs.
        const pid_t third = second + (pid_t)BUSTER_WF_LIMIT_SLOTS;
        b->reaped = true;
        wf_limit_note(third, noted, 10u);
        if (wf_limit_find(third) != b || wf_limit_find(first) != a || a->sec != 60u)
        {
            fprintf(stderr, "[self] FAIL: the entry of a process that was waited for isn't reused past one that still runs\n");
            ok = false;
        }
        a->reaped = true;
        b->reaped = true;
    }
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        char* av[] = { "bash", "-c", (char*)cases[i].script, NULL };
        (void)unlink(path);
        WfProcAlarm alarm_kind;
        const int rc = wf_wait_proc_end(wf_spawn_proc(av, cfg->tmp_dir, NULL, "/dev/null", "/dev/null", NULL, 0u, cases[i].limit), NULL, &alarm_kind);
        const int child = wf_read_pid(path);
        const bool started = child > 0;
        const bool ended = wf_pid_ended(child);
        if (rc != 128 + SIGALRM || alarm_kind != cases[i].alarm_kind || !started || !ended)
        {
            fprintf(stderr, "[self] FAIL: time limit control %u: exit %d, alarm %d (expected %d), child %d %s\n", i, rc, alarm_kind,
                    cases[i].alarm_kind, child, !started ? "not started" : ended ? "ended" : "still running");
            ok = false;
        }
    }
    // A wf_gates that a signal ends while its command waits for such a child: its own temporary directory goes too, and one that
    // an earlier run left beside it stays.
    char own[PATH_MAX] = "";
    char own_path[PATH_MAX];
    char kept[PATH_MAX];
    snprintf(own_path, sizeof(own_path), "%.4000s/own.path", cfg->tmp_dir);
    snprintf(kept, sizeof(kept), "%.4000s/own_kept", cfg->tmp_dir);
    ok = wf_mkdir_p(kept) && ok;
    static const int signals[] = { SIGINT, SIGTERM, SIGKILL };
    const struct timespec pause = { .tv_nsec = 10000000 };
    for (uint32_t i = 0u; i < sizeof(signals) / sizeof(signals[0]); i += 1u)
    {
        char* av[] = { "/proc/self/exe", "--cancel-control", (char*)cfg->tmp_dir, NULL };
        (void)unlink(path);
        const pid_t pid = wf_spawn_proc(av, cfg->tmp_dir, NULL, "/dev/null", "/dev/null", NULL, 0u, 60u);
        int child = 0;
        for (uint32_t t = 0u; t < 1000u && child <= 0; t += 1u)
        {
            child = wf_read_pid(path);
            (void)nanosleep(&pause, NULL);
        }
        FILE* const named = fopen(own_path, "rb");
        own[0] = '\0';
        if (named != NULL)
        {
            (void)!fgets(own, sizeof(own), named);
            own[strcspn(own, "\n")] = '\0';
            fclose(named);
        }
        const bool started = child > 0 && !wf_pid_ended(child) && own[0] != '\0' && wf_path_exists(own);
        if (pid > 0)
        {
            (void)kill(pid, signals[i]);
        }
        WfProcAlarm alarm_kind;
        const int rc = wf_wait_proc_end(pid, NULL, &alarm_kind);
        for (uint32_t t = 0u; t < 500u && (!wf_pid_ended(child) || wf_path_exists(own)); t += 1u)
        {
            (void)nanosleep(&pause, NULL);
        }
        (void)unlink(own_path);
        if (wf_path_exists(own) || !wf_path_exists(kept))
        {
            fprintf(stderr, "[self] FAIL: a wf_gates ended by signal %d %s\n", signals[i], wf_path_exists(kept) ? "leaves its temporary directory" : "removes another's directory");
            ok = false;
        }
        if (rc != 128 + signals[i] || alarm_kind != WF_ALARM_NONE || !started || !wf_pid_ended(child))
        {
            fprintf(stderr, "[self] FAIL: a wf_gates ended by signal %d: exit %d, its command's child %d %s\n", signals[i], rc, child, !started ? "not started" : wf_pid_ended(child) ? "ended" : "still running");
            ok = false;
        }
    }
    (void)unlink(path);
    return ok;
}

static bool wf_gate_self(const WfGateCfg* cfg)
{
    bool ok = cfg->ld_clang || wf_build_wait(cfg, 3u);
    // --test and the fixture suites (tests/compiler/gates_fixtures.c, #5992) are independent, each in a temporary directory
    // of its own, so they run at once and are reported in this order (#5466, #5572).
    static const struct
    {
        const char* suite;
        const char* log;
        uint32_t timeout;
        const char* pass;
    } steps[] = {
        { NULL, "self.log", 300u, NULL },
        { "batch", "self-batch.log", 120u, "--test, and batches (each unit as alone, with headers on demand and in full, in every order)" },
        { "values", "self-values.log", 300u, "value fixtures (literals, conditional arms, dense data and calls, 65 tile targets) PASS against clang" },
        { "cond", "self-cond.log", 120u, "conditional fixtures (unmatched, unterminated, repeated #else and active depth 63..65 across fast/slow push sites in both drivers, headers, batches) PASS against clang" },
        { "pragma", "self-pragma.log", 120u, "pragma fixtures (#pragma weak and GCC visibility against clang's symbols; redefine_extname and others refused)" },
        { "driver", "self-driver.log", 300u, "driver files (depfiles including in-place/link/interrupted across buster-cc, buster-wf and buster-opt -O2, manifest batches, ninja, GNU Make, byte order marks, line markers, #include_next, directories with a header's name, inputs from pipes in pieces, trigraphs) PASS against clang" },
        { "diag", "self-diag.log", 300u, "C17 diagnostic pairs c17-diag-01 (#5636: digests, checker self-test, clang and buster-cc 6/6 pairs at the manifest's lines), the pairs by clause of diag/clauses.txt (#5636) and required diagnostics (#5564: failed static assertions, undeclared names and members, misplaced break/continue/labels, duplicate cases, invalid directives, unclosed brackets, return values, refused with their message; valid controls compiled) and tokens no reader may step over (#5836) PASS" },
        { "attributes", "self-attributes.log", 120u, "attribute fixtures (#5572, #5855: weak, visibility, ifunc and object alias symbols and added sections against clang's; aligned functions (#5861) linked with GNU ld and buster-ld; ms_abi, unsupported modes and others refused) PASS" },
        { "outside", "self-outside.log", 120u, "addresses of functions and weak symbols from outside (#6106: from the global offset table as clang's, linked by GNU ld as a PIE, at a fixed address and statically)" },
        { "pptok", "self-pptok.log", 120u, "preprocessing tokens by macro place (#5895: 223 spellings in 45 places against clang's and gcc's frozen answers, known failures by issue) PASS" },
        { "options", "self-options.log", 300u, "driver options (rejected, ignored, include order, long definitions, outputs that are inputs, --wf-opt as an operand, --host-tier, -march's macros, --bench-front) PASS against clang" },
        { "sema", "self-sema.log", 300u, "types and constant expressions (#4961: forms by place against clang's and gcc's frozen answers, known failures by issue and slice) PASS" },
        { "errors", "self-errors.log", 300u, "errors from buster-opt -O2 as from buster-cc (#6089: every invalid unit of the other suites and of diag/errors.txt, 38 errors in functions that it refuses, with --opt-strict too) PASS" },
        { "names", "self-names.log", 120u, "names as they are where a function stands, from both drivers (#6172: later and hidden ones, known failures by issue) PASS against clang" },
        { "references", "self-references.log", 120u, "what makes each driver read a function that it holds back (#6089: 26 uses, known failures by issue) PASS" },
        { "target", "self-target.log", 180u, "the rules about types with Windows x64's constants (#6202) PASS against clang for that target" },
        { "tables", "self-tables.log", 120u, "units that fill the optimizer's tables (#6396: names, symbols, data and addresses, 65,535 functions, a preprocessed unit, no memory at all), all of it optimized or refused by both drivers, and lists of both (#6105, #6580, #6587)" },
        { NULL, "self-specs.log", 120u, "specifiers (#6202: every set of up to five keywords in 13 places against clang's frozen answers, in every order where it is valid) PASS at -O0" },
        { NULL, "self-specs-opt.log", 120u, "specifiers in the function bodies that buster-opt -O2 reads (#6202: every set of up to three keywords in 4 places) PASS" },
    };
    char specs[PATH_MAX];
    snprintf(specs, sizeof(specs), "%s/src/samples/compiler/specs/expected.tsv", cfg->repo);
    char log[BUSTER_WF_FX_COUNT(steps)][PATH_MAX];
    pid_t pid[BUSTER_WF_FX_COUNT(steps)];
    // The diagnostic pairs' report, a TSV of every run (#5636).
    char diag_report[PATH_MAX];
    snprintf(diag_report, sizeof(diag_report), "%s/self-diag.tsv", cfg->tmp_dir);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(steps); i += 1u)
    {
        snprintf(log[i], sizeof(log[i]), "%s/%s", cfg->tmp_dir, steps[i].log);
        if (steps[i].suite == NULL)
        {
            const bool driver = strcmp(steps[i].log, "self-specs-opt.log") == 0;
            char* const av[] = { (char*)cfg->wf_bin, i == 0u ? "--test" : driver ? "--specs-driver" : "--specs", i == 0u ? NULL : driver ? (char*)cfg->wf_opt_cc_bin : specs, driver ? specs : NULL, NULL };
            pid[i] = wf_spawn_proc(av, cfg->tmp_dir, NULL, log[i], log[i], NULL, 0u, steps[i].timeout);
        }
        else
        {
            const char* extra = NULL;
            if (strcmp(steps[i].suite, "diag") == 0)
            {
                extra = diag_report;
            }
            else if (strcmp(steps[i].suite, "batch") == 0 || strcmp(steps[i].suite, "options") == 0 || strcmp(steps[i].suite, "driver") == 0)
            {
                extra = cfg->wf_bin;
            }
            else if (strcmp(steps[i].suite, "attributes") == 0 && !cfg->ld_clang)
            {
                // The aligned functions are linked with buster-ld as well (#5861).
                extra = cfg->ld_bin;
            }
            else if (strcmp(steps[i].suite, "cond") == 0 || strcmp(steps[i].suite, "errors") == 0 || strcmp(steps[i].suite, "names") == 0 || strcmp(steps[i].suite, "references") == 0 ||
                     strcmp(steps[i].suite, "tables") == 0)
            {
                // The build gate has waited for it.
                extra = cfg->wf_opt_cc_bin;
            }
            pid[i] = wf_fx_start(cfg, steps[i].suite, cfg->wf_cc_bin, extra, log[i], NULL, 0u, steps[i].timeout);
        }
    }
    // The include, --wf-opt dispatch and #5488 TLS+label-capacity fixtures run in this process meanwhile.
    const bool limit_ok = wf_gate_self_limit(cfg);
    const bool include_ok = wf_gate_self_include(cfg);
    const bool opt_ok = wf_gate_self_opt(cfg);
    const bool opt_values_ok = wf_gate_self_opt_values(cfg);
    const bool opt_exec_ok = wf_gate_self_opt_exec(cfg);
    const bool spmd_ok = wf_gate_spmd(cfg);
    const bool tls_lbl_ok = wf_gate_self_tls_label_cap(cfg);
    char daemon_log[PATH_MAX];
    snprintf(daemon_log, sizeof(daemon_log), "%s/self-daemon.log", cfg->tmp_dir);
    bool daemon_ok = wf_build_wait(cfg, BUSTER_WF_BUILD_DAEMON) && wf_build_wait(cfg, BUSTER_WF_BUILD_DAEMON + 1);
    if (daemon_ok)
    {
        const int drc = wf_wait_proc(wf_fx_start(cfg, "daemon", cfg->wf_cc_bin, cfg->wf_wfd_bin, daemon_log, NULL, 0, 180));
        daemon_ok = drc == 0;
        if (!daemon_ok)
        {
            fprintf(stderr, "[self] FAIL: wf_gates --fixture daemon exited %d:\n", drc);
            wf_print_file_tail(daemon_log, 4096);
        }
        else
        {
            printf("  [self] daemon fixtures (#7276 Phase 1: buster-wfd/buster-wfc blocking epoll/accept4, abstract+fs sockets, keepalive, batch given/reverse/shuffled, H12 inotify+statx-verify, H15 isolation, LRU+RSS cap, fallback) PASS\n");
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(steps); i += 1u)
    {
        const int rc = wf_wait_proc(pid[i]);
        if (rc != 0)
        {
            if (steps[i].suite == NULL)
            {
                fprintf(stderr, "[self] FAIL: %s exited %d:\n", i == 0u ? "--test" : "--specs", rc);
            }
            else
            {
                fprintf(stderr, "[self] FAIL: wf_gates --fixture %s exited %d:\n", steps[i].suite, rc);
            }
            wf_print_file_tail(log[i], 4096u);
            ok = false;
        }
        else if (steps[i].pass != NULL)
        {
            printf("  [self] %s%s\n", steps[i].pass, strstr(steps[i].pass, "PASS") != NULL ? "" : " PASS");
            if (steps[i].suite == NULL)
            {
                wf_print_file_lines(log[i], "self", "[specs]");
            }
            else if (strcmp(steps[i].suite, "diag") == 0)
            {
                wf_print_file_lines(log[i], "self", "c17-diag-01 buster-cc");
                wf_print_file_lines(log[i], "self", "diagnostics: ");
            }
            else if (strcmp(steps[i].suite, "sema") == 0)
            {
                wf_print_file_lines(log[i], "self", "sema: ");
            }
            else if (strcmp(steps[i].suite, "errors") == 0)
            {
                wf_print_file_lines(log[i], "self", "not qualified: ");
            }
        }
        if (i == 0u && limit_ok)
        {
            printf("  [self] time limits (#6245: a command that reaches its own is named and leaves no child running; another SIGALRM is not taken for one; nor does a wf_gates that SIGINT, SIGTERM or SIGKILL ends) PASS\n");
        }
        if (i == 4u && include_ok)
        {
            printf("  [self] include fixtures (a missing #include and #include_next fail naming the header, no object; an operand that is not a header name fails as under clang; found, computed, __has_include and skipped unchanged) PASS\n");
        }
        if (i == 5u && opt_ok)
        {
            printf("  [self] --wf-opt sibling dispatch & Fallback Compatibility Contract negative refusals PASS\n");
        }
        if (i == 5u && opt_values_ok)
        {
            printf("  [self] old-style definition fixtures (#5882: kr_call, kr_declarator, unity) under buster-opt --wf-opt -O0 and -O2, every pairing with clang's objects PASS\n");
        }
        if (i == 5u && tls_lbl_ok)
        {
            printf("  [self] #5488 TLS raw-reloc dedicated label budget (15,800 ternary + 2,000 TLS runtime and --replay-mops PASS; 16,500 ternary overflow diagnosed) PASS\n");
        }
    }
    return ok && limit_ok && include_ok && opt_ok && opt_values_ok && opt_exec_ok && tls_lbl_ok && spmd_ok && daemon_ok;
}

// ---------------------------------------------------------------------------
// Gate 3: Tile-size invariance (4,096 / 24,576 / 49,152) on SQLite, Lua, RAD
// ---------------------------------------------------------------------------
static bool wf_gate_tile(const WfGateCfg* cfg)
{
    bool result;
    bool done = false;
    static const char* const targets[3] = { "4096", "24576", "49152" };
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/tile.log", cfg->tmp_dir);

    // 3a. SQLite3.c: 4096 == 24576 == 49152 AND buster-wf == buster-cc
    char sql_inc[PATH_MAX + 32];
    char sql_c[PATH_MAX];
    snprintf(sql_inc, sizeof(sql_inc), "-I%s/sqlite", cfg->corpus);
    snprintf(sql_c, sizeof(sql_c), "%s/sqlite/sqlite3.c", cfg->corpus);
    char sql_o[3][PATH_MAX];
    for (uint32_t ti = 0u; ti < 3u; ti += 1u)
    {
        snprintf(sql_o[ti], sizeof(sql_o[ti]), "%s/tile_sql_%s.o", cfg->tmp_dir, targets[ti]);
        char* argv[] = {
            (char*)cfg->wf_bin, "--tile-target", (char*)targets[ti],
            "-w", "-c", sql_inc, sql_c, "-o", sql_o[ti], NULL,
        };
        if (wf_run_proc(argv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0)
        {
            fprintf(stderr, "[tile] FAIL: sqlite3.c compile failed at %s\n", targets[ti]);
            wf_print_file_tail(log, 2048u);
            result = false;
            done = true;
            break;
        }
    }
    if (!done)
    {
        if (!wf_files_equal(sql_o[0], sql_o[1]) || !wf_files_equal(sql_o[1], sql_o[2]))
        {
            fprintf(stderr, "[tile] FAIL: sqlite3.c .o differs across tile targets 4096/24576/49152\n");
            result = false;
        }
        else
        {
            char sql_cc_o[PATH_MAX];
            snprintf(sql_cc_o, sizeof(sql_cc_o), "%s/tile_sql_cc.o", cfg->tmp_dir);
            char* argv_cc[] = { (char*)cfg->wf_cc_bin, "-w", "-c", sql_inc, sql_c, "-o", sql_cc_o, NULL };
            if (wf_run_proc(argv_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0 ||
                !wf_files_equal(sql_o[1], sql_cc_o))
            {
                fprintf(stderr, "[tile] FAIL: buster-cc .o differs from buster-wf on sqlite3.c\n");
                result = false;
            }
            else
            {
                // 3b. Lua 33u batch across 4096 / 24576 / 49152
                char* lua_files[128];
                uint32_t lua_cnt = 0u;
                DIR* const d = opendir(cfg->lua_src);
                if (d == NULL)
                {
                    fprintf(stderr, "[tile] FAIL: cannot open lua_src %s\n", cfg->lua_src);
                    result = false;
                }
                else
                {
                    struct dirent* de = NULL;
                    while ((de = readdir(d)) != NULL)
                    {
                        const size_t n = strlen(de->d_name);
                        if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && strcmp(de->d_name, "luac.c") != 0)
                        {
                            char full[PATH_MAX];
                            snprintf(full, sizeof(full), "%s/%s", cfg->lua_src, de->d_name);
                            if (lua_cnt < 128u)
                            {
                                lua_files[lua_cnt++] = strdup(full);
                            }
                        }
                    }
                    closedir(d);
                    qsort(lua_files, lua_cnt, sizeof(char*), wf_cmp_strptr);

                    char lua_dirs[3][PATH_MAX];
                    for (uint32_t ti = 0u; ti < 3u; ti += 1u)
                    {
                        snprintf(lua_dirs[ti], sizeof(lua_dirs[ti]), "%s/tile_lua_%s", cfg->tmp_dir, targets[ti]);
                        wf_mkdir_p(lua_dirs[ti]);
                        char* argv[160];
                        uint32_t k = 0u;
                        argv[k++] = (char*)cfg->wf_bin;
                        argv[k++] = "--tile-target";
                        argv[k++] = (char*)targets[ti];
                        argv[k++] = "-w";
                        argv[k++] = "-std=gnu99";
                        argv[k++] = "-DLUA_COMPAT_5_3";
                        argv[k++] = "-DLUA_USE_LINUX";
                        argv[k++] = "-c";
                        for (uint32_t i = 0u; i < lua_cnt; i += 1u)
                        {
                            argv[k++] = lua_files[i];
                        }
                        argv[k] = NULL;
                        if (wf_run_proc(argv, lua_dirs[ti], NULL, log, log, NULL, 0u, 60u) != 0)
                        {
                            fprintf(stderr, "[tile] FAIL: Lua batch failed at %s\n", targets[ti]);
                            for (uint32_t i = 0u; i < lua_cnt; i += 1u)
                            {
                                free(lua_files[i]);
                            }
                            result = false;
                            done = true;
                            break;
                        }
                    }
                    if (!done)
                    {
                        for (uint32_t i = 0u; i < lua_cnt; i += 1u)
                        {
                            const char* base = strrchr(lua_files[i], '/');
                            base = base != NULL ? base + 1 : lua_files[i];
                            const size_t blen = strlen(base) - 2u;
                            char p0[PATH_MAX], p1[PATH_MAX], p2[PATH_MAX];
                            snprintf(p0, sizeof(p0), "%s/%.*s.o", lua_dirs[0], (int)blen, base);
                            snprintf(p1, sizeof(p1), "%s/%.*s.o", lua_dirs[1], (int)blen, base);
                            snprintf(p2, sizeof(p2), "%s/%.*s.o", lua_dirs[2], (int)blen, base);
                            if (!wf_files_equal(p0, p1) || !wf_files_equal(p1, p2))
                            {
                                fprintf(stderr, "[tile] FAIL: Lua %.*s.o differs across 4096/24576/49152\n", (int)blen, base);
                                for (uint32_t j = 0u; j < lua_cnt; j += 1u)
                                {
                                    free(lua_files[j]);
                                }
                                result = false;
                                done = true;
                                break;
                            }
                        }
                        if (!done)
                        {
                            for (uint32_t i = 0u; i < lua_cnt; i += 1u)
                            {
                                free(lua_files[i]);
                            }

                            // 3c. RAD raddbg_main.c across 4096 / 24576 / 49152 (retry once if __TIME__ ticked across second boundary).
                            // A missing tree fails the gate (main checks it), never skips the unit (#5466).
                            {
                                bool rad_eq = false;
                                for (uint32_t attempt = 0u; !done && attempt < 2u && !rad_eq; attempt += 1u)
                                {
                                    char rad_o[3][PATH_MAX];
                                    for (uint32_t ti = 0u; ti < 3u; ti += 1u)
                                    {
                                        snprintf(rad_o[ti], sizeof(rad_o[ti]), "%s/tile_rad_%s.o", cfg->tmp_dir, targets[ti]);
                                        char* argv[64] = {
                                            (char*)cfg->wf_bin, "--tile-target", (char*)targets[ti],
                                            "-c", "-w", "-O0", "-mcx16",
                                        };
                                        (void)wf_rad_args(cfg, argv, 7u, "../src/raddbg/raddbg_main.c", rad_o[ti]);
                                        if (wf_run_proc(argv, cfg->rad_build, NULL, log, log, NULL, 0u, 120u) != 0)
                                        {
                                            fprintf(stderr, "[tile] FAIL: raddbg_main.c failed at %s\n", targets[ti]);
                                            wf_print_file_tail(log, 2048u);
                                            result = false;
                                            done = true;
                                            break;
                                        }
                                    }
                                    if (!done)
                                    {
                                        rad_eq = wf_files_equal(rad_o[0], rad_o[1]) && wf_files_equal(rad_o[1], rad_o[2]);
                                    }
                                }
                                if (!done)
                                {
                                    if (!rad_eq)
                                    {
                                        fprintf(stderr, "[tile] FAIL: raddbg_main.c .o differs across 4096/24576/49152\n");
                                        result = false;
                                        done = true;
                                    }
                                }
                            }
                            if (!done)
                            {
                                result = true;
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Gate 4: c-testsuite 220/220 (single == batch + link + run == .expected)
// ---------------------------------------------------------------------------
// The executables run on this CPU where -march=znver5 builds of them died on Intel's (#5827): buster-opt's optimizing
// path on the smallest program, whose object is then linked statically by buster-ld on four lanes, whose waits have
// to pass lane_wait's spins, and run. The link is repeated, since what a lane waits for depends on the schedule.
static bool wf_shipped_runs(const WfGateCfg* cfg)
{
    bool result = cfg->ld_clang || wf_build_wait(cfg, 3u);
    char log[PATH_MAX + 32];
    snprintf(log, sizeof(log), "%s/shipped.log", cfg->tmp_dir);
    char* argv_run[] = {
        "/bin/sh", "-c",
        "set -e\n"
        "echo 'int main(void) { return 0; }' > \"$1/shipped.c\"\n"
        "\"$2\" --wf-opt -O2 -c \"$1/shipped.c\" -o \"$1/shipped.o\"\n"
        "test -n \"$4\" || exit 0\n"
        "for round in 1 2 3 4 5 6 7 8 9 10 11 12; do\n"
        "    \"$3\" -static --ld-path=\"$4\" -Wl,--lanes=4 \"$1/shipped.o\" -o \"$1/shipped\"\n"
        "    \"$1/shipped\"\n"
        "done",
        "sh", (char*)cfg->tmp_dir, (char*)cfg->wf_opt_cc_bin, (char*)cfg->clang_bin, cfg->ld_clang ? "" : (char*)cfg->ld_bin, NULL,
    };
    if (result && wf_run_proc(argv_run, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0)
    {
        fprintf(stderr, "[ctest] FAIL: buster-opt --wf-opt -O2, then a static buster-ld --lanes=4 link, 12 times:\n");
        wf_print_file_tail(log, 4096u);
        result = false;
    }
    if (result)
    {
        printf("  [ctest] buster-opt --wf-opt -O2%s run on this CPU PASS\n", cfg->ld_clang ? "" : " and 12 static buster-ld --lanes=4 links");
    }
    return result;
}

static bool wf_gate_ctest(const WfGateCfg* cfg)
{
    bool result;
    bool done = false;
    char* files[512];
    uint32_t cnt = 0u;
    const bool shipped = wf_shipped_runs(cfg);
    DIR* const d = shipped ? opendir(cfg->ctest) : NULL;
    if (!shipped)
    {
        result = false;
    }
    else if (d == NULL)
    {
        fprintf(stderr, "[ctest] FAIL: cannot open %s\n", cfg->ctest);
        result = false;
    }
    else
    {
        struct dirent* de = NULL;
        while ((de = readdir(d)) != NULL)
        {
            const size_t n = strlen(de->d_name);
            if (n > 2u && de->d_name[0] >= '0' && de->d_name[0] <= '9' &&
                strcmp(de->d_name + n - 2u, ".c") == 0)
            {
                char full[PATH_MAX];
                snprintf(full, sizeof(full), "%s/%s", cfg->ctest, de->d_name);
                if (cnt < 512u)
                {
                    files[cnt++] = strdup(full);
                }
            }
        }
        closedir(d);
        qsort(files, cnt, sizeof(char*), wf_cmp_strptr);
        if (cnt < 220u)
        {
            fprintf(stderr, "[ctest] FAIL: expected >=220 tests, found %u\n", cnt);
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                free(files[i]);
            }
            result = false;
        }
        else
        {
            char dir_s[PATH_MAX], dir_b[PATH_MAX], log[PATH_MAX];
            snprintf(dir_s, sizeof(dir_s), "%s/ct_single", cfg->tmp_dir);
            snprintf(dir_b, sizeof(dir_b), "%s/ct_batch", cfg->tmp_dir);
            snprintf(log, sizeof(log), "%s/ct.log", cfg->tmp_dir);
            wf_mkdir_p(dir_s);
            wf_mkdir_p(dir_b);

            // Batch compile all 220 in one invocation
            {
                char* argv[600];
                uint32_t k = 0u;
                argv[k++] = (char*)cfg->wf_bin;
                argv[k++] = "-w";
                argv[k++] = "-c";
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    argv[k++] = files[i];
                }
                argv[k] = NULL;
                if (wf_run_proc(argv, dir_b, NULL, log, log, NULL, 0u, 120u) != 0)
                {
                    fprintf(stderr, "[ctest] FAIL: batch compile failed\n");
                    wf_print_file_tail(log, 2048u);
                    for (uint32_t i = 0u; i < cnt; i += 1u)
                    {
                        free(files[i]);
                    }
                    result = false;
                    done = true;
                }
            }
            if (!done)
            {
                bool ok = true;
                for (uint32_t i = 0u; i < cnt && ok; i += 1u)
                {
                    const char* base = strrchr(files[i], '/');
                    base = base != NULL ? base + 1 : files[i];
                    const size_t blen = strlen(base) - 2u;
                    char os[PATH_MAX], ob[PATH_MAX], exe[PATH_MAX], out[PATH_MAX], exp[PATH_MAX];
                    snprintf(os, sizeof(os), "%s/%.*s.o", dir_s, (int)blen, base);
                    snprintf(ob, sizeof(ob), "%s/%.*s.o", dir_b, (int)blen, base);
                    snprintf(exe, sizeof(exe), "%s/%.*s.exe", dir_s, (int)blen, base);
                    snprintf(out, sizeof(out), "%s/%.*s.out", dir_s, (int)blen, base);
                    snprintf(exp, sizeof(exp), "%s.expected", files[i]);

                    char* av_c[] = { (char*)cfg->wf_cc_bin, "-w", "-c", files[i], "-o", os, NULL };
                    if (wf_run_proc(av_c, dir_s, NULL, log, log, NULL, 0u, 30u) != 0)
                    {
                        fprintf(stderr, "[ctest] FAIL: single compile failed on %s\n", base);
                        ok = false;
                        break;
                    }
                    if (!wf_files_equal(os, ob))
                    {
                        fprintf(stderr, "[ctest] FAIL: batch != single .o on %s\n", base);
                        ok = false;
                        break;
                    }
                    char* av_l[] = { os, "-lm", "-o", exe, NULL };
                    if (!wf_link(cfg, av_l, false, dir_s, log, 30u))
                    {
                        fprintf(stderr, "[ctest] FAIL: link failed on %s\n", base);
                        ok = false;
                        break;
                    }
                    char* av_r[] = { exe, NULL };
                    if (wf_run_proc(av_r, dir_s, "/dev/null", out, log, NULL, 0u, 15u) != 0)
                    {
                        fprintf(stderr, "[ctest] FAIL: runtime exit != 0 on %s\n", base);
                        ok = false;
                        break;
                    }
                    if (!wf_files_equal(out, exp))
                    {
                        fprintf(stderr, "[ctest] FAIL: output mismatch on %s\n", base);
                        ok = false;
                        break;
                    }
                }
                ok = ok && wf_opt_ctest(cfg, files, cnt);
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    free(files[i]);
                }
                result = ok;
            }
            if (result)
            {
                printf("  [ctest] %u/%u PASS (single==batch, link+run==expected)\n", cnt, cnt);
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Gate 5: SQLite 3.53.2 (default 0-D + 14-D CLI + bench.sql byte-equal clang -O0)
// ---------------------------------------------------------------------------
#include "gates_sqlite.c"

static bool wf_gate_sqlite(const WfGateCfg* cfg)
{
    bool result;
    bool done = false;
    char sql_inc[PATH_MAX + 32], sql_c[PATH_MAX], shell_c[PATH_MAX], log[PATH_MAX];
    snprintf(sql_inc, sizeof(sql_inc), "-I%s/sqlite", cfg->corpus);
    snprintf(sql_c, sizeof(sql_c), "%s/sqlite/sqlite3.c", cfg->corpus);
    snprintf(shell_c, sizeof(shell_c), "%s/sqlite/shell.c", cfg->corpus);
    snprintf(log, sizeof(log), "%s/sqlite.log", cfg->tmp_dir);

    char bench_sql[PATH_MAX], ext_sql[PATH_MAX];
    snprintf(bench_sql, sizeof(bench_sql), "%s/bench.sql", cfg->tmp_dir);
    snprintf(ext_sql, sizeof(ext_sql), "%s/ext.sql", cfg->tmp_dir);
    wf_write_text(bench_sql,
        "CREATE TABLE t1(id INTEGER PRIMARY KEY, k INTEGER, v INTEGER, s TEXT);\n"
        "WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x < 40000)\n"
        "INSERT INTO t1(id, k, v, s)\n"
        "SELECT x, (x * 2654435761) & 1023, (x * 1103515245 + 12345) & 65535, 'row_' || (x % 97) FROM cnt;\n"
        "CREATE INDEX idx_t1_k ON t1(k);\n"
        "CREATE INDEX idx_t1_s ON t1(s);\n"
        "SELECT k % 16 AS bucket, COUNT(*), SUM(v), MIN(v), MAX(v) FROM t1 GROUP BY bucket ORDER BY bucket;\n"
        "SELECT a.s, COUNT(*), SUM(a.v + b.v) FROM t1 a JOIN t1 b ON a.id = b.id + 1 WHERE a.k < 256 GROUP BY a.s ORDER BY a.s LIMIT 20;\n"
        "UPDATE t1 SET v = (v * 3 + k) & 65535 WHERE k < 512;\n"
        "SELECT COUNT(*), SUM(v) FROM t1;\n");
    wf_write_text(ext_sql,
        "CREATE VIRTUAL TABLE docs USING fts5(title, body);\n"
        "INSERT INTO docs VALUES('zen5','avx512 wavefront compiler throughput'),('sqlite','btree pager vdbe engine');\n"
        "SELECT title FROM docs WHERE docs MATCH 'wavefront';\n"
        "CREATE VIRTUAL TABLE boxes USING rtree(id, minX, maxX, minY, maxY);\n"
        "INSERT INTO boxes VALUES(1,0.0,10.0,0.0,10.0),(2,5.0,15.0,5.0,15.0);\n"
        "SELECT id FROM boxes WHERE maxX >= 8.0 AND minY <= 6.0 ORDER BY id;\n"
        "SELECT printf('%.6f', sqrt(2.0)), printf('%.6f', sin(1.0)), json_extract('{\"a\":[10,20,30]}', '$.a[2]');\n");
    // cli14 keeps loadable extensions (#5794: SQLite's unixDlSym casts dlsym through a nested function-pointer type the
    // engine once dropped): a clang-built extension registers wf_answer(), which the shell loads and calls.
    char ext_c[PATH_MAX], ext_so[PATH_MAX], ext_load[PATH_MAX * 2 + 64];
    snprintf(ext_c, sizeof(ext_c), "%s/wfext.c", cfg->tmp_dir);
    snprintf(ext_so, sizeof(ext_so), "%s/wfext.so", cfg->tmp_dir);
    snprintf(ext_load, sizeof(ext_load), ".load %s/wfext\nSELECT wf_answer(), wf_answer(20);\n", cfg->tmp_dir);
    wf_write_text(ext_c,
        "#include <sqlite3ext.h>\n"
        "SQLITE_EXTENSION_INIT1\n"
        "static void wf_answer(sqlite3_context* ctx, int argc, sqlite3_value** argv)\n"
        "{\n"
        "    sqlite3_result_int(ctx, argc == 1 ? sqlite3_value_int(argv[0]) * 2 + 1 : 42);\n"
        "}\n"
        "int sqlite3_wfext_init(sqlite3* db, char** err, const sqlite3_api_routines* api)\n"
        "{\n"
        "    SQLITE_EXTENSION_INIT2(api);\n"
        "    (void)err;\n"
        "    return sqlite3_create_function(db, \"wf_answer\", -1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, 0, wf_answer, 0, 0);\n"
        "}\n");
    {
        FILE* const fp = fopen(ext_sql, "ab");
        if (fp != NULL)
        {
            fputs(ext_load, fp);
            fclose(fp);
        }
    }
    {
        char* av_ext[] = { (char*)cfg->clang_bin, "-O0", "-w", "-shared", "-fPIC", sql_inc, ext_c, "-o", ext_so, NULL };
        if (wf_run_proc(av_ext, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0)
        {
            fprintf(stderr, "[sqlite] FAIL: the loadable extension did not build\n");
            wf_print_file_tail(log, 2048u);
            result = false;
            done = true;
        }
    }

    for (uint32_t mode = 0u; !done && mode < 2u; mode += 1u)
    {
        const char* const tag = mode == 0u ? "sys0" : "cli14";
        char o_wf[PATH_MAX], o_sh_wf[PATH_MAX], o_c0[PATH_MAX], o_sh_c0[PATH_MAX];
        char exe_wf[PATH_MAX], exe_c0[PATH_MAX], out_wf[PATH_MAX], out_c0[PATH_MAX];
        snprintf(o_wf, sizeof(o_wf), "%s/sql_%s_wf.o", cfg->tmp_dir, tag);
        snprintf(o_sh_wf, sizeof(o_sh_wf), "%s/sh_%s_wf.o", cfg->tmp_dir, tag);
        snprintf(o_c0, sizeof(o_c0), "%s/sql_%s_c0.o", cfg->tmp_dir, tag);
        snprintf(o_sh_c0, sizeof(o_sh_c0), "%s/sh_%s_c0.o", cfg->tmp_dir, tag);
        snprintf(exe_wf, sizeof(exe_wf), "%s/sqlite_%s_wf", cfg->tmp_dir, tag);
        snprintf(exe_c0, sizeof(exe_c0), "%s/sqlite_%s_c0", cfg->tmp_dir, tag);
        snprintf(out_wf, sizeof(out_wf), "%s/sqlite_%s_wf.out", cfg->tmp_dir, tag);
        snprintf(out_c0, sizeof(out_c0), "%s/sqlite_%s_c0.out", cfg->tmp_dir, tag);

        const char* extra[20];
        uint32_t ne = 0u;
        extra[ne++] = "-DSQLITE_THREADSAFE=0";
        if (mode == 0u)
        {
            extra[ne++] = "-DSQLITE_OMIT_LOAD_EXTENSION";
        }
        if (mode == 1u)
        {
            extra[ne++] = "-DSQLITE_ENABLE_FTS4";
            extra[ne++] = "-DSQLITE_ENABLE_FTS5";
            extra[ne++] = "-DSQLITE_ENABLE_GEOPOLY";
            extra[ne++] = "-DSQLITE_ENABLE_MATH_FUNCTIONS";
            extra[ne++] = "-DSQLITE_ENABLE_DBPAGE_VTAB";
            extra[ne++] = "-DSQLITE_ENABLE_DBSTAT_VTAB";
            extra[ne++] = "-DSQLITE_ENABLE_BYTECODE_VTAB";
            extra[ne++] = "-DSQLITE_ENABLE_OFFSET_SQL_FUNC";
            extra[ne++] = "-DSQLITE_ENABLE_STMTVTAB";
            extra[ne++] = "-DSQLITE_ENABLE_EXPLAIN_COMMENTS";
            extra[ne++] = "-DSQLITE_ENABLE_UNKNOWN_SQL_FUNCTION";
            extra[ne++] = "-DSQLITE_ENABLE_RTREE";
        }

        // Compile sqlite3.c & shell.c with both wavefront and clang -O0
        for (uint32_t who = 0u; !done && who < 2u; who += 1u)
        {
            for (uint32_t f = 0u; f < 2u; f += 1u)
            {
                char* argv[40];
                uint32_t k = 0u;
                argv[k++] = who == 0u ? (char*)cfg->wf_cc_bin : (char*)cfg->clang_bin;
                if (who == 1u)
                {
                    argv[k++] = "-O0";
                }
                argv[k++] = "-w";
                argv[k++] = "-c";
                argv[k++] = sql_inc;
                for (uint32_t e = 0u; e < ne; e += 1u)
                {
                    argv[k++] = (char*)extra[e];
                }
                argv[k++] = f == 0u ? sql_c : shell_c;
                argv[k++] = "-o";
                argv[k++] = who == 0u ? (f == 0u ? o_wf : o_sh_wf) : (f == 0u ? o_c0 : o_sh_c0);
                argv[k] = NULL;
                if (wf_run_proc(argv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) != 0)
                {
                    fprintf(stderr, "[sqlite] FAIL: compile failed (%s who=%u f=%u)\n", tag, who, f);
                    wf_print_file_tail(log, 2048u);
                    result = false;
                    done = true;
                    break;
                }
            }
        }
        if (!done)
        {
            char* lk_wf[] = { o_wf, o_sh_wf, "-lm", "-ldl", "-lpthread", "-o", exe_wf, NULL };
            char* lk_c0[] = { o_c0, o_sh_c0, "-lm", "-ldl", "-lpthread", "-o", exe_c0, NULL };
            if (!wf_link(cfg, lk_wf, false, cfg->tmp_dir, log, 60u) || !wf_link(cfg, lk_c0, true, cfg->tmp_dir, log, 60u))
            {
                fprintf(stderr, "[sqlite] FAIL: link failed (%s)\n", tag);
                result = false;
                done = true;
                break;
            }
            const char* const sql_in = mode == 0u ? bench_sql : ext_sql;
            char* r_wf[] = { exe_wf, ":memory:", NULL };
            char* r_c0[] = { exe_c0, ":memory:", NULL };
            if (wf_run_proc(r_wf, cfg->tmp_dir, sql_in, out_wf, log, NULL, 0u, 60u) != 0 ||
                wf_run_proc(r_c0, cfg->tmp_dir, sql_in, out_c0, log, NULL, 0u, 60u) != 0 ||
                !wf_files_equal(out_wf, out_c0))
            {
                fprintf(stderr, "[sqlite] FAIL: stdout mismatch vs clang -O0 (%s)\n", tag);
                result = false;
                done = true;
                break;
            }
            if (mode == 1u && !wf_file_has(out_wf, "42|41"))
            {
                fprintf(stderr, "[sqlite] FAIL: cli14 did not load the extension and call wf_answer() (#5794)\n");
                wf_print_file_tail(out_wf, 2048u);
                result = false;
                done = true;
                break;
            }
            if (mode == 0u)
            {
                // The engine's objects through the external linker too, so that one it would reject can't pass.
                char exe_ext[PATH_MAX];
                snprintf(exe_ext, sizeof(exe_ext), "%s/sqlite_%s_wf_ext", cfg->tmp_dir, tag);
                char* lk_ext[] = { o_wf, o_sh_wf, "-lm", "-ldl", "-lpthread", "-o", exe_ext, NULL };
                const char* const shells[3] = { exe_c0, exe_ext, exe_wf };
                static const char* const names[3] = { "clang", "wavefront_external", "wavefront_buster-ld" };
                if (!wf_link(cfg, lk_ext, true, cfg->tmp_dir, log, 60u) || !wf_sqlite_on_disk(cfg, shells, names, 3u))
                {
                    fprintf(stderr, "[sqlite] FAIL: databases on disk (%s)\n", tag);
                    wf_print_file_tail(log, 2048u);
                    result = false;
                    done = true;
                    break;
                }
            }
            char* opt_flags[24] = { sql_inc };
            for (uint32_t e = 0u; e < ne; e += 1u)
            {
                opt_flags[1u + e] = (char*)extra[e];
            }
            if (!wf_opt_sqlite(cfg, tag, opt_flags, 1u + ne, sql_in, out_c0))
            {
                result = false;
                done = true;
                break;
            }
        }
    }
    if (!done)
    {
        char sql_mops_o[PATH_MAX];
        snprintf(sql_mops_o, sizeof(sql_mops_o), "%s/sqlite3_mops.o", cfg->tmp_dir);
        char* const sql_flags[] = { "-w", sql_inc, "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_LOAD_EXTENSION" };
        result = wf_build_wait(cfg, 15u) && wf_gate_replay_mops(cfg, "sqlite", sql_c, sql_flags, 4u, sql_mops_o) &&
                 wf_gate_corpus_check(cfg, "sqlite", "--decode", sql_mops_o, NULL);
        if (result)
        {
            printf("  [sqlite] sys0 (bench.sql) + cli14 (FTS5/RTree/math/JSON, loadable extension wf_answer()) PASS byte-equal vs clang -O0 (#5525: -O0 mops replayed to the same .text)\n");
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Gate 6: Lua 5.4.8 (33u batch==single, 3 link orders x 5 scripts byte-equal)
// ---------------------------------------------------------------------------
#define BUSTER_WF_LUA_CELLS 6u

static bool wf_gate_lua(const WfGateCfg* cfg)
{
    bool result;
    bool done = false;
    char* files[128];
    uint32_t cnt = 0u;
    DIR* const d = opendir(cfg->lua_src);
    if (d == NULL)
    {
        fprintf(stderr, "[lua] FAIL: cannot open %s\n", cfg->lua_src);
        result = false;
    }
    else
    {
        struct dirent* de = NULL;
        while ((de = readdir(d)) != NULL)
        {
            const size_t n = strlen(de->d_name);
            if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && strcmp(de->d_name, "luac.c") != 0)
            {
                char full[PATH_MAX];
                snprintf(full, sizeof(full), "%s/%s", cfg->lua_src, de->d_name);
                if (cnt < 128u)
                {
                    files[cnt++] = strdup(full);
                }
            }
        }
        closedir(d);
        qsort(files, cnt, sizeof(char*), wf_cmp_strptr);

        char d_wf_b[PATH_MAX], d_wf_s[PATH_MAX], d_cc_b[PATH_MAX], d_c0[PATH_MAX], log[PATH_MAX];
        snprintf(d_cc_b, sizeof(d_cc_b), "%s/lua_cc_b", cfg->tmp_dir);
        snprintf(d_wf_b, sizeof(d_wf_b), "%s/lua_wf_b", cfg->tmp_dir);
        snprintf(d_wf_s, sizeof(d_wf_s), "%s/lua_wf_s", cfg->tmp_dir);
        snprintf(d_c0, sizeof(d_c0), "%s/lua_c0", cfg->tmp_dir);
        snprintf(log, sizeof(log), "%s/lua.log", cfg->tmp_dir);
        wf_mkdir_p(d_wf_b);
        wf_mkdir_p(d_wf_s);
        wf_mkdir_p(d_c0);
        wf_mkdir_p(d_cc_b);

        // A run with a kept --tmp must not pass on an earlier run's files: no object is there before its compile, so
        // a compiler that reports success and writes none fails the comparison.
        for (uint32_t i = 0u; i < cnt && !done; i += 1u)
        {
            const char* const slash = strrchr(files[i], '/');
            const char* const base = slash != NULL ? slash + 1 : files[i];
            const char* const dirs[4] = { d_wf_b, d_wf_s, d_cc_b, d_c0 };
            for (uint32_t d_i = 0u; d_i < 4u && !done; d_i += 1u)
            {
                char object[PATH_MAX];
                const int length = snprintf(object, sizeof(object), "%s/%.*s.o", dirs[d_i], (int)strlen(base) - 2, base);
                if (length < 0 || (size_t)length >= sizeof(object) || (unlink(object) != 0 && errno != ENOENT))
                {
                    fprintf(stderr, "[lua] FAIL: cannot remove %s before its compile\n", object);
                    result = false;
                    done = true;
                }
            }
        }
        if (done)
        {
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                free(files[i]);
            }
        }

        // Batch compile Lua 33u, by buster-wf and by buster-cc
        for (uint32_t b = 0u; b < 2u && !done; b += 1u)
        {
            char* argv[160];
            uint32_t k = 0u;
            argv[k++] = (char*)(b == 0u ? cfg->wf_bin : cfg->wf_cc_bin);
            argv[k++] = "-w";
            argv[k++] = "-std=gnu99";
            argv[k++] = "-DLUA_COMPAT_5_3";
            argv[k++] = "-DLUA_USE_LINUX";
            argv[k++] = "-c";
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                argv[k++] = files[i];
            }
            argv[k] = NULL;
            if (wf_run_proc(argv, b == 0u ? d_wf_b : d_cc_b, NULL, log, log, NULL, 0u, 60u) != 0)
            {
                fprintf(stderr, "[lua] FAIL: %s batch compile failed\n", b == 0u ? "buster-wf" : "buster-cc");
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    free(files[i]);
                }
                result = false;
                done = true;
            }
        }
        if (!done)
        {
            char* obj_names[128];
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                const char* base = strrchr(files[i], '/');
                base = base != NULL ? base + 1 : files[i];
                const size_t blen = strlen(base) - 2u;
                char oname[128];
                snprintf(oname, sizeof(oname), "%.*s.o", (int)blen, base);
                obj_names[i] = strdup(oname);

                char os[PATH_MAX], ob[PATH_MAX], ocb[PATH_MAX], oc[PATH_MAX];
                snprintf(ocb, sizeof(ocb), "%s/%s", d_cc_b, oname);
                snprintf(os, sizeof(os), "%s/%s", d_wf_s, oname);
                snprintf(ob, sizeof(ob), "%s/%s", d_wf_b, oname);
                snprintf(oc, sizeof(oc), "%s/%s", d_c0, oname);
                char* av_s[] = { (char*)cfg->wf_cc_bin, "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c", files[i], "-o", os, NULL };
                char* av_c[] = { (char*)cfg->clang_bin, "-O0", "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c", files[i], "-o", oc, NULL };
                if (wf_run_proc(av_s, d_wf_s, NULL, log, log, NULL, 0u, 30u) != 0 ||
                    !wf_files_equal(os, ob) ||
                    !wf_files_equal(os, ocb) ||
                    wf_run_proc(av_c, d_c0, NULL, log, log, NULL, 0u, 30u) != 0)
                {
                    fprintf(stderr, "[lua] FAIL: unit %s compile, or buster-wf's or buster-cc's batch==buster-cc single, failed\n", oname);
                    for (uint32_t j = 0u; j <= i; j += 1u)
                    {
                        free(obj_names[j]);
                    }
                    for (uint32_t j = 0u; j < cnt; j += 1u)
                    {
                        free(files[j]);
                    }
                    result = false;
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                // 3 fixed link orders: alpha, reverse, deterministic Fisher-Yates shuffle
                uint32_t perm[3][128];
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    perm[0][i] = i;
                    perm[1][i] = cnt - 1u - i;
                    perm[2][i] = i;
                }
                uint64_t rng = UINT64_C(20261212);
                for (uint32_t i = cnt; i > 1u; i -= 1u)
                {
                    rng = rng * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
                    const uint32_t j = (uint32_t)((rng >> 32) % i);
                    const uint32_t t = perm[2][i - 1u];
                    perm[2][i - 1u] = perm[2][j];
                    perm[2][j] = t;
                }

                // Each link is a cell: whose objects (C clang -O0's, W the engine's), which linker (E an external one,
                // B buster-ld; --linker makes every cell external) and which order (A alphabetical, R reverse, S shuffled). Two cells that differ in one of
                // these name the cause of a failure (#5632). The first cell's output is the scripts' reference.
                static const struct
                {
                    const char* name;
                    bool clang_objects;
                    bool external;
                    uint32_t order;
                } cells[BUSTER_WF_LUA_CELLS] = {
                    { "C-E-A", true, true, 0u },
                    { "W-E-A", false, true, 0u },
                    { "C-B-A", true, false, 0u },
                    { "W-B-A", false, false, 0u },
                    { "W-B-R", false, false, 1u },
                    { "W-B-S", false, false, 2u },
                };
                char exe[BUSTER_WF_LUA_CELLS][PATH_MAX];
                for (uint32_t c = 0u; c < BUSTER_WF_LUA_CELLS; c += 1u)
                {
                    char* argv[160];
                    char paths[128][PATH_MAX];
                    uint32_t k = 0u;
                    for (uint32_t i = 0u; i < cnt; i += 1u)
                    {
                        snprintf(paths[i], sizeof(paths[i]), "%s/%s", cells[c].clang_objects ? d_c0 : d_wf_b, obj_names[perm[cells[c].order][i]]);
                        argv[k++] = paths[i];
                    }
                    snprintf(exe[c], sizeof(exe[c]), "%s/lua_%s", cfg->tmp_dir, cells[c].name);
                    argv[k++] = "-lm";
                    argv[k++] = "-ldl";
                    argv[k++] = "-o";
                    argv[k++] = exe[c];
                    argv[k] = NULL;
                    if (!wf_link(cfg, argv, cells[c].external, cfg->tmp_dir, log, 60u))
                    {
                        fprintf(stderr, "[lua] FAIL: cell %s did not link\n", cells[c].name);
                        wf_print_file_tail(log, 2048u);
                        for (uint32_t i = 0u; i < cnt; i += 1u)
                        {
                            free(obj_names[i]);
                            free(files[i]);
                        }
                        result = false;
                        done = true;
                        break;
                    }
                }
                if (!done)
                {
                    static const char* const scripts[5] = { "arithmetic", "calls", "closures", "strings", "tables" };
                    bool ok = true;
                    for (uint32_t s = 0u; s < 5u && ok; s += 1u)
                    {
                        char sp[PATH_MAX], oc[PATH_MAX], ow[PATH_MAX];
                        snprintf(sp, sizeof(sp), "%s/%s.lua", cfg->lua_scripts, scripts[s]);
                        if (!wf_path_exists(sp))
                        {
                            // Every script runs, or the gate fails: a missing one is never skipped (#5466).
                            fprintf(stderr, "[lua] FAIL: missing script %s\n", sp);
                            ok = false;
                            break;
                        }
                        snprintf(oc, sizeof(oc), "%s/lua_%s_c0.out", cfg->tmp_dir, scripts[s]);
                        for (uint32_t c = 0u; c < BUSTER_WF_LUA_CELLS && ok; c += 1u)
                        {
                            char err[PATH_MAX];
                            snprintf(err, sizeof(err), "%s/lua_%s_%s.err", cfg->tmp_dir, scripts[s], cells[c].name);
                            snprintf(ow, sizeof(ow), "%s/lua_%s_%s.out", cfg->tmp_dir, scripts[s], cells[c].name);
                            char* av[] = { exe[c], sp, NULL };
                            const int rc = wf_run_proc(av, cfg->tmp_dir, "/dev/null", c == 0u ? oc : ow, err, NULL, 0u, 30u);
                            struct stat st;
                            const char* why = NULL;
                            if (rc != 0)
                            {
                                why = "failed";
                            }
                            else if (stat(err, &st) != 0 || st.st_size != 0)
                            {
                                why = "wrote to stderr";
                            }
                            else if (c != 0u && !wf_files_equal(oc, ow))
                            {
                                why = "printed other than C-E-A";
                            }
                            if (why != NULL)
                            {
                                fprintf(stderr, "[lua] FAIL: cell %s, script %s.lua %s (exit %d):\n", cells[c].name, scripts[s], why, rc);
                                wf_print_file_tail(err, 2048u);
                                ok = false;
                            }
                        }
                    }
                    ok = ok && wf_opt_lua(cfg, files, cnt, scripts);
                    for (uint32_t i = 0u; i < cnt; i += 1u)
                    {
                        free(obj_names[i]);
                        free(files[i]);
                    }
                    if (ok)
                    {
                        printf("  [lua] %u units (buster-wf and buster-cc batch==single) x %u cells (C-E-A, W-E-A, C-B-A, W-B-A, W-B-R, W-B-S) x 5 scripts PASS byte-equal, no stderr\n", cnt, BUSTER_WF_LUA_CELLS);
                    }
                    result = ok;
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Gate 7: musl 1.2.5 (1,336 basename-unique units: batch == single + run set)
// ---------------------------------------------------------------------------
static uint32_t wf_collect_musl_files(const char* corpus, char** out, uint32_t max_out)
{
    uint32_t result;
    char src_dir[PATH_MAX];
    snprintf(src_dir, sizeof(src_dir), "%s/libc/musl/src", corpus);
    DIR* const root = opendir(src_dir);
    if (root == NULL)
    {
        result = 0u;
    }
    else
    {
        char* subdirs[256];
        uint32_t nsub = 0u;
        struct dirent* de = NULL;
        while ((de = readdir(root)) != NULL)
        {
            if (de->d_name[0] == '.')
            {
                continue;
            }
            char full[PATH_MAX];
            snprintf(full, sizeof(full), "%s/%s", src_dir, de->d_name);
            struct stat st;
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode) && nsub < 256u)
            {
                subdirs[nsub++] = strdup(de->d_name);
            }
        }
        closedir(root);
        qsort(subdirs, nsub, sizeof(char*), wf_cmp_strptr);

        char* seen[2048];
        uint32_t nseen = 0u;
        uint32_t cnt = 0u;
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            for (uint32_t si = 0u; si < nsub; si += 1u)
            {
                char dir[PATH_MAX];
                if (pass == 0u)
                {
                    snprintf(dir, sizeof(dir), "%s/%s/x86_64", src_dir, subdirs[si]);
                }
                else
                {
                    snprintf(dir, sizeof(dir), "%s/%s", src_dir, subdirs[si]);
                }
                DIR* const sd = opendir(dir);
                if (sd == NULL)
                {
                    continue;
                }
                char* local[512];
                uint32_t nloc = 0u;
                while ((de = readdir(sd)) != NULL)
                {
                    const size_t n = strlen(de->d_name);
                    if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && nloc < 512u)
                    {
                        local[nloc++] = strdup(de->d_name);
                    }
                }
                closedir(sd);
                qsort(local, nloc, sizeof(char*), wf_cmp_strptr);
                for (uint32_t li = 0u; li < nloc; li += 1u)
                {
                    bool dup = false;
                    for (uint32_t k = 0u; k < nseen; k += 1u)
                    {
                        if (strcmp(seen[k], local[li]) == 0)
                        {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup && cnt < max_out && nseen < 2048u)
                    {
                        seen[nseen++] = strdup(local[li]);
                        char full[PATH_MAX];
                        snprintf(full, sizeof(full), "%s/%s", dir, local[li]);
                        out[cnt++] = strdup(full);
                    }
                    free(local[li]);
                }
            }
        }
        for (uint32_t i = 0u; i < nsub; i += 1u)
        {
            free(subdirs[i]);
        }
        for (uint32_t i = 0u; i < nseen; i += 1u)
        {
            free(seen[i]);
        }
        result = cnt;
    }
    return result;
}

// musl's inventory (#5642): how many units the collector finds, and the SHA-256 of their names below libc/musl, sorted, each with a
// newline behind it.
#define BUSTER_WF_MUSL_UNITS 1336u
#define BUSTER_WF_MUSL_NAMES "7572aa039a4d9107b5d6336e6fc2443db84406a76e34de9019d50eab98fed22d"

// The units that the gate compiles alone as well, by name: every twentieth of the inventory when this list was made.
static const char* const wf_musl_sample[] = {
    "math/x86_64/fabs", "aio/lio_listio", "complex/casinl", "complex/clogf", "complex/csqrt", "crypt/crypt_sha512",
    "ctype/iswblank", "dirent/closedir", "env/setenv", "fenv/feholdexcept", "ipc/semctl", "legacy/euidaccess",
    "linux/clock_adjtime", "linux/name_to_handle_at", "linux/setns", "locale/__mo_lookup", "locale/strxfrm",
    "math/__fpclassifyf", "math/__signbitf", "math/atan", "math/cosh", "math/expm1l", "math/frexpl", "math/lgammal",
    "math/logf", "math/nexttowardl", "math/scalbn", "math/tanhl", "misc/gethostid", "misc/setdomainname", "mq/mq_close",
    "multibyte/mbsnrtowcs", "network/freeaddrinfo", "network/hstrerror", "network/netname", "network/sendto", "passwd/getspnam",
    "process/execle", "process/posix_spawnattr_init", "sched/sched_get_priority_max", "setjmp/longjmp", "signal/siginterrupt",
    "stat/__xstat", "stdio/__fclose_ca", "stdio/fclose", "stdio/fread", "stdio/getwc", "stdio/rewind", "stdio/vdprintf",
    "stdlib/atoll", "string/bzero", "string/strcspn", "string/strverscmp", "string/wcsrchr", "termios/tcdrain",
    "thread/cnd_signal", "thread/pthread_attr_setscope", "thread/pthread_condattr_setpshared", "thread/pthread_mutex_trylock",
    "thread/pthread_rwlockattr_setpshared", "thread/sem_open", "time/__secs_to_tm", "time/localtime", "unistd/alarm",
    "unistd/gethostname", "unistd/preadv", "unistd/setxid",
};

// Collects musl's units into FILES, which the caller frees. False, with a message from GATE, if they aren't the inventory's.
static bool wf_musl_units(const WfGateCfg* cfg, const char* gate, char** files, uint32_t max, uint32_t* count)
{
    char root[PATH_MAX], hash[65] = "";
    const uint32_t cnt = wf_collect_musl_files(cfg->corpus, files, max);
    const size_t skip = (size_t)snprintf(root, sizeof(root), "%s/libc/musl/", cfg->corpus);
    char** const sorted = malloc((cnt + 1u) * sizeof(*sorted));
    size_t bytes = 0u;
    for (uint32_t i = 0u; i < cnt; i += 1u)
    {
        bytes += strlen(files[i]) - skip + 1u;
    }
    char* const text = malloc(bytes + 1u);
    bool ok = sorted != NULL && text != NULL;
    if (ok)
    {
        size_t at = 0u;
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            sorted[i] = files[i] + skip;
        }
        qsort(sorted, cnt, sizeof(*sorted), wf_cmp_strptr);
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            at += (size_t)sprintf(text + at, "%s\n", sorted[i]);
        }
        wf_sha256_hex((const uint8_t*)text, bytes, hash);
        ok = cnt == BUSTER_WF_MUSL_UNITS && strcmp(hash, BUSTER_WF_MUSL_NAMES) == 0;
    }
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: musl has %u units whose names hash to %s, and not the %u of %s\n", gate, cnt, hash, BUSTER_WF_MUSL_UNITS, BUSTER_WF_MUSL_NAMES);
    }
    free(text);
    free(sorted);
    *count = cnt;
    return ok;
}

static bool wf_gate_musl(const WfGateCfg* cfg)
{
    bool result;
    bool done = false;
    char* files[2048];
    uint32_t cnt = 0u;
    if (!wf_musl_units(cfg, "musl", files, 2048u, &cnt))
    {
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            free(files[i]);
        }
        result = false;
    }
    else
    {
        char i0[PATH_MAX], i1[PATH_MAX], i2[PATH_MAX], i3[PATH_MAX], i4[PATH_MAX], i5[PATH_MAX], i6[PATH_MAX];
        snprintf(i0, sizeof(i0), "-I%s/libc/musl/arch/x86_64", cfg->corpus);
        snprintf(i1, sizeof(i1), "-I%s/libc/musl/arch/generic", cfg->corpus);
        snprintf(i2, sizeof(i2), "-I%s/musl-generated/obj/src/internal", cfg->corpus);
        snprintf(i3, sizeof(i3), "-I%s/libc/musl/src/include", cfg->corpus);
        snprintf(i4, sizeof(i4), "-I%s/libc/musl/src/internal", cfg->corpus);
        snprintf(i5, sizeof(i5), "-I%s/musl-generated/obj/include", cfg->corpus);
        snprintf(i6, sizeof(i6), "-I%s/libc/musl/include", cfg->corpus);

        char d_b[PATH_MAX], d_s[PATH_MAX], log[PATH_MAX];
        snprintf(d_b, sizeof(d_b), "%s/musl_b", cfg->tmp_dir);
        snprintf(d_s, sizeof(d_s), "%s/musl_s", cfg->tmp_dir);
        snprintf(log, sizeof(log), "%s/musl.log", cfg->tmp_dir);
        wf_mkdir_p(d_b);
        wf_mkdir_p(d_s);

        // Batch compile all 1,336 units
        {
            char* argv[2100];
            uint32_t k = 0u;
            argv[k++] = (char*)cfg->wf_bin;
            argv[k++] = "-w";
            argv[k++] = "-std=c99";
            argv[k++] = "-nostdinc";
            argv[k++] = "-ffreestanding";
            argv[k++] = "-D_XOPEN_SOURCE=700";
            argv[k++] = i0;
            argv[k++] = i1;
            argv[k++] = i2;
            argv[k++] = i3;
            argv[k++] = i4;
            argv[k++] = i5;
            argv[k++] = i6;
            argv[k++] = "-c";
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                argv[k++] = files[i];
            }
            argv[k] = NULL;
            if (wf_run_proc(argv, d_b, NULL, log, log, NULL, 0u, 120u) != 0)
            {
                fprintf(stderr, "[musl] FAIL: batch compile failed\n");
                wf_print_file_tail(log, 2048u);
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    free(files[i]);
                }
                result = false;
                done = true;
            }
        }
        if (!done)
        {
            // Verify batch == single on the sample, which has units of all subdirectories (keeps gate fast < 3s). Its units are
            // the inventory's: one that isn't has no object in the batch.
            bool ok = true;
            uint32_t checked = 0u;
            for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_musl_sample) && ok; i += 1u)
            {
                const char* const base = strrchr(wf_musl_sample[i], '/') + 1;
                char src[PATH_MAX], os[PATH_MAX], ob[PATH_MAX];
                snprintf(src, sizeof(src), "%s/libc/musl/src/%s.c", cfg->corpus, wf_musl_sample[i]);
                snprintf(os, sizeof(os), "%s/%s.o", d_s, base);
                snprintf(ob, sizeof(ob), "%s/%s.o", d_b, base);
                char* av_s[] = {
                    (char*)cfg->wf_cc_bin, "-w", "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700",
                    i0, i1, i2, i3, i4, i5, i6, "-c", src, "-o", os, NULL,
                };
                if (wf_run_proc(av_s, d_s, NULL, log, log, NULL, 0u, 30u) != 0 || !wf_files_equal(os, ob))
                {
                    fprintf(stderr, "[musl] FAIL: batch != single on %s\n", wf_musl_sample[i]);
                    ok = false;
                    break;
                }
                checked += 1u;
            }

            // Musl run set: link & execute wavefront-compiled musl string/crypt/sort routines against clang -O0, and
            // musl's normal-mutex and spin-lock fast paths: lock, trylock while held, unlock, reacquire (#5574; the
            // spin unlock is a_store, which was compiled as an atomic OR and left the lock held). Those paths never
            // read __pthread_self(), so they run in this glibc-hosted program; the slow paths' callees are stubs that
            // abort, and the driver calls the mutex functions by their own names, not glibc's.
            if (ok)
            {
                char drv[PATH_MAX], drv_o[PATH_MAX], exe_w[PATH_MAX], exe_c[PATH_MAX], out_w[PATH_MAX], out_c[PATH_MAX];
                snprintf(drv, sizeof(drv), "%s/musl_run.c", cfg->tmp_dir);
                snprintf(drv_o, sizeof(drv_o), "%s/musl_run.o", cfg->tmp_dir);
                snprintf(exe_w, sizeof(exe_w), "%s/musl_run_wf", cfg->tmp_dir);
                snprintf(exe_c, sizeof(exe_c), "%s/musl_run_c0", cfg->tmp_dir);
                snprintf(out_w, sizeof(out_w), "%s/musl_run_wf.out", cfg->tmp_dir);
                snprintf(out_c, sizeof(out_c), "%s/musl_run_c0.out", cfg->tmp_dir);
                wf_write_text(drv,
                    "#include <stdio.h>\n#include <stdint.h>\n#include <stddef.h>\n#include <stdlib.h>\n"
                    "extern int strverscmp(const char*, const char*);\n"
                    "extern char* __crypt_sha256(const char*, const char*, char*);\n"
                    "extern void* bsearch(const void*, const void*, size_t, size_t, int(*)(const void*, const void*));\n"
                    "extern int __pthread_mutex_lock(void*);\n"
                    "extern int __pthread_mutex_trylock(void*);\n"
                    "extern int __pthread_mutex_unlock(void*);\n"
                    "extern int pthread_spin_lock(volatile int*);\n"
                    "extern int pthread_spin_trylock(volatile int*);\n"
                    "extern int pthread_spin_unlock(volatile int*);\n"
                    "int __pthread_mutex_timedlock(void* m, const void* t) { (void)m; (void)t; abort(); }\n"
                    "void __vm_lock(void) { abort(); }\n"
                    "void __vm_unlock(void) { abort(); }\n"
                    "static int cmp_i(const void* a, const void* b) { int x=*(const int*)a, y=*(const int*)b; return (x>y)-(x<y); }\n"
                    "int main(void) {\n"
                    "    char out[256];\n"
                    "    const char* h = __crypt_sha256(\"wavefront-zen5\", \"$5$rounds=1000$saltsalt\", out);\n"
                    "    int arr[8] = { 3, 7, 11, 19, 23, 31, 41, 59 };\n"
                    "    int key = 31;\n"
                    "    int* f = (int*)bsearch(&key, arr, 8, sizeof(int), cmp_i);\n"
                    "    printf(\"%s|%d|%d|%d\\n\", h ? h : \"NULL\", strverscmp(\"v1.10\", \"v1.2\") > 0, strverscmp(\"a09\", \"a10\") < 0, f ? *f : -1);\n"
                    "    _Alignas(8) int m[10] = { 0 };\n"
                    "    int r[7];\n"
                    "    r[0] = __pthread_mutex_lock(m);\n"
                    "    r[1] = __pthread_mutex_trylock(m);\n"
                    "    r[2] = __pthread_mutex_unlock(m);\n"
                    "    r[3] = __pthread_mutex_trylock(m);\n"
                    "    r[4] = __pthread_mutex_unlock(m);\n"
                    "    r[5] = __pthread_mutex_lock(m);\n"
                    "    r[6] = __pthread_mutex_unlock(m);\n"
                    "    printf(\"mutex %d %d %d %d %d %d %d word %d\\n\", r[0], r[1], r[2], r[3], r[4], r[5], r[6], m[1]);\n"
                    "    volatile int s = 0;\n"
                    "    r[0] = pthread_spin_lock(&s);\n"
                    "    r[1] = pthread_spin_trylock(&s);\n"
                    "    r[2] = pthread_spin_unlock(&s);\n"
                    "    r[3] = pthread_spin_trylock(&s);\n"
                    "    r[4] = pthread_spin_unlock(&s);\n"
                    "    printf(\"spin %d %d %d %d %d word %d\\n\", r[0], r[1], r[2], r[3], r[4], s);\n"
                    "    return 0;\n"
                    "}\n");
                static const char* const run_units[9] = {
                    "string/strverscmp",
                    "crypt/crypt_sha256",
                    "stdlib/bsearch",
                    "thread/pthread_mutex_lock",
                    "thread/pthread_mutex_trylock",
                    "thread/pthread_mutex_unlock",
                    "thread/pthread_spin_lock",
                    "thread/pthread_spin_trylock",
                    "thread/pthread_spin_unlock",
                };
                char o_w[9][PATH_MAX];
                char o_c[9][PATH_MAX];
                char* lw[13];
                char* lc[13];
                uint32_t nl = 0u;
                lw[nl] = drv_o;
                lc[nl] = drv_o;
                nl += 1u;
                bool run_ok = true;
                for (uint32_t u = 0u; run_ok && u < 9u; u += 1u)
                {
                    const char* const base = strrchr(run_units[u], '/') + 1;
                    char src[PATH_MAX];
                    snprintf(src, sizeof(src), "%s/libc/musl/src/%s.c", cfg->corpus, run_units[u]);
                    snprintf(o_w[u], sizeof(o_w[u]), "%s/%s.o", d_b, base);
                    snprintf(o_c[u], sizeof(o_c[u]), "%s/%s_c0.o", cfg->tmp_dir, base);
                    char* cc[] = { (char*)cfg->clang_bin, "-O0", "-w", "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700", i0, i1, i2, i3, i4, i5, i6, "-c", src, "-o", o_c[u], NULL };
                    run_ok = wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
                    lw[nl] = o_w[u];
                    lc[nl] = o_c[u];
                    nl += 1u;
                }
                lw[nl] = "-o";
                lc[nl] = "-o";
                lw[nl + 1u] = exe_w;
                lc[nl + 1u] = exe_c;
                lw[nl + 2u] = NULL;
                lc[nl + 2u] = NULL;
                // The harness compiles once, so that both links take objects alone, as buster-ld's do.
                char* c4[] = { (char*)cfg->clang_bin, "-w", "-c", drv, "-o", drv_o, NULL };
                char* rw[] = { exe_w, NULL };
                char* rc[] = { exe_c, NULL };
                if (!run_ok ||
                    wf_run_proc(c4, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 ||
                    !wf_link(cfg, lw, false, cfg->tmp_dir, log, 30u) ||
                    !wf_link(cfg, lc, true, cfg->tmp_dir, log, 30u) ||
                    wf_run_proc(rw, cfg->tmp_dir, "/dev/null", out_w, log, NULL, 0u, 15u) != 0 ||
                    wf_run_proc(rc, cfg->tmp_dir, "/dev/null", out_c, log, NULL, 0u, 15u) != 0 ||
                    !wf_files_equal(out_w, out_c))
                {
                    fprintf(stderr, "[musl] FAIL: musl run set (crypt_sha256/strverscmp/bsearch, mutex and spin lock/unlock/reacquire) mismatch\n");
                    wf_print_file_tail(log, 2048u);
                    ok = false;
                }
                ok = ok && wf_musl_driver_calls(drv_o) && wf_musl_defines(exe_w) && wf_musl_defines(exe_c);
                char* options[] = { "-w", "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700", i0, i1, i2, i3, i4, i5, i6 };
                ok = ok && wf_opt_musl(cfg, files, cnt, options, 12u, run_units, 9u, drv_o, out_c);
            }
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                free(files[i]);
            }
            if (ok)
            {
                printf("  [musl] %u/%u compiled, the inventory's names (batch==single on %u sampled by name + run set and mutex/spin lock smoke, whose executables define the musl functions they call, PASS)\n", cnt, cnt, checked);
            }
            result = ok;
        }
    }
    return result;
}

// Reads PATH completely into a malloc'd buffer, looping on short reads and EINTR (#6744).
static bool wf_rad_read_all(const char* path, uint8_t** out_buf, size_t* out_size)
{
    bool ok = false;
    uint8_t* buf = NULL;
    size_t size = 0u;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size >= 0)
        {
            size = (size_t)st.st_size;
            buf = malloc(size != 0u ? size : 1u);
            if (buf != NULL)
            {
                size_t got = 0u;
                ok = true;
                while (got < size && ok)
                {
                    const ssize_t r = read(fd, buf + got, size - got);
                    if (r > 0)
                    {
                        got += (size_t)r;
                    }
                    else if (r < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
        }
        close(fd);
    }
    if (!ok)
    {
        free(buf);
        buf = NULL;
        size = 0u;
    }
    *out_buf = buf;
    *out_size = size;
    return ok;
}

static size_t wf_rad_first_diff(const uint8_t* a, size_t na, const uint8_t* b, size_t nb)
{
    const size_t lim = na < nb ? na : nb;
    size_t i = 0u;
    while (i < lim && a[i] == b[i])
    {
        i += 1u;
    }
    return i;
}

static void wf_rad_print_window(const char* label, const uint8_t* buf, size_t size, size_t start, size_t count)
{
    fprintf(stderr, "  [rad]   %-10s [+%zu]:", label, start);
    if (start >= size)
    {
        fprintf(stderr, " <eof>\n");
    }
    else
    {
        const size_t end = start + count < size ? start + count : size;
        for (size_t i = start; i < end; i += 1u)
        {
            fprintf(stderr, " %02x", buf[i]);
        }
        fprintf(stderr, "\n");
    }
}

// Prints which builds differed, both sizes, both SHA-256 hashes, and the first differing offset with nearby bytes (#6744).
static void wf_rad_report_mismatch(
    const char* test_name, const char* build_a, const char* path_a, const char* build_b, const char* path_b)
{
    uint8_t* ba = NULL;
    uint8_t* bb = NULL;
    size_t na = 0u;
    size_t nb = 0u;
    const bool oa = wf_rad_read_all(path_a, &ba, &na);
    const bool ob = wf_rad_read_all(path_b, &bb, &nb);
    fprintf(stderr, "[rad] FAIL: %s output mismatch (%s vs %s)\n", test_name, build_a, build_b);
    if (!oa || !ob)
    {
        fprintf(stderr, "  [rad]   could not read outputs (%s: %s, %s: %s)\n",
                build_a, oa ? "ok" : "read error", build_b, ob ? "ok" : "read error");
    }
    else
    {
        char ha[65];
        char hb[65];
        wf_sha256_hex(ba, na, ha);
        wf_sha256_hex(bb, nb, hb);
        fprintf(stderr, "  [rad]   %-10s: %zu bytes, sha256 %s\n", build_a, na, ha);
        fprintf(stderr, "  [rad]   %-10s: %zu bytes, sha256 %s\n", build_b, nb, hb);
        const size_t off = wf_rad_first_diff(ba, na, bb, nb);
        if (off < na || off < nb)
        {
            const size_t win_start = off >= 4u ? off - 4u : 0u;
            fprintf(stderr, "  [rad]   first diff at offset %zu (0x%zx):\n", off, off);
            wf_rad_print_window(build_a, ba, na, win_start, 16u);
            wf_rad_print_window(build_b, bb, nb, win_start, 16u);
        }
        else
        {
            fprintf(stderr, "  [rad]   re-read matches byte-for-byte (initial comparison saw a short read or transient I/O error)\n");
        }
    }
    free(ba);
    free(bb);
}

// Compares a program's rerun output against its first output and prints whether it changed (#6744).
// Returns 0 if unchanged, 1 if changed, -1 if the rerun or file read failed.
static int wf_rad_report_rerun(const char* build_name, const char* prev_path, const char* rerun_path, bool run_ok)
{
    int state = -1;
    if (!run_ok)
    {
        fprintf(stderr, "  [rad]   rerun %-10s: FAILED\n", build_name);
    }
    else
    {
        uint8_t* bp = NULL;
        uint8_t* br = NULL;
        size_t np = 0u;
        size_t nr = 0u;
        if (!wf_rad_read_all(prev_path, &bp, &np) || !wf_rad_read_all(rerun_path, &br, &nr))
        {
            fprintf(stderr, "  [rad]   rerun %-10s: read error\n", build_name);
        }
        else
        {
            char hr[65];
            wf_sha256_hex(br, nr, hr);
            const size_t off = wf_rad_first_diff(bp, np, br, nr);
            if (off == np && np == nr)
            {
                fprintf(stderr, "  [rad]   rerun %-10s: unchanged (%zu bytes, sha256 %s)\n", build_name, nr, hr);
                state = 0;
            }
            else
            {
                fprintf(stderr, "  [rad]   rerun %-10s: CHANGED (%zu -> %zu bytes, sha256 %s, first diff at offset %zu (0x%zx))\n",
                        build_name, np, nr, hr, off, off);
                state = 1;
            }
        }
        free(bp);
        free(br);
    }
    return state;
}

static void wf_rad_print_rerun_verdict(
    const char* build_a, int state_a, const char* rerun_a, const char* build_b, int state_b, const char* rerun_b)
{
    const char* const who = state_a == 1 && state_b == 1   ? "both changed"
                            : state_a == 1 && state_b == 0 ? build_a
                            : state_a == 0 && state_b == 1 ? build_b
                            : state_a == 0 && state_b == 0 ? "neither changed"
                                                           : "inconclusive (rerun failed)";
    if (state_a >= 0 && state_b >= 0)
    {
        const bool same_now = wf_files_equal(rerun_a, rerun_b);
        fprintf(stderr, "  [rad]   rerun verdict: %s%s (%s)\n",
                who, (state_a ^ state_b) == 1 ? " changed" : "",
                same_now ? "reruns now match" : "reruns still differ");
    }
    else
    {
        fprintf(stderr, "  [rad]   rerun verdict: %s\n", who);
    }
}

static bool wf_rad_run_rdi(
    const char* exe, const char* a1, const char* a2, const char* inp, const char* out_arg, const char* run_out,
    const char* dst_path, const char* run_dir, const char* log, const char* const* env_kv)
{
    unlink(run_out);
    char* av[10];
    uint32_t k = 0u;
    av[k++] = (char*)exe;
    av[k++] = (char*)a1;
    if (a2 != NULL)
    {
        av[k++] = (char*)a2;
    }
    av[k++] = (char*)inp;
    av[k++] = (char*)out_arg;
    av[k++] = "--thread_count:1";
    av[k] = NULL;
    return wf_run_proc(av, run_dir, "/dev/null", log, log, env_kv, 1u, 60u) == 0 && wf_copy_file(run_out, dst_path);
}

static bool wf_rad_run_t7(
    const char* radlink_exe, const char* radbin_exe, char* const* objs, const char* win_dir, const char* log,
    const char* const* env_kv, const char* cur_pe, const char* cur_rdi, const char* cur_pdb, const char* cur_pdbr,
    const char* dst_pe, const char* dst_rdi, const char* dst_pdbr, const char* dst_pdb)
{
    unlink(cur_pe);
    unlink(cur_rdi);
    unlink(cur_pdb);
    unlink(cur_pdbr);
    char* av[] = {
        (char*)radlink_exe,
        "/BREPRO", "/NODEFAULTLIB", "/ENTRY:mainCRTStartup", "/SUBSYSTEM:CONSOLE",
        "/DEBUG:FULL", "/RAD_DEBUG", "/RAD_WORKERS:1", "/OUT:windows.exe",
        objs[0], objs[1], objs[2], objs[3], objs[4], objs[5], objs[6], NULL,
    };
    char* conv[] = { (char*)radbin_exe, "--rdi", "windows.pdb", "--out:windows.pdb.rdi", "--thread_count:1", NULL };
    return wf_run_proc(av, win_dir, "/dev/null", log, log, env_kv, 1u, 60u) == 0 &&
           wf_run_proc(conv, win_dir, "/dev/null", log, log, env_kv, 1u, 60u) == 0 &&
           wf_copy_file(cur_pe, dst_pe) && wf_copy_file(cur_rdi, dst_rdi) && wf_copy_file(cur_pdbr, dst_pdbr) &&
           (dst_pdb == NULL || wf_copy_file(cur_pdb, dst_pdb));
}

// ---------------------------------------------------------------------------
// Gate 8: RAD Debugger (5 unity builds + assets + 8 official tests byte-equal)
// ---------------------------------------------------------------------------
static bool wf_gate_rad(const WfGateCfg* cfg)
{
    bool result;
    bool done = false;
    bool assets = false;
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/rad.log", cfg->tmp_dir);
    if (!wf_path_exists(cfg->rad_build))
    {
        fprintf(stderr, "[rad] FAIL: RAD tree not found at %s\n", cfg->rad_build);
        result = false;
    }
    else
    {
        static const char* const units[5] = {
            "metagen/metagen_main", "raddbg_server/raddbg_server_main",
            "radbin/radbin_main", "linker/lnk", "raddbg/raddbg_main",
        };
        static const char* const names[5] = { "metagen", "raddbg_server", "radbin", "radlink", "raddbg" };
        static const char* const b3_names[4] = { "sse2", "sse41", "avx2", "avx512" };

        char b3_o[4][PATH_MAX];
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            char src[PATH_MAX];
            snprintf(src, sizeof(src), "%s/src/third_party/blake3/blake3_%s_x86-64_unix.S", cfg->rad_tree, b3_names[i]);
            snprintf(b3_o[i], sizeof(b3_o[i]), "%s/b3_%s.o", cfg->tmp_dir, b3_names[i]);
            char* av[] = { (char*)cfg->clang_bin, "-c", src, "-o", b3_o[i], NULL };
            if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
            {
                fprintf(stderr, "[rad] FAIL: blake3 asm %s\n", b3_names[i]);
                result = false;
                done = true;
                break;
            }
        }
        if (!done)
        {
            char exe_wf[5][PATH_MAX], exe_c0[5][PATH_MAX];
            // The five clang -O0 reference compiles run at once (#5466): about 13.5 s one after another in a 4-CPU
            // container, 5.7 s (raddbg's) together. Each unit's turn below waits for its own; each has its own log.
            pid_t c0_pid[5];
            char c0_log[5][PATH_MAX];
            for (uint32_t u = 0u; u < 5u; u += 1u)
            {
                char rel_src[256], o_c0[PATH_MAX];
                snprintf(rel_src, sizeof(rel_src), "../src/%s.c", units[u]);
                snprintf(o_c0, sizeof(o_c0), "%s/rad_%s_c0.o", cfg->tmp_dir, names[u]);
                snprintf(c0_log[u], sizeof(c0_log[u]), "%s/rad_%s_c0.log", cfg->tmp_dir, names[u]);
                char* av[64] = {
                    (char*)cfg->clang_bin, "-c", "-w", "-O0", "-g", "-mcx16",
                };
                (void)wf_rad_args(cfg, av, 6u, rel_src, o_c0);
                c0_pid[u] = wf_spawn_proc(av, cfg->rad_build, NULL, c0_log[u], c0_log[u], NULL, 0u, 240u);
            }
            for (uint32_t u = 0u; !done && u < 5u; u += 1u)
            {
                char rel_src[256], o_wf[PATH_MAX], o_c0[PATH_MAX];
                snprintf(rel_src, sizeof(rel_src), "../src/%s.c", units[u]);
                snprintf(o_wf, sizeof(o_wf), "%s/rad_%s_wf.o", cfg->tmp_dir, names[u]);
                snprintf(o_c0, sizeof(o_c0), "%s/rad_%s_c0.o", cfg->tmp_dir, names[u]);
                snprintf(exe_wf[u], sizeof(exe_wf[u]), "%s/rad_%s_wf", cfg->tmp_dir, names[u]);
                snprintf(exe_c0[u], sizeof(exe_c0[u]), "%s/rad_%s_c0", cfg->tmp_dir, names[u]);

                for (uint32_t who = 0u; who < 2u; who += 1u)
                {
                    char* av[64] = {
                        who == 0u ? (char*)cfg->wf_cc_bin : (char*)cfg->clang_bin,
                        "-c", "-w", "-O0", "-g", "-mcx16",
                    };
                    (void)wf_rad_args(cfg, av, 6u, rel_src, who == 0u ? o_wf : o_c0);
                    int status;
                    if (who == 0u)
                    {
                        status = wf_run_proc(av, cfg->rad_build, NULL, log, log, NULL, 0u, 240u);
                    }
                    else
                    {
                        status = wf_wait_proc(c0_pid[u]);
                        c0_pid[u] = -1;
                    }
                    if (status != 0)
                    {
                        fprintf(stderr, "[rad] FAIL: compile %s (%s)\n", names[u], who == 0u ? "wf" : "clang0");
                        wf_print_file_tail(who == 0u ? log : c0_log[u], 2048u);
                        result = false;
                        done = true;
                        break;
                    }
                    char* lk[32];
                    uint32_t k = 0u;
                    lk[k++] = "-Wl,--start-group";
                    lk[k++] = who == 0u ? o_wf : o_c0;
                    for (uint32_t b = 0u; b < 4u; b += 1u)
                    {
                        lk[k++] = b3_o[b];
                    }
                    lk[k++] = "-latomic";
                    lk[k++] = "-Wl,--end-group";
                    lk[k++] = "-lpthread";
                    lk[k++] = "-lm";
                    lk[k++] = "-lrt";
                    lk[k++] = "-ldl";
                    if (u == 4u)
                    {
                        lk[k++] = "-lX11";
                        lk[k++] = "-lXext";
                        lk[k++] = "-lXfixes";
                        lk[k++] = "-lXrandr";
                        lk[k++] = "-lGL";
                        lk[k++] = "-lEGL";
                        lk[k++] = "-lfreetype";
                    }
                    lk[k++] = "-o";
                    lk[k++] = who == 0u ? exe_wf[u] : exe_c0[u];
                    lk[k] = NULL;
                    if (!wf_link(cfg, lk, who != 0u, cfg->tmp_dir, log, 60u))
                    {
                        fprintf(stderr, "[rad] FAIL: link %s (%s)\n", names[u], who == 0u ? "wf" : "clang0");
                        wf_print_file_tail(log, 2048u);
                        result = false;
                        done = true;
                        break;
                    }
                }
            }
            for (uint32_t u = 0u; u < 5u; u += 1u)
            {
                // A unit that failed earlier left the later reference compiles running.
                if (c0_pid[u] >= 0)
                {
                    (void)wf_wait_proc(c0_pid[u]);
                }
            }
            if (!done)
            {
                // Also compile raddbg-assets.c
                char assets_c[PATH_MAX], assets_o[PATH_MAX];
                snprintf(assets_c, sizeof(assets_c), "%s/raddbg-assets.c", cfg->rad_root);
                snprintf(assets_o, sizeof(assets_o), "%s/raddbg_assets_wf.o", cfg->tmp_dir);
                // The 9700X's tree carries the assets unit beside its headers; a pinned checkout has none.
                assets = wf_path_exists(assets_c);
                if (assets)
                {
                    char* av[] = { (char*)cfg->wf_cc_bin, "-c", "-w", assets_c, "-o", assets_o, NULL };
                    if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) != 0)
                    {
                        fprintf(stderr, "[rad] FAIL: raddbg-assets.c\n");
                        result = false;
                        done = true;
                    }
                }
                if (!done)
                {
                    // Run all 8 official RAD Debugger tests sequentially in same DIR/run!
                    char run_dir[PATH_MAX];
                    snprintf(run_dir, sizeof(run_dir), "%s/rad_run", cfg->tmp_dir);
                    wf_mkdir_p(run_dir);
                    char home_env[PATH_MAX + 16];
                    snprintf(home_env, sizeof(home_env), "HOME=%s", run_dir);
                    const char* env_kv[1] = { home_env };

                    // Test 1: metagen on copied src/ without generated files
                    {
                        char mg_c[PATH_MAX], mg_w[PATH_MAX], cmd[PATH_MAX * 2];
                        snprintf(mg_c, sizeof(mg_c), "%s/mg_c0", cfg->tmp_dir);
                        snprintf(mg_w, sizeof(mg_w), "%s/mg_wf", cfg->tmp_dir);
                        for (uint32_t who = 0u; who < 2u; who += 1u)
                        {
                            const char* dst = who == 0u ? mg_c : mg_w;
                            snprintf(cmd, sizeof(cmd),
                                     "rm -rf '%s' && mkdir -p '%s/build' && cp -a '%s/src' '%s/src' && "
                                     "find '%s/src' -type d -name generated -exec rm -rf {} + && "
                                     "cp '%s' '%s/build/metagen' && (cd '%s/build' && HOME='%s' ./metagen >/dev/null 2>&1) && rm -f '%s/build/metagen'",
                                     dst, dst, cfg->rad_tree, dst, dst,
                                     who == 0u ? exe_c0[0] : exe_wf[0], dst, dst, dst, dst);
                            char* sh[] = { "bash", "-c", cmd, NULL };
                            if (wf_run_proc(sh, cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 60u) != 0)
                            {
                                fprintf(stderr, "[rad] FAIL: Test 1 metagen failed (who=%u)\n", who);
                                result = false;
                                done = true;
                                break;
                            }
                        }
                        if (!done)
                        {
                            snprintf(cmd, sizeof(cmd), "diff -rq '%s/src' '%s/src'", mg_c, mg_w);
                            char* sh[] = { "bash", "-c", cmd, NULL };
                            if (wf_run_proc(sh, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
                            {
                                fprintf(stderr, "[rad] FAIL: Test 1 metagen output differs\n");
                                result = false;
                                done = true;
                            }
                        }
                    }
                    if (!done)
                    {
                        // Tests 2..6: radbin --rdi (radbin, raddbg_server, raddbg), --breakpad raddbg_server, raddbg --bin --rdi raddbg_server
                        static const struct
                        {
                            const char* name;
                            uint32_t prog;
                            uint32_t inp;
                            const char* a1;
                            const char* a2;
                            const char* out;
                        } rdi_tests[5] = {
                            { "T2 radbin --rdi radbin", 2u, 2u, "--rdi", NULL, "out.rdi" },
                            { "T3 radbin --rdi server", 2u, 1u, "--rdi", NULL, "out.rdi" },
                            { "T4 radbin --rdi raddbg", 2u, 4u, "--rdi", NULL, "out.rdi" },
                            { "T5 radbin --breakpad server", 2u, 1u, "--breakpad", NULL, "out.sym" },
                            { "T6 raddbg --bin --rdi server", 4u, 1u, "--bin", "--rdi", "out.rdi" },
                        };
                        for (uint32_t t = 0u; !done && t < 5u; t += 1u)
                        {
                            char out_c[PATH_MAX], out_w[PATH_MAX], out_arg[PATH_MAX + 16];
                            snprintf(out_c, sizeof(out_c), "%s/rad_t%u_c0.bin", cfg->tmp_dir, t + 2u);
                            snprintf(out_w, sizeof(out_w), "%s/rad_t%u_wf.bin", cfg->tmp_dir, t + 2u);
                            snprintf(out_arg, sizeof(out_arg), "--out:%s/%s", run_dir, rdi_tests[t].out);
                            char run_out[PATH_MAX];
                            snprintf(run_out, sizeof(run_out), "%s/%s", run_dir, rdi_tests[t].out);
                            for (uint32_t who = 0u; who < 2u; who += 1u)
                            {
                                const char* const exe = who == 0u ? exe_c0[rdi_tests[t].prog] : exe_wf[rdi_tests[t].prog];
                                if (!wf_rad_run_rdi(exe, rdi_tests[t].a1, rdi_tests[t].a2, exe_c0[rdi_tests[t].inp], out_arg, run_out,
                                                    who == 0u ? out_c : out_w, run_dir, log, env_kv))
                                {
                                    fprintf(stderr, "[rad] FAIL: %s failed (who=%u)\n", rdi_tests[t].name, who);
                                    wf_print_file_tail(log, 2048u);
                                    result = false;
                                    done = true;
                                    break;
                                }
                            }
                            if (!done)
                            {
                                if (!wf_files_equal(out_c, out_w))
                                {
                                    wf_rad_report_mismatch(rdi_tests[t].name, "clang -O0", out_c, "buster-cc", out_w);
                                    char out_c2[PATH_MAX], out_w2[PATH_MAX];
                                    snprintf(out_c2, sizeof(out_c2), "%s/rad_t%u_c0_rerun.bin", cfg->tmp_dir, t + 2u);
                                    snprintf(out_w2, sizeof(out_w2), "%s/rad_t%u_wf_rerun.bin", cfg->tmp_dir, t + 2u);
                                    const bool ok_c2 = wf_rad_run_rdi(exe_c0[rdi_tests[t].prog], rdi_tests[t].a1, rdi_tests[t].a2,
                                                                      exe_c0[rdi_tests[t].inp], out_arg, run_out, out_c2, run_dir, log, env_kv);
                                    const bool ok_w2 = wf_rad_run_rdi(exe_wf[rdi_tests[t].prog], rdi_tests[t].a1, rdi_tests[t].a2,
                                                                      exe_c0[rdi_tests[t].inp], out_arg, run_out, out_w2, run_dir, log, env_kv);
                                    const int sc = wf_rad_report_rerun("clang -O0", out_c, out_c2, ok_c2);
                                    const int sw = wf_rad_report_rerun("buster-cc", out_w, out_w2, ok_w2);
                                    wf_rad_print_rerun_verdict("clang -O0", sc, out_c2, "buster-cc", sw, out_w2);
                                    result = false;
                                    done = true;
                                    break;
                                }
                            }
                        }
                        if (!done)
                        {
                            // Tests 7 & 8: radlink /BREPRO on 7 Windows COFF objects (sequential in run_dir!) + radbin --rdi of PDB
                            {
                                char win_dir[PATH_MAX];
                                snprintf(win_dir, sizeof(win_dir), "%s/win_run", cfg->tmp_dir);
                                wf_mkdir_p(win_dir);
                                char* objs[7];
                                char obj_bufs[7][PATH_MAX];
                                for (uint32_t u = 0u; u < 7u; u += 1u)
                                {
                                    char src[PATH_MAX], body[1024];
                                    snprintf(src, sizeof(src), "%s/u%u.c", win_dir, u);
                                    snprintf(obj_bufs[u], sizeof(obj_bufs[u]), "u%u.obj", u);
                                    objs[u] = obj_bufs[u];
                                    if (u < 5u)
                                    {
                                        snprintf(body, sizeof(body),
                                                 "struct S%u { int a; int b; };\nint chain%u(int x) { struct S%u s = { x + %u, x ^ %u }; return s.a * 3 + s.b; }\n",
                                                 u, u, u, u + 1u, u * 17u + 5u);
                                    }
                                    else if (u == 5u)
                                    {
                                        snprintf(body, sizeof(body),
                                                 "int chain0(int); int chain1(int); int chain2(int); int chain3(int); int chain4(int);\n"
                                                 "int mainCRTStartup(void) { int t = 1; t += chain0(t); t += chain1(t); t += chain2(t); t += chain3(t); t += chain4(t); return t & 0xff; }\n");
                                    }
                                    else
                                    {
                                        snprintf(body, sizeof(body), "int _fltused = 0;\n");
                                    }
                                    wf_write_text(src, body);
                                    char obj_full[PATH_MAX];
                                    snprintf(obj_full, sizeof(obj_full), "%s/u%u.obj", win_dir, u);
                                    char* av[] = {
                                        (char*)cfg->clang_bin, "--target=x86_64-pc-windows-msvc", "-c", "-O0", "-g", "-gcodeview",
                                        "-fno-builtin", "-fno-stack-protector", "-w", src, "-o", obj_full, NULL,
                                    };
                                    if (wf_run_proc(av, win_dir, NULL, log, log, NULL, 0u, 30u) != 0)
                                    {
                                        fprintf(stderr, "[rad] FAIL: Windows COFF compile u%u.c\n", u);
                                        result = false;
                                        done = true;
                                        break;
                                    }
                                }
                                if (!done)
                                {
                                    char pe_c[PATH_MAX], pe_w[PATH_MAX], rdi_c[PATH_MAX], rdi_w[PATH_MAX], pdbr_c[PATH_MAX], pdbr_w[PATH_MAX];
                                    char pdb_c_copy[PATH_MAX];
                                    snprintf(pe_c, sizeof(pe_c), "%s/win_c0.exe", cfg->tmp_dir);
                                    snprintf(pe_w, sizeof(pe_w), "%s/win_wf.exe", cfg->tmp_dir);
                                    snprintf(rdi_c, sizeof(rdi_c), "%s/win_c0.rdi", cfg->tmp_dir);
                                    snprintf(rdi_w, sizeof(rdi_w), "%s/win_wf.rdi", cfg->tmp_dir);
                                    snprintf(pdbr_c, sizeof(pdbr_c), "%s/win_pdb_c0.rdi", cfg->tmp_dir);
                                    snprintf(pdbr_w, sizeof(pdbr_w), "%s/win_pdb_wf.rdi", cfg->tmp_dir);
                                    snprintf(pdb_c_copy, sizeof(pdb_c_copy), "%s/win_c0.pdb", cfg->tmp_dir);
                                    char cur_pe[PATH_MAX], cur_rdi[PATH_MAX], cur_pdb[PATH_MAX], cur_pdbr[PATH_MAX];
                                    snprintf(cur_pe, sizeof(cur_pe), "%s/windows.exe", win_dir);
                                    snprintf(cur_rdi, sizeof(cur_rdi), "%s/windows.rdi", win_dir);
                                    snprintf(cur_pdb, sizeof(cur_pdb), "%s/windows.pdb", win_dir);
                                    snprintf(cur_pdbr, sizeof(cur_pdbr), "%s/windows.pdb.rdi", win_dir);

                                    for (uint32_t who = 0u; who < 2u; who += 1u)
                                    {
                                        if (!wf_rad_run_t7(who == 0u ? exe_c0[3] : exe_wf[3], exe_c0[2], objs, win_dir, log, env_kv,
                                                           cur_pe, cur_rdi, cur_pdb, cur_pdbr,
                                                           who == 0u ? pe_c : pe_w, who == 0u ? rdi_c : rdi_w,
                                                           who == 0u ? pdbr_c : pdbr_w, who == 0u ? pdb_c_copy : NULL))
                                        {
                                            fprintf(stderr, "[rad] FAIL: T7 radlink failed (who=%u)\n", who);
                                            wf_print_file_tail(log, 2048u);
                                            result = false;
                                            done = true;
                                            break;
                                        }
                                    }
                                    if (!done)
                                    {
                                        const bool pe_eq = wf_files_equal(pe_c, pe_w);
                                        const bool rdi_eq = wf_files_equal(rdi_c, rdi_w);
                                        const bool pdbr_eq = wf_files_equal(pdbr_c, pdbr_w);
                                        if (!pe_eq || !rdi_eq || !pdbr_eq)
                                        {
                                            char pe_c2[PATH_MAX], pe_w2[PATH_MAX], rdi_c2[PATH_MAX], rdi_w2[PATH_MAX], pdbr_c2[PATH_MAX], pdbr_w2[PATH_MAX];
                                            snprintf(pe_c2, sizeof(pe_c2), "%s/win_c0_rerun.exe", cfg->tmp_dir);
                                            snprintf(pe_w2, sizeof(pe_w2), "%s/win_wf_rerun.exe", cfg->tmp_dir);
                                            snprintf(rdi_c2, sizeof(rdi_c2), "%s/win_c0_rerun.rdi", cfg->tmp_dir);
                                            snprintf(rdi_w2, sizeof(rdi_w2), "%s/win_wf_rerun.rdi", cfg->tmp_dir);
                                            snprintf(pdbr_c2, sizeof(pdbr_c2), "%s/win_pdb_c0_rerun.rdi", cfg->tmp_dir);
                                            snprintf(pdbr_w2, sizeof(pdbr_w2), "%s/win_pdb_wf_rerun.rdi", cfg->tmp_dir);
                                            const bool ok_c2 = wf_rad_run_t7(exe_c0[3], exe_c0[2], objs, win_dir, log, env_kv,
                                                                             cur_pe, cur_rdi, cur_pdb, cur_pdbr, pe_c2, rdi_c2, pdbr_c2, NULL);
                                            const bool ok_w2 = wf_rad_run_t7(exe_wf[3], exe_c0[2], objs, win_dir, log, env_kv,
                                                                             cur_pe, cur_rdi, cur_pdb, cur_pdbr, pe_w2, rdi_w2, pdbr_w2, NULL);
                                            const struct
                                            {
                                                const char* label;
                                                bool eq;
                                                const char* c1;
                                                const char* w1;
                                                const char* c2;
                                                const char* w2;
                                            } parts[3] = {
                                                { "T7 radlink PE", pe_eq, pe_c, pe_w, pe_c2, pe_w2 },
                                                { "T7 radlink RDI", rdi_eq, rdi_c, rdi_w, rdi_c2, rdi_w2 },
                                                { "T7 radlink PDB-RDI", pdbr_eq, pdbr_c, pdbr_w, pdbr_c2, pdbr_w2 },
                                            };
                                            for (uint32_t pi = 0u; pi < 3u; pi += 1u)
                                            {
                                                if (!parts[pi].eq)
                                                {
                                                    wf_rad_report_mismatch(parts[pi].label, "clang -O0", parts[pi].c1, "buster-cc", parts[pi].w1);
                                                    const int sc = wf_rad_report_rerun("clang -O0", parts[pi].c1, parts[pi].c2, ok_c2);
                                                    const int sw = wf_rad_report_rerun("buster-cc", parts[pi].w1, parts[pi].w2, ok_w2);
                                                    wf_rad_print_rerun_verdict("clang -O0", sc, parts[pi].c2, "buster-cc", sw, parts[pi].w2);
                                                }
                                            }
                                            result = false;
                                            done = true;
                                        }
                                        else
                                        {
                                            // T8: radbin --rdi of clang's PDB
                                            char t8_c[PATH_MAX], t8_w[PATH_MAX], t8_out[PATH_MAX];
                                            snprintf(t8_c, sizeof(t8_c), "%s/t8_c0.rdi", cfg->tmp_dir);
                                            snprintf(t8_w, sizeof(t8_w), "%s/t8_wf.rdi", cfg->tmp_dir);
                                            snprintf(t8_out, sizeof(t8_out), "%s/pdb.rdi", win_dir);
                                            for (uint32_t who = 0u; who < 2u; who += 1u)
                                            {
                                                if (!wf_rad_run_rdi(who == 0u ? exe_c0[2] : exe_wf[2], "--rdi", NULL, pdb_c_copy,
                                                                    "--out:pdb.rdi", t8_out, who == 0u ? t8_c : t8_w, win_dir, log, env_kv))
                                                {
                                                    fprintf(stderr, "[rad] FAIL: T8 radbin --rdi PDB failed (who=%u)\n", who);
                                                    result = false;
                                                    done = true;
                                                    break;
                                                }
                                            }
                                            if (!done)
                                            {
                                                if (!wf_files_equal(t8_c, t8_w))
                                                {
                                                    wf_rad_report_mismatch("T8 radbin --rdi PDB", "clang -O0", t8_c, "buster-cc", t8_w);
                                                    char t8_c2[PATH_MAX], t8_w2[PATH_MAX];
                                                    snprintf(t8_c2, sizeof(t8_c2), "%s/t8_c0_rerun.rdi", cfg->tmp_dir);
                                                    snprintf(t8_w2, sizeof(t8_w2), "%s/t8_wf_rerun.rdi", cfg->tmp_dir);
                                                    const bool ok_c2 = wf_rad_run_rdi(exe_c0[2], "--rdi", NULL, pdb_c_copy,
                                                                                      "--out:pdb.rdi", t8_out, t8_c2, win_dir, log, env_kv);
                                                    const bool ok_w2 = wf_rad_run_rdi(exe_wf[2], "--rdi", NULL, pdb_c_copy,
                                                                                      "--out:pdb.rdi", t8_out, t8_w2, win_dir, log, env_kv);
                                                    const int sc = wf_rad_report_rerun("clang -O0", t8_c, t8_c2, ok_c2);
                                                    const int sw = wf_rad_report_rerun("buster-cc", t8_w, t8_w2, ok_w2);
                                                    wf_rad_print_rerun_verdict("clang -O0", sc, t8_c2, "buster-cc", sw, t8_w2);
                                                    result = false;
                                                    done = true;
                                                }
                                                else if (!wf_opt_rad(cfg, units, names, objs))
                                                {
                                                    result = false;
                                                    done = true;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            if (!done)
                            {
                                result = true;
                                printf("  [rad] 5/5 unity builds%s + 8/8 official RAD tests PASS byte-equal\n", assets ? " + raddbg-assets" : "");
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Gate 9: ASan + UBSan (and leaks) sweep across --test, SQLite0/14, Lua, RAD, musl, c-testsuite
// ---------------------------------------------------------------------------
// The sanitizer sweep of the san, msan and tsan gates (#5467): BIN, a driver built with WHAT, over --test and the
// corpora, under ENV, its log TAG.log. A failure names the unit and WHAT and prints the log's tail.
static bool wf_san_sweep(const WfGateCfg* cfg, const char* tag, const char* what, const char* bin, const char* const* env, uint32_t env_cnt)
{
    bool result;
    bool done = false;
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/%s.log", cfg->tmp_dir, tag);
    // 9a. --test
    {
        char* av[] = { (char*)bin, "--test", NULL };
        if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, env, env_cnt, 180u) != 0)
        {
            fprintf(stderr, "[%s] FAIL: --test under %s:\n", tag, what);
            wf_print_file_tail(log, 4096u);
            result = false;
            done = true;
        }
    }
    if (!done)
    {
        // 9b. SQLite0 + SQLite14
        {
            // One directory that doesn't exist and one that is given twice (#6574).
            char sql_inc[PATH_MAX + 32], sql_again[PATH_MAX + 32], sql_c[PATH_MAX], out_o[PATH_MAX];
            snprintf(sql_inc, sizeof(sql_inc), "-I%s/sqlite", cfg->corpus);
            snprintf(sql_again, sizeof(sql_again), "-I%s/sqlite/.", cfg->corpus);
            snprintf(sql_c, sizeof(sql_c), "%s/sqlite/sqlite3.c", cfg->corpus);
            snprintf(out_o, sizeof(out_o), "%s/san_sql.o", cfg->tmp_dir);
            char* av[] = {
                (char*)bin, "-w", "-c", sql_inc, "-Inone", sql_again,
                "-DSQLITE_ENABLE_FTS4", "-DSQLITE_ENABLE_FTS5", "-DSQLITE_ENABLE_RTREE",
                "-DSQLITE_ENABLE_MATH_FUNCTIONS", "-DSQLITE_THREADSAFE=0",
                sql_c, "-o", out_o, NULL,
            };
            if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, env, env_cnt, 120u) != 0)
            {
                fprintf(stderr, "[%s] FAIL: sqlite3.c under %s:\n", tag, what);
                wf_print_file_tail(log, 4096u);
                result = false;
                done = true;
            }
        }
        if (!done)
        {
            // 9c. Lua 33u batch
            {
                char* files[128];
                uint32_t cnt = 0u;
                DIR* const d = opendir(cfg->lua_src);
                struct dirent* de = NULL;
                while (d != NULL && (de = readdir(d)) != NULL)
                {
                    const size_t n = strlen(de->d_name);
                    if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && strcmp(de->d_name, "luac.c") != 0 && cnt < 128u)
                    {
                        char full[PATH_MAX];
                        snprintf(full, sizeof(full), "%s/%s", cfg->lua_src, de->d_name);
                        files[cnt++] = strdup(full);
                    }
                }
                if (d != NULL)
                {
                    closedir(d);
                }
                char* av[160];
                uint32_t k = 0u;
                av[k++] = (char*)bin;
                av[k++] = "-w";
                av[k++] = "-std=gnu99";
                av[k++] = "-DLUA_COMPAT_5_3";
                av[k++] = "-DLUA_USE_LINUX";
                av[k++] = "--no-write";
                av[k++] = "-c";
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    av[k++] = files[i];
                }
                av[k] = NULL;
                const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, env, env_cnt, 120u);
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    free(files[i]);
                }
                if (rc != 0)
                {
                    fprintf(stderr, "[%s] FAIL: Lua batch under %s:\n", tag, what);
                    wf_print_file_tail(log, 4096u);
                    result = false;
                    done = true;
                }
            }
            if (!done)
            {
                // 9d. RAD raddbg_main.c
                {
                    char out_o[PATH_MAX];
                    snprintf(out_o, sizeof(out_o), "%s/san_rad.o", cfg->tmp_dir);
                    {
                        char* av[64] = {
                            (char*)bin, "-c", "-w", "-O0", "-mcx16",
                        };
                        (void)wf_rad_args(cfg, av, 5u, "../src/raddbg/raddbg_main.c", out_o);
                        if (wf_run_proc(av, cfg->rad_build, NULL, log, log, env, env_cnt, 300u) != 0)
                        {
                            fprintf(stderr, "[%s] FAIL: RAD raddbg_main.c under %s:\n", tag, what);
                            wf_print_file_tail(log, 4096u);
                            result = false;
                            done = true;
                        }
                    }
                }
                if (!done)
                {
                    // 9e. musl 1,336u batch
                    {
                        char* files[2048];
                        uint32_t cnt = 0u;
                        const bool inventory = wf_musl_units(cfg, tag, files, 2048u, &cnt);
                        char i0[PATH_MAX], i1[PATH_MAX], i2[PATH_MAX], i3[PATH_MAX], i4[PATH_MAX], i5[PATH_MAX], i6[PATH_MAX];
                        snprintf(i0, sizeof(i0), "-I%s/libc/musl/arch/x86_64", cfg->corpus);
                        snprintf(i1, sizeof(i1), "-I%s/libc/musl/arch/generic", cfg->corpus);
                        snprintf(i2, sizeof(i2), "-I%s/musl-generated/obj/src/internal", cfg->corpus);
                        snprintf(i3, sizeof(i3), "-I%s/libc/musl/src/include", cfg->corpus);
                        snprintf(i4, sizeof(i4), "-I%s/libc/musl/src/internal", cfg->corpus);
                        snprintf(i5, sizeof(i5), "-I%s/musl-generated/obj/include", cfg->corpus);
                        snprintf(i6, sizeof(i6), "-I%s/libc/musl/include", cfg->corpus);
                        char* av[2100];
                        uint32_t k = 0u;
                        av[k++] = (char*)bin;
                        av[k++] = "-w";
                        av[k++] = "-std=c99";
                        av[k++] = "-nostdinc";
                        av[k++] = "-ffreestanding";
                        av[k++] = "-D_XOPEN_SOURCE=700";
                        av[k++] = i0;
                        av[k++] = i1;
                        av[k++] = i2;
                        av[k++] = i3;
                        av[k++] = i4;
                        av[k++] = i5;
                        av[k++] = i6;
                        av[k++] = "--no-write";
                        av[k++] = "-c";
                        for (uint32_t i = 0u; i < cnt; i += 1u)
                        {
                            av[k++] = files[i];
                        }
                        av[k] = NULL;
                        const int rc = !inventory ? 1 : wf_run_proc(av, cfg->tmp_dir, NULL, log, log, env, env_cnt, 180u);
                        for (uint32_t i = 0u; i < cnt; i += 1u)
                        {
                            free(files[i]);
                        }
                        if (rc != 0)
                        {
                            fprintf(stderr, "[%s] FAIL: musl 1,336u batch under %s:\n", tag, what);
                            wf_print_file_tail(log, 4096u);
                            result = false;
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        // 9f. c-testsuite 220 batch
                        {
                            char* files[512];
                            uint32_t cnt = 0u;
                            DIR* const d = opendir(cfg->ctest);
                            struct dirent* de = NULL;
                            while (d != NULL && (de = readdir(d)) != NULL)
                            {
                                const size_t n = strlen(de->d_name);
                                if (n > 2u && de->d_name[0] >= '0' && de->d_name[0] <= '9' && strcmp(de->d_name + n - 2u, ".c") == 0 && cnt < 512u)
                                {
                                    char full[PATH_MAX];
                                    snprintf(full, sizeof(full), "%s/%s", cfg->ctest, de->d_name);
                                    files[cnt++] = strdup(full);
                                }
                            }
                            if (d != NULL)
                            {
                                closedir(d);
                            }
                            char* av[600];
                            uint32_t k = 0u;
                            av[k++] = (char*)bin;
                            av[k++] = "-w";
                            av[k++] = "--no-write";
                            av[k++] = "-c";
                            for (uint32_t i = 0u; i < cnt; i += 1u)
                            {
                                av[k++] = files[i];
                            }
                            av[k] = NULL;
                            const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, env, env_cnt, 120u);
                            for (uint32_t i = 0u; i < cnt; i += 1u)
                            {
                                free(files[i]);
                            }
                            if (rc != 0)
                            {
                                fprintf(stderr, "[%s] FAIL: c-testsuite 220 batch under %s:\n", tag, what);
                                wf_print_file_tail(log, 4096u);
                                result = false;
                                done = true;
                            }
                        }
                        if (!done)
                        {
                            // 9g. The value fixtures: wide.c (#5310), zero_fill.c (#5315), splice_skip.c's
                            // logical-line checks in skipped groups and include guards (#5293), splice_token.c's
                            // joining splices, whose rewrite writes the source in place (#5312), splice_comment.c's in
                            // comment ends, #define and pragmas (#5968, #5969, #5970), splice_stringize.c's
                            // splices in # operands (#5893), t1l_pp.c (#5322),
                            // hide_chain.c's hide-set chains (#5372), paren_depth.c's 255-deep parentheses (#5373),
                            // macro_nest.c's macro arguments nested past the expander's stack frames (#5378),
                            // brace_depth.c's compound statements 253 deep (#5418), cl_elide.c's unsized compound
                            // literals of aggregates (#5421), scalar_excess.c's braced scalars with excess
                            // values (#5422), char_const.c's and char_residual.c's character constants (#5419,
                            // #5451), def_burst.c's #define burst prefetching and interning (#5271), uint_fold.c's
                            // typed constant expressions (#5495), line_sat.c's #line saturation (#5527),
                            // array_param.c's C17 array parameter qualifiers (#5531), and lazy_member.c / memb_sat.c /
                            // unity_grow.c (#5487 lazy member indexing, >32K saturation, packed inl_data growth),
                            // unwind.c (#5615 ordinary C/C++ unwind interoperability).
                            char vdir[PATH_MAX];
                            snprintf(vdir, sizeof(vdir), "%s/src/samples/compiler/values", cfg->repo);
                            static const char* const vunits[] = {
                                "aligned_args_callee",
                                "aligned_args_caller",
                                "aligned_results_callee",
                                "aligned_results_caller",
                                "array_literal",
                                "array_static",
                                "array_param",
                                "attr_place",
                                "brace_depth",
                                "builtins",
                                "builtin_convert",
                                "builtin_types",
                                "library_builtins",
                                "call_abi",
                                "callee_save",
                                "char_const",
                                "char_residual",
                                "cl_elide",
                                "compact_encode",
                                "complex_fold",
                                "cond",
                                "const_arith",
                                "const_contexts",
                                "const_values",
                                "decl_phrase",
                                "def_burst",
                                "dense",
                                "directive_name",
                                "directive_text",
                                "double_vector_callee",
                                "double_vector_caller",
                                "target_vec_abi_callee",
                                "target_vec_abi_caller",
                                "elide",
                                "float_once",
                                "fn_declarators",
                                "fold64",
                                "fold_reloc",
                                "generic_const",
                                "gnu_va_comma",
                                "hide_chain",
                                "holes",
                                "i128_array",
                                "empty_init",
                                "open_array_len",
                                "init_again",
                                "init_none",
                                "init_outer",
                                "init_places",
                                "init_range_gnu",
                                "init_range_struct",
                                "init_variables",
                                "init_walk",
                                "kr_declarator_callee",
                                "kr_declarator_caller",
                                "later_types",
                                "lazy_member",
                                "limits",
                                "literal_place",
                                "limits_held",
                                "line_marker",
                                "line_sat",
                                "literal_init",
                                "literals",
                                "local_init",
                                "long_double_conv",
                                "macro_nest",
                                "memb_sat",
                                "nan_fold",
                                "narrow_call_callee",
                                "narrow_call_caller",
                                "narrow_cast",
                                "narrow_width",
                                "nested_regs",
                                "open_array",
                                "open_array_gnu",
                                "open_array_types",
                                "overflow",
                                "one_reader",
                                "own_align",
                                "paren_depth",
                                "pointee_addr",
                                "pp_tmpl",
                                "proto_declarator_callee",
                                "proto_declarator_caller",
                                "scalar_excess",
                                "splice_comment",
                                "splice_digraph",
                                "splice_skip",
                                "splice_stringize",
                                "splice_token",
                                "static_linkage",
                                "str_subscript",
                                "stream_self",
                                "t1l_pp",
                                "tiles",
                                "transparent_union",
                                "two_phase",
                                "type_quals",
                                "uint_fold",
                                "union_cast",
                                "unity",
                                "va_opt",
                                "va_comma_raw",
                                "value_type",
                                "unity_grow",
                                "unwind",
                                "variadic_long_double_callee",
                                "variadic_long_double_caller",
                                "volatile_unused",
                                "wide",
                                "zero_fill",
                            };
                            char* vfiles[sizeof(vunits) / sizeof(vunits[0])];
                            char* av[sizeof(vunits) / sizeof(vunits[0]) + 8u];
                            uint32_t k = 0u;
                            av[k++] = (char*)bin;
                            av[k++] = "-w";
                            av[k++] = "--no-write";
                            av[k++] = "-c";
                            for (uint32_t i = 0u; i < sizeof(vunits) / sizeof(vunits[0]); i += 1u)
                            {
                                char full[PATH_MAX + 64];
                                snprintf(full, sizeof(full), "%s/%s.c", vdir, vunits[i]);
                                vfiles[i] = strdup(full);
                                av[k++] = vfiles[i];
                            }
                            av[k] = NULL;
                            const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, env, env_cnt, 120u);
                            for (uint32_t i = 0u; i < sizeof(vunits) / sizeof(vunits[0]); i += 1u)
                            {
                                free(vfiles[i]);
                            }
                            if (rc != 0)
                            {
                                fprintf(stderr, "[%s] FAIL: value fixtures under %s:\n", tag, what);
                                wf_print_file_tail(log, 4096u);
                                result = false;
                                done = true;
                            }
                        }
                        if (!done)
                        {
                            result = true;
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Runs one trace-build skip census against its reviewed list and logs the census report and any mismatch lines.
static bool wf_skip_census_run(const WfGateCfg* cfg, const char* tag, char* const* av)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/skip_%s.log", cfg->tmp_dir, tag);
    bool result = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
    if (!result)
    {
        fprintf(stderr, "[skip] FAIL: %s skip census differs from its reviewed list:\n", tag);
        wf_print_file_tail(log, 4096u);
    }
    return result;
}

// Gate 8b: zlib, libpng and PCRE2 as static libraries (#5641, #5643, #5644)
// ---------------------------------------------------------------------------
#include "gates_libraries.c"

// ---------------------------------------------------------------------------
// Gate 9: C3 skip census (#5715). The four corpora with frozen or self-contained headers must match their reviewed
// TSV lists exactly; RAD's host/GUI headers are not pinned by src/buster/tools/ci/fetch-pinned.c, so its counts are a
// record observation, not a gate input.
static bool wf_gate_skip(const WfGateCfg* cfg)
{
    bool result = true;
    char clang_inc[PATH_MAX], sys_inc[PATH_MAX];
    char expect[PATH_MAX];
    snprintf(clang_inc, sizeof(clang_inc), "%s/headers/usr/lib/clang/23/include", cfg->corpus);
    snprintf(sys_inc, sizeof(sys_inc), "%s/headers/usr/include", cfg->corpus);

    // SQLite 3.53.2 amalgamation under the frozen headers.
    if (result)
    {
        char sql_inc[PATH_MAX], sql_c[PATH_MAX];
        snprintf(sql_inc, sizeof(sql_inc), "-I%s/sqlite", cfg->corpus);
        snprintf(sql_c, sizeof(sql_c), "%s/sqlite/sqlite3.c", cfg->corpus);
        snprintf(expect, sizeof(expect), "%s/src/samples/compiler/skip_census/sqlite.tsv", cfg->repo);
        char* av[32];
        uint32_t k = 0u;
        av[k++] = (char*)cfg->wf_bin;
        av[k++] = "-c";
        av[k++] = sql_c;
        av[k++] = "--census";
        av[k++] = "--census-skip-expect";
        av[k++] = expect;
        av[k++] = "--no-write";
        av[k++] = "-w";
        av[k++] = "-nostdinc";
        av[k++] = "-isystem";
        av[k++] = clang_inc;
        av[k++] = "-isystem";
        av[k++] = sys_inc;
        av[k++] = sql_inc;
        av[k++] = "-DSQLITE_THREADSAFE=0";
        av[k++] = "-DSQLITE_OMIT_LOAD_EXTENSION";
        av[k] = NULL;
        result = wf_skip_census_run(cfg, "sqlite", av);
    }

    // Lua 5.4.8's 33 units under the frozen headers.
    if (result)
    {
        char* files[128];
        uint32_t cnt = 0u;
        DIR* const d = opendir(cfg->lua_src);
        if (d == NULL)
        {
            fprintf(stderr, "[skip] FAIL: cannot open %s\n", cfg->lua_src);
            result = false;
        }
        else
        {
            struct dirent* de = NULL;
            uint32_t found = 0u;
            while ((de = readdir(d)) != NULL)
            {
                const size_t n = strlen(de->d_name);
                if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && strcmp(de->d_name, "luac.c") != 0)
                {
                    char full[PATH_MAX];
                    snprintf(full, sizeof(full), "%s/%s", cfg->lua_src, de->d_name);
                    found += 1u;
                    if (cnt < 128u)
                    {
                        files[cnt++] = strdup(full);
                    }
                }
            }
            closedir(d);
            qsort(files, cnt, sizeof(char*), wf_cmp_strptr);
            if (found > 128u)
            {
                fprintf(stderr, "[skip] FAIL: too many Lua units: %u (limit 128)\n", found);
                result = false;
            }
            else if (cnt < 33u)
            {
                fprintf(stderr, "[skip] FAIL: expected 33 Lua units, found %u\n", cnt);
                result = false;
            }
            else
            {
                char* av[15u + 128u + 1u];
                uint32_t k = 0u;
                snprintf(expect, sizeof(expect), "%s/src/samples/compiler/skip_census/lua.tsv", cfg->repo);
                av[k++] = (char*)cfg->wf_bin;
                av[k++] = "-c";
                av[k++] = "--census";
                av[k++] = "--census-skip-expect";
                av[k++] = expect;
                av[k++] = "--no-write";
                av[k++] = "-w";
                av[k++] = "-std=gnu99";
                av[k++] = "-DLUA_COMPAT_5_3";
                av[k++] = "-DLUA_USE_LINUX";
                av[k++] = "-nostdinc";
                av[k++] = "-isystem";
                av[k++] = clang_inc;
                av[k++] = "-isystem";
                av[k++] = sys_inc;
                if (k + cnt + 1u > (uint32_t)(sizeof(av) / sizeof(av[0])))
                {
                    fprintf(stderr, "[skip] FAIL: Lua argument list overflow (%u files)\n", cnt);
                    result = false;
                }
                else
                {
                    for (uint32_t i = 0u; i < cnt; i += 1u)
                    {
                        av[k++] = files[i];
                    }
                    av[k] = NULL;
                    result = wf_skip_census_run(cfg, "lua", av);
                }
            }
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                free(files[i]);
            }
        }
    }

    // c-testsuite's 220 single-exec units under the frozen headers.
    if (result)
    {
        char* files[512];
        uint32_t cnt = 0u;
        DIR* const d = opendir(cfg->ctest);
        if (d == NULL)
        {
            fprintf(stderr, "[skip] FAIL: cannot open %s\n", cfg->ctest);
            result = false;
        }
        else
        {
            struct dirent* de = NULL;
            uint32_t found = 0u;
            while ((de = readdir(d)) != NULL)
            {
                const size_t n = strlen(de->d_name);
                if (n > 2u && de->d_name[0] >= '0' && de->d_name[0] <= '9' &&
                    strcmp(de->d_name + n - 2u, ".c") == 0)
                {
                    char full[PATH_MAX];
                    snprintf(full, sizeof(full), "%s/%s", cfg->ctest, de->d_name);
                    found += 1u;
                    if (cnt < 512u)
                    {
                        files[cnt++] = strdup(full);
                    }
                }
            }
            closedir(d);
            qsort(files, cnt, sizeof(char*), wf_cmp_strptr);
            if (found > 512u)
            {
                fprintf(stderr, "[skip] FAIL: too many c-testsuite units: %u (limit 512)\n", found);
                result = false;
            }
            else if (cnt < 220u)
            {
                fprintf(stderr, "[skip] FAIL: expected >=220 c-testsuite units, found %u\n", cnt);
                result = false;
            }
            else
            {
                char* av[13u + 512u + 1u];
                uint32_t k = 0u;
                snprintf(expect, sizeof(expect), "%s/src/samples/compiler/skip_census/ctest.tsv", cfg->repo);
                av[k++] = (char*)cfg->wf_bin;
                av[k++] = "-c";
                av[k++] = "--census";
                av[k++] = "--census-skip-expect";
                av[k++] = expect;
                av[k++] = "--no-write";
                av[k++] = "-w";
                av[k++] = "-nostdinc";
                av[k++] = "-isystem";
                av[k++] = clang_inc;
                av[k++] = "-isystem";
                av[k++] = sys_inc;
                if (k + cnt + 1u > (uint32_t)(sizeof(av) / sizeof(av[0])))
                {
                    fprintf(stderr, "[skip] FAIL: c-testsuite argument list overflow (%u files)\n", cnt);
                    result = false;
                }
                else
                {
                    for (uint32_t i = 0u; i < cnt; i += 1u)
                    {
                        av[k++] = files[i];
                    }
                    av[k] = NULL;
                    result = wf_skip_census_run(cfg, "ctest", av);
                }
            }
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                free(files[i]);
            }
        }
    }

    // musl 1.2.5's 1,336 unique-basename units; its headers are self-contained in the corpus.
    if (result)
    {
        char* files[2048];
        uint32_t cnt = 0u;
        if (!wf_musl_units(cfg, "skip", files, 2048u, &cnt))
        {
            result = false;
        }
        else
        {
            char i0[PATH_MAX], i1[PATH_MAX], i2[PATH_MAX], i3[PATH_MAX], i4[PATH_MAX], i5[PATH_MAX], i6[PATH_MAX];
            snprintf(i0, sizeof(i0), "-I%s/libc/musl/arch/x86_64", cfg->corpus);
            snprintf(i1, sizeof(i1), "-I%s/libc/musl/arch/generic", cfg->corpus);
            snprintf(i2, sizeof(i2), "-I%s/musl-generated/obj/src/internal", cfg->corpus);
            snprintf(i3, sizeof(i3), "-I%s/libc/musl/src/include", cfg->corpus);
            snprintf(i4, sizeof(i4), "-I%s/libc/musl/src/internal", cfg->corpus);
            snprintf(i5, sizeof(i5), "-I%s/musl-generated/obj/include", cfg->corpus);
            snprintf(i6, sizeof(i6), "-I%s/libc/musl/include", cfg->corpus);
            char* av[18u + 2048u + 1u];
            uint32_t k = 0u;
            snprintf(expect, sizeof(expect), "%s/src/samples/compiler/skip_census/musl.tsv", cfg->repo);
            av[k++] = (char*)cfg->wf_bin;
            av[k++] = "-c";
            av[k++] = "--census";
            av[k++] = "--census-skip-expect";
            av[k++] = expect;
            av[k++] = "--no-write";
            av[k++] = "-w";
            av[k++] = "-std=c99";
            av[k++] = "-nostdinc";
            av[k++] = "-ffreestanding";
            av[k++] = "-D_XOPEN_SOURCE=700";
            av[k++] = i0;
            av[k++] = i1;
            av[k++] = i2;
            av[k++] = i3;
            av[k++] = i4;
            av[k++] = i5;
            av[k++] = i6;
            if (k + cnt + 1u > (uint32_t)(sizeof(av) / sizeof(av[0])))
            {
                fprintf(stderr, "[skip] FAIL: musl argument list overflow (%u files)\n", cnt);
                result = false;
            }
            else
            {
                for (uint32_t i = 0u; i < cnt; i += 1u)
                {
                    av[k++] = files[i];
                }
                av[k] = NULL;
                result = wf_skip_census_run(cfg, "musl", av);
            }
        }
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            free(files[i]);
        }
    }

    if (result)
    {
        printf("  [skip] SQLite, Lua, musl and c-testsuite skip censuses match the reviewed lists\n");
    }
    return result;
}

// raddbg's optimized code (#5525), which has the atomics, aggregates and unsigned conversions that SQLite and Lua lack.
static bool wf_gate_opt_rad(const WfGateCfg* cfg)
{
    char log[PATH_MAX], wfir[PATH_MAX], wfenc[PATH_MAX];
    snprintf(log, sizeof(log), "%s/rad_enc.log", cfg->tmp_dir);
    snprintf(wfir, sizeof(wfir), "%s/raddbg.wfir", cfg->tmp_dir);
    snprintf(wfenc, sizeof(wfenc), "%s/raddbg.wfenc", cfg->tmp_dir);
    char* av_b1[64] = {
        (char*)cfg->wf_opt_b1_test_bin, "--file", "../src/raddbg/raddbg_main.c", "--dump-bin", wfir, "--unity-lazy", "-w", "-mcx16",
        "-DBUILD_DEBUG=1", "-D_GNU_SOURCE", "-D_USE_MATH_DEFINES", "-Dstrdup=_strdup", "-Dgnu_printf=printf", "-DLNX_WM_ICON=1",
        "-DBUILD_GIT_HASH=\"5b0d5f6\"", "-DBUILD_GIT_HASH_FULL=5b0d5f67a46af5fffa52322e95a116dabf393103",
    };
    uint32_t k = 16u;
    for (uint32_t i = 0u; i < cfg->rad_inc_count && k < 63u; i += 1u)
    {
        av_b1[k++] = cfg->rad_inc[i];
    }
    char* av_b2[] = { (char*)cfg->wf_opt_b2_test_bin, "--dump", wfir, "--verify", "--dump-enc", wfenc, "--quiet", NULL };
    bool ok = wf_build_wait(cfg, 11u) && wf_build_wait(cfg, 13u) && wf_build_wait(cfg, 15u);
    if (ok && (wf_run_proc(av_b1, cfg->rad_build, NULL, log, log, NULL, 0u, 180u) != 0 ||
               wf_run_proc(av_b2, cfg->rad_build, NULL, log, log, NULL, 0u, 120u) != 0))
    {
        fprintf(stderr, "[opt] FAIL: wf_opt_b1_test --dump-bin or wf_opt_b2_test --dump-enc on raddbg_main.c:\n");
        wf_print_file_tail(log, 4096u);
        ok = false;
    }
    return ok && wf_gate_corpus_check(cfg, "opt_rad", "--verify-enc", wfenc, NULL);
}

// c-testsuite's programs through B1's IR and B2's machine operations: 00040.c alone interprets 840 million IR steps, so
// the other checks run beside it.
static pid_t wf_gate_opt_ctest_start(const WfGateCfg* cfg, const char* log)
{
    char* av[] = { (char*)cfg->wf_opt_b1_test_bin, "--ctest", (char*)cfg->ctest, "--run-b2", NULL };
    return wf_spawn_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u);
}

// One corpus unit through B1 and B2: B1's IR of AV_B1's unit in WFIR, B2's verified operations and their encodings in the
// stream beside it, B2's seeded faults, and the encoder against LLVM. With EXEC, the generated functions run beside the rest, with their
// output in EXEC_LOG, and must have every shape of operation that the unit has (#5833): *EXEC is their process, for the caller to wait for.
static bool wf_gate_opt_unit(const WfGateCfg* cfg, const char* unit, char* const* av_b1, const char* wfir, pid_t* exec, const char* exec_log)
{
    char log[PATH_MAX], fault_log[PATH_MAX], wfenc[PATH_MAX], gate[64];
    snprintf(log, sizeof(log), "%s/opt_%s.log", cfg->tmp_dir, unit);
    snprintf(fault_log, sizeof(fault_log), "%s/opt_%s_faults.log", cfg->tmp_dir, unit);
    snprintf(wfenc, sizeof(wfenc), "%s/%s.wfenc", cfg->tmp_dir, unit);
    snprintf(gate, sizeof(gate), "opt_%s", unit);
    bool result = wf_run_proc(av_b1, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
    if (!result)
    {
        fprintf(stderr, "[opt] FAIL: wf_opt_b1_test on %s (#5523 B1 coverage and mandatory functions):\n", unit);
        wf_print_file_tail(log, 4096u);
    }
    else
    {
        char* av_b2[] = { (char*)cfg->wf_opt_b2_test_bin, "--dump", (char*)wfir, "--verify", "--dump-enc", wfenc, "--quiet", NULL };
        char* av_exec[] = { (char*)cfg->wf_opt_b2_test_bin, "--exec", "--dump", (char*)wfir, NULL };
        if (exec != NULL)
        {
            *exec = wf_spawn_proc(av_exec, cfg->tmp_dir, NULL, exec_log, exec_log, NULL, 0u, 120u);
        }
        const pid_t faults = wf_b2_faults_start(cfg, cfg->wf_opt_b2_test_bin, wfir, false, fault_log, NULL, 0u);
        const bool verified = wf_run_proc(av_b2, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
        result = wf_b2_faults_wait(faults, "opt", unit, fault_log) && verified;
        if (!verified)
        {
            fprintf(stderr, "[opt] FAIL: wf_opt_b2_test on %s's IR (#5523 B2 SoA verify, #5525 stream):\n", unit);
            wf_print_file_tail(log, 4096u);
        }
        result = result && wf_gate_encode(cfg, gate, wfir) && wf_gate_corpus_check(cfg, gate, "--verify-enc", wfenc, NULL);
    }
    return result;
}

static bool wf_gate_opt_corpora(const WfGateCfg* cfg, pid_t* exec, const char* exec_log)
{
    char sql_inc[PATH_MAX + 32], sql_c[PATH_MAX], sql_wfir[PATH_MAX], lvm_c[PATH_MAX], lvm_wfir[PATH_MAX];
    snprintf(sql_inc, sizeof(sql_inc), "-I%s/sqlite", cfg->corpus);
    snprintf(sql_c, sizeof(sql_c), "%s/sqlite/sqlite3.c", cfg->corpus);
    snprintf(sql_wfir, sizeof(sql_wfir), "%s/sqlite3.wfir", cfg->tmp_dir);
    snprintf(lvm_c, sizeof(lvm_c), "%s/lvm.c", cfg->lua_src);
    snprintf(lvm_wfir, sizeof(lvm_wfir), "%s/lvm.wfir", cfg->tmp_dir);
    char* av_sql[] = {
        (char*)cfg->wf_opt_b1_test_bin, "--file", sql_c,
        "--require-fn", "sqlite3VdbeExec", "--require-fn", "yy_reduce", "--min-cov", "90",
        "--dump-bin", sql_wfir,
        "-w", sql_inc, "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_LOAD_EXTENSION", NULL,
    };
    char* av_lvm[] = {
        (char*)cfg->wf_opt_b1_test_bin, "--file", lvm_c,
        "--require-fn", "luaV_execute", "--min-cov", "90",
        "--dump-bin", lvm_wfir,
        "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", NULL,
    };
    const bool result = wf_gate_opt_unit(cfg, "sqlite3", av_sql, sql_wfir, exec, exec_log) && wf_gate_opt_unit(cfg, "lvm", av_lvm, lvm_wfir, NULL, NULL) &&
                        wf_gate_opt_rad(cfg);
    if (result)
    {
        printf("  [opt] sqlite3.c (sqlite3VdbeExec, yy_reduce), lvm.c (luaV_execute) and raddbg_main.c: B1/B2 verified, seeded B2 faults rejected in the first two, B2's streams assembled and decoded back (#5525) PASS\n");
    }
    return result;
}

#include "gates_objcheck.c"
#include "gates_equiv.c"
#include "gates_number.c"
#include "gates_cxx.c"
#include "gates_tokfuzz.c"

// ---------------------------------------------------------------------------
// Gate 11: the optimizing compiler's wf_opt_* suites (#5966), which need none of the programs the gates before it run
// ---------------------------------------------------------------------------
static bool wf_gate_opt(const WfGateCfg* cfg)
{
    static const struct
    {
        uint32_t build;
        const char* log;
        const char* what;
        const char* pass;
    } suites[8] = {
        { 7u, "self-opt-test.log", "wf_opt_test --opt1", "Opt-1 (#5522) unit & negative tests (capture, qualifiers, TBAA, fn-sigs, CLI/predefs, fallback contract)" },
        { 7u, "self-opt-ir-test.log", "wf_opt_test --ir", "M1a Opt-2.1/Opt-3 (#5523/#5524) IR, 2-tier SSA, verifier, complexity & interpreter tests" },
        { 7u, "self-opt-const.log", "wf_opt_test --const", "constant values (#6202): operator x type x type and the table of forms against clang, addresses and their subobjects" },
        { 7u, "self-opt-specs.log", "wf_opt_test --specs", "specifiers (#6202) at -O2: every set of up to five keywords in 13 places against clang's frozen answers" },
        { 7u, "self-opt-const-random.log", "wf_opt_test --const-random", "random constant expressions (#6202): value, type and the three facts against clang" },
        { 11u, "self-opt-b1-test.log", "wf_opt_b1_test --op-families --run-b2 --t1-self-test", "M1b Opt-2.2 (#5523) B1 C17->SSA IR op-families (atomics, switch, by-val agg/bitfields, volatile, computed goto) + T1.1 (#4967) recognizer shapes" },
        { 15u, "self-opt-corpus.log", "wf_opt_corpus_test --self-test", "encoder corpus checker (#5525 Opt-10.1): bodies that differ in encoding alone compare equal, and ones that differ in effect do not" },
        { 9u, "self-opt-enc-test.log", "wf_opt_enc_test --self-test", "encoder, branch relaxation, and Zen 5 alignment (#5829, #6125, #5525: scalar/vector parity, live AVX-512 silicon, guard pages, partition invariance, alignment/relaxation, ISA gates) against LLVM MC and GNU as" },
    };
    char ctest_log[PATH_MAX], exec_log[PATH_MAX], constants[PATH_MAX];
    snprintf(ctest_log, sizeof(ctest_log), "%s/ctest_b1.log", cfg->tmp_dir);
    snprintf(exec_log, sizeof(exec_log), "%s/self-opt-b2-exec.log", cfg->tmp_dir);
    char* const clang = (char*)cfg->clang_bin;
    snprintf(constants, sizeof(constants), "%s/src/samples/compiler/constants", cfg->repo);
    char specs[PATH_MAX];
    snprintf(specs, sizeof(specs), "%s/src/samples/compiler/specs/expected.tsv", cfg->repo);
    char* const args[8][8] = {
        { "--opt1", NULL },
        { "--ir", NULL },
        { "--const", constants, NULL },
        { "--specs", specs, NULL },
        { "--const-random", clang, "10000", "1", NULL },
        { "--op-families", "--run-b2", "--t1-self-test", NULL },
        { "--self-test", "--clang", clang, NULL },
        { "--self-test", "--clang", clang, NULL },
    };
    // Every suite starts as soon as its own build ends, in the order the builds are waited for.
    bool built = true;
    char log[8][PATH_MAX];
    pid_t pid[8];
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        char* av[10] = { (char*)wf_build_output(cfg, suites[i].build) };
        for (uint32_t k = 0u; args[i][k] != NULL; k += 1u)
        {
            av[k + 1u] = args[i][k];
        }
        snprintf(log[i], sizeof(log[i]), "%s/%s", cfg->tmp_dir, suites[i].log);
        const bool ready = wf_build_wait(cfg, suites[i].build);
        built = built && ready;
        pid[i] = ready ? wf_spawn_proc(av, cfg->tmp_dir, NULL, log[i], log[i], NULL, 0u, 120u) : -1;
    }
    built = wf_build_wait(cfg, 13u) && built; // wf_opt_b2_test
    const pid_t ctest = built ? wf_gate_opt_ctest_start(cfg, ctest_log) : -1;
    const bool b2_ok = built && wf_gate_opt_b2(cfg) && wf_gate_opt_b2_faults(cfg);
    const bool t3_ok = built && wf_gate_opt_t3(cfg);
    pid_t exec = -1;
    const bool corpora_ok = built && wf_gate_opt_corpora(cfg, &exec, exec_log);
    bool ok = built;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const int rc = pid[i] >= 0 ? wf_wait_proc(pid[i]) : 1;
        if (rc != 0)
        {
            if (pid[i] >= 0)
            {
                fprintf(stderr, "[opt] FAIL: %s exited %d:\n", suites[i].what, rc);
                wf_print_file_tail(log[i], 4096u);
            }
            else
            {
                fprintf(stderr, "[opt] FAIL: %s did not start\n", suites[i].what);
            }
            ok = false;
        }
        else
        {
            printf("  [opt] %s PASS\n", suites[i].pass);
        }
    }
    if (exec < 0)
    {
        fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --exec did not start\n");
        ok = false;
    }
    else if (wf_wait_proc(exec) != 0)
    {
        fprintf(stderr, "[opt] FAIL: wf_opt_b2_test --exec --dump sqlite3.wfir:\n");
        wf_print_file_tail(exec_log, 4096u);
        ok = false;
    }
    else
    {
        printf("  [opt] B2's machine operations and their native code against the IR (#5833, #6125: each selection pattern over boundary values, every shape of sqlite3.c's operations, random functions, seeded faults) PASS\n");
        wf_print_file_lines(exec_log, "opt", "[exec] run:");
    }
    if (built && wf_wait_proc(ctest) != 0)
    {
        fprintf(stderr, "[opt] FAIL: wf_opt_b1_test --ctest --run-b2 (#5523 B1 220/220 zero-fallback, #5833 B2's operations):\n");
        wf_print_file_tail(ctest_log, 4096u);
        ok = false;
    }
    else if (built)
    {
        printf("  [opt] c-testsuite: B1 IR+interp 220/220 zero-fallback PASS\n");
        wf_print_file_lines(ctest_log, "opt", "ctest as B2's");
    }
    if (b2_ok)
    {
        printf("  [opt] M1b Opt-2.3 (#5523) B2 --dump-mop CLI validation (9 rejected cases, full+named WFMOMOP1 exports, /dev/full fclose check) PASS\n");
        printf("  [opt] B2 checker (#5834): every class of seeded fault rejected on src/samples/compiler/opt/b2/faults.c PASS\n");
    }
    if (t3_ok)
    {
        printf("  [opt] T3.1 (#4969) early-exit scan recognizer: every loop of src/samples/compiler/opt/t3/scans.c gets its verdict and predicate form PASS\n");
    }
    return ok && b2_ok && t3_ok && corpora_ok;
}

// The batch fixtures with a sanitized driver as both of their drivers, for the san and msan gates.
static bool wf_gate_batch_sanitized(const WfGateCfg* cfg, const char* tag, const char* what, const char* bin, const char* const* env, uint32_t env_count)
{
    char log[PATH_MAX + 32];
    snprintf(log, sizeof(log), "%s/%s-batch.log", cfg->tmp_dir, tag);
    const int rc = wf_wait_proc(wf_fx_start(cfg, "batch", bin, bin, log, env, env_count, 300u));
    if (rc != 0)
    {
        fprintf(stderr, "[%s] FAIL: wf_gates --fixture batch under %s exited %d:\n", tag, what, rc);
        wf_print_file_tail(log, 4096u);
    }
    return rc == 0;
}

static bool wf_gate_daemon_sanitized(const WfGateCfg* cfg, const char* tag, const char* what, const char* const* env, uint32_t env_count)
{
    char log[PATH_MAX + 32];
    snprintf(log, sizeof(log), "%s/%s-daemon.log", cfg->tmp_dir, tag);
    const int rc = wf_wait_proc(wf_fx_start(cfg, "daemon", cfg->wf_san_bin, cfg->wf_wfd_san_bin, log, env, env_count, 300));
    if (rc != 0)
    {
        fprintf(stderr, "[%s] FAIL: wf_gates --fixture daemon under %s exited %d:\n", tag, what, rc);
        wf_print_file_tail(log, 4096);
    }
    return rc == 0;
}

// B2 on lvm.c's IR and its seeded faults, with the sanitized test. The plain one of B1 writes the IR.
static bool wf_san_b2(const WfGateCfg* cfg, const char* const* env, uint32_t env_count)
{
    char lvm_c[PATH_MAX], dump_log[PATH_MAX], log[PATH_MAX], wfir[PATH_MAX];
    snprintf(lvm_c, sizeof(lvm_c), "%s/lvm.c", cfg->lua_src);
    snprintf(dump_log, sizeof(dump_log), "%s/san_b1_dump_lvm.log", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/san_opt_b2_test.log", cfg->tmp_dir);
    snprintf(wfir, sizeof(wfir), "%s/san_lvm.wfir", cfg->tmp_dir);
    char* av_dump[] = {
        (char*)cfg->wf_opt_b1_test_bin, "--file", lvm_c, "--dump-bin", wfir,
        "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", NULL,
    };
    char* av_verify[] = { (char*)cfg->wf_opt_b2_test_san_bin, "--dump", wfir, "--verify", "--quiet", NULL };
    bool ok = false;
    if (wf_run_proc(av_dump, cfg->tmp_dir, NULL, dump_log, dump_log, NULL, 0u, 120u) != 0)
    {
        fprintf(stderr, "[san] FAIL: wf_opt_b1_test dump lvm.c for B2 sanitizer gate:\n");
        wf_print_file_tail(dump_log, 4096u);
    }
    else if (wf_run_proc(av_verify, cfg->tmp_dir, NULL, log, log, env, env_count, 120u) != 0)
    {
        fprintf(stderr, "[san] FAIL: wf_opt_b2_test_san under ASan+UBSan+LSan:\n");
        wf_print_file_tail(log, 4096u);
    }
    else if (wf_b2_faults_dump(cfg, "san", wfir, dump_log))
    {
        const pid_t faults = wf_b2_faults_start(cfg, cfg->wf_opt_b2_test_san_bin, wfir, true, log, env, env_count);
        ok = wf_b2_faults_wait(faults, "san", "src/samples/compiler/opt/b2/faults.c under ASan+UBSan+LSan", log);
    }
    return ok;
}

static bool wf_gate_san(const WfGateCfg* cfg)
{
    // LeakSanitizer too (#5467): the drivers leave by exit_group, where os.h checks first under ASan, so
    // a block the allocator handed out and nothing still reaches fails the run, as any report does.
    static const char* const san_env[2] = {
        "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1",
        "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1",
    };
    char constants[PATH_MAX];
    snprintf(constants, sizeof(constants), "%s/src/samples/compiler/constants", cfg->repo);
    char* const clang = (char*)cfg->clang_bin;
    // The optimizing compiler's own tests need nothing of the sweep or of each other, and each has one thread, so they run beside
    // the rest, as the opt gate's do. The longest starts first.
    const struct
    {
        uint32_t build;
        const char* log;
        const char* args[5];
    } suites[8] = {
        { 14u, "san_opt_b2_exec.log", { "--exec", "--inputs", "40" } },
        { 8u, "san_opt_ir_test.log", { "--ir" } },
        { 10u, "san_opt_enc_test.log", { "--self-test", "--clang", clang } },
        { 14u, "san_opt_b2_self_test.log", { "--self-test", "--quiet" } },
        { 12u, "san_opt_b1_test.log", { "--op-families", "--run-b2" } },
        { 8u, "san_opt_const_test.log", { "--const", constants } },
        { 8u, "san_opt_test.log", { "--opt1" } },
        { 16u, "san_opt_corpus_test.log", { "--self-test", "--clang", clang } },
    };
    // The drivers the build gate left compiling, when it did.
    bool built = wf_build_wait(cfg, 2u) && wf_build_wait(cfg, 11u) && wf_build_wait(cfg, 22u) &&
                 wf_build_wait(cfg, BUSTER_WF_BUILD_DAEMON + 2) && wf_build_wait(cfg, BUSTER_WF_BUILD_DAEMON + 3);
    char log[8][PATH_MAX];
    pid_t pid[8];
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        char* av[7] = { (char*)wf_build_output(cfg, suites[i].build) };
        for (uint32_t k = 0u; k < 5u && suites[i].args[k] != NULL; k += 1u)
        {
            av[k + 1u] = (char*)(uintptr_t)suites[i].args[k];
        }
        snprintf(log[i], sizeof(log[i]), "%s/%s", cfg->tmp_dir, suites[i].log);
        built = built && wf_build_wait(cfg, suites[i].build);
        pid[i] = built ? wf_spawn_proc(av, cfg->tmp_dir, NULL, log[i], log[i], san_env, 2u, 300u) : -1;
    }
    bool result = built && wf_san_sweep(cfg, "san", "ASan+UBSan", cfg->wf_san_bin, san_env, 2u) &&
                  wf_gate_batch_sanitized(cfg, "san", "ASan+UBSan+LSan", cfg->wf_san_bin, san_env, 2u) &&
                  wf_gate_daemon_sanitized(cfg, "san", "ASan+UBSan+LSan", san_env, 2u) &&
                  wf_opt_arena_reuse(cfg, cfg->wf_opt_san_bin, "san", san_env, 2u, false) && wf_opt_small_tables(cfg, san_env, 2u) &&
                  wf_opt_growth_refusals(cfg, san_env, 2u) && wf_opt_shared_memory(cfg, "san", cfg->wf_san_bin, cfg->wf_opt_san_bin, san_env, 2u) && wf_san_b2(cfg, san_env, 2u);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const int rc = pid[i] >= 0 ? wf_wait_proc(pid[i]) : 1;
        if (rc != 0 && pid[i] >= 0)
        {
            const char* const bin = strrchr(wf_build_output(cfg, suites[i].build), '/');
            fprintf(stderr, "[san] FAIL: %s %s under ASan+UBSan+LSan exited %d:\n", bin != NULL ? bin + 1 : "a test", suites[i].args[0], rc);
            wf_print_file_tail(log[i], 4096u);
        }
        result = result && rc == 0;
    }
    if (result)
    {
        printf("  [san] ASan+UBSan, LeakSanitizer and the label check clean across --test, wf_opt_test (--opt1, --ir, --const), wf_opt_b1_test, wf_opt_b2_test, wf_opt_corpus_test, wf_opt_enc_test, SQLite14, Lua 33u, RAD raddbg_main, musl 1,336u, c-testsuite 220u, value fixtures, batch fixtures\n");
    }
    return result;
}

// The sanitizer's options for the msan and tsan gates' drivers: the job's own when it set them
// (src/buster/tools/ci/sanitizers.c configure's fatal policy, whose reports its audit reads), else DEFAULTS. Returns
// the count of ENV's entries.
static uint32_t wf_sanitizer_env(const char* name, const char* defaults, const char** env)
{
    uint32_t count = 0u;
    if (getenv(name) == NULL)
    {
        env[0] = defaults;
        count = 1u;
    }
    return count;
}

// ---------------------------------------------------------------------------
// Gate 12: MemorySanitizer sweep (#5467), run only where --only names it
// ---------------------------------------------------------------------------
// The engine reuses its slab arenas, the state of headers on demand, the header replay's variants and
// its fixed tables across units, where a plain or ASan build reads an uninitialised byte silently: the MSan driver,
// with origins, over the san gate's sweep, then the batch fixtures with it as both of their drivers.
static bool wf_gate_msan(const WfGateCfg* cfg)
{
    const char* env[1];
    const uint32_t env_cnt = wf_sanitizer_env("MSAN_OPTIONS", "MSAN_OPTIONS=halt_on_error=1", env);
    const bool result = wf_build_wait(cfg, 4u) && wf_san_sweep(cfg, "msan", "MSan", cfg->wf_msan_bin, env, env_cnt) &&
                        wf_gate_batch_sanitized(cfg, "msan", "MSan", cfg->wf_msan_bin, env, env_cnt) && wf_opt_shared_memory(cfg, "msan", cfg->wf_msan_bin, NULL, env, env_cnt);
    if (result)
    {
        printf("  [msan] MSan (origins) clean across --test, SQLite14, Lua 33u, RAD raddbg_main, musl 1,336u, c-testsuite 220u, value fixtures, batch fixtures\n");
    }
    return result;
}

// ---------------------------------------------------------------------------
// Gate 13: ThreadSanitizer on the two-thread pipeline (--wf-pipe, #5066), run only where --only names it (#5467)
// ---------------------------------------------------------------------------
// Lua's units, sorted, without luac.c; their count, at most MAX.
static uint32_t wf_collect_lua_files(const WfGateCfg* cfg, char** files, uint32_t max)
{
    uint32_t count = 0u;
    DIR* const d = opendir(cfg->lua_src);
    struct dirent* de = NULL;
    while (d != NULL && (de = readdir(d)) != NULL)
    {
        const size_t n = strlen(de->d_name);
        if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && strcmp(de->d_name, "luac.c") != 0 && count < max)
        {
            char full[PATH_MAX];
            snprintf(full, sizeof(full), "%s/%s", cfg->lua_src, de->d_name);
            files[count] = strdup(full);
            count += 1u;
        }
    }
    if (d != NULL)
    {
        closedir(d);
    }
    qsort(files, count, sizeof(char*), wf_cmp_strptr);
    return count;
}

// Runs ARGV in CWD; false, naming WHAT and printing the log's tail, when it fails.
static bool wf_tsan_run(char* const* argv, const char* cwd, const char* log, const char* const* env, uint32_t env_cnt, const char* what)
{
    const int rc = wf_run_proc(argv, cwd, NULL, log, log, env, env_cnt, 300u);
    if (rc != 0)
    {
        fprintf(stderr, "[tsan] FAIL: %s exited %d:\n", what, rc);
        wf_print_file_tail(log, 4096u);
    }
    return rc == 0;
}

// The pipeline runs a frontend thread (lexing, interning, preprocessing) ahead of the backend through a 4-slot ring,
// for a unit of more than one tile, outside batches, on a process allowed two CPUs or more. The TSan driver with
// --wf-pipe compiles SQLite (its own tile size and 4,096 / 24,576 / 49,152), each of Lua's 33 units alone and RAD's
// raddbg_main.c, and every object must be buster-cc's (one thread) byte for byte; --test runs under TSan first.
static bool wf_gate_tsan(const WfGateCfg* cfg)
{
    bool result = true;
    const char* env[1];
    const uint32_t env_cnt = wf_sanitizer_env("TSAN_OPTIONS", "TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1", env);
    char log[PATH_MAX + 32];
    snprintf(log, sizeof(log), "%s/tsan.log", cfg->tmp_dir);
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    if (sched_getaffinity(0, sizeof(cpus), &cpus) != 0 || CPU_COUNT(&cpus) < 2)
    {
        // The engine compiles on one thread there, and the gate would check nothing.
        fprintf(stderr, "[tsan] FAIL: the pipeline needs 2 CPUs or more; this process may run on %d\n", CPU_COUNT(&cpus));
        result = false;
    }
    result = result && wf_build_wait(cfg, 5u);
    if (result)
    {
        char* av[] = { (char*)cfg->wf_tsan_bin, "--test", NULL };
        result = wf_tsan_run(av, cfg->tmp_dir, log, env, env_cnt, "--test under TSan");
    }

    // SQLite: buster-cc's reference, then the pipeline at its own tile size and the tile gate's three.
    char sql_inc[PATH_MAX + 32];
    char sql_c[PATH_MAX];
    char ref_o[PATH_MAX + 32];
    char pipe_o[PATH_MAX + 32];
    snprintf(sql_inc, sizeof(sql_inc), "-I%s/sqlite", cfg->corpus);
    snprintf(sql_c, sizeof(sql_c), "%s/sqlite/sqlite3.c", cfg->corpus);
    snprintf(ref_o, sizeof(ref_o), "%s/tsan_ref_sql.o", cfg->tmp_dir);
    snprintf(pipe_o, sizeof(pipe_o), "%s/tsan_pipe_sql.o", cfg->tmp_dir);
    if (result)
    {
        char* av[] = { (char*)cfg->wf_cc_bin, "-w", "-c", sql_inc, sql_c, "-o", ref_o, NULL };
        result = wf_tsan_run(av, cfg->tmp_dir, log, NULL, 0u, "buster-cc on sqlite3.c");
    }
    static const char* const targets[4] = { NULL, "4096", "24576", "49152" };
    for (uint32_t ti = 0u; ti < 4u && result; ti += 1u)
    {
        char* av[16];
        uint32_t k = 0u;
        av[k++] = (char*)cfg->wf_tsan_bin;
        av[k++] = "--wf-pipe";
        if (targets[ti] != NULL)
        {
            av[k++] = "--tile-target";
            av[k++] = (char*)targets[ti];
        }
        av[k++] = "-w";
        av[k++] = "-c";
        av[k++] = sql_inc;
        av[k++] = sql_c;
        av[k++] = "-o";
        av[k++] = pipe_o;
        av[k] = NULL;
        (void)unlink(pipe_o);
        result = wf_tsan_run(av, cfg->tmp_dir, log, env, env_cnt, "sqlite3.c --wf-pipe under TSan");
        if (result && !wf_files_equal(ref_o, pipe_o))
        {
            fprintf(stderr, "[tsan] FAIL: sqlite3.c --wf-pipe%s%s differs from buster-cc's object\n", targets[ti] != NULL ? " --tile-target " : "",
                    targets[ti] != NULL ? targets[ti] : "");
            result = false;
        }
    }

    // Lua: buster-cc's batch as the reference, each unit alone through the pipeline.
    char* lua_files[128];
    const uint32_t lua_cnt = result ? wf_collect_lua_files(cfg, lua_files, 128u) : 0u;
    char ref_dir[PATH_MAX + 32];
    char pipe_dir[PATH_MAX + 32];
    snprintf(ref_dir, sizeof(ref_dir), "%s/tsan_ref_lua", cfg->tmp_dir);
    snprintf(pipe_dir, sizeof(pipe_dir), "%s/tsan_pipe_lua", cfg->tmp_dir);
    if (result && (lua_cnt < 30u || !wf_mkdir_p(ref_dir) || !wf_mkdir_p(pipe_dir)))
    {
        fprintf(stderr, "[tsan] FAIL: %u Lua units in %s, or no directories for their objects\n", lua_cnt, cfg->lua_src);
        result = false;
    }
    if (result)
    {
        char* av[160];
        uint32_t k = 0u;
        av[k++] = (char*)cfg->wf_cc_bin;
        av[k++] = "-w";
        av[k++] = "-std=gnu99";
        av[k++] = "-DLUA_COMPAT_5_3";
        av[k++] = "-DLUA_USE_LINUX";
        av[k++] = "-c";
        for (uint32_t i = 0u; i < lua_cnt; i += 1u)
        {
            av[k++] = lua_files[i];
        }
        av[k] = NULL;
        result = wf_tsan_run(av, ref_dir, log, NULL, 0u, "buster-cc on Lua's batch");
    }
    for (uint32_t i = 0u; i < lua_cnt && result; i += 1u)
    {
        const char* base = strrchr(lua_files[i], '/');
        base = base != NULL ? base + 1 : lua_files[i];
        const int blen = (int)strlen(base) - 2;
        char ref_unit[PATH_MAX * 2];
        char pipe_unit[PATH_MAX * 2];
        snprintf(ref_unit, sizeof(ref_unit), "%s/%.*s.o", ref_dir, blen, base);
        snprintf(pipe_unit, sizeof(pipe_unit), "%s/%.*s.o", pipe_dir, blen, base);
        char* av[] = {
            (char*)cfg->wf_tsan_bin, "--wf-pipe", "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c", lua_files[i], "-o", pipe_unit, NULL,
        };
        result = wf_tsan_run(av, pipe_dir, log, env, env_cnt, base);
        if (result && !wf_files_equal(ref_unit, pipe_unit))
        {
            fprintf(stderr, "[tsan] FAIL: Lua %s --wf-pipe differs from buster-cc's object\n", base);
            result = false;
        }
    }
    for (uint32_t i = 0u; i < lua_cnt; i += 1u)
    {
        free(lua_files[i]);
    }

    // RAD's raddbg_main.c, both compiles again once if __TIME__ ticked between them.
    bool rad_equal = false;
    snprintf(ref_o, sizeof(ref_o), "%s/tsan_ref_rad.o", cfg->tmp_dir);
    snprintf(pipe_o, sizeof(pipe_o), "%s/tsan_pipe_rad.o", cfg->tmp_dir);
    for (uint32_t attempt = 0u; attempt < 2u && result && !rad_equal; attempt += 1u)
    {
        char* av_ref[64] = { (char*)cfg->wf_cc_bin, "-c", "-w", "-O0", "-mcx16" };
        (void)wf_rad_args(cfg, av_ref, 5u, "../src/raddbg/raddbg_main.c", ref_o);
        char* av_pipe[64] = { (char*)cfg->wf_tsan_bin, "--wf-pipe", "-c", "-w", "-O0", "-mcx16" };
        (void)wf_rad_args(cfg, av_pipe, 6u, "../src/raddbg/raddbg_main.c", pipe_o);
        result = wf_tsan_run(av_ref, cfg->rad_build, log, NULL, 0u, "buster-cc on raddbg_main.c") &&
                 wf_tsan_run(av_pipe, cfg->rad_build, log, env, env_cnt, "raddbg_main.c --wf-pipe under TSan");
        rad_equal = result && wf_files_equal(ref_o, pipe_o);
    }
    if (result && !rad_equal)
    {
        fprintf(stderr, "[tsan] FAIL: raddbg_main.c --wf-pipe differs from buster-cc's object\n");
        result = false;
    }
    if (result)
    {
        printf("  [tsan] TSan clean on --test and --wf-pipe across SQLite (4 tile sizes), Lua 33u alone and RAD raddbg_main; every object buster-cc's\n");
    }
    return result;
}

// The flags that build.sh's print-host-flags gives for BUSTER_HOST_ARCH=ARCH, in TEXT.
static bool wf_arch_flags(const WfGateCfg* cfg, const char* arch, char* text, size_t capacity)
{
    char env_arch[128];
    char build_sh[PATH_MAX + 16];
    snprintf(env_arch, sizeof(env_arch), "BUSTER_HOST_ARCH=%s", arch);
    snprintf(build_sh, sizeof(build_sh), "%s/build.sh", cfg->repo);
    const char* env_kv[1] = { env_arch };
    char* av[] = { "bash", build_sh, "print-host-flags", NULL };
    const bool result = wf_capture(cfg, av, env_kv, 1u, text, capacity);
    if (!result)
    {
        fprintf(stderr, "fatal: BUSTER_HOST_ARCH=%s %s print-host-flags failed\n", arch, build_sh);
    }
    return result;
}

// Splits TEXT into a target's FLAGS, at most 32, and asks isa.h which of the engine's host versions they build: V3 for the one for AVX2.
static bool wf_target_version(const WfGateCfg* cfg, char* text, char** flags, uint32_t* count, bool* v3)
{
    char probe[2][PATH_MAX + 32];
    char probe_log[PATH_MAX + 32];
    char src_inc[PATH_MAX + 8];
    bool result = false;
    snprintf(probe[0], sizeof(probe[0]), "%s/host_isa_zen5.c", cfg->tmp_dir);
    snprintf(probe[1], sizeof(probe[1]), "%s/host_isa_v3.c", cfg->tmp_dir);
    snprintf(probe_log, sizeof(probe_log), "%s/host_isa_probe.log", cfg->tmp_dir);
    snprintf(src_inc, sizeof(src_inc), "-I%s/src", cfg->repo);
    *count = wf_split_words(text, flags, 32u);
    if (*count == 0u || *count > 32u)
    {
        fprintf(stderr, "fatal: the host target needs 1 to 32 flags\n");
    }
    else if (!wf_write_text(probe[0], "#include <buster/isa.h>\n#ifndef BUSTER_HOST_ISA_ZEN5\n#error not_zen5\n#endif\n") ||
             !wf_write_text(probe[1], "#include <buster/isa.h>\n#ifndef BUSTER_HOST_ISA_V3\n#error not_v3\n#endif\n"))
    {
        fprintf(stderr, "fatal: cannot write isa.h probe\n");
    }
    else
    {
        for (uint32_t i = 0u; i < 2u && !result; i += 1u)
        {
            char* av[48];
            uint32_t k = 0u;
            av[k++] = (char*)cfg->clang_bin;
            av[k++] = "-std=c17";
            for (uint32_t f = 0u; f < *count; f += 1u)
            {
                av[k++] = flags[f];
            }
            av[k++] = src_inc;
            av[k++] = "-fsyntax-only";
            av[k++] = probe[i];
            av[k] = NULL;
            result = wf_run_proc(av, cfg->repo, NULL, probe_log, probe_log, NULL, 0u, 30u) == 0;
            *v3 = i == 1u;
        }
        if (!result)
        {
            fprintf(stderr, "fatal: isa.h refuses the host target flags\n");
            wf_print_file_tail(probe_log, 2048u);
        }
    }
    return result;
}

// The host target's flags (#5466): --host-flags as given, --arch NAME as build.sh's print-host-flags gives
// BUSTER_HOST_ARCH=NAME (vector: x86-64-v4 and the extensions isa.h's predicate names, which every drawn AVX-512
// runner has, tuned for Zen 5), or the same flags by default, without build.sh.
static bool wf_host_target(WfGateCfg* cfg, const char* arch, const char* flags)
{
    bool result = true;
    if (flags != NULL || arch == NULL)
    {
        snprintf(cfg->host_flag_text, sizeof(cfg->host_flag_text), "%s", flags != NULL ? flags : BUSTER_WF_ZEN5_FLAGS);
    }
    else
    {
        result = wf_arch_flags(cfg, arch, cfg->host_flag_text, sizeof(cfg->host_flag_text));
    }
    return result && wf_target_version(cfg, cfg->host_flag_text, cfg->host_flags, &cfg->host_flag_count, &cfg->host_v3);
}

// --other-arch's flags, which have to build the engine's other host version (#6507): two builds of one version would compare as equal and say
// nothing.
static bool wf_other_target(WfGateCfg* cfg, const char* arch)
{
    bool v3 = false;
    bool result = wf_arch_flags(cfg, arch, cfg->other_flag_text, sizeof(cfg->other_flag_text)) && wf_target_version(cfg, cfg->other_flag_text, cfg->other_flags, &cfg->other_flag_count, &v3);
    if (result && v3 == cfg->host_v3)
    {
        fprintf(stderr, "fatal: --other-arch %s builds the host version that --arch builds\n", arch);
        result = false;
    }
    return result;
}

// The drivers' own flags, from the tree's drivers.flags.
static bool wf_driver_flags(WfGateCfg* cfg)
{
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/" BUSTER_WF_DRIVER_FLAGS_PATH, cfg->repo);
    const bool result = wf_driver_flags_read(path, cfg->wf_flag_text, sizeof(cfg->wf_flag_text)) &&
                        wf_driver_flags_parse(cfg->wf_flag_text, "buster-wf", &cfg->wf_flags) &&
                        wf_driver_flags_read(path, cfg->cc_flag_text, sizeof(cfg->cc_flag_text)) &&
                        wf_driver_flags_parse(cfg->cc_flag_text, "buster-cc", &cfg->cc_flags) &&
                        wf_driver_flags_read(path, cfg->opt_flag_text, sizeof(cfg->opt_flag_text)) &&
                        wf_driver_flags_parse(cfg->opt_flag_text, "buster-opt", &cfg->opt_flags) &&
                        wf_driver_flags_read(path, cfg->cxx_flag_text, sizeof(cfg->cxx_flag_text)) &&
                        wf_driver_flags_parse(cfg->cxx_flag_text, "buster-cxx", &cfg->cxx_flags);
    if (!result)
    {
        fprintf(stderr, "fatal: %s isn't the drivers' flag lists\n", path);
    }
    return result;
}

// Every input a selected gate reads, before any gate runs (#5466): a missing corpus, script or tree fails the run
// naming it, never skips the gate or a unit of it. Also sets up the RAD Debugger's layout and build directory.
static bool wf_inputs_present(WfGateCfg* cfg, bool rad_system)
{
    bool result = true;
    const bool tile = wf_gate_selected(cfg, "tile");
    const bool san = wf_gate_selected(cfg, "san") || wf_gate_selected(cfg, "msan");
    const bool tsan = wf_gate_selected(cfg, "tsan");
    const bool skip = wf_gate_selected(cfg, "skip");
    const bool opt = wf_gate_selected(cfg, "opt");
    const bool objects = wf_gate_selected(cfg, "objcheck") || wf_gate_selected(cfg, "equiv") || wf_gate_selected(cfg, "kernels") || wf_gate_selected(cfg, "versions") || wf_gate_selected(cfg, "number") || wf_gate_selected(cfg, "tokfuzz");
    const bool rad = wf_gate_selected(cfg, "rad") || tile || opt || san || tsan || objects;
    char path[PATH_MAX + 64];
    static const char* const scripts[5] = { "arithmetic", "calls", "closures", "strings", "tables" };
    static const char* const skip_lists[4] = { "sqlite", "lua", "musl", "ctest" };
    struct
    {
        bool needed;
        const char* what;
        const char* dir;
        const char* file;
    } need[11] = {
        { tile || opt || san || tsan || skip || objects || wf_gate_selected(cfg, "sqlite"), "SQLite (--corpus)", cfg->corpus, "sqlite/sqlite3.c" },
        { san || skip || objects || wf_gate_selected(cfg, "musl"), "musl (--corpus)", cfg->corpus, "libc/musl/src/string/strverscmp.c" },
        { opt || san || skip || objects || wf_gate_selected(cfg, "ctest"), "c-testsuite (--ctest)", cfg->ctest, "00001.c" },
        { tile || opt || san || tsan || skip || objects || wf_gate_selected(cfg, "lua"), "Lua (--lua)", cfg->lua_src, "lua.c" },
        { wf_gate_selected(cfg, "libraries"), "zlib (--libraries)", cfg->libraries, "zlib/zlib.h" },
        { wf_gate_selected(cfg, "libraries"), "libpng (--libraries)", cfg->libraries, "libpng/png.h" },
        { wf_gate_selected(cfg, "libraries"), "PCRE2 (--libraries)", cfg->libraries, "pcre2/src/pcre2.h.generic" },
        { wf_gate_selected(cfg, "lua"), "the Lua scripts (--lua-scripts)", cfg->lua_scripts, NULL },
        { rad, "the RAD Debugger (--rad)", cfg->rad_root, NULL },
        { skip, "frozen clang headers (--corpus)", cfg->corpus, "headers/usr/lib/clang/23/include/stdarg.h" },
        { skip, "frozen system headers (--corpus)", cfg->corpus, "headers/usr/include/stdio.h" },
    };
    for (uint32_t i = 0u; i < sizeof(need) / sizeof(need[0]); i += 1u)
    {
        if (need[i].needed)
        {
            snprintf(path, sizeof(path), "%s/%s", need[i].dir, need[i].file != NULL ? need[i].file : ".");
            if (!wf_path_exists(path))
            {
                fprintf(stderr, "fatal: missing input, %s: no %s\n", need[i].what, path);
                if (need[i].dir == cfg->libraries)
                {
                    // "zlib/zlib.h": the first part is fetch-pinned's name for it.
                    const int length = (int)strcspn(need[i].file, "/");
                    fprintf(stderr, "       fetch it: fetch-pinned %.*s %s/%.*s (src/buster/tools/ci/fetch-pinned.c)\n", length, need[i].file, cfg->libraries, length, need[i].file);
                }
                result = false;
            }
        }
    }
    for (uint32_t s = 0u; result && wf_gate_selected(cfg, "lua") && s < 5u; s += 1u)
    {
        snprintf(path, sizeof(path), "%s/%s.lua", cfg->lua_scripts, scripts[s]);
        if (!wf_path_exists(path))
        {
            fprintf(stderr, "fatal: the Lua script %s is missing\n", path);
            result = false;
        }
    }
    for (uint32_t i = 0u; result && skip && i < 4u; i += 1u)
    {
        snprintf(path, sizeof(path), "%s/src/samples/compiler/skip_census/%s.tsv", cfg->repo, skip_lists[i]);
        if (!wf_path_exists(path))
        {
            fprintf(stderr, "fatal: missing input, the C3 reviewed skip list: no %s\n", path);
            result = false;
        }
    }
    if (result && rad)
    {
        result = wf_rad_layout(cfg, rad_system);
        snprintf(path, sizeof(path), "%s/src/raddbg/raddbg_main.c", cfg->rad_tree);
        if (result && !wf_path_exists(path))
        {
            fprintf(stderr, "fatal: the RAD Debugger is missing: no %s\n", path);
            result = false;
        }
        if (result && !wf_mkdir_p(cfg->rad_build))
        {
            fprintf(stderr, "fatal: cannot create %s\n", cfg->rad_build);
            result = false;
        }
    }
    return result;
}

// A file older than this goes when a gate has failed: it is of a gate that passed, or a program that can be built again.
static struct timespec wf_failed_since;

static int wf_failed_remove_entry(const char* path, const struct stat* st, int kind, struct FTW* at)
{
    (void)at;
    const char* const dot = strrchr(path, '.');
    const bool older = st->st_ctim.tv_sec != wf_failed_since.tv_sec ? st->st_ctim.tv_sec < wf_failed_since.tv_sec : st->st_ctim.tv_nsec < wf_failed_since.tv_nsec;
    if (kind == FTW_DP)
    {
        (void)rmdir(path); // which leaves one that isn't empty
    }
    else if (kind != FTW_DNR && older && (dot == NULL || strcmp(dot, ".log") != 0))
    {
        (void)unlink(path);
    }
    return 0;
}

// One gate. Those that say BESIDE use one or two CPUs each and nothing of each other's, and run at once.
typedef struct WfGate WfGate;
struct WfGate
{
    const char* name;
    bool (*fn)(const WfGateCfg*);
    bool beside;
};

typedef struct WfGateRun WfGateRun;
struct WfGateRun
{
    double start;
    double end;
    bool ok;
    bool done;
};

// Runs the selected ones of the COUNT gates that say BESIDE, each in a process of its own with its output in two files of the
// run's directory, and waits for all of them. RUNS gets their times and results.
static void wf_gates_beside(const WfGateCfg* cfg, const WfGate* gates, uint32_t count, WfGateRun* runs)
{
    pid_t pids[32];
    // Only this process can wait for the compiles it started: buster-ld's and wf_opt_corpus_test's, which these gates use.
    const bool built = wf_build_wait(cfg, 3u) && wf_build_wait(cfg, 15u);
    WfGateRun* const shared = mmap(NULL, count * sizeof(WfGateRun), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    const bool ready = built && shared != MAP_FAILED && count <= sizeof(pids) / sizeof(pids[0]);
    fflush(stdout);
    fflush(stderr);
    for (uint32_t g = 0u; g < count; g += 1u)
    {
        const bool selected = gates[g].beside && wf_gate_selected(cfg, gates[g].name);
        runs[g].done = selected;
        runs[g].start = wf_now_sec();
        if (g < sizeof(pids) / sizeof(pids[0]))
        {
            pids[g] = selected && ready ? wf_fork_worker() : -1;
            if (pids[g] == 0)
            {
                char out[PATH_MAX + 32], err[PATH_MAX + 32];
                snprintf(out, sizeof(out), "%s/gate_%s.out", cfg->tmp_dir, gates[g].name);
                snprintf(err, sizeof(err), "%s/gate_%s.err", cfg->tmp_dir, gates[g].name);
                bool ok = freopen(out, "w", stdout) != NULL && freopen(err, "w", stderr) != NULL;
                wf_gate_now = gates[g].name;
                ok = ok && gates[g].fn(cfg);
                ok = fflush(stdout) == 0 && fflush(stderr) == 0 && ok;
                shared[g] = (WfGateRun){ .end = wf_now_sec(), .ok = ok };
                _exit(ok ? 0 : 1);
            }
        }
    }
    for (uint32_t g = 0u; g < count && ready; g += 1u)
    {
        if (runs[g].done)
        {
            const bool ended = pids[g] > 0 && wf_wait_proc(pids[g]) == 0;
            runs[g].ok = ended && shared[g].ok;
            runs[g].end = shared[g].end != 0.0 ? shared[g].end : wf_now_sec();
        }
    }
    if (shared != MAP_FAILED)
    {
        (void)munmap(shared, count * sizeof(WfGateRun));
    }
}

// What the gate NAME wrote while it ran beside others.
static void wf_gate_print(const WfGateCfg* cfg, const char* name)
{
    FILE* const streams[2] = { stdout, stderr };
    static const char* const ends[2] = { "out", "err" };
    for (uint32_t s = 0u; s < 2u; s += 1u)
    {
        char path[PATH_MAX + 32], bytes[4096];
        snprintf(path, sizeof(path), "%s/gate_%s.%s", cfg->tmp_dir, name, ends[s]);
        FILE* const file = fopen(path, "rb");
        for (size_t n = file != NULL ? fread(bytes, 1u, sizeof(bytes), file) : 0u; n != 0u; n = fread(bytes, 1u, sizeof(bytes), file))
        {
            (void)fwrite(bytes, 1u, n, streams[s]);
        }
        if (file != NULL)
        {
            fclose(file);
        }
        fflush(streams[s]);
    }
}

// Resolve a supplied driver before a worker changes to a corpus's build directory.
static bool wf_driver_path(const char* option, const char* path, char bin[PATH_MAX])
{
    struct stat status;
    const bool ok = realpath(path, bin) != NULL && stat(bin, &status) == 0 && S_ISREG(status.st_mode) && access(bin, X_OK) == 0;
    if (!ok)
    {
        fprintf(stderr, "fatal: %s: no such program: %s\n", option, path);
    }
    return ok;
}

static int wf_gates_main(int argc, char** argv)
{
    int result;
    WfGateCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    const char* const home = getenv("HOME") != NULL ? getenv("HOME") : "/tmp";
    if (getcwd(cfg.repo, sizeof(cfg.repo)) == NULL)
    {
        snprintf(cfg.repo, sizeof(cfg.repo), ".");
    }
    snprintf(cfg.corpus, sizeof(cfg.corpus), "/var/lib/buster-9700x/corpora/preprocessor-391e729af658");
    if (!wf_path_exists(cfg.corpus))
    {
        snprintf(cfg.corpus, sizeof(cfg.corpus), "%s/buster-fast-bench/wf-corpus", home);
    }
    snprintf(cfg.ctest, sizeof(cfg.ctest), "%s/buster-fast-bench/wf-c-testsuite/tests/single-exec", home);
    snprintf(cfg.lua_src, sizeof(cfg.lua_src), "%s/buster-fast-bench/wf-m1/corpora/lua-5.4.8/src", home);
    snprintf(cfg.libraries, sizeof(cfg.libraries), "%s/buster-fast-bench/wf-m1/corpora", home);
    snprintf(cfg.rad_root, sizeof(cfg.rad_root), "%s/buster-fast-bench/wf-vs-tape-agy/rad/raddebugger-tape-5b0d5f6", home);
    snprintf(cfg.clang_bin, sizeof(cfg.clang_bin),
             "%s/.cache/buster/benchpress-clang/efdd1dbd089b99bfcfcde7b8eb1236163f2e88df5a981cca4f783ec9cb5e0378/bin/clang", home);
    if (!wf_path_exists(cfg.clang_bin))
    {
        snprintf(cfg.clang_bin, sizeof(cfg.clang_bin), "clang");
    }
    snprintf(cfg.tmp_dir, sizeof(cfg.tmp_dir), "/dev/shm/wf_gates_%d_XXXXXX", (int)getpid());
    cfg.own_tmp = true;
    const char* linker = "built";
    const char* arch = NULL;
    const char* host_flags = NULL;
    const char* other_arch = NULL;
    bool rad_system = false;
    bool usage = false;

    for (int i = 1; i < argc && !usage; i += 1)
    {
        if (strcmp(argv[i], "--inputs") == 0 && i + 1 < argc)
        {
            // src/buster/tools/ci/fetch-pinned.c's `wavefront` layout (#5466): every corpus under one directory.
            const char* const root = argv[++i];
            snprintf(cfg.corpus, sizeof(cfg.corpus), "%s/corpus", root);
            snprintf(cfg.ctest, sizeof(cfg.ctest), "%s/c-testsuite/tests/single-exec", root);
            snprintf(cfg.lua_src, sizeof(cfg.lua_src), "%s/lua/src", root);
            snprintf(cfg.libraries, sizeof(cfg.libraries), "%s", root);
            snprintf(cfg.rad_root, sizeof(cfg.rad_root), "%s/raddebugger", root);
        }
        else if (strcmp(argv[i], "--arch") == 0 && i + 1 < argc)
        {
            arch = argv[++i];
        }
        else if (strcmp(argv[i], "--other-arch") == 0 && i + 1 < argc)
        {
            other_arch = argv[++i];
        }
        else if (strcmp(argv[i], "--host-flags") == 0 && i + 1 < argc)
        {
            host_flags = argv[++i];
        }
        else if (strcmp(argv[i], "--rad-system-headers") == 0)
        {
            rad_system = true;
        }
        else if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc)
        {
            snprintf(cfg.repo, sizeof(cfg.repo), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--corpus") == 0 && i + 1 < argc)
        {
            snprintf(cfg.corpus, sizeof(cfg.corpus), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--ctest") == 0 && i + 1 < argc)
        {
            snprintf(cfg.ctest, sizeof(cfg.ctest), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--lua") == 0 && i + 1 < argc)
        {
            snprintf(cfg.lua_src, sizeof(cfg.lua_src), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--lua-scripts") == 0 && i + 1 < argc)
        {
            snprintf(cfg.lua_scripts, sizeof(cfg.lua_scripts), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--libraries") == 0 && i + 1 < argc)
        {
            snprintf(cfg.libraries, sizeof(cfg.libraries), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--rad") == 0 && i + 1 < argc)
        {
            snprintf(cfg.rad_root, sizeof(cfg.rad_root), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            snprintf(cfg.clang_bin, sizeof(cfg.clang_bin), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc)
        {
            cfg.only = argv[++i];
        }
        else if (strcmp(argv[i], "--except") == 0 && i + 1 < argc)
        {
            cfg.except = argv[++i];
        }
        else if (strcmp(argv[i], "--tmp") == 0 && i + 1 < argc)
        {
            snprintf(cfg.tmp_dir, sizeof(cfg.tmp_dir), "%s", argv[++i]);
            cfg.own_tmp = false;
        }
        else if (strcmp(argv[i], "--linker") == 0 && i + 1 < argc)
        {
            linker = argv[++i];
        }
        else if ((strcmp(argv[i], "--parent-cc") == 0 || strcmp(argv[i], "--parent-opt") == 0) && i + 1 < argc)
        {
            char* const parent = strcmp(argv[i], "--parent-cc") == 0 ? cfg.parent_cc_bin : cfg.parent_opt_bin;
            usage = !wf_driver_path(argv[i], argv[i + 1], parent);
            i += 1;
        }
        else if ((strcmp(argv[i], "--candidate-cc") == 0 || strcmp(argv[i], "--candidate-opt") == 0) && i + 1 < argc)
        {
            char* const candidate = strcmp(argv[i], "--candidate-cc") == 0 ? cfg.candidate_cc_bin : cfg.candidate_opt_bin;
            usage = !wf_driver_path(argv[i], argv[i + 1], candidate);
            i += 1;
        }
        else if (strcmp(argv[i], "--require-qemu") == 0)
        {
            cfg.require_qemu = true;
        }
        else if (strcmp(argv[i], "--keep-tmp") == 0)
        {
            cfg.keep_tmp = true;
        }
        else
        {
            // An option it doesn't know, or one without its operand, fails: a misspelt input never runs the defaults.
            fprintf(stderr, "fatal: unknown option or missing operand: %s\n", argv[i]);
            usage = true;
        }
    }
    // Each name --only or --except lists is a gate's, or `all` for --only: a misspelt one would otherwise run nothing, or
    // everything, and pass.
    for (uint32_t list = 0u; list < 2u; list += 1u)
    {
        for (const char* p = list == 0u ? cfg.only : cfg.except; !usage && p != NULL && *p != '\0';)
        {
            const char* const comma = strchr(p, ',');
            const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
            bool known = false;
            for (uint32_t g = list; g < BUSTER_WF_GATE_NAMES && !known; g += 1u)
            {
                known = strlen(wf_gate_names[g]) == len && memcmp(wf_gate_names[g], p, len) == 0;
            }
            if (!known)
            {
                fprintf(stderr, "fatal: --%s names no gate: %.*s\n", list == 0u ? "only" : "except", (int)len, p);
                usage = true;
            }
            p = comma != NULL ? comma + 1 : NULL;
        }
    }
    if (!usage && (cfg.parent_cc_bin[0] != '\0') != (cfg.parent_opt_bin[0] != '\0'))
    {
        fprintf(stderr, "fatal: --parent-cc and --parent-opt go together\n");
        usage = true;
    }
    if (!usage && (cfg.candidate_cc_bin[0] != '\0') != (cfg.candidate_opt_bin[0] != '\0'))
    {
        fprintf(stderr, "fatal: --candidate-cc and --candidate-opt go together\n");
        usage = true;
    }
    if (!usage && cfg.candidate_cc_bin[0] != '\0' && (!wf_gate_selected(&cfg, "objcheck") || cfg.parent_cc_bin[0] == '\0'))
    {
        fprintf(stderr, "fatal: --candidate-cc and --candidate-opt need the objcheck gate with --parent-cc and --parent-opt\n");
        usage = true;
    }
    if (!usage && cfg.parent_cc_bin[0] != '\0' && !wf_gate_selected(&cfg, "objcheck") && !wf_gate_selected(&cfg, "versions"))
    {
        fprintf(stderr, "fatal: --parent-cc and --parent-opt are for the gates objcheck and versions, which --only or --except leaves out\n");
        usage = true;
    }
    if (!usage && cfg.parent_cc_bin[0] == '\0' && wf_gate_selected(&cfg, "versions"))
    {
        fprintf(stderr, "fatal: the versions gate needs --parent-cc and --parent-opt, the drivers of the other host version\n");
        usage = true;
    }
    if (!usage && other_arch != NULL && !wf_gate_selected(&cfg, "equiv"))
    {
        fprintf(stderr, "fatal: --other-arch is for the equiv gate, which --only doesn't name\n");
        usage = true;
    }
    if (cfg.lua_scripts[0] == '\0')
    {
        snprintf(cfg.lua_scripts, sizeof(cfg.lua_scripts), "%s/src/samples/compiler/lua", cfg.repo);
    }

    // Before any path in it is written down: this run's own has its name only now.
    const bool made = !usage && (cfg.own_tmp ? wf_own_directory(cfg.tmp_dir, !cfg.keep_tmp) : wf_mkdir_p(cfg.tmp_dir));
    cfg.ld_clang = strcmp(linker, "clang") == 0;
    cfg.ld_build = strcmp(linker, "built") == 0;
    if (cfg.ld_clang)
    {
        const char* const slash = strrchr(cfg.clang_bin, '/');
        if (slash != NULL)
        {
            char lld_path[PATH_MAX];
            const size_t dir_len = (size_t)(slash - cfg.clang_bin);
            if (dir_len + 8u < sizeof(lld_path))
            {
                snprintf(lld_path, sizeof(lld_path), "%.*s/ld.lld", (int)dir_len, cfg.clang_bin);
                cfg.ld_lld = access(lld_path, X_OK) == 0;
            }
        }
    }
    if (cfg.ld_build)
    {
        snprintf(cfg.ld_bin, sizeof(cfg.ld_bin), "%s/buster-ld", cfg.tmp_dir);
    }
    else if (!cfg.ld_clang && realpath(linker, cfg.ld_bin) == NULL)
    {
        cfg.ld_bin[0] = '\0';
    }

    if (usage)
    {
        fprintf(stderr, "usage: wf_gates [--only GATE[,GATE...]] [--except GATE[,GATE...]] [--inputs DIR] [--corpus DIR] [--ctest DIR] [--lua DIR] "
                        "[--lua-scripts DIR] [--libraries DIR] [--rad DIR] [--rad-system-headers] [--clang PATH] [--arch NAME | --host-flags FLAGS] [--other-arch NAME] "
                        "[--linker built|clang|PATH] [--parent-cc PATH --parent-opt PATH [--candidate-cc PATH --candidate-opt PATH]] "
                        "[--require-qemu] [--repo DIR] [--tmp DIR] [--keep-tmp]\n"
                        "       wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]]\n");
        result = 2;
    }
    else if (!made)
    {
        fprintf(stderr, "fatal: cannot create %s\n", cfg.tmp_dir);
        result = 1;
    }
    else if (!wf_host_target(&cfg, arch, host_flags) || (other_arch != NULL && !wf_other_target(&cfg, other_arch)) || !wf_driver_flags(&cfg))
    {
        result = 1;
    }
    else if (!wf_inputs_present(&cfg, rad_system))
    {
        result = 1;
    }
    else if (!cfg.ld_clang && cfg.ld_bin[0] == '\0')
    {
        fprintf(stderr, "fatal: --linker %s: no such file (built, clang or the path of a buster-ld)\n", linker);
        result = 1;
    }
    else
    {
        printf("linker: %s\n", cfg.ld_clang ? (cfg.ld_lld ? "clang -no-pie -fuse-ld=lld" : "clang -no-pie") : cfg.ld_bin);
        printf("host version: %s\n", cfg.host_v3 ? "v3 (x86-64-v3 + AES-NI)" : "zen5 (AVX-512)");
        printf("host target:");
        for (uint32_t i = 0u; i < cfg.host_flag_count; i += 1u)
        {
            printf(" %s", cfg.host_flags[i]);
        }
        if (cfg.other_flag_count != 0u)
        {
            printf("\nother host target:");
            for (uint32_t i = 0u; i < cfg.other_flag_count; i += 1u)
            {
                printf(" %s", cfg.other_flags[i]);
            }
        }
        printf("\nRAD headers: %s\n", cfg.rad_system_headers ? "this host's (--rad-system-headers)" : "rad_root/headers");
        (void)setenv("BUSTER_WF_HOST_TIER", cfg.host_v3 ? "v3" : "zen5", 1);
        snprintf(cfg.wf_bin, sizeof(cfg.wf_bin), "%s/buster-wf", cfg.tmp_dir);
        snprintf(cfg.wf_cc_bin, sizeof(cfg.wf_cc_bin), "%s/buster-cc", cfg.tmp_dir);
        snprintf(cfg.wf_opt_cc_bin, sizeof(cfg.wf_opt_cc_bin), "%s/buster-opt", cfg.tmp_dir);
        snprintf(cfg.wf_opt_san_bin, sizeof(cfg.wf_opt_san_bin), "%s/buster-opt-san", cfg.tmp_dir);
        snprintf(cfg.wf_opt_test_bin, sizeof(cfg.wf_opt_test_bin), "%s/wf_opt_test", cfg.tmp_dir);
        snprintf(cfg.wf_opt_test_san_bin, sizeof(cfg.wf_opt_test_san_bin), "%s/wf_opt_test_san", cfg.tmp_dir);
        snprintf(cfg.wf_opt_b1_test_bin, sizeof(cfg.wf_opt_b1_test_bin), "%s/wf_opt_b1_test", cfg.tmp_dir);
        snprintf(cfg.wf_opt_b1_test_san_bin, sizeof(cfg.wf_opt_b1_test_san_bin), "%s/wf_opt_b1_test_san", cfg.tmp_dir);
        snprintf(cfg.wf_opt_b2_test_bin, sizeof(cfg.wf_opt_b2_test_bin), "%s/wf_opt_b2_test", cfg.tmp_dir);
        snprintf(cfg.wf_opt_b2_test_san_bin, sizeof(cfg.wf_opt_b2_test_san_bin), "%s/wf_opt_b2_test_san", cfg.tmp_dir);
        snprintf(cfg.wf_opt_corpus_test_bin, sizeof(cfg.wf_opt_corpus_test_bin), "%s/wf_opt_corpus_test", cfg.tmp_dir);
        snprintf(cfg.wf_opt_corpus_test_san_bin, sizeof(cfg.wf_opt_corpus_test_san_bin), "%s/wf_opt_corpus_test_san", cfg.tmp_dir);
        snprintf(cfg.wf_opt_enc_test_bin, sizeof(cfg.wf_opt_enc_test_bin), "%s/wf_opt_enc_test", cfg.tmp_dir);
        snprintf(cfg.wf_opt_enc_test_san_bin, sizeof(cfg.wf_opt_enc_test_san_bin), "%s/wf_opt_enc_test_san", cfg.tmp_dir);
        snprintf(cfg.wf_objcheck_bin, sizeof(cfg.wf_objcheck_bin), "%s/wf_objcheck", cfg.tmp_dir);
        snprintf(cfg.wf_equiv_bin, sizeof(cfg.wf_equiv_bin), "%s/wf_equiv", cfg.tmp_dir);
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            snprintf(cfg.wf_number_test_bin[i], sizeof(cfg.wf_number_test_bin[i]), "%s/wf_number_test%s", cfg.tmp_dir, i == 0u ? "" : "_ubsan");
            snprintf(cfg.wf_other_obj[i], sizeof(cfg.wf_other_obj[i]), "%s/%s_other.o", cfg.tmp_dir, i == 0u ? "wf_cc" : "wf_opt_cc");
            snprintf(cfg.wf_other_bin[i], sizeof(cfg.wf_other_bin[i]), "%s/%s-other", cfg.tmp_dir, i == 0u ? "buster-cc" : "buster-opt");
            snprintf(cfg.wf_version_obj[i], sizeof(cfg.wf_version_obj[i]), "%s/%s_version.o", cfg.tmp_dir, i == 0u ? "wf_cc" : "wf_opt_cc");
            snprintf(cfg.wf_version_bin[i], sizeof(cfg.wf_version_bin[i]), "%s/%s-version", cfg.tmp_dir, i == 0u ? "buster-cc" : "buster-opt");
        }
        snprintf(cfg.wf_san_bin, sizeof(cfg.wf_san_bin), "%s/buster-wf-san", cfg.tmp_dir);
        snprintf(cfg.wf_cxx_bin, sizeof(cfg.wf_cxx_bin), "%s/buster-cxx", cfg.tmp_dir);
        snprintf(cfg.wf_cxx_san_bin, sizeof(cfg.wf_cxx_san_bin), "%s/buster-cxx-san", cfg.tmp_dir);
        snprintf(cfg.wf_cxx_check_bin, sizeof(cfg.wf_cxx_check_bin), "%s/wf_cxx_check", cfg.tmp_dir);
        snprintf(cfg.wf_wfd_bin, sizeof(cfg.wf_wfd_bin), "%s/buster-wfd", cfg.tmp_dir);
        snprintf(cfg.wf_wfc_bin, sizeof(cfg.wf_wfc_bin), "%s/buster-wfc", cfg.tmp_dir);
        snprintf(cfg.wf_wfd_san_bin, sizeof(cfg.wf_wfd_san_bin), "%s/buster-wfd-san", cfg.tmp_dir);
        snprintf(cfg.wf_wfc_san_bin, sizeof(cfg.wf_wfc_san_bin), "%s/buster-wfc-san", cfg.tmp_dir);
        snprintf(cfg.wf_msan_bin, sizeof(cfg.wf_msan_bin), "%s/buster-wf-msan", cfg.tmp_dir);
        snprintf(cfg.wf_tsan_bin, sizeof(cfg.wf_tsan_bin), "%s/buster-wf-tsan", cfg.tmp_dir);

        const double t_start = wf_now_sec();
        wf_gates_start = t_start;
        static const WfGate gates[] = {
            { "build", wf_gate_build, false },
            { "self", wf_gate_self, false },
            { "tile", wf_gate_tile, true },
            { "ctest", wf_gate_ctest, true },
            { "sqlite", wf_gate_sqlite, true },
            { "lua", wf_gate_lua, true },
            { "musl", wf_gate_musl, true },
            { "rad", wf_gate_rad, true },
            { "libraries", wf_gate_libraries, true },
            { "skip", wf_gate_skip, true },
            { "tokfuzz", wf_gate_tokfuzz, true },
            { "objcheck", wf_gate_objcheck, false },
            { "opt", wf_gate_opt, false },
            { "san", wf_gate_san, false },
            { "cxx", wf_gate_cxx, false },
            { "calls", wf_gate_calls, false },
            { "msan", wf_gate_msan, false },
            { "tsan", wf_gate_tsan, false },
            { "csmith", wf_gate_csmith, false },
            { "equiv", wf_gate_equiv, false },
            { "kernels", wf_gate_kernels, false },
            { "versions", wf_gate_versions, false },
            { "number", wf_gate_number, false },
            { "gen", wf_gate_gen, false },
        };

        bool all_ok = true;
        WfGateRun runs[sizeof(gates) / sizeof(gates[0])] = { 0 };
        for (uint32_t g = 0u; g < sizeof(gates) / sizeof(gates[0]); g += 1u)
        {
            if (!all_ok && !runs[g].done)
            {
                // A gate that ran beside a failed one still says what it found.
                continue;
            }
            if (g > 0u && !wf_gate_selected(&cfg, gates[g].name))
            {
                continue;
            }
            if (g == 0u && !wf_gate_selected(&cfg, "build"))
            {
                bool built = true;
                for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
                {
                    built = built && (!wf_build_wanted(&cfg, i, NULL) || wf_path_exists(wf_build_output(&cfg, i)));
                }
                if (built)
                {
                    continue;
                }
            }
            if (gates[g].beside && !runs[g].done)
            {
                (void)clock_gettime(CLOCK_REALTIME_COARSE, &wf_failed_since); // the clock of the files' times
                wf_gate_now = gates[g].name;
                wf_gates_beside(&cfg, gates, sizeof(gates) / sizeof(gates[0]), runs);
            }
            if (runs[g].done)
            {
                printf("==> GATE [%s] at %.2fs ...\n", gates[g].name, runs[g].start - t_start);
                wf_gate_print(&cfg, gates[g].name);
                printf("==> GATE [%s]: %s (%.2fs, beside others)\n", gates[g].name, runs[g].ok ? "PASS" : "FAIL", runs[g].end - runs[g].start);
                all_ok = all_ok && runs[g].ok;
            }
            else
            {
                const double tg0 = wf_now_sec();
                (void)clock_gettime(CLOCK_REALTIME_COARSE, &wf_failed_since);
                wf_gate_now = gates[g].name;
                printf("==> GATE [%s] at %.2fs ...\n", gates[g].name, tg0 - t_start);
                fflush(stdout);
                all_ok = gates[g].fn(&cfg);
                printf("==> GATE [%s]: %s (%.2fs)\n", gates[g].name, all_ok ? "PASS" : "FAIL", wf_now_sec() - tg0);
            }
            fflush(stdout);
        }

        wf_gate_now = "none";
        for (uint32_t i = 0u; i < BUSTER_WF_BUILD_COUNT; i += 1u)
        {
            if (wf_build_pending[i] >= 0 && all_ok)
            {
                // No gate waited for it, so a failure would otherwise go unseen.
                all_ok = wf_build_wait(&cfg, i);
            }
            else if (wf_build_pending[i] >= 0)
            {
                // An earlier gate failed before a gate that uses this build waited for it.
                (void)kill(-wf_build_pending[i], SIGKILL);
                (void)wf_wait_proc(wf_build_pending[i]);
                wf_build_pending[i] = -1;
            }
        }
        if (!cfg.keep_tmp && all_ok)
        {
            char rm_cmd[PATH_MAX + 32];
            snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", cfg.tmp_dir);
            char* av[] = { "bash", "-c", rm_cmd, NULL };
            (void)wf_run_proc(av, "/tmp", NULL, "/dev/null", "/dev/null", NULL, 0u, 30u);
            if (!wf_path_exists(cfg.tmp_dir))
            {
                // Its name may be another's from here on.
                wf_guard_directory->path[0] = '\0';
            }
        }
        else if (!cfg.keep_tmp && cfg.own_tmp)
        {
            wf_guard_directory->path[0] = '\0';
            (void)nftw(cfg.tmp_dir, wf_failed_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
            printf("%s has the logs and the failed gate's files; --keep-tmp keeps the rest too\n", cfg.tmp_dir);
        }
        wf_build_print_times();
        printf("=== WAVEFRONT GATES: %s (total %.2fs) ===\n", all_ok ? "ALL PASS" : "FAILED", wf_now_sec() - t_start);
        result = all_ok ? 0 : 1;
    }
    return result;
}

int main(int argc, char** argv)
{
    int result = 1;
    if (!wf_guard_supported() || !wf_guard_start())
    {
        // It has said so.
    }
    else if (argc == 3 && strcmp(argv[1], "--cancel-control") == 0)
    {
        result = wf_cancel_control(argv[2]);
    }
    else
    {
        result = argc > 1 && strcmp(argv[1], "--fixture") == 0 ? wf_fx_main(argc, argv) : wf_gates_main(argc, argv);
    }
    if (wf_guard_pid > 0)
    {
        wf_guard_stop();
    }
    return result;
}
