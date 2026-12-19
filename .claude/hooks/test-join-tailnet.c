// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fixtures for join-tailnet.sh, with no network and no real daemon: stand-ins for tailscale, tailscaled and pgrep on
// PATH, a /proc of the fixture's own (each daemon there a real sleep process, so that the hook's signals land on
// something the test can check), and the default socket, its /var/run link to /run and a state file in a temporary
// directory. Each case says which daemons must survive, which must be stopped, and whether a new one starts.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static char root[PATH_MAX];
static char work[PATH_MAX];
static char fixture_dir[PATH_MAX];
static char default_socket[PATH_MAX];
static char hook_path[PATH_MAX];
static char self_path[PATH_MAX];
static char current_name[256];
static int failures;
static int number;
static pid_t last_daemon;
static pid_t daemon_pids[128];
static int daemon_count;
static ino_t socket_inode;

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("test-join-tailnet: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void fail_check(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "FAIL: %s: ", current_name);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    failures += 1;
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail_fixture("formatted path or text too long");
    }
}

static void join_path(char* out, const char* left, const char* right)
{
    size_t left_length = strlen(left);
    size_t right_length = strlen(right);
    if (left_length + right_length + 2 > PATH_MAX)
    {
        fail_fixture("path too long");
    }
    memcpy(out, left, left_length);
    out[left_length] = '/';
    memcpy(out + left_length + 1, right, right_length + 1);
}

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_all(void)
{
    for (int i = 0; i < daemon_count; i += 1)
    {
        if (daemon_pids[i] > 0)
        {
            (void)kill(daemon_pids[i], SIGKILL);
        }
    }
    if (work[0] != 0)
    {
        (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static bool path_exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static char* slurp(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long length = ftell(file);
            if (length >= 0 && fseek(file, 0, SEEK_SET) == 0)
            {
                data = malloc((size_t)length + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)length, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static void write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        bool wrote = fputs(text, file) >= 0;
        bool closed = fclose(file) == 0;
        ok = wrote && closed && ok;
    }
    if (!ok)
    {
        fail_fixture("cannot write %s", path);
    }
}

static void write_executable(const char* path, const char* text)
{
    write_text(path, text);
    if (chmod(path, 0755) != 0)
    {
        fail_fixture("cannot mark %s executable", path);
    }
}

static void append_pid(const char* path, pid_t pid)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL;
    if (file != NULL)
    {
        bool wrote = fprintf(file, "%d\n", (int)pid) > 0;
        bool closed = fclose(file) == 0;
        ok = wrote && closed && ok;
    }
    if (!ok)
    {
        fail_fixture("cannot append %s", path);
    }
}

static void make_directories(const char* path)
{
    char buffer[PATH_MAX];
    if (strlen(path) >= sizeof(buffer))
    {
        fail_fixture("path too long");
    }
    strcpy(buffer, path);
    for (char* at = buffer + 1; *at != 0; at += 1)
    {
        if (*at == '/')
        {
            *at = 0;
            if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
            {
                fail_fixture("cannot create %s", buffer);
            }
            *at = '/';
        }
    }
    if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
    {
        fail_fixture("cannot create %s", buffer);
    }
}

static bool bind_unix_socket(const char* path)
{
    int descriptor = socket(AF_UNIX, SOCK_STREAM, 0);
    bool ok = descriptor >= 0;
    if (ok)
    {
        struct sockaddr_un address;
        memset(&address, 0, sizeof(address));
        address.sun_family = AF_UNIX;
        size_t length = strlen(path);
        if (length >= sizeof(address.sun_path))
        {
            ok = false;
        }
        else
        {
            memcpy(address.sun_path, path, length + 1);
            ok = bind(descriptor, (const struct sockaddr*)&address, sizeof(address)) == 0;
        }
        close(descriptor);
    }
    return ok;
}

static bool socket_matches(const char* path, ino_t inode)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISSOCK(info.st_mode) && info.st_ino == inode;
}

static void setup_fake_tools(void)
{
    char bin[PATH_MAX];
    char path[PATH_MAX];
    join_path(bin, work, "bin");
    make_directories(bin);
    join_path(path, bin, "pgrep");
    write_executable(path,
        "#!/bin/sh\n"
        "cat \"$FIX/daemons\" 2> /dev/null || :\n");
    join_path(path, bin, "tailscale");
    write_executable(path,
        "#!/bin/sh\n"
        "case $1 in --socket=*) shift ;; esac\n"
        "case $1 in\n"
        "status)\n"
        "    [ ! -e \"$FIX/status-fails\" ] || exit 1\n"
        "    echo \"100.64.0.2    claude-cloud-test  claude-cloud-test.example.ts.net  linux  -\"\n"
        "    echo \"100.64.0.3    benchpress         tagged-devices                    linux  -\"\n"
        "    ;;\n"
        "ping) [ ! -e \"$FIX/ping-fails\" ] || exit 1 ;;\n"
        "up) echo \"$*\" >> \"$FIX/up\" ;;\n"
        "esac\n");
    join_path(path, bin, "tailscaled");
    write_executable(path,
        "#!/bin/sh\n"
        "echo \"$*\" >> \"$FIX/started\"\n"
        "for argument in \"$@\"; do\n"
        "    case $argument in --socket=*) \"$BUSTER_JOIN_FIXTURE_BIN\" --bind-socket \"${argument#--socket=}\" ;; esac\n"
        "done\n");
}

static void start_fixture(const char* init, const char* name)
{
    number += 1;
    format_text(current_name, sizeof(current_name), "%s", name);
    format_text(fixture_dir, sizeof(fixture_dir), "%s/%d", work, number);
    if (setenv("FIX", fixture_dir, 1) != 0)
    {
        fail_fixture("cannot set FIX");
    }
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/proc/1", fixture_dir);
    make_directories(path);
    format_text(path, sizeof(path), "%s/root/run/tailscale", fixture_dir);
    make_directories(path);
    format_text(path, sizeof(path), "%s/root/var/lib/tailscale", fixture_dir);
    make_directories(path);
    format_text(path, sizeof(path), "%s/root/var/run", fixture_dir);
    if (symlink("../run", path) != 0)
    {
        fail_fixture("cannot create var/run link");
    }
    format_text(path, sizeof(path), "%s/proc/1/comm", fixture_dir);
    char comm[256];
    format_text(comm, sizeof(comm), "%s\n", init);
    write_text(path, comm);
    format_text(path, sizeof(path), "%s/root/var/lib/tailscale/tailscaled.state", fixture_dir);
    write_text(path, "persistent\n");
    format_text(default_socket, sizeof(default_socket), "%s/root/var/run/tailscale/tailscaled.sock", fixture_dir);
    if (!bind_unix_socket(default_socket))
    {
        fail_fixture("cannot bind default socket");
    }
    struct stat info;
    if (stat(default_socket, &info) != 0 || !S_ISSOCK(info.st_mode))
    {
        fail_fixture("default socket is missing");
    }
    socket_inode = info.st_ino;
}

static pid_t spawn_sleep(void)
{
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        fail_fixture("cannot create pipe");
    }
    pid_t first = fork();
    if (first == 0)
    {
        close(descriptors[0]);
        pid_t second = fork();
        if (second == 0)
        {
            char text[32];
            int length = snprintf(text, sizeof(text), "%d\n", (int)getpid());
            ssize_t wrote = write(descriptors[1], text, (size_t)length);
            (void)wrote;
            close(descriptors[1]);
            int null_fd = open("/dev/null", O_RDWR);
            if (null_fd >= 0)
            {
                (void)dup2(null_fd, STDIN_FILENO);
                (void)dup2(null_fd, STDOUT_FILENO);
                (void)dup2(null_fd, STDERR_FILENO);
                if (null_fd > STDERR_FILENO)
                {
                    close(null_fd);
                }
            }
            execlp("sleep", "sleep", "600", (char*)NULL);
            _exit(127);
        }
        close(descriptors[1]);
        _exit(second < 0 ? 1 : 0);
    }
    close(descriptors[1]);
    char text[32];
    ssize_t length = read(descriptors[0], text, sizeof(text) - 1);
    close(descriptors[0]);
    int raw = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(first, &raw, 0);
    }
    while (waited < 0 && errno == EINTR);
    pid_t pid = 0;
    if (first > 0 && length > 0)
    {
        text[length] = 0;
        pid = (pid_t)strtol(text, NULL, 10);
    }
    if (pid <= 0)
    {
        fail_fixture("cannot start a daemon process");
    }
    return pid;
}

static void daemon_args(size_t count, const char* const* arguments)
{
    pid_t pid = spawn_sleep();
    last_daemon = pid;
    if (daemon_count < (int)(sizeof(daemon_pids) / sizeof(daemon_pids[0])))
    {
        daemon_pids[daemon_count] = pid;
        daemon_count += 1;
    }
    char proc_path[PATH_MAX];
    format_text(proc_path, sizeof(proc_path), "%s/proc/%d", fixture_dir, (int)pid);
    make_directories(proc_path);
    char cmdline[PATH_MAX];
    format_text(cmdline, sizeof(cmdline), "%s/proc/%d/cmdline", fixture_dir, (int)pid);
    FILE* file = fopen(cmdline, "wb");
    if (file == NULL)
    {
        fail_fixture("cannot write %s", cmdline);
    }
    bool ok = fwrite("tailscaled", 1, strlen("tailscaled") + 1, file) == strlen("tailscaled") + 1;
    for (size_t i = 0; i < count && ok; i += 1)
    {
        size_t length = strlen(arguments[i]);
        ok = fwrite(arguments[i], 1, length + 1, file) == length + 1;
    }
    ok = fclose(file) == 0 && ok;
    if (!ok)
    {
        fail_fixture("cannot write daemon command line");
    }
    char daemons_path[PATH_MAX];
    join_path(daemons_path, fixture_dir, "daemons");
    append_pid(daemons_path, pid);
}

static int run_hook_with(const char* authkey, size_t extra_count, const char* const* extras)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        const char* old_path = getenv("PATH");
        char combined[PATH_MAX * 2];
        format_text(combined, sizeof(combined), "%s/bin:%s", work, old_path != NULL ? old_path : "");
        (void)setenv("PATH", combined, 1);
        (void)setenv("FIX", fixture_dir, 1);
        (void)setenv("BUSTER_JOIN_FIXTURE_BIN", self_path, 1);
        (void)setenv("BUSTER_TAILNET_FOREGROUND", "1", 1);
        (void)setenv("TS_AUTHKEY", authkey, 1);
        char proc_path[PATH_MAX];
        format_text(proc_path, sizeof(proc_path), "%s/proc", fixture_dir);
        (void)setenv("BUSTER_TAILNET_PROC", proc_path, 1);
        (void)setenv("BUSTER_TAILNET_SOCKET", default_socket, 1);
        char log_path[PATH_MAX];
        format_text(log_path, sizeof(log_path), "%s/root/var/lib/tailscale/log", fixture_dir);
        (void)setenv("BUSTER_TAILNET_LOG", log_path, 1);
        (void)unsetenv("CLAUDE_CODE_REMOTE");
        (void)unsetenv("BUSTER_TAILNET_DISPOSABLE");
        for (size_t i = 0; i < extra_count; i += 1)
        {
            char* copy = strdup(extras[i]);
            if (copy == NULL)
            {
                _exit(127);
            }
            char* equals = strchr(copy, '=');
            if (equals != NULL)
            {
                *equals = 0;
                (void)setenv(copy, equals + 1, 1);
            }
            free(copy);
        }
        char* arguments[] = { "bash", hook_path, NULL };
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
        }
    }
    return result;
}

static void run_hook(const char* authkey, size_t extra_count, const char* const* extras)
{
    int status = run_hook_with(authkey, extra_count, extras);
    if (status != 0)
    {
        fail_check("the hook exited with %d", status);
    }
    char state_path[PATH_MAX];
    format_text(state_path, sizeof(state_path), "%s/root/var/lib/tailscale/tailscaled.state", fixture_dir);
    char* state = slurp(state_path);
    bool unchanged = state != NULL && strcmp(state, "persistent\n") == 0;
    if (!unchanged)
    {
        fail_check("the state file changed");
    }
    free(state);
}

static bool daemon_alive(pid_t pid)
{
    char proc_path[PATH_MAX];
    format_text(proc_path, sizeof(proc_path), "/proc/%d", (int)pid);
    bool alive = path_exists(proc_path);
    if (alive)
    {
        char stat_path[PATH_MAX];
        format_text(stat_path, sizeof(stat_path), "/proc/%d/stat", (int)pid);
        char* data = slurp(stat_path);
        if (data == NULL)
        {
            alive = false;
        }
        else
        {
            char* close_paren = strrchr(data, ')');
            alive = !(close_paren != NULL && close_paren[1] == ' ' && close_paren[2] == 'Z');
        }
        free(data);
    }
    return alive;
}

static void check_survives(pid_t pid)
{
    if (!daemon_alive(pid))
    {
        fail_check("daemon %d was stopped", (int)pid);
    }
}

static void check_stopped(pid_t pid)
{
    if (daemon_alive(pid))
    {
        fail_check("daemon %d is still running", (int)pid);
    }
}

static void check_nothing_started(void)
{
    char started[PATH_MAX];
    char up[PATH_MAX];
    format_text(started, sizeof(started), "%s/started", fixture_dir);
    format_text(up, sizeof(up), "%s/up", fixture_dir);
    if (path_exists(started))
    {
        char* data = slurp(started);
        fail_check("a daemon was started: %s", data != NULL ? data : "");
        free(data);
    }
    if (path_exists(up))
    {
        char* data = slurp(up);
        fail_check("tailscale up ran: %s", data != NULL ? data : "");
        free(data);
    }
    if (!socket_matches(default_socket, socket_inode))
    {
        fail_check("the default socket was removed or replaced");
    }
}

static void check_replaced(void)
{
    char started[PATH_MAX];
    char up[PATH_MAX];
    format_text(started, sizeof(started), "%s/started", fixture_dir);
    format_text(up, sizeof(up), "%s/up", fixture_dir);
    char* contents = path_exists(started) ? slurp(started) : NULL;
    int lines = 0;
    if (contents != NULL)
    {
        for (const char* at = contents; *at != 0; at += 1)
        {
            if (*at == '\n')
            {
                lines += 1;
            }
        }
    }
    if (lines != 1)
    {
        fail_check("expected one daemon started, got: %s", contents != NULL ? contents : "");
    }
    char expected[PATH_MAX + 64];
    format_text(expected, sizeof(expected), "--socket=%s --state=mem:", default_socket);
    if (contents == NULL || strstr(contents, expected) == NULL)
    {
        fail_check("the new daemon isn't in memory on the default socket");
    }
    free(contents);
    char* up_contents = path_exists(up) ? slurp(up) : NULL;
    if (up_contents == NULL || strstr(up_contents, "--authkey=tskey-test") == NULL)
    {
        fail_check("tailscale up didn't run with the key");
    }
    free(up_contents);
    struct stat info;
    if (stat(default_socket, &info) != 0 || !S_ISSOCK(info.st_mode))
    {
        fail_check("no socket");
    }
}

static void run_cases(void)
{
    start_fixture("systemd", "a persistent host: a healthy daemon with its state on disk");
    {
        const char* args[] = { "--state=/var/lib/tailscale/tailscaled.state" };
        daemon_args(1, args);
        run_hook("tskey-test", 0, NULL);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("systemd", "a persistent host: a daemon that answers no status");
    {
        daemon_args(0, NULL);
        char marker[PATH_MAX];
        format_text(marker, sizeof(marker), "%s/status-fails", fixture_dir);
        write_text(marker, "");
        run_hook("tskey-test", 0, NULL);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("systemd", "a persistent host: a daemon that does not reach benchpress");
    {
        const char* args[] = { "--state=mem:" };
        daemon_args(1, args);
        char marker[PATH_MAX];
        format_text(marker, sizeof(marker), "%s/ping-fails", fixture_dir);
        write_text(marker, "");
        run_hook("tskey-test", 0, NULL);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("systemd", "a cloud session: a healthy daemon with its state on disk");
    {
        const char* args[] = { "--tun=userspace-networking", "--socks5-server=localhost:1055" };
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(2, args);
        run_hook("tskey-test", 1, extras);
        check_stopped(last_daemon);
        check_replaced();
    }

    start_fixture("systemd", "a cloud session: the default socket named through /run");
    {
        char socket_argument[PATH_MAX + 16];
        format_text(socket_argument, sizeof(socket_argument), "--socket=%s/root/run/tailscale/tailscaled.sock", fixture_dir);
        const char* args[] = { socket_argument, "--statedir=/var/lib/tailscale" };
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(2, args);
        run_hook("tskey-test", 1, extras);
        check_stopped(last_daemon);
        check_replaced();
    }

    start_fixture("systemd", "a cloud session: the default socket as a separate argument, with one dash");
    {
        char socket_argument[PATH_MAX];
        format_text(socket_argument, sizeof(socket_argument), "%s/root/var/run/tailscale/tailscaled.sock", fixture_dir);
        const char* args[] = { "-socket", socket_argument, "-state", "/var/lib/tailscale/tailscaled.state" };
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(4, args);
        run_hook("tskey-test", 1, extras);
        check_stopped(last_daemon);
        check_replaced();
    }

    start_fixture("systemd", "a cloud session: a daemon on a socket of its own, and none on the default one");
    {
        char socket_argument[PATH_MAX + 16];
        format_text(socket_argument, sizeof(socket_argument), "--socket=%s/own.sock", fixture_dir);
        const char* args[] = { socket_argument, "--state=/var/lib/tailscale/own.state" };
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(2, args);
        char marker[PATH_MAX];
        format_text(marker, sizeof(marker), "%s/status-fails", fixture_dir);
        write_text(marker, "");
        run_hook("tskey-test", 1, extras);
        check_survives(last_daemon);
        check_replaced();
    }

    start_fixture("systemd", "a cloud session: a healthy daemon in memory");
    {
        const char* args[] = { "--tun=userspace-networking", "--state=mem:" };
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(2, args);
        run_hook("tskey-test", 1, extras);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("systemd", "a cloud session: a daemon in memory that benchpress does not answer");
    {
        char socket_argument[PATH_MAX + 16];
        format_text(socket_argument, sizeof(socket_argument), "--socket=%s/root/var/run/tailscale/tailscaled.sock", fixture_dir);
        const char* args[] = { socket_argument, "--state=mem:" };
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(2, args);
        char marker[PATH_MAX];
        format_text(marker, sizeof(marker), "%s/ping-fails", fixture_dir);
        write_text(marker, "");
        run_hook("tskey-test", 1, extras);
        check_stopped(last_daemon);
        check_replaced();
    }

    start_fixture("runit", "a persistent host whose process 1 is runit: a healthy daemon with its state on disk");
    {
        const char* args[] = { "--state=/var/lib/tailscale/tailscaled.state" };
        daemon_args(1, args);
        run_hook("tskey-test", 0, NULL);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("s6-svscan", "a persistent host whose process 1 is s6-svscan: a daemon that answers no status");
    {
        char socket_argument[PATH_MAX + 16];
        format_text(socket_argument, sizeof(socket_argument), "--socket=%s/root/run/tailscale/tailscaled.sock", fixture_dir);
        const char* args[] = { socket_argument };
        daemon_args(1, args);
        char marker[PATH_MAX];
        format_text(marker, sizeof(marker), "%s/status-fails", fixture_dir);
        write_text(marker, "");
        run_hook("tskey-test", 0, NULL);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("process_api", "a container without CLAUDE_CODE_REMOTE or the opt-in: a healthy daemon with its state on disk");
    {
        const char* args[] = { "--statedir=/var/lib/tailscale" };
        daemon_args(1, args);
        run_hook("tskey-test", 0, NULL);
        check_survives(last_daemon);
        check_nothing_started();
    }

    start_fixture("systemd", "BUSTER_TAILNET_DISPOSABLE=1 on a host with an init system");
    {
        const char* extras[] = { "BUSTER_TAILNET_DISPOSABLE=1" };
        daemon_args(0, NULL);
        run_hook("tskey-test", 1, extras);
        check_stopped(last_daemon);
        check_replaced();
    }

    start_fixture("systemd", "a cloud session without an auth key");
    {
        const char* extras[] = { "CLAUDE_CODE_REMOTE=true" };
        daemon_args(0, NULL);
        char marker[PATH_MAX];
        format_text(marker, sizeof(marker), "%s/status-fails", fixture_dir);
        write_text(marker, "");
        run_hook("", 1, extras);
        check_survives(last_daemon);
        check_nothing_started();
    }
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc == 3 && strcmp(argv[1], "--bind-socket") == 0)
    {
        result = bind_unix_socket(argv[2]) ? 0 : 1;
    }
    else
    {
        (void)unsetenv("CLAUDE_CODE_REMOTE");
        (void)unsetenv("BUSTER_TAILNET_DISPOSABLE");
        char scratch[] = "/tmp/test-join-tailnet.XXXXXX";
        if (mkdtemp(scratch) == NULL)
        {
            fputs("test-join-tailnet: cannot create temporary directory\n", stderr);
            result = 1;
        }
        else
        {
            format_text(work, sizeof(work), "%s", scratch);
            atexit(cleanup_all);
            if (getcwd(root, sizeof(root)) == NULL)
            {
                fail_fixture("cannot get current directory");
            }
            format_text(hook_path, sizeof(hook_path), "%s/.claude/hooks/join-tailnet.sh", root);
            if (!path_exists(hook_path))
            {
                fail_fixture("cannot find .claude/hooks/join-tailnet.sh");
            }
            ssize_t length = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1);
            if (length <= 0)
            {
                fail_fixture("cannot locate the fixture binary");
            }
            self_path[length] = 0;
            setup_fake_tools();
            run_cases();
            if (failures != 0)
            {
                fprintf(stderr, "test-join-tailnet: %d checks failed in %d cases\n", failures, number);
                result = 1;
            }
            else
            {
                printf("test-join-tailnet: %d cases pass\n", number);
            }
        }
    }
    return result;
}
