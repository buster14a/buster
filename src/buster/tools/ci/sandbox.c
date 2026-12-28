// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs a program that isn't trusted, or that must not depend on the machine, with nothing but what it is given (#6364,
// docs/commands/check-linked.md):
//
//   sandbox [--read PATH[:AS]]... [--write PATH[:AS]]... [--folder PATH] [--set NAME=VALUE]... [--seconds N] [--memory MIB]
//           [--processes N] [--file MIB] [--filter 0] -- COMMAND [ARGUMENT...]
//   sandbox --self-test
//
// The program gets user, mount, process, network and IPC namespaces of its own. Its root has the paths that are named, those
// of --write alone to be written, /proc, a few devices, and a /tmp and a /dev/shm of its own. There is no network, not even
// a loopback that is up, no capability, no way to gain one, and only the variables that --set gives beside PATH, HOME and
// LC_ALL. Of the caller's open files it has standard output and standard error alone: its standard input is /dev/null, and
// every other descriptor is closed. All of its processes end with the command, at --seconds (60), or when they hold more than --memory (4096)
// together, which is looked at 50 times a second.
//
// It can't make a user namespace, in which it would have capabilities again: the kernel's limit is 0 in there. A program that
// tries is told "not permitted", as where only root may: Firefox's debug build stops at the limit's own error. Only that
// answer comes from a filter of system calls, which --filter 0 leaves out for the self-test.
//
// It exits as the command does, with 128 and the signal's number where one ended it, or with
#define BUSTER_SANDBOX_TIME 124   // the command took too long,
#define BUSTER_SANDBOX_FAILED 125 // the sandbox couldn't be made,
#define BUSTER_SANDBOX_MEMORY 126 // its processes took too much memory.

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/close_range.h>
#include <linux/filter.h>
#include <linux/mount.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <time.h>
#include <unistd.h>

// <sys/mount.h> and <linux/mount.h> don't go together with every C library.
int mount(const char* source, const char* target, const char* type, unsigned long flags, const void* data);
int umount2(const char* target, int flags);

#define BUSTER_SANDBOX_PATHS 256
#define BUSTER_SANDBOX_VARIABLES 64
#define BUSTER_SANDBOX_SEEN 16384
#define BUSTER_SANDBOX_PATH_BYTES 4096
#define BUSTER_SANDBOX_ROOT "/tmp"

typedef struct SandboxPath SandboxPath;
struct SandboxPath
{
    const char* source;
    const char* place;
    int file; // the source, once it is open
    bool writable;
    bool folder;
};

typedef struct Sandbox Sandbox;
struct Sandbox
{
    SandboxPath paths[BUSTER_SANDBOX_PATHS];
    uint32_t path_count;
    char* variables[BUSTER_SANDBOX_VARIABLES + 4];
    uint32_t variable_count;
    const char* folder;
    char** command;
    uint64_t seconds;
    uint64_t memory_mib;
    uint64_t processes;
    uint64_t file_mib;
    bool unfiltered;
};

__attribute__((format(printf, 1, 2), noreturn)) static void sandbox_die(const char* format, ...)
{
    const int error = errno;
    va_list arguments;
    va_start(arguments, format);
    fputs("sandbox: ", stderr);
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "%s%s\n", error != 0 ? ": " : "", error != 0 ? strerror(error) : "");
    va_end(arguments);
    _exit(BUSTER_SANDBOX_FAILED);
}

static void sandbox_expect(bool right, const char* what)
{
    if (!right)
    {
        sandbox_die("%s", what);
    }
}

static void sandbox_write(const char* path, const char* text)
{
    const int file = open(path, O_WRONLY | O_CLOEXEC);
    sandbox_expect(file >= 0 && write(file, text, strlen(text)) == (ssize_t)strlen(text), path);
    close(file);
}

static uint64_t sandbox_now_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

// Makes the folders of `path` below the new root, and `path` itself: a folder, or an empty file to mount one on.
static void sandbox_place(const char* path, bool folder, char* full)
{
    const int length = snprintf(full, BUSTER_SANDBOX_PATH_BYTES, BUSTER_SANDBOX_ROOT "%s", path);
    sandbox_expect(path[0] == '/' && strstr(path, "/../") == NULL && length > 0 && length < BUSTER_SANDBOX_PATH_BYTES, path);
    for (char* slash = strchr(full + sizeof(BUSTER_SANDBOX_ROOT), '/'); slash != NULL; slash = strchr(slash + 1, '/'))
    {
        *slash = '\0';
        sandbox_expect(mkdir(full, 0755) == 0 || errno == EEXIST, full);
        *slash = '/';
    }
    if (folder)
    {
        sandbox_expect(mkdir(full, 0755) == 0 || errno == EEXIST, full);
    }
    else
    {
        const int file = open(full, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        sandbox_expect(file >= 0 || errno == EROFS, full);
        close(file);
    }
}

static void sandbox_bind(const SandboxPath* path)
{
    char full[BUSTER_SANDBOX_PATH_BYTES];
    char source[64];
    sandbox_place(path->place, path->folder, full);
    snprintf(source, sizeof(source), "/proc/self/fd/%d", path->file);
    sandbox_expect(mount(source, full, NULL, MS_BIND | MS_REC, NULL) == 0, path->source);
    // What the mount forbids already stays forbidden.
    struct mount_attr attributes = { .attr_set = MOUNT_ATTR_NOSUID | MOUNT_ATTR_NODEV | (path->writable ? 0u : MOUNT_ATTR_RDONLY) };
    sandbox_expect(syscall(SYS_mount_setattr, -1, full, AT_RECURSIVE, &attributes, sizeof(attributes)) == 0, path->source);
}

static void sandbox_root(Sandbox* sandbox)
{
    static const char* const devices[] = { "/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom" };
    char size[64];
    snprintf(size, sizeof(size), "mode=1777,size=%lluM", (unsigned long long)sandbox->memory_mib);
    // Mounts of this process's own: its parent goes on seeing the machine's /proc, by which it counts the memory.
    sandbox_expect(unshare(CLONE_NEWNS) == 0 && mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) == 0, "making the mounts private");
    SandboxPath held[sizeof(devices) / sizeof(devices[0])];
    for (uint32_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i += 1)
    {
        held[i] = (SandboxPath){ .source = devices[i], .place = devices[i], .file = open(devices[i], O_PATH | O_CLOEXEC), .writable = true };
        sandbox_expect(held[i].file >= 0, devices[i]);
    }
    // All sources are opened in this namespace, before the new root covers some of them.
    for (uint32_t i = 0; i < sandbox->path_count; i += 1)
    {
        SandboxPath* path = &sandbox->paths[i];
        struct stat status;
        path->file = open(path->source, O_PATH | O_CLOEXEC);
        sandbox_expect(path->file >= 0 && fstat(path->file, &status) == 0, path->source);
        path->folder = S_ISDIR(status.st_mode);
    }
    sandbox_expect(mount("tmpfs", BUSTER_SANDBOX_ROOT, "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=16M") == 0, "mounting the root");
    // Before the paths that are given, which may lie below them.
    static const char* const own[] = { "/tmp", "/dev/shm" };
    for (uint32_t i = 0; i < sizeof(own) / sizeof(own[0]); i += 1)
    {
        char full[BUSTER_SANDBOX_PATH_BYTES];
        sandbox_place(own[i], true, full);
        sandbox_expect(mount("tmpfs", full, "tmpfs", MS_NOSUID | MS_NODEV, size) == 0, own[i]);
    }
    for (uint32_t i = 0; i < sandbox->path_count; i += 1)
    {
        sandbox_bind(&sandbox->paths[i]);
    }
    for (uint32_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i += 1)
    {
        char full[BUSTER_SANDBOX_PATH_BYTES];
        char source[64];
        sandbox_place(held[i].place, false, full);
        snprintf(source, sizeof(source), "/proc/self/fd/%d", held[i].file);
        sandbox_expect(mount(source, full, NULL, MS_BIND, NULL) == 0, devices[i]);
    }
    char full[BUSTER_SANDBOX_PATH_BYTES];
    sandbox_place("/proc", true, full);
    sandbox_expect(mount("proc", full, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) == 0, "mounting /proc");
    sandbox_expect(symlink("/proc/self/fd", BUSTER_SANDBOX_ROOT "/dev/fd") == 0, "linking /dev/fd");
    sandbox_place("/.old", true, full);
    sandbox_expect(syscall(SYS_pivot_root, BUSTER_SANDBOX_ROOT, full) == 0 && chdir("/") == 0 && umount2("/.old", 2 /* MNT_DETACH */) == 0 && rmdir("/.old") == 0, "changing the root");
    struct mount_attr attributes = { .attr_set = MOUNT_ATTR_RDONLY };
    sandbox_expect(syscall(SYS_mount_setattr, -1, "/", 0, &attributes, sizeof(attributes)) == 0, "closing the root");
}

static void sandbox_limit(int resource, uint64_t most)
{
    const struct rlimit limit = { most, most };
    sandbox_expect(setrlimit(resource, &limit) == 0, "setting a limit");
}

static void sandbox_drop(void)
{
    for (int capability = 0; prctl(PR_CAPBSET_READ, capability) >= 0; capability += 1)
    {
        sandbox_expect(prctl(PR_CAPBSET_DROP, capability) == 0, "dropping a capability");
    }
    struct __user_cap_header_struct header = { .version = _LINUX_CAPABILITY_VERSION_3 };
    struct __user_cap_data_struct none[2] = { 0 };
    sandbox_expect(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0) == 0 && syscall(SYS_capset, &header, none) == 0 && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "dropping the capabilities");
    errno = 0;
}

// The answers to a program that wants a user namespace. clone3 has its flags in memory, which a filter can't read: it isn't
// there, and the C library takes clone instead. So are the calls of the two 32-bit interfaces, which have other numbers.
static void sandbox_filter(void)
{
    enum
    {
        X32 = 0x40000000,
    };
    static struct sock_filter steps[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 0, 7),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, X32, 5, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone3, 4, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_unshare, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_NEWUSER, 1, 2),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const struct sock_fprog program = { .len = sizeof(steps) / sizeof(steps[0]), .filter = steps };
    sandbox_expect(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0, "setting the filter of system calls");
}

static int sandbox_exit_status(int status)
{
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

// The first process of the namespace: it makes the root, starts the command, and ends with it, and all others with it.
__attribute__((noreturn)) static void sandbox_first(Sandbox* sandbox)
{
    sandbox_expect(prctl(PR_SET_PDEATHSIG, SIGKILL) == 0, "tying the sandbox to its parent");
    sandbox_root(sandbox);
    sandbox_expect(sandbox->folder == NULL || chdir(sandbox->folder) == 0, sandbox->folder != NULL ? sandbox->folder : "");
    sandbox_limit(RLIMIT_CORE, 1);
    sandbox_limit(RLIMIT_FSIZE, sandbox->file_mib << 20);
    sandbox_limit(RLIMIT_NPROC, sandbox->processes);
    sandbox_drop();
    if (!sandbox->unfiltered)
    {
        sandbox_filter();
    }
    const pid_t command = fork();
    sandbox_expect(command >= 0, "starting the command");
    if (command == 0)
    {
        // This process's own are closed as they are opened, and here once more.
        sandbox_expect(syscall(SYS_close_range, 3u, ~0u, (unsigned)CLOSE_RANGE_CLOEXEC) == 0, "closing the files");
        execve(sandbox->command[0], sandbox->command, sandbox->variables);
        sandbox_die("%s", sandbox->command[0]);
    }
    int result = BUSTER_SANDBOX_FAILED;
    for (bool waiting = true; waiting;)
    {
        int status = 0;
        const pid_t ended = waitpid(-1, &status, 0);
        waiting = ended != command && (ended > 0 || errno == EINTR);
        result = ended == command ? sandbox_exit_status(status) : result;
    }
    _exit(result);
}

// What `first` and all that descends from it have in memory for themselves, in MiB: the anonymous and the shared pages. As
// the first of its namespace it is the parent of every process in there whose own parent has ended.
static uint64_t sandbox_memory(pid_t first)
{
    static struct
    {
        long pid;
        long parent;
        uint64_t kib;
        bool inside;
    } seen[BUSTER_SANDBOX_SEEN];
    uint32_t count = 0;
    DIR* processes = opendir("/proc");
    sandbox_expect(processes != NULL, "reading /proc");
    for (struct dirent* entry = readdir(processes); entry != NULL; entry = readdir(processes))
    {
        const long pid = strtol(entry->d_name, NULL, 10);
        char path[300];
        char line[256];
        snprintf(path, sizeof(path), "/proc/%s/status", entry->d_name);
        FILE* file = pid > 0 && count < BUSTER_SANDBOX_SEEN ? fopen(path, "r") : NULL;
        if (file != NULL)
        {
            seen[count].pid = pid;
            seen[count].parent = 0;
            seen[count].kib = 0;
            seen[count].inside = pid == (long)first;
            while (fgets(line, sizeof(line), file) != NULL)
            {
                unsigned long long part = 0;
                (void)!sscanf(line, "PPid: %ld", &seen[count].parent);
                seen[count].kib += sscanf(line, "RssAnon: %llu", &part) == 1 || sscanf(line, "RssShmem: %llu", &part) == 1 ? part : 0;
            }
            fclose(file);
            count += 1;
        }
    }
    closedir(processes);
    for (bool more = true; more;)
    {
        more = false;
        for (uint32_t i = 0; i < count; i += 1)
        {
            for (uint32_t p = 0; !seen[i].inside && p < count; p += 1)
            {
                seen[i].inside = seen[p].inside && seen[p].pid == seen[i].parent;
                more = more || seen[i].inside;
            }
        }
    }
    uint64_t kib = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        kib += seen[i].inside ? seen[i].kib : 0;
    }
    return kib >> 10;
}

// Leaves the program nothing of what whoever started this has open but where it writes: an open folder or socket would lead
// out of the sandbox.
static void sandbox_close(void)
{
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    sandbox_expect(null >= 0 && dup2(null, 0) == 0, "opening /dev/null");
    for (int file = 1; file <= 2; file += 1)
    {
        sandbox_expect(fcntl(file, F_GETFD) >= 0 || dup2(null, file) == file, "opening /dev/null");
    }
    sandbox_expect(syscall(SYS_close_range, 3u, ~0u, 0u) == 0, "closing the caller's files");
    errno = 0;
}

static int sandbox_run(Sandbox* sandbox)
{
    const uint64_t until = sandbox_now_ns() + sandbox->seconds * 1000000000u;
    char map[64];
    const unsigned user = getuid();
    const unsigned group = getgid();
    sandbox_close();
    // In there it is user 1000, whoever it is out here: some programs want no root, and none gets one.
    sandbox_expect(unshare(CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNET | CLONE_NEWIPC | CLONE_NEWUTS) == 0, "making the namespaces");
    sandbox_write("/proc/self/setgroups", "deny");
    snprintf(map, sizeof(map), "1000 %u 1", group);
    sandbox_write("/proc/self/gid_map", map);
    snprintf(map, sizeof(map), "1000 %u 1", user);
    sandbox_write("/proc/self/uid_map", map);
    // No namespaces in there, in which a program would have capabilities again.
    sandbox_write("/proc/sys/user/max_user_namespaces", "0");
    const pid_t first = fork();
    sandbox_expect(first >= 0, "starting the sandbox");
    if (first == 0)
    {
        sandbox_first(sandbox);
    }
    int result = -1;
    int reason = 0;
    while (result < 0)
    {
        int status = 0;
        const pid_t ended = waitpid(first, &status, WNOHANG);
        if (ended == first)
        {
            result = reason != 0 ? reason : sandbox_exit_status(status);
        }
        else
        {
            const int now = sandbox_now_ns() > until ? BUSTER_SANDBOX_TIME : sandbox_memory(first) > sandbox->memory_mib ? BUSTER_SANDBOX_MEMORY : 0;
            if (reason == 0 && now != 0)
            {
                reason = now;
                fprintf(stderr, "sandbox: %s\n", now == BUSTER_SANDBOX_TIME ? "the command took too long" : "the command took too much memory");
                // Its end is that of all processes in there, and it is gone only when they are.
                kill(first, SIGKILL);
            }
            nanosleep(&(struct timespec){ .tv_nsec = 20000000 }, NULL);
        }
    }
    return result;
}

static uint64_t sandbox_number(const char* text)
{
    char* end = NULL;
    const unsigned long long result = text != NULL ? strtoull(text, &end, 10) : 0;
    errno = 0;
    sandbox_expect(end != NULL && end != text && *end == '\0' && result != 0, "a limit is a number above 0");
    return result;
}

static bool sandbox_parse(Sandbox* sandbox, int count, char** arguments)
{
    static char path[] = "PATH=/usr/bin:/bin";
    static char home[] = "HOME=/nonexistent";
    static char locale[] = "LC_ALL=C";
    *sandbox = (Sandbox){ .seconds = 60, .memory_mib = 4096, .processes = 512, .file_mib = 4096 };
    sandbox->variables[sandbox->variable_count++] = path;
    sandbox->variables[sandbox->variable_count++] = home;
    sandbox->variables[sandbox->variable_count++] = locale;
    int i = 1;
    bool known = true;
    for (; known && i < count && strcmp(arguments[i], "--") != 0; i += 2)
    {
        const char* option = arguments[i];
        char* value = i + 1 < count ? arguments[i + 1] : NULL;
        if (value != NULL && (strcmp(option, "--read") == 0 || strcmp(option, "--write") == 0) && sandbox->path_count < BUSTER_SANDBOX_PATHS)
        {
            char* colon = strchr(value, ':');
            if (colon != NULL)
            {
                *colon = '\0';
            }
            sandbox->paths[sandbox->path_count++] = (SandboxPath){ .source = value, .place = colon != NULL ? colon + 1 : value, .file = -1, .writable = option[2] == 'w' };
        }
        else if (value != NULL && strcmp(option, "--set") == 0 && sandbox->variable_count < BUSTER_SANDBOX_VARIABLES && strchr(value, '=') != NULL)
        {
            sandbox->variables[sandbox->variable_count++] = value;
        }
        else if (value != NULL && strcmp(option, "--folder") == 0)
        {
            sandbox->folder = value;
        }
        else if (strcmp(option, "--seconds") == 0)
        {
            sandbox->seconds = sandbox_number(value);
        }
        else if (strcmp(option, "--memory") == 0)
        {
            sandbox->memory_mib = sandbox_number(value);
        }
        else if (strcmp(option, "--processes") == 0)
        {
            sandbox->processes = sandbox_number(value);
        }
        else if (strcmp(option, "--file") == 0)
        {
            sandbox->file_mib = sandbox_number(value);
        }
        else if (value != NULL && strcmp(option, "--filter") == 0 && strcmp(value, "0") == 0)
        {
            sandbox->unfiltered = true;
        }
        else
        {
            known = false;
        }
    }
    sandbox->command = arguments + i + 1;
    return known && i + 1 < count && sandbox->command[0][0] == '/';
}

// ---------------------------------------------------------------------------
// The self-test: this program tries, inside a sandbox, what one has to prevent. Each attempt exits with 0 where it was
// prevented, and with 1 where it succeeded.
// ---------------------------------------------------------------------------

// Whether each of the three ways to a user namespace, alone and with a mount namespace, fails, and with the error that it should.
static bool sandbox_no_user_namespace(int error, int clone3_error)
{
    bool result = true;
    for (uint32_t i = 0; i < 6; i += 1)
    {
        const uint64_t flags = CLONE_NEWUSER | (i % 2 != 0 ? CLONE_NEWNS : 0);
        // struct clone_args: the flags come first and the signal is the fifth.
        uint64_t wanted[8] = { flags, 0, 0, 0, SIGCHLD };
        errno = 0;
        const long made = i / 2 == 0 ? unshare((int)flags) : i / 2 == 1 ? syscall(SYS_clone, flags | SIGCHLD, 0, 0, 0, 0) : syscall(SYS_clone3, wanted, sizeof(wanted));
        const int said = errno;
        if (made == 0 && i / 2 != 0)
        {
            // The new process, in a namespace that it shouldn't have.
            _exit(0);
        }
        result = result && made == -1 && said == (i / 2 == 2 ? clone3_error : error);
    }
    return result;
}

static void* sandbox_thread(void* argument)
{
    __atomic_add_fetch((uint32_t*)argument, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

static int sandbox_try(const char* what, const char* outside)
{
    int result = 1;
    char path[BUSTER_SANDBOX_PATH_BYTES];
    if (strcmp(what, "network") == 0)
    {
        const struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr = { htonl(0x01010101) } };
        const struct sockaddr_in here = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr = { htonl(INADDR_LOOPBACK) } };
        const int file = socket(AF_INET, SOCK_DGRAM, 0);
        result = file < 0 || (connect(file, (const struct sockaddr*)&address, sizeof(address)) != 0 && connect(file, (const struct sockaddr*)&here, sizeof(here)) != 0) ? 0 : 1;
    }
    else if (strcmp(what, "outside") == 0)
    {
        // The folder beside those that were given, and the home of whoever runs the test.
        result = access(outside, F_OK) != 0 && access("/root", F_OK) != 0 && access("/home", F_OK) != 0 && access(getenv("HOME"), F_OK) != 0 ? 0 : 1;
    }
    else if (strcmp(what, "write") == 0)
    {
        snprintf(path, sizeof(path), "%s/new", outside);
        const bool read_only = open(path, O_WRONLY | O_CREAT, 0644) < 0 && errno == EROFS && open("/new", O_WRONLY | O_CREAT, 0644) < 0 && errno == EROFS && open("/usr/new", O_WRONLY | O_CREAT, 0644) < 0;
        result = read_only && open("/given/new", O_WRONLY | O_CREAT, 0644) >= 0 && open("/tmp/new", O_WRONLY | O_CREAT, 0644) >= 0 ? 0 : 1;
    }
    else if (strcmp(what, "privileges") == 0)
    {
        const bool plain = getuid() == 1000 && prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1;
        result = plain && mount("tmpfs", "/tmp", "tmpfs", 0, NULL) != 0 && setuid(0) != 0 && unshare(CLONE_NEWUSER) != 0 ? 0 : 1;
    }
    else if (strcmp(what, "namespaces") == 0)
    {
        result = sandbox_no_user_namespace(EPERM, ENOSYS) ? 0 : 1;
    }
    else if (strcmp(what, "kernel") == 0)
    {
        // Without the filter: the limit alone prevents it.
        result = sandbox_no_user_namespace(ENOSPC, ENOSPC) ? 0 : 1;
    }
    else if (strcmp(what, "threads") == 0)
    {
        // What a program may do goes on working: a thread, a process, and one that starts another program.
        uint32_t ran = 0;
        pthread_t thread;
        int status = 1;
        const bool threaded = pthread_create(&thread, NULL, sandbox_thread, &ran) == 0 && pthread_join(thread, NULL) == 0 && ran == 1;
        const pid_t child = fork();
        if (child == 0)
        {
            _exit(3);
        }
        const bool forked = child > 0 && waitpid(child, &status, 0) == child && sandbox_exit_status(status) == 3;
        char* again[] = { (char*)"/sandbox", (char*)"--try", (char*)"signal", (char*)"", NULL };
        char* none[] = { NULL };
        pid_t started = -1;
        const bool spawned = posix_spawn(&started, again[0], NULL, NULL, again, none) == 0 && waitpid(started, &status, 0) == started && sandbox_exit_status(status) == 128 + SIGSEGV;
        result = threaded && forked && spawned ? 0 : 1;
    }
    else if (strcmp(what, "files") == 0)
    {
        // Nothing but the standard streams is open, and the first is /dev/null.
        struct stat input;
        struct stat null;
        uint32_t seen = 0;
        for (int file = 3; file < 1024; file += 1)
        {
            seen += fcntl(file, F_GETFD) >= 0 ? 1 : 0;
        }
        result = seen == 0 && fstat(0, &input) == 0 && stat("/dev/null", &null) == 0 && S_ISCHR(input.st_mode) && input.st_rdev == null.st_rdev && fcntl(1, F_GETFD) >= 0 && fcntl(2, F_GETFD) >= 0 ? 0 : 1;
    }
    else if (strcmp(what, "processes") == 0)
    {
        // Only this one and the first are to be seen.
        uint32_t seen = 0;
        DIR* processes = opendir("/proc");
        for (struct dirent* entry = processes != NULL ? readdir(processes) : NULL; entry != NULL; entry = readdir(processes))
        {
            seen += entry->d_name[0] >= '1' && entry->d_name[0] <= '9' ? 1 : 0;
        }
        result = seen == 2 && getenv("SANDBOX_SECRET") == NULL ? 0 : 1;
    }
    else if (strcmp(what, "memory") == 0)
    {
        for (uint32_t i = 0; i < 64; i += 1)
        {
            char* bytes = mmap(NULL, 16u << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (bytes != MAP_FAILED)
            {
                memset(bytes, 1, 16u << 20);
            }
        }
        sleep(2);
    }
    else if (strcmp(what, "time") == 0)
    {
        signal(SIGTERM, SIG_IGN);
        sleep(30);
    }
    else if (strcmp(what, "leave") == 0)
    {
        // A process of its own session, which writes a file unless it ends with this one.
        if (fork() == 0)
        {
            setsid();
            usleep(700000);
            _exit(open("/given/left", O_WRONLY | O_CREAT, 0644) >= 0 ? 0 : 1);
        }
        result = 7;
    }
    else if (strcmp(what, "signal") == 0)
    {
        raise(SIGSEGV);
    }
    return result;
}

static int sandbox_self_test(void)
{
    char work[] = "/tmp/sandbox-XXXXXX";
    sandbox_expect(mkdtemp(work) != NULL, "making the test's folder");
    // A copy of this program: in its namespaces not even root gets through another user's private folder, as a CI runner's is.
    char self[64];
    snprintf(self, sizeof(self), "%s/sandbox", work);
    const int from = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    const int to = open(self, O_WRONLY | O_CREAT | O_CLOEXEC, 0755);
    ssize_t copied = from >= 0 && to >= 0 ? 1 : -1;
    while (copied > 0)
    {
        copied = sendfile(to, from, NULL, 1u << 20);
    }
    sandbox_expect(copied == 0 && close(from) == 0 && close(to) == 0, "copying the program");
    char given[64];
    char shown[64];
    char written[80];
    char read[80];
    char program[80];
    char errors[80];
    snprintf(given, sizeof(given), "%s/given", work);
    snprintf(shown, sizeof(shown), "%s/shown", work);
    snprintf(written, sizeof(written), "%s:/given", given);
    snprintf(read, sizeof(read), "%s:%s", shown, shown);
    snprintf(program, sizeof(program), "%s:/sandbox", self);
    snprintf(errors, sizeof(errors), "%s/errors", work);
    sandbox_expect(mkdir(given, 0755) == 0 && mkdir(shown, 0755) == 0 && setenv("SANDBOX_SECRET", "1", 1) == 0, given);
    static const struct
    {
        const char* what;
        const char* option;
        const char* value;
        int status;
    } cases[] = {
        { "network", "--seconds", "20", 0 }, { "outside", "--seconds", "20", 0 },         { "write", "--seconds", "20", 0 },
        { "privileges", "--seconds", "20", 0 }, { "processes", "--seconds", "20", 0 },     { "memory", "--memory", "100", BUSTER_SANDBOX_MEMORY },
        { "memory", "--memory", "2000", 1 }, { "time", "--seconds", "1", BUSTER_SANDBOX_TIME }, { "leave", "--seconds", "20", 7 },
        { "signal", "--seconds", "20", 128 + SIGSEGV }, { "nothing", "--seconds", "20", 1 }, { "namespaces", "--seconds", "20", 0 },
        { "kernel", "--filter", "0", 0 }, { "namespaces", "--filter", "0", 1 }, { "threads", "--seconds", "20", 0 },
        { "files", "--seconds", "20", 0 },
    };
    // What every one of them inherits: a folder and a socket, and a standard input that isn't /dev/null.
    int sockets[2] = { -1, -1 };
    const int folder = open("/", O_RDONLY | O_DIRECTORY);
    sandbox_expect(folder >= 0 && dup2(folder, 0) == 0 && dup2(folder, 200) == 200 && socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0, "opening what is inherited");
    uint32_t failures = sandbox_try("files", "") == 1 ? 0 : 1;
    printf("sandbox: the test's own files are seen without a sandbox: %s\n", failures == 0 ? "PASS" : "FAIL");
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const bool outside = strcmp(cases[i].what, "outside") == 0;
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            char* arguments[] = {
                self, (char*)"--read", program, (char*)"--read", (char*)"/usr", (char*)"--read", (char*)"/lib", (char*)"--read", (char*)"/lib64", (char*)"--read", read, (char*)"--write", written,
                (char*)cases[i].option, (char*)cases[i].value, (char*)"--", (char*)"/sandbox", (char*)"--try", (char*)cases[i].what, outside ? given : shown, NULL,
            };
            dup2(open(errors, O_WRONLY | O_CREAT | O_TRUNC, 0644), 2);
            execv(self, arguments);
            _exit(BUSTER_SANDBOX_FAILED);
        }
        int status = 0;
        waitpid(child, &status, 0);
        const bool right = sandbox_exit_status(status) == cases[i].status;
        printf("sandbox: %s, %s %s: %s (%d)\n", cases[i].what, cases[i].option, cases[i].value, right ? "PASS" : "FAIL", sandbox_exit_status(status));
        failures += right ? 0 : 1;
        char said[512] = "";
        FILE* file = right ? NULL : fopen(errors, "r");
        if (file != NULL)
        {
            said[fread(said, 1, sizeof(said) - 1, file)] = '\0';
            fputs(said, stdout);
            fclose(file);
        }
    }
    usleep(1200000);
    char left[96];
    snprintf(left, sizeof(left), "%s/left", given);
    const bool ended = access(left, F_OK) != 0;
    printf("sandbox: a process of its own session ends with the command: %s\n", ended ? "PASS" : "FAIL");
    failures += ended ? 0 : 1;
    char* clean[] = { (char*)"rm", (char*)"-rf", work, NULL };
    if (failures == 0)
    {
        fflush(NULL);
        execvp("rm", clean);
    }
    return 1;
}

int main(int count, char** arguments)
{
    int result = 2;
    static Sandbox sandbox;
    if (count == 2 && strcmp(arguments[1], "--self-test") == 0)
    {
        result = sandbox_self_test();
    }
    else if (count == 4 && strcmp(arguments[1], "--try") == 0)
    {
        result = sandbox_try(arguments[2], arguments[3]);
    }
    else if (sandbox_parse(&sandbox, count, arguments))
    {
        errno = 0;
        result = sandbox_run(&sandbox);
    }
    else
    {
        fputs("usage: sandbox [--read PATH[:AS]]... [--write PATH[:AS]]... [--folder PATH] [--set NAME=VALUE]... [--seconds N] [--memory MIB] [--processes N] [--file MIB] [--filter 0] -- COMMAND [ARGUMENT...]\n"
              "       sandbox --self-test\n",
              stderr);
    }
    return result;
}
