// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Download a file and verify its SHA-256 digest. A populated BUSTER_CI_CACHE keeps verified copies under their
// digests with a per-digest lock and rechecks every cached copy before reuse.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

static char temporary_path[PATH_MAX];

static void remove_temporary(int signal_number)
{
    if (temporary_path[0] != 0)
    {
        (void)unlink(temporary_path);
    }
    _exit(128 + signal_number);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("cached-download: path or command too long\n", stderr);
        exit(1);
    }
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_download(char** arguments)
{
    int result = 1;
    pid_t child = fork();
    if (child == 0)
    {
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
            result = status_code(raw);
        }
    }
    return result;
}

static bool file_digest(const char* path, char hex[65])
{
    int descriptor = open(path, O_RDONLY);
    PerfSha256 hash = perf_sha256_start();
    bool ok = descriptor >= 0;
    bool reading = ok;
    unsigned char block[65536];
    while (reading)
    {
        ssize_t size = read(descriptor, block, sizeof(block));
        if (size > 0)
        {
            ok = perf_sha256_add(&hash, (PerfBytes){ .data = block, .size = (size_t)size }) && ok;
            reading = ok;
        }
        else if (size == 0)
        {
            reading = false;
        }
        else if (errno != EINTR)
        {
            ok = false;
            reading = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    if (ok)
    {
        perf_sha256_finish(&hash, hex);
    }
    return ok;
}

static bool verify_digest(const char* path, const char* digest)
{
    char actual[65];
    bool ok = file_digest(path, actual) && strcmp(actual, digest) == 0;
    return ok;
}

static bool make_directories(const char* path)
{
    char buffer[PATH_MAX];
    struct stat info;
    bool ok = path[0] != 0 && strlen(path) < sizeof(buffer);
    if (ok)
    {
        memcpy(buffer, path, strlen(path) + 1);
        for (char* at = buffer + 1; *at != 0; at += 1)
        {
            if (*at == '/')
            {
                *at = 0;
                ok = (mkdir(buffer, 0777) == 0 || errno == EEXIST) && ok;
                *at = '/';
            }
        }
        ok = ok && (mkdir(buffer, 0777) == 0 || errno == EEXIST);
        ok = ok && stat(buffer, &info) == 0 && S_ISDIR(info.st_mode);
    }
    return ok;
}

static int download_file(const char* url, const char* digest, const char* output)
{
    char* arguments[24];
    size_t count = 0;
    arguments[count++] = "curl";
    arguments[count++] = "--fail";
    arguments[count++] = "--location";
    if (strncasecmp(url, "file://", 7) != 0)
    {
        arguments[count++] = "--retry";
        arguments[count++] = "8";
        arguments[count++] = "--retry-all-errors";
        arguments[count++] = "--retry-max-time";
        arguments[count++] = "240";
    }
    arguments[count++] = "--silent";
    arguments[count++] = "--show-error";
    arguments[count++] = (char*)url;
    arguments[count++] = "--output";
    arguments[count++] = (char*)output;
    arguments[count] = NULL;
    int status = run_download(arguments);
    if (status == 0 && !verify_digest(output, digest))
    {
        fprintf(stderr, "cached-download: %s does not match its SHA-256 %s\n", url, digest);
        status = 1;
    }
    return status;
}

static bool copy_file(const char* source, const char* destination)
{
    int input = open(source, O_RDONLY);
    int output = input >= 0 ? open(destination, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
    bool ok = input >= 0 && output >= 0;
    unsigned char block[65536];
    while (ok)
    {
        ssize_t got = read(input, block, sizeof(block));
        if (got > 0)
        {
            size_t offset = 0;
            while (ok && offset < (size_t)got)
            {
                ssize_t written = write(output, block + offset, (size_t)got - offset);
                if (written > 0)
                {
                    offset += (size_t)written;
                }
                else if (written < 0 && errno != EINTR)
                {
                    ok = false;
                }
            }
        }
        else if (got == 0)
        {
            break;
        }
        else if (errno != EINTR)
        {
            ok = false;
        }
    }
    if (input >= 0)
    {
        ok = close(input) == 0 && ok;
    }
    if (output >= 0)
    {
        ok = close(output) == 0 && ok;
    }
    return ok;
}

static void install_signal_handlers(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = remove_temporary;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);
}

static void run_cached(const char* cache, const char* url, const char* digest, const char* output)
{
    char directory[PATH_MAX];
    char lock_path[PATH_MAX];
    char cached[PATH_MAX];
    char template[PATH_MAX];
    format_text(directory, sizeof(directory), "%s/downloads", cache);
    if (!make_directories(directory))
    {
        exit(1);
    }
    format_text(lock_path, sizeof(lock_path), "%s/%s.lock", directory, digest);
    int lock = open(lock_path, O_CREAT | O_WRONLY, 0666);
    bool locked = lock >= 0;
    while (locked && flock(lock, LOCK_EX) != 0)
    {
        locked = errno == EINTR;
    }
    if (!locked)
    {
        exit(1);
    }
    format_text(cached, sizeof(cached), "%s/%s", directory, digest);
    bool exists = true;
    if (!verify_digest(cached, digest))
    {
        exists = false;
        (void)unlink(cached);
    }
    if (exists)
    {
        printf("cached-download: reusing the verified copy of %s\n", url);
    }
    else
    {
        format_text(template, sizeof(template), "%s/.download.XXXXXXXX", directory);
        int descriptor = mkstemp(template);
        if (descriptor < 0)
        {
            exit(1);
        }
        close(descriptor);
        memcpy(temporary_path, template, strlen(template) + 1);
        int status = download_file(url, digest, template);
        if (status != 0)
        {
            (void)unlink(template);
            temporary_path[0] = 0;
            exit(status);
        }
        if (rename(template, cached) != 0)
        {
            (void)unlink(template);
            temporary_path[0] = 0;
            exit(1);
        }
        temporary_path[0] = 0;
        exists = true;
    }
    if (!exists || !copy_file(cached, output) || !verify_digest(output, digest))
    {
        fprintf(stderr, "cached-download: %s does not match its SHA-256 %s\n", url, digest);
        exit(1);
    }
    close(lock);
}

// Downloads `url` into `output`, through BUSTER_CI_CACHE where it is set, or takes the prepared copy alone with
// BUSTER_CI_OFFLINE=1: 0 where `output` then matches `digest`. It may end the process instead, with a status above 0.
static int cached_download(const char* url, const char* digest, const char* output)
{
    int result = 0;
    const char* cache_value = getenv("BUSTER_CI_CACHE");
    const char* cache = cache_value != NULL ? cache_value : "";
    const char* offline_value = getenv("BUSTER_CI_OFFLINE");
    const char* offline_text = offline_value != NULL && offline_value[0] != 0 ? offline_value : "0";
    bool offline = strcmp(offline_text, "1") == 0;
    bool arguments_valid = strcmp(offline_text, "0") == 0 || offline;
    if (!arguments_valid)
    {
        fprintf(stderr, "cached-download: BUSTER_CI_OFFLINE must be 0 or 1, not %s\n", offline_text);
        result = 1;
    }
    else if (offline && cache[0] == 0)
    {
        fputs("cached-download: BUSTER_CI_OFFLINE needs the prepared bundle, BUSTER_CI_CACHE\n", stderr);
        result = 1;
    }
    else if (offline)
    {
        char cached[PATH_MAX];
        format_text(cached, sizeof(cached), "%s/downloads/%s", cache, digest);
        if (!verify_digest(cached, digest))
        {
            fprintf(stderr,
                    "cached-download: the prepared bundle has no copy of %s matching its SHA-256 %s, and BUSTER_CI_OFFLINE forbids downloading it\n",
                    url, digest);
            result = 1;
        }
        else if (!copy_file(cached, output) || !verify_digest(output, digest))
        {
            result = 1;
        }
        else
        {
            printf("cached-download: using the prepared copy of %s\n", url);
        }
    }
    else if (cache[0] != 0)
    {
        install_signal_handlers();
        run_cached(cache, url, digest, output);
    }
    else
    {
        install_signal_handlers();
        result = download_file(url, digest, output);
    }
    return result;
}

// src/buster/tools/ci/fetch-pinned.c includes this file without its command.
#ifndef BUSTER_CACHED_DOWNLOAD_NO_MAIN
static bool valid_digest(const char* digest)
{
    bool valid = strlen(digest) == 64;
    for (size_t i = 0; valid && i < 64; i += 1)
    {
        char c = digest[i];
        valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return valid;
}

int main(int argc, char** argv)
{
    int result = 1;
    if (argc < 4)
    {
        fputs("usage: cached-download URL SHA256 OUTPUT\n", stderr);
    }
    else if (valid_digest(argv[2]))
    {
        result = cached_download(argv[1], argv[2], argv[3]);
    }
    return result;
}
#endif
