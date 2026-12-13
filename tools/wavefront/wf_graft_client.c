// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The client of graft's server (docs/commands/graft.md): takes buster-wf-graft's command line, hands it to the server
// that listens in the cache directory, and ends with the server's exit code and stderr. It starts a server when none
// answers. Whenever the server cannot be used (no cache directory, an option that is the driver's own business, a
// WFG_ variable set, no answer) it becomes the driver itself with the same arguments, so a build never depends on a
// server being there.
//
//   buster-wf-graft-client --graft-dir DIR [flags] -c unit.c -o unit.o
//   buster-wf-graft-client --graft-dir DIR --graft-sync      # returns once the server has nothing left to do
//
// The driver is $BUSTER_GRAFT_BIN, or buster-wf-graft beside this executable.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define WFG_SERVE_ASK UINT32_C(0x51474657)
#define WFG_SERVE_ANSWER UINT32_C(0x41474657)

extern char** environ;

static char driver[4096];

static bool read_all(int fd, void* buf, size_t n)
{
    size_t got = 0u;
    while (got < n)
    {
        const ssize_t r = read(fd, (uint8_t*)buf + got, n - got);
        if (r > 0) got += (size_t)r;
        else if (r == 0 || errno != EINTR) break;
    }
    return got == n;
}

static bool write_all(int fd, const void* buf, size_t n)
{
    size_t put = 0u;
    while (put < n)
    {
        const ssize_t w = write(fd, (const uint8_t*)buf + put, n - put);
        if (w > 0) put += (size_t)w;
        else if (w == 0 || errno != EINTR) break;
    }
    return put == n;
}

static int connect_to(const char* sock_path)
{
    int fd = -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    if (strlen(sock_path) < sizeof(sa.sun_path))
    {
        memcpy(sa.sun_path, sock_path, strlen(sock_path) + 1u);
        fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd >= 0 && connect(fd, (const struct sockaddr*)&sa, sizeof(sa)) != 0)
        {
            (void)close(fd);
            fd = -1;
        }
    }
    return fd;
}

// A server for `dir`, detached from this process: it outlives the build that started it.
static void start_server(const char* dir)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        (void)setsid();
        const int null_fd = open("/dev/null", O_RDWR);
        if (null_fd >= 0)
        {
            (void)dup2(null_fd, 0);
            (void)dup2(null_fd, 1);
            (void)dup2(null_fd, 2);
            if (null_fd > 2) (void)close(null_fd);
        }
        // A second fork: the server is nobody's child, and nobody has to wait for it.
        if (fork() == 0)
        {
            char* argv[4] = { driver, (char*)"--graft-serve", (char*)(uintptr_t)dir, NULL };
            execv(driver, argv);
        }
        _exit(0);
    }
}

int main(int argc, char** argv)
{
    int result = 1;
    const char* dir = getenv("BUSTER_GRAFT_DIR");
    bool direct = getenv("BUSTER_GRAFT_OFF") != NULL;
    for (char** e = environ; *e != NULL && !direct; e += 1) direct = strncmp(*e, "WFG_", 4u) == 0;
    for (int i = 1; i < argc; i += 1)
    {
        const char* const arg = argv[i];
        if (strcmp(arg, "--graft-dir") == 0 && i + 1 < argc) dir = argv[++i];
        else if (strcmp(arg, "--graft-off") == 0 || strcmp(arg, "--graft-info") == 0 || strcmp(arg, "--graft-census") == 0 ||
                 strcmp(arg, "--graft-unit") == 0 || strcmp(arg, "--graft-serve") == 0 || strcmp(arg, "--graft-record-all") == 0 ||
                 strcmp(arg, "--graft-no-splice") == 0)
        {
            direct = true;
        }
    }
    const char* const bin = getenv("BUSTER_GRAFT_BIN");
    if (bin != NULL && bin[0] != '\0' && strlen(bin) < sizeof(driver))
    {
        memcpy(driver, bin, strlen(bin) + 1u);
    }
    else
    {
        const ssize_t n = readlink("/proc/self/exe", driver, sizeof(driver) - 32u);
        char* const slash = n > 0 ? (driver[n] = '\0', strrchr(driver, '/')) : NULL;
        if (slash != NULL) memcpy(slash + 1, "buster-wf-graft", sizeof("buster-wf-graft"));
        else memcpy(driver, "buster-wf-graft", sizeof("buster-wf-graft"));
    }

    bool answered = false;
    bool sync = false;
    for (int i = 1; i < argc; i += 1) sync = sync || strcmp(argv[i], "--graft-sync") == 0;
    if (!direct && dir != NULL && dir[0] != '\0')
    {
        static char sock_path[4096];
        static char cwd[4096];
        snprintf(sock_path, sizeof(sock_path), "%s/server.sock", dir);
        int fd = connect_to(sock_path);
        if (fd < 0 && !sync)
        {
            // No server: start one, and give it up to 100 ms to listen.
            start_server(dir);
            for (int tries = 0; tries < 400 && fd < 0; tries += 1)
            {
                const struct timespec nap = { .tv_sec = 0, .tv_nsec = 250000 };
                (void)nanosleep(&nap, NULL);
                fd = connect_to(sock_path);
            }
        }
        if (fd >= 0 && getcwd(cwd, sizeof(cwd)) != NULL)
        {
            // argc, directory, SOURCE_DATE_EPOCH (or nothing), then each argument: a length and bytes that end in 0.
            const char* const epoch = getenv("SOURCE_DATE_EPOCH");
            size_t need = 12u + strlen(cwd) + 1u + (epoch != NULL ? strlen(epoch) + 1u : 0u);
            for (int i = 0; i < argc; i += 1) need += 4u + strlen(argv[i]) + 1u;
            uint8_t* const msg = (uint8_t*)malloc(need + 8u);
            if (msg != NULL)
            {
                size_t at = 8u;
                const uint32_t n_args = (uint32_t)argc;
                const uint32_t cwd_len = (uint32_t)strlen(cwd) + 1u;
                const uint32_t epoch_len = epoch != NULL ? (uint32_t)strlen(epoch) + 1u : 0u;
                memcpy(msg + at, &n_args, 4u); at += 4u;
                memcpy(msg + at, &cwd_len, 4u); at += 4u;
                memcpy(msg + at, cwd, cwd_len); at += cwd_len;
                memcpy(msg + at, &epoch_len, 4u); at += 4u;
                if (epoch_len != 0u) memcpy(msg + at, epoch, epoch_len);
                at += epoch_len;
                for (int i = 0; i < argc; i += 1)
                {
                    const uint32_t len = (uint32_t)strlen(argv[i]) + 1u;
                    memcpy(msg + at, &len, 4u); at += 4u;
                    memcpy(msg + at, argv[i], len); at += len;
                }
                const uint32_t head[2] = { WFG_SERVE_ASK, (uint32_t)(at - 8u) };
                memcpy(msg, head, 8u);
                uint32_t answer[3] = { 0u, 0u, 0u };
                if (write_all(fd, msg, at) && read_all(fd, answer, sizeof(answer)) && answer[0] == WFG_SERVE_ANSWER && answer[2] <= (1u << 16))
                {
                    static uint8_t err[1 << 16];
                    if (read_all(fd, err, answer[2]))
                    {
                        if (answer[2] != 0u) (void)write_all(2, err, answer[2]);
                        result = (int)answer[1];
                        answered = true;
                    }
                }
            }
        }
        if (fd >= 0) (void)close(fd);
    }
    if (!answered && sync)
    {
        // --graft-sync waits until the server has nothing left to do; with no server there is nothing to wait for.
        result = 0;
    }
    else if (!answered)
    {
        // Be the driver.
        argv[0] = driver;
        execv(driver, argv);
        fprintf(stderr, "buster-wf-graft-client: cannot run %s\n", driver);
        result = 127;
    }
    return result;
}
