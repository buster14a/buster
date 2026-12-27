// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Hosted feedback records and exact reproductions (#1427): builds and correctness suites, result classification,
// environment handoffs, CPU probes, and replay against the recorded revision and pinned inputs.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <regex.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_FEEDBACK_PATH PATH_MAX

static char feedback_directory[PATH_MAX];
static char feedback_profile[128];
static char feedback_kind[64];
static char feedback_phase[64];
static char feedback_result[64];
static int feedback_exit_status;
static bool feedback_finish_active;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("feedback: path or command too long\n", stderr);
        exit(1);
    }
}

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_list copy;
    va_start(arguments, format);
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (length >= 0)
    {
        result = malloc((size_t)length + 1);
        if (result != NULL)
        {
            (void)vsnprintf(result, (size_t)length + 1, format, copy);
        }
    }
    va_end(copy);
    return result;
}

static bool make_directories(const char* path)
{
    char buffer[BUSTER_FEEDBACK_PATH];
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

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static bool remove_tree(const char* path)
{
    struct stat info;
    bool removed = lstat(path, &info) != 0 && errno == ENOENT;
    if (!removed)
    {
        removed = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return removed;
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int open_redirect(int mode)
{
    int result = mode;
    if (mode == -2)
    {
        result = open("/dev/null", O_WRONLY);
    }
    return result;
}

static int run_command(char** arguments, const char* cwd, int stdin_fd, int stdout_fd, int stderr_fd)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        int in_fd = stdin_fd;
        int out_fd = open_redirect(stdout_fd);
        int err_fd = open_redirect(stderr_fd);
        bool ok = (in_fd == -1 || in_fd >= 0) && (out_fd == -1 || out_fd >= 0) && (err_fd == -1 || err_fd >= 0);
        if (ok && cwd != NULL && chdir(cwd) != 0)
        {
            ok = false;
        }
        if (ok && in_fd >= 0 && dup2(in_fd, STDIN_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && out_fd >= 0 && dup2(out_fd, STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && err_fd >= 0 && dup2(err_fd, STDERR_FILENO) < 0)
        {
            ok = false;
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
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

static int run_simple(char** arguments)
{
    return run_command(arguments, NULL, -1, -1, -1);
}

static int run_to_file(char** arguments, const char* path, bool merge_stderr)
{
    int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    int status = 1;
    if (descriptor >= 0)
    {
        status = run_command(arguments, NULL, -1, descriptor, merge_stderr ? descriptor : -1);
        close(descriptor);
    }
    return status;
}

static char* capture_command(char** arguments, const char* cwd, int stderr_mode, int* status_out, size_t* length_out)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        int err_fd = open_redirect(stderr_mode);
        bool child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        if (child_ok && err_fd >= 0 && dup2(err_fd, STDERR_FILENO) < 0)
        {
            child_ok = false;
        }
        close(descriptors[1]);
        if (child_ok && cwd != NULL && chdir(cwd) != 0)
        {
            child_ok = false;
        }
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    char* data = NULL;
    size_t length = 0;
    int status = 1;
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 4096;
        data = malloc(capacity);
        ok = data != NULL;
        bool reading = ok;
        while (reading)
        {
            if (length + 1 >= capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
                reading = ok;
            }
            if (reading)
            {
                ssize_t got = read(descriptors[0], data + length, capacity - length - 1);
                if (got > 0)
                {
                    length += (size_t)got;
                }
                else if (got == 0)
                {
                    reading = false;
                }
                else if (errno != EINTR)
                {
                    ok = false;
                    reading = false;
                }
            }
        }
        close(descriptors[0]);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        status = waited == child ? status_code(raw) : 1;
        if (!ok)
        {
            free(data);
            data = NULL;
            length = 0;
            status = 1;
        }
        else
        {
            data[length] = 0;
        }
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static bool write_bytes(const char* path, const char* data, size_t length, bool append)
{
    FILE* file = fopen(path, append ? "ab" : "wb");
    bool ok = file != NULL;
    if (ok)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool write_text(const char* path, const char* text)
{
    return write_bytes(path, text, strlen(text), false);
}

static char* read_file_all(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long size = ftell(file);
            if (size >= 0)
            {
                rewind(file);
                data = malloc((size_t)size + 1);
                if (data != NULL)
                {
                    length = fread(data, 1, (size_t)size, file);
                    data[length] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static bool copy_file(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_all(source, &length);
    bool ok = data != NULL && write_bytes(destination, data, length, false);
    free(data);
    return ok;
}

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static bool file_has_line(const char* path, const char* line)
{
    FILE* file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char* data = NULL;
        size_t capacity = 0;
        ssize_t length = 0;
        while (!found && (length = getline(&data, &capacity, file)) >= 0)
        {
            if (length > 0 && data[length - 1] == '\n')
            {
                data[--length] = 0;
            }
            found = strcmp(data, line) == 0;
        }
        free(data);
        fclose(file);
    }
    return found;
}

static bool file_matches(const char* path, const char* pattern)
{
    regex_t expression;
    bool valid = regcomp(&expression, pattern, REG_EXTENDED) == 0;
    bool found = false;
    if (valid)
    {
        FILE* file = fopen(path, "r");
        if (file != NULL)
        {
            char* line = NULL;
            size_t capacity = 0;
            ssize_t length = 0;
            while (!found && (length = getline(&line, &capacity, file)) >= 0)
            {
                if (length > 0 && line[length - 1] == '\n')
                {
                    line[--length] = 0;
                }
                if (length > 0 && line[length - 1] == '\r')
                {
                    line[--length] = 0;
                }
                found = regexec(&expression, line, 0, NULL, 0) == 0;
            }
            free(line);
            fclose(file);
        }
        regfree(&expression);
    }
    return found;
}

static bool safe_shell_char(unsigned char c)
{
    bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    safe = safe || strchr("_@%+=:,./-", c) != NULL;
    return safe;
}

static char* shell_quote(const char* text)
{
    bool safe = text[0] != 0;
    for (size_t i = 0; safe && text[i] != 0; i += 1)
    {
        safe = safe_shell_char((unsigned char)text[i]);
    }
    char* result = NULL;
    if (safe)
    {
        result = strdup(text);
    }
    else
    {
        size_t length = strlen(text);
        char* quoted = malloc(length * 4 + 3);
        if (quoted != NULL)
        {
            size_t at = 0;
            quoted[at++] = '\'';
            for (size_t i = 0; i < length; i += 1)
            {
                if (text[i] == '\'')
                {
                    memcpy(quoted + at, "'\\''", 4);
                    at += 4;
                }
                else
                {
                    quoted[at++] = text[i];
                }
            }
            quoted[at++] = '\'';
            quoted[at] = 0;
            result = quoted;
        }
    }
    return result;
}

static bool command_exists(const char* command)
{
    bool found = false;
    if (strchr(command, '/') != NULL)
    {
        found = access(command, X_OK) == 0;
    }
    else
    {
        const char* path = getenv("PATH");
        path = path != NULL ? path : "/usr/bin:/bin";
        char* copy = strdup(path);
        char* save = NULL;
        for (char* directory = copy != NULL ? strtok_r(copy, ":", &save) : NULL;
             !found && directory != NULL; directory = strtok_r(NULL, ":", &save))
        {
            char candidate[PATH_MAX];
            int length = snprintf(candidate, sizeof(candidate), "%s/%s", directory, command);
            found = length > 0 && (size_t)length < sizeof(candidate) && access(candidate, X_OK) == 0;
        }
        free(copy);
    }
    return found;
}

static void utc_timestamp(char* out, size_t capacity)
{
    time_t now = time(NULL);
    struct tm broken;
    if (gmtime_r(&now, &broken) == NULL || strftime(out, capacity, "%Y-%m-%dT%H:%M:%SZ", &broken) == 0)
    {
        format_text(out, capacity, "unknown");
    }
}

static char* file_text_or_unknown(const char* path)
{
    size_t length = 0;
    char* data = read_file_all(path, &length);
    if (data == NULL)
    {
        data = strdup("unknown");
    }
    else
    {
        while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
        {
            data[--length] = 0;
        }
    }
    return data;
}

static bool parse_nul_argv(char* data, size_t length, char*** arguments, size_t* count)
{
    size_t items = 0;
    size_t offset = 0;
    while (offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != 0)
        {
            end += 1;
        }
        if (end > offset)
        {
            items += 1;
        }
        offset = end + 1;
    }
    char** list = calloc(items + 1, sizeof(char*));
    bool ok = list != NULL;
    size_t at = 0;
    offset = 0;
    while (ok && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != 0)
        {
            end += 1;
        }
        if (end > offset)
        {
            char* item = malloc(end - offset + 1);
            ok = item != NULL;
            if (ok)
            {
                memcpy(item, data + offset, end - offset);
                item[end - offset] = 0;
                list[at++] = item;
            }
        }
        offset = end + 1;
    }
    if (!ok)
    {
        for (size_t i = 0; i < at; i += 1)
        {
            free(list[i]);
        }
        free(list);
        list = NULL;
        at = 0;
    }
    *arguments = list;
    *count = at;
    return ok;
}

static void free_argv_list(char** arguments, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        free(arguments[i]);
    }
    free(arguments);
}

static bool string_matches(const char* text, const char* pattern)
{
    regex_t expression;
    bool valid = regcomp(&expression, pattern, REG_EXTENDED) == 0;
    bool matches = valid && regexec(&expression, text, 0, NULL, 0) == 0;
    if (valid)
    {
        regfree(&expression);
    }
    return matches;
}

static int probe(const char* file)
{
    const char* configured = getenv("BUSTER_VECTOR_PROBE");
    char* executable = configured != NULL && configured[0] != 0 ? strdup(configured) : NULL;
    char* built = NULL;
    bool ok = executable != NULL;
    int status = 1;
    if (!ok)
    {
        const char* old_arch = getenv("BUSTER_HOST_ARCH");
        char* saved_arch = old_arch != NULL ? strdup(old_arch) : NULL;
        (void)setenv("BUSTER_HOST_ARCH", "vector", 1);
        char* flag_arguments[] = { "./build.sh", "print-host-flags", NULL };
        int flag_status = 1;
        size_t flag_length = 0;
        char* flag_data = capture_command(flag_arguments, NULL, -1, &flag_status, &flag_length);
        if (old_arch != NULL)
        {
            (void)setenv("BUSTER_HOST_ARCH", saved_arch != NULL ? saved_arch : "", 1);
        }
        else
        {
            (void)unsetenv("BUSTER_HOST_ARCH");
        }
        free(saved_arch);
        char** flags = NULL;
        size_t flag_count = 0;
        ok = flag_data != NULL && flag_status == 0 && parse_nul_argv(flag_data, flag_length, &flags, &flag_count) && flag_count > 0;
        free(flag_data);
        if (ok)
        {
            const char* temp_base = getenv("TMPDIR");
            temp_base = temp_base != NULL && temp_base[0] != 0 ? temp_base : "/tmp";
            built = format_alloc("%s/feedback-probe.XXXXXX", temp_base);
            int descriptor = built != NULL ? mkstemp(built) : -1;
            ok = descriptor >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
            if (ok)
            {
                (void)unlink(built);
                char** compile = calloc(flag_count + 10, sizeof(char*));
                ok = compile != NULL;
                size_t count = 0;
                if (ok)
                {
                    compile[count++] = "cc";
                    compile[count++] = "-std=c17";
                    compile[count++] = "-O2";
                    compile[count++] = "-Wall";
                    compile[count++] = "-Wextra";
                    compile[count++] = "-Werror";
                    for (size_t i = 0; i < flag_count; i += 1)
                    {
                        compile[count++] = flags[i];
                    }
                    compile[count++] = "src/buster/tools/ci/vector-probe.c";
                    compile[count++] = "-o";
                    compile[count++] = built;
                    compile[count] = NULL;
                    ok = run_simple(compile) == 0;
                    free(compile);
                }
                if (ok)
                {
                    executable = built;
                }
            }
        }
        free_argv_list(flags, flag_count);
    }
    if (ok && executable != NULL)
    {
        char* arguments[] = { executable, NULL };
        int descriptor = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        status = 1;
        if (descriptor >= 0)
        {
            status = run_command(arguments, NULL, -1, descriptor, descriptor);
            close(descriptor);
        }
        FILE* output = fopen(file, "ab");
        if (output != NULL)
        {
            fprintf(output, "status\t%d\n", status);
            fclose(output);
        }
    }
    if (built != NULL)
    {
        (void)unlink(built);
    }
    if (executable != NULL && executable != built)
    {
        free(executable);
    }
    free(built);
    return status;
}

static void finish_record(void)
{
    if (feedback_finish_active)
    {
        char timestamp[64];
        utc_timestamp(timestamp, sizeof(timestamp));
        char result_path[PATH_MAX];
        format_text(result_path, sizeof(result_path), "%s/result.tsv", feedback_directory);
        FILE* result = fopen(result_path, "wb");
        if (result != NULL)
        {
            fprintf(result, "result\t%s\nexit\t%d\nphase\t%s\nfinished\t%s\n",
                    feedback_result, feedback_exit_status, feedback_phase, timestamp);
            fclose(result);
        }
        const char* summary = getenv("GITHUB_STEP_SUMMARY");
        if (summary != NULL && summary[0] != 0)
        {
            char revision_path[PATH_MAX];
            format_text(revision_path, sizeof(revision_path), "%s/revision", feedback_directory);
            char* revision = file_text_or_unknown(revision_path);
            FILE* file = fopen(summary, "ab");
            if (file != NULL && revision != NULL)
            {
                fprintf(file,
                        "\n### Hosted feedback: %s (%s)\n\nRevision: `%s`. Profile: `%s`. Result: **%s**.\n\n"
                        "Download this job's `feedback-*` artifact and run `bash reproduce.sh` from a clean checkout of that "
                        "revision on Ubuntu 26.04. The artifact contains the exact inventory, runner arguments, CPU and its probe, "
                        "tool pins and logs.\n",
                        feedback_kind, feedback_phase, revision, feedback_profile, feedback_result);
                fclose(file);
            }
            free(revision);
        }
        if (strcmp(feedback_result, "passed") != 0)
        {
            printf("::error title=Hosted feedback %s::%s: %s (exit %d). Exact reproduction and logs: feedback artifact.\n",
                   feedback_result, feedback_kind, feedback_profile, feedback_exit_status);
        }
        feedback_finish_active = false;
    }
}

static void record_exit(int status)
{
    feedback_exit_status = status;
    exit(status);
}

static bool write_all_fd(int descriptor, const char* data, size_t length)
{
    bool ok = true;
    size_t offset = 0;
    while (ok && offset < length)
    {
        ssize_t written = write(descriptor, data + offset, length - offset);
        if (written > 0)
        {
            offset += (size_t)written;
        }
        else if (written < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}

static void run_tee(char** arguments, const char* stdin_path, const char* log_path, int* command_status, int* tee_status)
{
    *command_status = 1;
    *tee_status = 0;
    int descriptors[2];
    int log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (log_fd < 0)
    {
        *tee_status = 1;
    }
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool child_ok = true;
        if (stdin_path != NULL)
        {
            int input = open(stdin_path, O_RDONLY);
            child_ok = input >= 0 && dup2(input, STDIN_FILENO) >= 0;
            if (input >= 0)
            {
                close(input);
            }
        }
        if (child_ok)
        {
            child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0 && dup2(descriptors[1], STDERR_FILENO) >= 0;
        }
        close(descriptors[1]);
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        close(descriptors[1]);
        char buffer[65536];
        bool reading = true;
        while (reading)
        {
            ssize_t got = read(descriptors[0], buffer, sizeof(buffer));
            if (got > 0)
            {
                if (!write_all_fd(STDOUT_FILENO, buffer, (size_t)got) || (log_fd >= 0 && !write_all_fd(log_fd, buffer, (size_t)got)))
                {
                    *tee_status = 1;
                }
            }
            else if (got == 0)
            {
                reading = false;
            }
            else if (errno != EINTR)
            {
                *tee_status = 1;
                reading = false;
            }
        }
        close(descriptors[0]);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            *command_status = status_code(raw);
        }
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    if (log_fd >= 0)
    {
        close(log_fd);
    }
}

static char* shell_unquote(const char* word, bool* ok)
{
    size_t length = strlen(word);
    char* result = malloc(length + 1);
    bool good = result != NULL;
    size_t at = 0;
    size_t i = 0;
    while (good && i < length)
    {
        if (word[i] == '\'' || (word[i] == '$' && i + 1 < length && word[i + 1] == '\''))
        {
            bool dollar = word[i] == '$';
            i += dollar ? 2 : 1;
            while (good && i < length && word[i] != '\'')
            {
                if (dollar && word[i] == '\\' && i + 1 < length)
                {
                    i += 1;
                    char c = word[i++];
                    if (c == 'n')
                    {
                        result[at++] = '\n';
                    }
                    else if (c == 't')
                    {
                        result[at++] = '\t';
                    }
                    else if (c == 'r')
                    {
                        result[at++] = '\r';
                    }
                    else
                    {
                        result[at++] = c;
                    }
                }
                else
                {
                    result[at++] = word[i++];
                }
            }
            if (i >= length || word[i] != '\'')
            {
                good = false;
            }
            else
            {
                i += 1;
            }
        }
        else if (word[i] == '"')
        {
            i += 1;
            while (good && i < length && word[i] != '"')
            {
                if (word[i] == '\\' && i + 1 < length)
                {
                    i += 1;
                    result[at++] = word[i++];
                }
                else
                {
                    result[at++] = word[i++];
                }
            }
            if (i >= length || word[i] != '"')
            {
                good = false;
            }
            else
            {
                i += 1;
            }
        }
        else if (word[i] == '\\' && i + 1 < length)
        {
            i += 1;
            result[at++] = word[i++];
        }
        else
        {
            result[at++] = word[i++];
        }
    }
    if (good)
    {
        result[at] = 0;
    }
    else
    {
        free(result);
        result = NULL;
    }
    *ok = good;
    return result;
}

static bool valid_identifier(const char* name, size_t length)
{
    bool valid = length > 0 && (isalpha((unsigned char)name[0]) || name[0] == '_');
    for (size_t i = 1; valid && i < length; i += 1)
    {
        valid = isalnum((unsigned char)name[i]) || name[i] == '_';
    }
    return valid;
}

static bool apply_environment_script(const char* path)
{
    FILE* file = fopen(path, "r");
    bool ok = file != NULL;
    if (ok)
    {
        char* line = NULL;
        size_t capacity = 0;
        ssize_t length = 0;
        while (ok && (length = getline(&line, &capacity, file)) >= 0)
        {
            if (length > 0 && line[length - 1] == '\n')
            {
                line[--length] = 0;
            }
            if (length == 0)
            {
                continue;
            }
            if (strncmp(line, "unset ", 6) == 0)
            {
                const char* name = line + 6;
                ok = valid_identifier(name, strlen(name));
                if (ok)
                {
                    (void)unsetenv(name);
                }
            }
            else if (strncmp(line, "export ", 7) == 0)
            {
                const char* assignment = line + 7;
                const char* equals = strchr(assignment, '=');
                ok = equals != NULL && valid_identifier(assignment, (size_t)(equals - assignment));
                if (ok)
                {
                    char name[256];
                    size_t name_length = (size_t)(equals - assignment);
                    ok = name_length < sizeof(name);
                    if (ok)
                    {
                        memcpy(name, assignment, name_length);
                        name[name_length] = 0;
                        bool decoded = false;
                        char* value = shell_unquote(equals + 1, &decoded);
                        ok = value != NULL && decoded && setenv(name, value, 1) == 0;
                        free(value);
                    }
                }
            }
            else
            {
                ok = false;
            }
        }
        free(line);
        fclose(file);
    }
    return ok;
}

static bool consume_environment(void)
{
    bool ok = true;
    const char* environment = getenv("GITHUB_ENV");
    const char* path_file = getenv("GITHUB_PATH");
    ok = environment != NULL && path_file != NULL;
    if (ok)
    {
        FILE* file = fopen(environment, "r");
        ok = file != NULL;
        if (ok)
        {
            char* line = NULL;
            size_t capacity = 0;
            ssize_t length = 0;
            while (ok && (length = getline(&line, &capacity, file)) >= 0)
            {
                if (length > 0 && line[length - 1] == '\n')
                {
                    line[--length] = 0;
                }
                const char* equals = strchr(line, '=');
                ok = equals != NULL && valid_identifier(line, (size_t)(equals - line));
                if (ok)
                {
                    char name[256];
                    size_t name_length = (size_t)(equals - line);
                    ok = name_length < sizeof(name);
                    if (ok)
                    {
                        memcpy(name, line, name_length);
                        name[name_length] = 0;
                        ok = setenv(name, equals + 1, 1) == 0;
                    }
                }
            }
            free(line);
            fclose(file);
        }
        if (!ok)
        {
            fputs("feedback: invalid environment handoff\n", stderr);
        }
        else
        {
            FILE* reset = fopen(environment, "wb");
            ok = reset != NULL && fclose(reset) == 0;
        }
    }
    if (ok)
    {
        FILE* file = fopen(path_file, "r");
        ok = file != NULL;
        if (ok)
        {
            char* line = NULL;
            size_t capacity = 0;
            ssize_t length = 0;
            while (ok && (length = getline(&line, &capacity, file)) >= 0)
            {
                if (length > 0 && line[length - 1] == '\n')
                {
                    line[--length] = 0;
                }
                const char* existing = getenv("PATH");
                char* combined = format_alloc("%s:%s", line, existing != NULL ? existing : "");
                ok = combined != NULL && setenv("PATH", combined, 1) == 0;
                free(combined);
            }
            free(line);
            fclose(file);
        }
        if (ok)
        {
            FILE* reset = fopen(path_file, "wb");
            ok = reset != NULL && fclose(reset) == 0;
        }
    }
    return ok;
}

static bool compile_hosted_product(char* tool, size_t capacity)
{
    const char* temp = getenv("RUNNER_TEMP");
    if (temp == NULL || temp[0] == 0)
    {
        temp = "/tmp";
    }
    format_text(tool, capacity, "%s/hosted-product", temp);
    char* arguments[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        "src/buster/tools/ci/hosted-product.c", "-o", tool, NULL
    };
    return run_simple(arguments) == 0;
}

static void record_action(const char* kind, const char* directory_arg, const char* profile, int option_count, char** options)
{
    if (!make_directories(directory_arg) || realpath(directory_arg, feedback_directory) == NULL)
    {
        exit(1);
    }
    format_text(feedback_kind, sizeof(feedback_kind), "%s", kind);
    format_text(feedback_profile, sizeof(feedback_profile), "%s", profile);
    format_text(feedback_phase, sizeof(feedback_phase), "infrastructure");
    format_text(feedback_result, sizeof(feedback_result), "infrastructure-failure");
    feedback_exit_status = 1;
    feedback_finish_active = true;
    atexit(finish_record);
    char timestamp[64];
    utc_timestamp(timestamp, sizeof(timestamp));
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/context.tsv", feedback_directory);
    char* context = format_alloc("started\t%s\nprofile\t%s\nkind\t%s\n", timestamp, profile, kind);
    if (context == NULL || !write_text(path, context))
    {
        free(context);
        record_exit(1);
    }
    free(context);
    char* rev_args[] = { "git", "rev-parse", "HEAD", NULL };
    format_text(path, sizeof(path), "%s/revision", feedback_directory);
    int status = run_to_file(rev_args, path, false);
    if (status != 0)
    {
        record_exit(status);
    }
    char* status_args[] = { "git", "status", "--porcelain", NULL };
    format_text(path, sizeof(path), "%s/working-tree.txt", feedback_directory);
    status = run_to_file(status_args, path, false);
    if (status != 0)
    {
        record_exit(status);
    }
    format_text(path, sizeof(path), "%s/hosted-tools.lock", feedback_directory);
    if (!copy_file("src/buster/tools/ci/hosted-tools.lock", path))
    {
        record_exit(1);
    }
    const char* hosted_tools = getenv("BUSTER_FEEDBACK_HOSTED_TOOLS");
    if (hosted_tools != NULL && hosted_tools[0] != 0)
    {
        const char* repository = getenv("GITHUB_REPOSITORY");
        const char* run = getenv("GITHUB_RUN_ID");
        if (repository == NULL || repository[0] == 0 || run == NULL || run[0] == 0)
        {
            record_exit(1);
        }
        char* line = format_alloc("%s\t%s\t%s\n", repository, run, hosted_tools);
        format_text(path, sizeof(path), "%s/hosted-inputs.tsv", feedback_directory);
        bool written = line != NULL && write_text(path, line);
        free(line);
        if (!written)
        {
            record_exit(1);
        }
    }
    format_text(path, sizeof(path), "%s/os-release", feedback_directory);
    if (!copy_file("/etc/os-release", path))
    {
        record_exit(1);
    }
    const char* offline = getenv("BUSTER_HOSTED_OFFLINE");
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/apt/MANIFEST", offline != NULL ? offline : "");
    if (regular_file(manifest))
    {
        format_text(path, sizeof(path), "%s/apt-manifest", feedback_directory);
        if (!copy_file(manifest, path))
        {
            record_exit(1);
        }
    }
    char* kernel_args[] = { "uname", "-a", NULL };
    format_text(path, sizeof(path), "%s/kernel.txt", feedback_directory);
    status = run_to_file(kernel_args, path, false);
    if (status != 0)
    {
        record_exit(status);
    }
    (void)setenv("LC_ALL", "C", 1);
    char* cpu_args[] = { "lscpu", NULL };
    format_text(path, sizeof(path), "%s/cpu.txt", feedback_directory);
    status = run_to_file(cpu_args, path, false);
    if (status != 0)
    {
        record_exit(status);
    }
    char* clang_args[] = { "clang", "--version", NULL };
    format_text(path, sizeof(path), "%s/clang.txt", feedback_directory);
    status = run_to_file(clang_args, path, false);
    if (status != 0)
    {
        record_exit(status);
    }
    char* flag_arguments[] = { "./build.sh", "print-host-flags", NULL };
    int flag_status = 1;
    size_t flag_length = 0;
    char* flag_data = capture_command(flag_arguments, NULL, -1, &flag_status, &flag_length);
    char** flags = NULL;
    size_t flag_count = 0;
    bool flag_ok = flag_data != NULL && flag_status == 0 && parse_nul_argv(flag_data, flag_length, &flags, &flag_count) && flag_count > 0;
    free(flag_data);
    if (!flag_ok)
    {
        free_argv_list(flags, flag_count);
        record_exit(1);
    }
    format_text(path, sizeof(path), "%s/host-flags.txt", feedback_directory);
    FILE* flag_file = fopen(path, "wb");
    bool flag_written = flag_file != NULL;
    for (size_t i = 0; flag_written && i < flag_count; i += 1)
    {
        char* quoted = shell_quote(flags[i]);
        flag_written = quoted != NULL && fputs(quoted, flag_file) >= 0 && fputc(' ', flag_file) != EOF;
        free(quoted);
    }
    if (flag_file != NULL)
    {
        flag_written = fclose(flag_file) == 0 && flag_written;
    }
    free_argv_list(flags, flag_count);
    if (!flag_written)
    {
        record_exit(1);
    }
    format_text(path, sizeof(path), "%s/probe.txt", feedback_directory);
    (void)probe(path);
    format_text(path, sizeof(path), "%s/environment.sh", feedback_directory);
    FILE* environment = fopen(path, "wb");
    const char* names[] = {
        "BUSTER_HOST_ARCH", "BUSTER_SANITIZER", "BUSTER_SANITIZER_OPTIMIZATION", "BUSTER_LINKER",
        "BUSTER_DEBUG_INFO", "BUSTER_OMIT_BENCHMARKS", "ImageOS", "ImageVersion"
    };
    bool environment_ok = environment != NULL;
    for (size_t i = 0; environment_ok && i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        const char* value = getenv(names[i]);
        if (value != NULL)
        {
            char* quoted = shell_quote(value);
            environment_ok = quoted != NULL && fprintf(environment, "export %s=%s\n", names[i], quoted) > 0;
            free(quoted);
        }
        else
        {
            environment_ok = fprintf(environment, "unset %s\n", names[i]) > 0;
        }
    }
    if (environment != NULL)
    {
        environment_ok = fclose(environment) == 0 && environment_ok;
    }
    if (!environment_ok)
    {
        record_exit(1);
    }
    format_text(path, sizeof(path), "%s/reproduce.sh", feedback_directory);
    const char* reproduce =
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "record=$(cd -- \"$(dirname -- \"$0\")\" && pwd)\n"
        "tool=$(mktemp \"${TMPDIR:-/tmp}/feedback-replay.XXXXXX\")\n"
        "trap 'rm -f -- \"$tool\"' EXIT\n"
        "clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/feedback.c -o \"$tool\"\n"
        "\"$tool\" replay \"$record\"\n";
    if (!write_text(path, reproduce))
    {
        record_exit(1);
    }
    format_text(path, sizeof(path), "%s/README.txt", feedback_directory);
    const char* readme =
        "Run from the recorded clean checkout on Ubuntu 26.04: bash /path/to/artifact/reproduce.sh\n"
        "The replay acquires the revision's pinned tools and rebuilds once. CPU model is in cpu.txt; the replay's CPU must "
        "pass the vector probe (probe.txt), and a native replay needs the same model.\n"
        "Case/seed: the headings retain their literal seed options/defaults in selected.tests; the failing case and any "
        "generated seed are in output.log.\n";
    if (!write_text(path, readme))
    {
        record_exit(1);
    }
    if (strcmp(kind, "build") == 0)
    {
        format_text(feedback_phase, sizeof(feedback_phase), "build");
        char hosted_tool[PATH_MAX];
        if (!compile_hosted_product(hosted_tool, sizeof(hosted_tool)))
        {
            format_text(feedback_result, sizeof(feedback_result), "infrastructure-failure");
            status = 1;
        }
        else
        {
            char* build_args[] = { hosted_tool, "build", NULL };
            format_text(path, sizeof(path), "%s/output.log", feedback_directory);
            int command_status = 1;
            int tee_status = 1;
            run_tee(build_args, NULL, path, &command_status, &tee_status);
            status = command_status;
            if (tee_status != 0)
            {
                format_text(feedback_result, sizeof(feedback_result), "infrastructure-failure");
                status = tee_status;
            }
            else if (status == 0)
            {
                format_text(feedback_result, sizeof(feedback_result), "passed");
            }
            else
            {
                format_text(feedback_result, sizeof(feedback_result), "product-failure");
            }
        }
    }
    else
    {
        const char* compiler = getenv("BUSTER_COMPILER");
        if (compiler == NULL || compiler[0] == 0 || access(compiler, X_OK) != 0)
        {
            record_exit(1);
        }
        format_text(path, sizeof(path), "%s/selected.tests", feedback_directory);
        if (!copy_file("src/buster/tools/ci/correctness.tests", path))
        {
            record_exit(1);
        }
        format_text(path, sizeof(path), "%s/command.sh", feedback_directory);
        FILE* command_file = fopen(path, "wb");
        bool command_ok = command_file != NULL &&
                          fputs("#!/usr/bin/env bash\nset -euo pipefail\nrecord=${1:?artifact directory}\n"
                                "\"${BUSTER_COMPILER:?built compiler}\" parallel --github ", command_file) >= 0;
        for (int i = 0; command_ok && i < option_count; i += 1)
        {
            char* quoted = shell_quote(options[i]);
            command_ok = quoted != NULL && fputs(quoted, command_file) >= 0 && fputc(' ', command_file) != EOF;
            free(quoted);
        }
        if (command_ok)
        {
            command_ok = fputs("< \"$record/selected.tests\"\n", command_file) >= 0;
        }
        if (command_file != NULL)
        {
            command_ok = fclose(command_file) == 0 && command_ok;
        }
        if (!command_ok)
        {
            record_exit(1);
        }
        const char* product = getenv("BUSTER_PRODUCT");
        if (product != NULL && product[0] != 0)
        {
            char* source = format_alloc("%s/provenance", product);
            char* destination = format_alloc("%s/product-provenance", feedback_directory);
            char* copy_arguments[] = { "cp", "-r", "--", source, destination, NULL };
            status = source != NULL && destination != NULL ? run_simple(copy_arguments) : 1;
            free(source);
            free(destination);
            if (status != 0)
            {
                record_exit(status);
            }
        }
        format_text(feedback_phase, sizeof(feedback_phase), "tests");
        format_text(feedback_result, sizeof(feedback_result), "incomplete");
        char** arguments = calloc((size_t)option_count + 4, sizeof(char*));
        if (arguments == NULL)
        {
            record_exit(1);
        }
        size_t count = 0;
        arguments[count++] = (char*)compiler;
        arguments[count++] = "parallel";
        arguments[count++] = "--github";
        for (int i = 0; i < option_count; i += 1)
        {
            arguments[count++] = options[i];
        }
        arguments[count] = NULL;
        char selected[PATH_MAX];
        format_text(selected, sizeof(selected), "%s/selected.tests", feedback_directory);
        format_text(path, sizeof(path), "%s/output.log", feedback_directory);
        int command_status = 1;
        int tee_status = 1;
        run_tee(arguments, selected, path, &command_status, &tee_status);
        free(arguments);
        status = command_status;
        if (tee_status != 0)
        {
            format_text(feedback_result, sizeof(feedback_result), "infrastructure-failure");
            status = tee_status;
        }
        else if (file_matches(path, "^::error title=.*::failed \\(can.t start "))
        {
            format_text(feedback_result, sizeof(feedback_result), "infrastructure-failure");
            status = status == 0 ? 1 : status;
        }
        else if (file_matches(path, "^::error title=.*::failed \\(timed out\\)"))
        {
            format_text(feedback_result, sizeof(feedback_result), "incomplete");
            status = status == 0 ? 1 : status;
        }
        else if (status == 0 && file_matches(path, "^parallel: .* [1-9][0-9]* passed, 0 failed, [0-9]+ skipped, 0 not started$"))
        {
            format_text(feedback_result, sizeof(feedback_result), "passed");
        }
        else if (status == 0 &&
                 file_matches(path, "^parallel: shard [0-9]+ of [0-9]+, 0 of [1-9][0-9]* commands") &&
                 file_matches(path, "^parallel: 0 commands in .*: 0 passed, 0 failed, 0 skipped, 0 not started$"))
        {
            format_text(feedback_result, sizeof(feedback_result), "passed");
        }
        else if (file_matches(path, "^parallel: .* [1-9][0-9]* failed,"))
        {
            format_text(feedback_result, sizeof(feedback_result), "product-failure");
        }
        else
        {
            format_text(feedback_result, sizeof(feedback_result), "incomplete");
            status = status == 0 ? 1 : status;
        }
    }
    record_exit(status);
}

static void replay_fail(const char* message)
{
    fprintf(stderr, "feedback: %s\n", message);
    exit(1);
}

static void replay_script(char** arguments)
{
    int status = run_simple(arguments);
    if (status != 0)
    {
        exit(status);
    }
}

static char* filtered_lines(const char* data, size_t length, const char* prefix, size_t* out_length)
{
    char* result = malloc(length + 1);
    size_t at = 0;
    bool ok = result != NULL;
    size_t offset = 0;
    while (ok && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        size_t prefix_length = strlen(prefix);
        bool drop = end - offset >= prefix_length && memcmp(data + offset, prefix, prefix_length) == 0;
        if (!drop)
        {
            memcpy(result + at, data + offset, end - offset);
            at += end - offset;
            if (end < length)
            {
                result[at++] = '\n';
            }
        }
        offset = end < length ? end + 1 : end;
    }
    if (ok)
    {
        result[at] = 0;
    }
    else
    {
        free(result);
        result = NULL;
        at = 0;
    }
    if (out_length != NULL)
    {
        *out_length = at;
    }
    return result;
}

static bool filtered_equal(const char* first, const char* second)
{
    size_t first_length = 0;
    size_t second_length = 0;
    char* a = read_file_all(first, &first_length);
    char* b = read_file_all(second, &second_length);
    char* filtered_a = a != NULL ? filtered_lines(a, first_length, "runner ", NULL) : format_alloc("");
    char* filtered_b = b != NULL ? filtered_lines(b, second_length, "runner ", NULL) : format_alloc("");
    bool equal = filtered_a != NULL && filtered_b != NULL && strcmp(filtered_a, filtered_b) == 0;
    free(a);
    free(b);
    free(filtered_a);
    free(filtered_b);
    return equal;
}

static char* select_model_lines(const char* data, size_t length, size_t* out_length)
{
    char* result = malloc(length + 1);
    size_t at = 0;
    bool ok = result != NULL;
    size_t offset = 0;
    while (ok && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        if (end - offset >= 11 && memcmp(data + offset, "Model name:", 11) == 0)
        {
            memcpy(result + at, data + offset, end - offset);
            at += end - offset;
            result[at++] = '\n';
        }
        offset = end < length ? end + 1 : end;
    }
    if (ok)
    {
        result[at] = 0;
    }
    else
    {
        free(result);
        result = NULL;
        at = 0;
    }
    if (out_length != NULL)
    {
        *out_length = at;
    }
    return result;
}

static void replay_action(const char* record_arg)
{
    char record[PATH_MAX];
    if (realpath(record_arg, record) == NULL)
    {
        exit(1);
    }
    char* current_arguments[] = { "git", "rev-parse", "HEAD", NULL };
    int status = 1;
    size_t length = 0;
    char* current = capture_command(current_arguments, NULL, -1, &status, &length);
    if (current != NULL)
    {
        while (length > 0 && (current[length - 1] == '\n' || current[length - 1] == '\r'))
        {
            current[--length] = 0;
        }
    }
    char revision_path[PATH_MAX];
    format_text(revision_path, sizeof(revision_path), "%s/revision", record);
    char* expected = file_text_or_unknown(revision_path);
    bool revision_ok = status == 0 && current != NULL && expected != NULL && strcmp(current, expected) == 0;
    if (!revision_ok)
    {
        fprintf(stderr, "feedback: checkout %s first (current %s)\n",
                expected != NULL ? expected : "", current != NULL ? current : "");
    }
    free(current);
    free(expected);
    if (!revision_ok)
    {
        exit(1);
    }
    char* diff_arguments[] = { "git", "diff", "--quiet", "HEAD", "--", NULL };
    if (run_simple(diff_arguments) != 0)
    {
        replay_fail("replay requires the recorded revision without tracked edits");
    }
    char context_path[PATH_MAX];
    char command_path[PATH_MAX];
    char selected_path[PATH_MAX];
    format_text(context_path, sizeof(context_path), "%s/context.tsv", record);
    format_text(command_path, sizeof(command_path), "%s/command.sh", record);
    format_text(selected_path, sizeof(selected_path), "%s/selected.tests", record);
    if (file_has_line(context_path, "kind\ttests") && (!nonempty_file(command_path) || !nonempty_file(selected_path)))
    {
        replay_fail("incomplete test record; no passing reproduction can be claimed");
    }
    (void)unsetenv("BUSTER_PRODUCT");
    (void)unsetenv("BUSTER_COMPILER");
    (void)unsetenv("BUSTER_HOST_RUNTIME");
    char environment_path[PATH_MAX];
    format_text(environment_path, sizeof(environment_path), "%s/environment.sh", record);
    if (!apply_environment_script(environment_path))
    {
        replay_fail("cannot apply the recorded environment");
    }
    char runner_template[] = "/tmp/feedback-replay.XXXXXX";
    char* runner_temp = mkdtemp(runner_template);
    if (runner_temp == NULL)
    {
        exit(1);
    }
    format_text(feedback_directory, sizeof(feedback_directory), "%s", runner_temp);
    char github_env[PATH_MAX];
    char github_path[PATH_MAX];
    char github_output[PATH_MAX];
    format_text(github_env, sizeof(github_env), "%s/environment", runner_temp);
    format_text(github_path, sizeof(github_path), "%s/path", runner_temp);
    format_text(github_output, sizeof(github_output), "%s/output", runner_temp);
    setenv("RUNNER_TEMP", runner_temp, 1);
    setenv("GITHUB_ENV", github_env, 1);
    setenv("GITHUB_PATH", github_path, 1);
    setenv("GITHUB_OUTPUT", github_output, 1);
    const char* empty = "";
    if (!write_text(github_env, empty) || !write_text(github_path, empty))
    {
        exit(1);
    }
    char probe_path[PATH_MAX];
    format_text(probe_path, sizeof(probe_path), "%s/probe.txt", runner_temp);
    if (probe(probe_path) != 0)
    {
        size_t probe_length = 0;
        char* probe_text = read_file_all(probe_path, &probe_length);
        if (probe_text != NULL)
        {
            (void)fwrite(probe_text, 1, probe_length, stderr);
            free(probe_text);
        }
        replay_fail("this CPU lacks a feature the compiler's AVX-512 host needs");
    }
    const char* architecture = getenv("BUSTER_HOST_ARCH");
    bool native = architecture == NULL || architecture[0] == 0 || strcmp(architecture, "native") == 0;
    if (native)
    {
        (void)setenv("LC_ALL", "C", 1);
        char* lscpu_arguments[] = { "lscpu", NULL };
        int lscpu_status = 1;
        size_t lscpu_length = 0;
        char* lscpu_data = capture_command(lscpu_arguments, NULL, -1, &lscpu_status, &lscpu_length);
        char model_path[PATH_MAX];
        char recorded_model_path[PATH_MAX];
        format_text(model_path, sizeof(model_path), "%s/cpu-model", runner_temp);
        format_text(recorded_model_path, sizeof(recorded_model_path), "%s/recorded-cpu-model", runner_temp);
        size_t current_length = 0;
        char* current_model = lscpu_data != NULL && lscpu_status == 0 ? select_model_lines(lscpu_data, lscpu_length, &current_length) : NULL;
        free(lscpu_data);
        bool model_ok = current_model != NULL && write_bytes(model_path, current_model, current_length, false);
        free(current_model);
        if (!model_ok)
        {
            exit(1);
        }
        char cpu_txt[PATH_MAX];
        format_text(cpu_txt, sizeof(cpu_txt), "%s/cpu.txt", record);
        size_t cpu_length = 0;
        char* cpu_data = read_file_all(cpu_txt, &cpu_length);
        size_t recorded_model_length = 0;
        char* recorded_model = cpu_data != NULL ? select_model_lines(cpu_data, cpu_length, &recorded_model_length) : NULL;
        free(cpu_data);
        bool recorded_ok = recorded_model != NULL && write_bytes(recorded_model_path, recorded_model, recorded_model_length, false);
        free(recorded_model);
        if (!recorded_ok)
        {
            exit(1);
        }
        size_t a_length = 0;
        size_t b_length = 0;
        char* a = read_file_all(model_path, &a_length);
        char* b = read_file_all(recorded_model_path, &b_length);
        bool same = a != NULL && b != NULL && a_length == b_length && memcmp(a, b, a_length) == 0;
        free(a);
        free(b);
        if (!same)
        {
            replay_fail("native replay needs the recorded CPU model");
        }
    }
    char releases[PATH_MAX];
    char offline[PATH_MAX];
    format_text(releases, sizeof(releases), "%s/releases", runner_temp);
    format_text(offline, sizeof(offline), "%s/offline", runner_temp);
    setenv("BUSTER_HOSTED_RELEASES", releases, 1);
    setenv("BUSTER_HOSTED_OFFLINE", offline, 1);
    char release_tool[PATH_MAX];
    format_text(release_tool, sizeof(release_tool), "%s/hosted-release", runner_temp);
    char* compile_release[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        "src/buster/tools/ci/hosted-release.c", "-o", release_tool, NULL
    };
    replay_script(compile_release);
    char* prepare_release[] = { release_tool, "prepare", releases, NULL };
    replay_script(prepare_release);
    bool restored = false;
    char hosted_inputs[PATH_MAX];
    format_text(hosted_inputs, sizeof(hosted_inputs), "%s/hosted-inputs.tsv", record);
    if (nonempty_file(hosted_inputs) && command_exists("gh"))
    {
        size_t inputs_length = 0;
        char* inputs = read_file_all(hosted_inputs, &inputs_length);
        char* newline = inputs != NULL ? strchr(inputs, '\n') : NULL;
        if (newline != NULL)
        {
            *newline = 0;
        }
        char* tab1 = inputs != NULL ? strchr(inputs, '\t') : NULL;
        char* tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
        bool valid = tab1 != NULL && tab2 != NULL && strchr(tab2 + 1, '\t') == NULL;
        char repo[512];
        char run[256];
        char handoff[256];
        if (valid)
        {
            size_t repo_len = (size_t)(tab1 - inputs);
            size_t run_len = (size_t)(tab2 - tab1 - 1);
            const char* handoff_text = tab2 + 1;
            valid = repo_len > 0 && repo_len < sizeof(repo) && run_len > 0 && run_len < sizeof(run) && strlen(handoff_text) < sizeof(handoff);
            if (valid)
            {
                memcpy(repo, inputs, repo_len);
                repo[repo_len] = 0;
                memcpy(run, tab1 + 1, run_len);
                run[run_len] = 0;
                format_text(handoff, sizeof(handoff), "%s", handoff_text);
                valid = string_matches(repo, "^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$") &&
                        string_matches(run, "^[1-9][0-9]*$") &&
                        string_matches(handoff, "^hosted-inputs-[0-9]+-[0-9]+$");
            }
        }
        free(inputs);
        if (!valid)
        {
            replay_fail("invalid prepared-input identity");
        }
        char name[300];
        format_text(name, sizeof(name), "%s-offline", handoff);
        char* gh_arguments[] = {
            "gh", "run", "download", run, "--repo", repo, "--name", name, "--dir", offline, NULL
        };
        if (run_simple(gh_arguments) == 0)
        {
            restored = true;
        }
        else
        {
            (void)remove_tree(offline);
            fputs("feedback: original handoff unavailable; reacquiring and comparing pinned inputs\n", stderr);
        }
    }
    char offline_tool[PATH_MAX];
    format_text(offline_tool, sizeof(offline_tool), "%s/hosted-offline", runner_temp);
    char* compile_offline[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        "src/buster/tools/ci/hosted-offline.c", "-o", offline_tool, NULL
    };
    replay_script(compile_offline);
    if (!restored)
    {
        char* prepare_offline[] = { offline_tool, "prepare", offline, NULL };
        replay_script(prepare_offline);
    }
    char* verify_offline[] = { offline_tool, "verify", offline, NULL };
    replay_script(verify_offline);
    char apt_manifest[PATH_MAX];
    format_text(apt_manifest, sizeof(apt_manifest), "%s/apt-manifest", record);
    if (regular_file(apt_manifest))
    {
        char offline_manifest[PATH_MAX];
        format_text(offline_manifest, sizeof(offline_manifest), "%s/apt/MANIFEST", offline);
        if (!filtered_equal(apt_manifest, offline_manifest))
        {
            replay_fail("apt inputs differ; use the recorded runner image and apt manifest");
        }
    }
    char setup_hosted_binary[PATH_MAX];
    format_text(setup_hosted_binary, sizeof(setup_hosted_binary), "%s/setup-hosted", runner_temp);
    char* compile_setup_hosted[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        "src/buster/tools/ci/setup-hosted.c", "-o", setup_hosted_binary, NULL
    };
    replay_script(compile_setup_hosted);
    char* setup_hosted[] = { setup_hosted_binary, NULL };
    replay_script(setup_hosted);
    if (!consume_environment())
    {
        exit(1);
    }
    const char* sanitizer = getenv("BUSTER_SANITIZER");
    if (sanitizer == NULL)
    {
        exit(1);
    }
    char sanitizer_tool[PATH_MAX] = { 0 };
    if (strcmp(sanitizer, "none") != 0)
    {
        format_text(sanitizer_tool, sizeof(sanitizer_tool), "%s/sanitizers", runner_temp);
        char* compile_sanitizers[] = {
            "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            "src/buster/tools/ci/sanitizers.c", "-o", sanitizer_tool, NULL
        };
        replay_script(compile_sanitizers);
        char reports[PATH_MAX];
        format_text(reports, sizeof(reports), "%s/sanitizer-reports", runner_temp);
        char* configure_args[] = { sanitizer_tool, "configure", reports, NULL };
        replay_script(configure_args);
        if (!consume_environment())
        {
            exit(1);
        }
        char probes[PATH_MAX];
        format_text(probes, sizeof(probes), "%s/sanitizer-probes", runner_temp);
        char* probe_args[] = { sanitizer_tool, "probe", probes, NULL };
        replay_script(probe_args);
    }
    char hosted_product[PATH_MAX];
    format_text(hosted_product, sizeof(hosted_product), "%s/hosted-product", runner_temp);
    char* compile_hosted_product_args[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        "src/buster/tools/ci/hosted-product.c", "-o", hosted_product, NULL
    };
    replay_script(compile_hosted_product_args);
    char* product_build[] = { hosted_product, "build", NULL };
    replay_script(product_build);
    if (!consume_environment())
    {
        exit(1);
    }
    if (regular_file(command_path))
    {
        char* command_args[] = { "bash", command_path, record, NULL };
        replay_script(command_args);
    }
    if (strcmp(sanitizer, "none") != 0)
    {
        char reports[PATH_MAX];
        format_text(reports, sizeof(reports), "%s/sanitizer-reports", runner_temp);
        char* audit_args[] = { sanitizer_tool, "audit", reports, NULL };
        replay_script(audit_args);
    }
}

int main(int argc, char** argv)
{
    int result = 2;
    const char* action = argc >= 2 ? argv[1] : "";
    if (strcmp(action, "replay") == 0 && argc >= 3)
    {
        replay_action(argv[2]);
        result = 0;
    }
    else if (strcmp(action, "build") == 0 && argc >= 3)
    {
        record_action("build", argv[2], "full", 0, NULL);
    }
    else if (strcmp(action, "run") == 0 && argc >= 4 && strcmp(argv[3], "full") == 0)
    {
        record_action("tests", argv[2], "full", argc - 4, argv + 4);
    }
    else
    {
        fputs("usage: feedback build DIRECTORY | run DIRECTORY full [parallel options] | replay DIRECTORY\n", stderr);
    }
    return result;
}
