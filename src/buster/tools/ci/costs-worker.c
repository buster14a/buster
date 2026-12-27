// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fetch the given 9700x runs' shard and vector-draw logs through GitHub's API, then collect, peak or check the
// hosted row cost tables. API retries and bounded sleeps mirror the original shell wrapper; the analysis stays
// in src/buster/tools/ci/costs.c.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_COSTS_PATH 4096
#define BUSTER_COSTS_JQ_FILTER ".jobs[] | select(.name | test(\", shard [0-9]+ of [0-9]+\\\\)$| / Vector draw [0-9]+, candidate [0-9]+ \\\\(\"))\n              | select(any(.steps[]?; .name == \"Run correctness tests within the hosted CPU budget\" and (.conclusion == \"success\" or .conclusion == \"failure\")))\n              | .id"

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("costs: path or command too long\n", stderr);
        exit(1);
    }
}

static bool make_directories(const char* path)
{
    char buffer[BUSTER_COSTS_PATH];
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

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0;
}

static int run_redirect(char** arguments, const char* output_path)
{
    int descriptor = output_path != NULL ? open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
    bool ok = output_path == NULL || descriptor >= 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        if (output_path != NULL)
        {
            ok = dup2(descriptor, STDOUT_FILENO) >= 0;
            close(descriptor);
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    int result = 1;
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

static int fetch_to_file(char** arguments, const char* output_path)
{
    int status = 1;
    for (int attempt = 1; attempt <= 3; attempt += 1)
    {
        status = run_redirect(arguments, output_path);
        if (status == 0)
        {
            break;
        }
        sleep((unsigned int)(1u << attempt));
    }
    if (status != 0)
    {
        status = run_redirect(arguments, output_path);
    }
    return status;
}

static bool valid_run_id(const char* text)
{
    bool valid = text[0] >= '1' && text[0] <= '9';
    for (size_t i = 1; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
    }
    return valid;
}

static bool append_path(char*** items, size_t* count, const char* path)
{
    char** grown = realloc(*items, (*count + 1) * sizeof(char*));
    bool ok = grown != NULL;
    if (ok)
    {
        *items = grown;
        char* copy = strdup(path);
        ok = copy != NULL;
        if (ok)
        {
            grown[*count] = copy;
            *count += 1;
        }
    }
    return ok;
}

static void fetch_jobs(const char* logs, const char* run, char*** fetched, size_t* fetched_count)
{
    const char* repository = "buster14a/buster";
    char jobs_path[BUSTER_COSTS_PATH];
    char url[BUSTER_COSTS_PATH];
    format_text(jobs_path, sizeof(jobs_path), "%s/jobs-%s.txt", logs, run);
    format_text(url, sizeof(url), "repos/%s/actions/runs/%s/jobs?per_page=100&filter=latest", repository, run);
    char* arguments[] = {
        "gh", "api", "--paginate", url, "--jq", (char*)BUSTER_COSTS_JQ_FILTER, NULL
    };
    int status = fetch_to_file(arguments, jobs_path);
    if (status != 0)
    {
        exit(status);
    }
    FILE* file = fopen(jobs_path, "rb");
    if (file == NULL)
    {
        exit(1);
    }
    char* line = NULL;
    size_t capacity = 0;
    ssize_t length = 0;
    size_t lines = 0;
    while ((length = getline(&line, &capacity, file)) >= 0)
    {
        if (length > 0 && line[length - 1] == '\n')
        {
            line[--length] = 0;
        }
        if (!valid_run_id(line))
        {
            free(line);
            fclose(file);
            exit(1);
        }
        char log_path[BUSTER_COSTS_PATH];
        char part_path[BUSTER_COSTS_PATH];
        char log_url[BUSTER_COSTS_PATH];
        format_text(log_path, sizeof(log_path), "%s/%s-%s.log", logs, run, line);
        format_text(part_path, sizeof(part_path), "%s.part", log_path);
        format_text(log_url, sizeof(log_url), "repos/%s/actions/jobs/%s/logs", repository, line);
        if (!nonempty_file(log_path))
        {
            char* log_arguments[] = { "gh", "api", "--allow-escape-sequences", log_url, NULL };
            int log_status = fetch_to_file(log_arguments, part_path);
            if (log_status != 0)
            {
                free(line);
                fclose(file);
                exit(log_status);
            }
            if (rename(part_path, log_path) != 0)
            {
                free(line);
                fclose(file);
                exit(1);
            }
        }
        if (!append_path(fetched, fetched_count, log_path))
        {
            free(line);
            fclose(file);
            exit(1);
        }
        lines += 1;
    }
    free(line);
    fclose(file);
    fprintf(stderr, "costs: run %s: %zu shard logs\n", run, lines);
}

int main(int argc, char** argv)
{
    int result = 0;
    bool peaks = false;
    int index = 1;
    if (index < argc && strcmp(argv[index], "--peaks") == 0)
    {
        peaks = true;
        index += 1;
    }
    if (index >= argc || argv[index][0] == 0)
    {
        fputs("usage: costs [--peaks] LOGS_DIRECTORY RUN...\n", stderr);
        result = 1;
    }
    else if (argc - index - 1 < 1)
    {
        fputs("usage: costs [--peaks] LOGS_DIRECTORY RUN...\n", stderr);
        result = 2;
    }
    else
    {
        const char* logs = argv[index];
        index += 1;
        if (!make_directories(logs))
        {
            fputs("costs: cannot create the logs directory\n", stderr);
            exit(1);
        }
        char** fetched = NULL;
        size_t fetched_count = 0;
        for (; index < argc; index += 1)
        {
            if (!valid_run_id(argv[index]))
            {
                fprintf(stderr, "costs: not a run id: %s\n", argv[index]);
                exit(2);
            }
            fetch_jobs(logs, argv[index], &fetched, &fetched_count);
        }
        char costs_binary[BUSTER_COSTS_PATH];
        format_text(costs_binary, sizeof(costs_binary), "%s/costs", logs);
        char* compile_arguments[] = {
            "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", "-Isrc",
            "src/buster/tools/ci/costs.c", "-o", costs_binary, NULL
        };
        int status = run_redirect(compile_arguments, NULL);
        if (status != 0)
        {
            exit(status);
        }
        if (fetched_count == 0)
        {
            fputs("costs: the runs have no shard logs\n", stderr);
            exit(1);
        }
        char** analysis = calloc(fetched_count + 10, sizeof(char*));
        if (analysis == NULL)
        {
            exit(1);
        }
        size_t count = 0;
        analysis[count++] = costs_binary;
        analysis[count++] = peaks ? "peaks" : "collect";
        analysis[count++] = "--tests";
        analysis[count++] = "src/buster/tools/ci/correctness.tests";
        analysis[count++] = peaks ? "--costs" : "--output";
        analysis[count++] = "src/buster/tools/ci/costs";
        for (size_t i = 0; i < fetched_count; i += 1)
        {
            analysis[count++] = fetched[i];
        }
        analysis[count] = NULL;
        status = run_redirect(analysis, NULL);
        if (status != 0)
        {
            exit(status);
        }
        char* check_arguments[] = {
            costs_binary, "check", "--tests", "src/buster/tools/ci/correctness.tests", "--costs", "src/buster/tools/ci/costs", NULL
        };
        status = run_redirect(check_arguments, NULL);
        if (status != 0)
        {
            exit(status);
        }
        for (size_t i = 0; i < fetched_count; i += 1)
        {
            free(fetched[i]);
        }
        free(fetched);
        free(analysis);
    }
    return result;
}
