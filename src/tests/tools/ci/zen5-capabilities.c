// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fixture checks for the generic CPU/OS admission probe and its build guards.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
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

static char *slurp(const char *path)
{
    FILE *file = fopen(path, "rb");
    char *data = NULL;
    if (file != NULL)
    {
        fseek(file, 0, SEEK_END);
        long size = ftell(file);
        rewind(file);
        data = malloc((size_t)size + 1);
        if (data != NULL)
        {
            size_t got = fread(data, 1, (size_t)size, file);
            data[got] = 0;
        }
        fclose(file);
    }
    return data;
}

static bool same_file(const char *left, const char *right)
{
    char *a = slurp(left);
    char *b = slurp(right);
    bool same = a != NULL && b != NULL && strcmp(a, b) == 0;
    free(a);
    free(b);
    return same;
}

int main(void)
{
    char work[] = "/tmp/zen5-capabilities.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    char root[4096];
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    const char *compiler = getenv("CC");
    if (compiler == NULL || compiler[0] == 0)
    {
        compiler = "clang";
    }
    char source[4096];
    snprintf(source, sizeof(source), "%s/src/buster/tools/ci/zen5-capabilities.c", root);
    char fixtures[4096];
    char probe[4096];
    char host[4096];
    char environment[4096];
    char options[4096];
    char unsafe[4096];
    snprintf(fixtures, sizeof(fixtures), "%s/fixtures", work);
    snprintf(probe, sizeof(probe), "%s/probe", work);
    snprintf(host, sizeof(host), "%s/host.tsv", work);
    snprintf(environment, sizeof(environment), "%s/environment.tsv", work);
    snprintf(options, sizeof(options), "%s/options.log", work);
    snprintf(unsafe, sizeof(unsafe), "%s/unsafe.log", work);
    char flags[8192];
    snprintf(flags, sizeof(flags),
        "-std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -I'%s/src' -march=x86-64 -mtune=generic", root);
    bool ok = sh("%s %s -DBUSTER_ZEN5_CAPABILITIES_TEST '%s' -o '%s'", compiler, flags, source, fixtures) == 0 &&
              sh("'%s'", fixtures) == 0 &&
              sh("%s %s '%s' -o '%s'", compiler, flags, source, probe) == 0;
    int status = ok ? sh("'%s' > '%s'", probe, host) : 1;
    if (ok && (status == 0 || status == 1))
    {
        char *data = slurp(host);
        bool valid = data != NULL;
        size_t lines = 0;
        if (valid)
        {
            char *line = data;
            bool has_no = strstr(data, "\tno\n") != NULL;
            valid = status == 0 ? !has_no : has_no;
            while (*line != 0)
            {
                char *newline = strchr(line, '\n');
                size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
                lines += 1;
                char *tab = memchr(line, '\t', length);
                bool line_ok = tab != NULL && tab > line && length - (size_t)(tab + 1 - line) <= 3;
                for (const char *p = line; line_ok && p < tab; p += 1)
                {
                    line_ok = (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '/' || *p == '-';
                }
                if (line_ok)
                {
                    const char *tail = tab + 1;
                    size_t tail_len = length - (size_t)(tab + 1 - line);
                    line_ok = (tail_len == 3 && memcmp(tail, "yes", 3) == 0) || (tail_len == 2 && memcmp(tail, "no", 2) == 0);
                }
                valid = valid && line_ok && newline != NULL;
                if (newline == NULL)
                {
                    break;
                }
                line = newline + 1;
            }
            valid = valid && lines == 71;
        }
        free(data);
        ok = ok && valid;
        if (ok)
        {
            int host_status = status;
            int env_status = sh("BUSTER_ZEN5_CAPABILITIES_TEST=1 '%s' > '%s'", probe, environment);
            int option_status = sh("BUSTER_ZEN5_CAPABILITIES_TEST=1 '%s' --self-test > '%s' 2>&1", probe, options);
            char *option_log = slurp(options);
            ok = env_status == host_status && same_file(host, environment) && option_status == 2 &&
                 option_log != NULL && strstr(option_log, "usage: zen5-capabilities") != NULL;
            free(option_log);
        }
        if (ok)
        {
            ok = sh("%s %s -mavx2 '%s' -o '%s' > '%s' 2>&1", compiler, flags, source, probe, unsafe) != 0;
            char *log = slurp(unsafe);
            ok = ok && log != NULL && strstr(log, "compile zen5-capabilities with the generic") != NULL;
            free(log);
        }
    }
    else
    {
        ok = false;
    }
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    if (ok)
    {
        printf("zen5-capabilities: production options and generic-build guards passed\n");
    }
    return ok ? 0 : 1;
}
