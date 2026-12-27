// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// No retry sleeps or network: inspect the production command through a stand-in transport.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static int sh(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

static char *cap(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    if (size < 0 || command == NULL)
    {
        free(command);
        return NULL;
    }
    FILE *pipe = popen(command, "r");
    free(command);
    if (pipe == NULL)
    {
        return NULL;
    }
    char data[4096] = { 0 };
    if (fgets(data, sizeof(data), pipe) == NULL)
    {
        data[0] = 0;
    }
    (void)pclose(pipe);
    data[strcspn(data, "\r\n")] = 0;
    return strdup(data);
}

static bool write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static bool same_file(const char *left, const char *right)
{
    FILE *a = fopen(left, "rb");
    FILE *b = fopen(right, "rb");
    bool same = a != NULL && b != NULL;
    unsigned char x[4096];
    unsigned char y[4096];
    while (same)
    {
        size_t nx = fread(x, 1, sizeof(x), a);
        size_t ny = fread(y, 1, sizeof(y), b);
        same = nx == ny && (nx == 0 || memcmp(x, y, nx) == 0);
        if (nx == 0)
        {
            break;
        }
    }
    if (a != NULL)
    {
        fclose(a);
    }
    if (b != NULL)
    {
        fclose(b);
    }
    return same;
}

static bool has_line(const char *path, const char *line)
{
    FILE *file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char buffer[4096];
        while (!found && fgets(buffer, sizeof(buffer), file) != NULL)
        {
            buffer[strcspn(buffer, "\n")] = 0;
            found = strcmp(buffer, line) == 0;
        }
        fclose(file);
    }
    return found;
}

static bool has_line_prefix_value(const char *path, const char *option, const char *value)
{
    FILE *file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char buffer[4096];
        while (!found && fgets(buffer, sizeof(buffer), file) != NULL)
        {
            buffer[strcspn(buffer, "\n")] = 0;
            if (strcmp(buffer, option) == 0)
            {
                if (fgets(buffer, sizeof(buffer), file) != NULL)
                {
                    buffer[strcspn(buffer, "\n")] = 0;
                    found = strcmp(buffer, value) == 0;
                }
            }
        }
        fclose(file);
    }
    return found;
}

static bool no_download_temp(const char *cache)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/downloads", cache);
    DIR *dir = opendir(path);
    bool clean = true;
    if (dir != NULL)
    {
        for (struct dirent *entry = readdir(dir); clean && entry != NULL; entry = readdir(dir))
        {
            clean = strncmp(entry->d_name, ".download.", 10) != 0;
        }
        closedir(dir);
    }
    return clean;
}

static const char fake_curl[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "printf '%s\\n' \"$@\" > \"$FAKE_CURL_LOG\"\n"
    "output=''\n"
    "while [ \"$#\" -gt 0 ]; do\n"
    "    case \"$1\" in --output) output=$2; shift 2 ;; *) shift ;; esac\n"
    "done\n"
    "[ -n \"$output\" ]\n"
    "case \"$FAKE_CURL_MODE\" in\n"
    "    transport) printf 'partial transport\\n' > \"$output\"; exit 7 ;;\n"
    "    mismatch) printf 'wrong content\\n' > \"$output\" ;;\n"
    "    *) cp \"$FAKE_CURL_SOURCE\" \"$output\" ;;\n"
    "esac\n";

int main(void)
{
    char work[] = "/tmp/cached-download-fixture.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    char source[4096];
    char tool[4096];
    char bin[4096];
    char curl[4096];
    char log[4096];
    char cache[4096];
    char output[4096];
    snprintf(source, sizeof(source), "%s/source", work);
    snprintf(tool, sizeof(tool), "%s/cached-download", work);
    snprintf(bin, sizeof(bin), "%s/bin", work);
    snprintf(curl, sizeof(curl), "%s/curl", bin);
    snprintf(log, sizeof(log), "%s/arguments", work);
    snprintf(cache, sizeof(cache), "%s/cache", work);
    snprintf(output, sizeof(output), "%s/output", work);
    bool ok = write_file(source, "verified source\n") && mkdir(bin, 0755) == 0 && write_file(curl, fake_curl) && chmod(curl, 0755) == 0 &&
              sh("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/cached-download.c -o '%s'", tool) == 0;
    char *digest = ok ? cap("sha256sum '%s' | cut -c 1-64", source) : NULL;
    ok = ok && digest != NULL;
    char path[4096];
    const char *old_path = getenv("PATH");
    snprintf(path, sizeof(path), "%s:%s", bin, old_path != NULL ? old_path : "/usr/bin:/bin");
    setenv("PATH", path, 1);
    setenv("FAKE_CURL_SOURCE", source, 1);
    setenv("FAKE_CURL_LOG", log, 1);
    setenv("FAKE_CURL_MODE", "success", 1);
    setenv("BUSTER_CI_CACHE", "", 1);
    const char *protocols[] = { "file", "FILE", "http", "https" };
    for (size_t i = 0; ok && i < 4; i += 1)
    {
        char url[512];
        snprintf(url, sizeof(url), "%s://fixture.invalid/source", protocols[i]);
        ok = sh("'%s' '%s' '%s' '%s'", tool, url, digest, output) == 0 && same_file(source, output);
        const char *options[] = { "--fail", "--location", "--silent", "--show-error", "--output" };
        for (size_t j = 0; ok && j < 5; j += 1)
        {
            ok = has_line(log, options[j]);
        }
        if (ok)
        {
            bool local = i < 2;
            ok = local ? !has_line(log, "--retry") : has_line(log, "--retry-all-errors") &&
                 has_line_prefix_value(log, "--retry", "8") && has_line_prefix_value(log, "--retry-max-time", "240");
        }
    }
    setenv("BUSTER_CI_CACHE", cache, 1);
    unlink(log);
    if (ok)
    {
        setenv("FAKE_CURL_MODE", "transport", 1);
        char failed[4096];
        snprintf(failed, sizeof(failed), "%s/failed-output", work);
        ok = sh("'%s' 'https://fixture.invalid/source' '%s' '%s'", tool, digest, failed) == 7;
        char downloaded[4096];
        snprintf(downloaded, sizeof(downloaded), "%s/downloads/%s", cache, digest);
        struct stat info;
        ok = ok && access(downloaded, F_OK) != 0 && access(failed, F_OK) != 0 && no_download_temp(cache);
        setenv("FAKE_CURL_MODE", "mismatch", 1);
        char mismatched[4096];
        snprintf(mismatched, sizeof(mismatched), "%s/mismatched-output", work);
        int status = sh("'%s' 'https://fixture.invalid/source' '%s' '%s' > /dev/null 2>&1", tool, digest, mismatched);
        ok = ok && status != 0 && access(downloaded, F_OK) != 0 && access(mismatched, F_OK) != 0 && no_download_temp(cache);
        setenv("FAKE_CURL_MODE", "success", 1);
        char recovered[4096];
        snprintf(recovered, sizeof(recovered), "%s/recovered-output", work);
        ok = ok && sh("'%s' 'https://fixture.invalid/source' '%s' '%s'", tool, digest, recovered) == 0 &&
             same_file(source, recovered);
        unlink(log);
        char reused[4096];
        snprintf(reused, sizeof(reused), "%s/reused-output", work);
        ok = ok && sh("'%s' 'https://fixture.invalid/source' '%s' '%s'", tool, digest, reused) == 0 &&
             same_file(source, reused) && access(log, F_OK) != 0;
        (void)info;
    }
    free(digest);
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    if (ok)
    {
        printf("cached-download retry fixtures: local/remote arguments, transfer and digest failure, cleanup, recovery and verified reuse passed\n");
    }
    return ok ? 0 : 1;
}
