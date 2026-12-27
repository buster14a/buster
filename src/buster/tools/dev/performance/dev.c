// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Measure Release builds and disassemble functions with instruction costs, locally or through benchpress.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct Text Text;
struct Text
{
    char* data;
    size_t length;
    size_t capacity;
};

typedef struct StringList StringList;
struct StringList
{
    char** items;
    size_t count;
    size_t capacity;
};

static char root[PATH_MAX];
static char out_dir[PATH_MAX];
static bool benchpress;
static const char* jobs;
static const char* action_name;
static const char* single_script =
    "cpu=$1; shift\n"
    "if [[ -z $cpu ]]; then\n"
    "    read -r cpu < <(awk \"/^Cpus_allowed_list:/ {print \\$2}\" /proc/self/status)\n"
    "    cpu=${cpu%%[-,]*}\n"
    "fi\n"
    "echo \"pinned CPU $cpu\" >&2\n"
    "exec taskset -c \"$cpu\" \"$@\"\n";
static const char* exclusive_script =
    "log=$1; shift\n"
    "snapshot() {\n"
    "    { date -Is; cat /proc/loadavg; ps -eo psr,pcpu,pid,etimes,user,comm --sort=-pcpu | head -11; } >> \"$log\"\n"
    "}\n"
    "snapshot\n"
    "trap snapshot EXIT\n"
    "\"$@\"\n";
static const char* build_time_script =
    "TIMEFORMAT=\"build total %3R s wall, %3U s user, %3S s system\"; time \"$@\"\n";

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("dev: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        die("formatted path or text too long");
    }
}

static void usage(FILE* stream)
{
    fputs(
        "Usage: src/buster/tools/dev/performance/dev.c [--9700x CHECKOUT] [--out NEW_DIR] COMMAND ...\n"
        "  build [--trace] [--report] [--config CONFIG] [--jobs N] [--target TARGET]...\n"
        "  asm BINARY SYMBOL [--uops instructions.xml] [--mca znver4] [--mca znver5]\n"
        "\n"
        "build defaults to Release. asm accepts objects or executables.\n"
        "--9700x uses the specified checkout on benchpress and copies the results back.\n"
        "Paths are relative to the repository root on the execution host. See docs/commands/profiling.md.\n",
        stream);
}

static void text_reserve(Text* text, size_t needed)
{
    if (text->capacity < needed)
    {
        size_t capacity = text->capacity == 0 ? 256 : text->capacity;
        while (capacity < needed)
        {
            capacity *= 2;
        }
        char* grown = realloc(text->data, capacity);
        if (grown == NULL)
        {
            die("out of memory");
        }
        text->data = grown;
        text->capacity = capacity;
    }
}

static void text_append_n(Text* text, const char* bytes, size_t length)
{
    text_reserve(text, text->length + length + 1);
    memcpy(text->data + text->length, bytes, length);
    text->length += length;
    text->data[text->length] = 0;
}

static void text_append(Text* text, const char* bytes)
{
    text_append_n(text, bytes, strlen(bytes));
}

static void text_append_word(Text* text, const char* word)
{
    text_append(text, "'");
    for (const char* at = word; *at != 0; at += 1)
    {
        if (*at == '\'')
        {
            text_append(text, "'\\''");
        }
        else
        {
            text_append_n(text, at, 1);
        }
    }
    text_append(text, "'");
}

static void text_append_spaced_word(Text* text, const char* word)
{
    text_append_word(text, word);
    text_append(text, " ");
}

static void text_free(Text* text)
{
    free(text->data);
    text->data = NULL;
    text->length = 0;
    text->capacity = 0;
}

static void list_add(StringList* list, const char* item)
{
    if (list->count + 2 > list->capacity)
    {
        size_t capacity = list->capacity == 0 ? 16 : list->capacity * 2;
        char** grown = realloc(list->items, capacity * sizeof(char*));
        if (grown == NULL)
        {
            die("out of memory");
        }
        list->items = grown;
        list->capacity = capacity;
    }
    list->items[list->count] = strdup(item);
    if (list->items[list->count] == NULL)
    {
        die("out of memory");
    }
    list->count += 1;
    list->items[list->count] = NULL;
}

static void list_add_format(StringList* list, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* item = NULL;
    int length = vasprintf(&item, format, arguments);
    va_end(arguments);
    if (length < 0 || item == NULL)
    {
        die("out of memory");
    }
    list_add(list, item);
    free(item);
}

static void list_free(StringList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int wait_for_child(pid_t child)
{
    int raw = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &raw, 0);
    }
    while (waited < 0 && errno == EINTR);
    return waited == child ? status_value(raw) : 1;
}

static int run_inherit(char* const arguments[])
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        result = wait_for_child(child);
    }
    return result;
}

static int run_redirect(char* const arguments[], const char* path, bool append)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
        int descriptor = open(path, flags, 0666);
        if (descriptor < 0 || dup2(descriptor, STDOUT_FILENO) < 0)
        {
            _exit(127);
        }
        if (descriptor != STDOUT_FILENO)
        {
            close(descriptor);
        }
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        result = wait_for_child(child);
    }
    return result;
}

static int run_tee(char* const arguments[], const char* path, bool merge_stderr)
{
    int result = 1;
    bool recording_ok = true;
    char buffer[8192];
    fflush(stdout);
    FILE* log = fopen(path, "wb");
    if (log == NULL)
    {
        die("cannot open %s", path);
    }
    int log_descriptor = fileno(log);
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        fclose(log);
        die("cannot create pipe");
    }
    pid_t child = fork();
    if (child < 0)
    {
        close(descriptors[0]);
        close(descriptors[1]);
        fclose(log);
        die("cannot start timed command");
    }
    if (child == 0)
    {
        close(descriptors[0]);
        bool ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        if (ok && merge_stderr)
        {
            ok = dup2(descriptors[1], STDERR_FILENO) >= 0;
        }
        if (descriptors[1] != STDOUT_FILENO && descriptors[1] != STDERR_FILENO)
        {
            close(descriptors[1]);
        }
        if (log_descriptor >= 0 && log_descriptor != STDOUT_FILENO && log_descriptor != STDERR_FILENO &&
            log_descriptor != descriptors[1])
        {
            close(log_descriptor);
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    close(descriptors[1]);
    for (;;)
    {
        ssize_t got = read(descriptors[0], buffer, sizeof(buffer));
        if (got > 0)
        {
            size_t length = (size_t)got;
            bool stdout_ok = fwrite(buffer, 1, length, stdout) == length;
            bool log_ok = fwrite(buffer, 1, length, log) == length;
            if (!stdout_ok || !log_ok)
            {
                recording_ok = false;
            }
        }
        else if (got < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            if (got < 0)
            {
                recording_ok = false;
            }
            break;
        }
    }
    close(descriptors[0]);
    if (fflush(stdout) != 0)
    {
        recording_ok = false;
    }
    if (fflush(log) != 0)
    {
        recording_ok = false;
    }
    if (fclose(log) != 0)
    {
        recording_ok = false;
    }
    result = wait_for_child(child);
    if (!recording_ok && result == 0)
    {
        result = 1;
    }
    if (!recording_ok)
    {
        fputs("dev: failed to record command output\n", stderr);
    }
    return result;
}

static int run_pipeline(char* const producer[], char* const consumer[])
{
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        die("cannot create pipe");
    }
    pid_t first = fork();
    if (first == 0)
    {
        close(descriptors[0]);
        if (dup2(descriptors[1], STDOUT_FILENO) < 0)
        {
            _exit(127);
        }
        close(descriptors[1]);
        execvp(producer[0], producer);
        _exit(127);
    }
    pid_t second = fork();
    if (second == 0)
    {
        close(descriptors[1]);
        if (dup2(descriptors[0], STDIN_FILENO) < 0)
        {
            _exit(127);
        }
        close(descriptors[0]);
        execvp(consumer[0], consumer);
        _exit(127);
    }
    close(descriptors[0]);
    close(descriptors[1]);
    int first_status = first > 0 ? wait_for_child(first) : 1;
    int second_status = second > 0 ? wait_for_child(second) : 1;
    return second_status != 0 ? second_status : first_status;
}

static bool command_exists(const char* name)
{
    const char* path = getenv("PATH");
    bool found = false;
    if (path != NULL)
    {
        char* copy = strdup(path);
        if (copy == NULL)
        {
            die("out of memory");
        }
        char* save = NULL;
        for (char* part = strtok_r(copy, ":", &save); part != NULL && !found; part = strtok_r(NULL, ":", &save))
        {
            char candidate[PATH_MAX];
            format_text(candidate, sizeof(candidate), "%s/%s", part[0] != 0 ? part : ".", name);
            struct stat info;
            found = stat(candidate, &info) == 0 && S_ISREG(info.st_mode) && access(candidate, X_OK) == 0;
        }
        free(copy);
    }
    return found;
}

static bool source_root(const char* candidate)
{
    char path[PATH_MAX];
    struct stat info;
    bool result = false;
    if (candidate != NULL && candidate[0] != 0 && strlen(candidate) < PATH_MAX)
    {
        format_text(path, sizeof(path), "%s/src/buster/tools/dev/performance/main.c", candidate);
        result = stat(path, &info) == 0 && S_ISREG(info.st_mode);
    }
    return result;
}

static bool resolve_root(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    if (source_root(configured))
    {
        format_text(root, sizeof(root), "%s", configured);
        found = true;
    }
    char current[PATH_MAX];
    if (!found && getcwd(current, sizeof(current)) != NULL && source_root(current))
    {
        format_text(root, sizeof(root), "%s", current);
        found = true;
    }
    char executable[PATH_MAX];
    if (!found)
    {
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            while (!found && slash != NULL && slash > executable)
            {
                *slash = 0;
                if (source_root(executable))
                {
                    format_text(root, sizeof(root), "%s", executable);
                    found = true;
                }
                slash = strrchr(executable, '/');
            }
        }
    }
    return found;
}

static void make_directories(const char* path)
{
    char buffer[PATH_MAX];
    if (strlen(path) >= sizeof(buffer))
    {
        die("path too long");
    }
    strcpy(buffer, path);
    for (char* at = buffer + 1; *at != 0; at += 1)
    {
        if (*at == '/')
        {
            *at = 0;
            if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
            {
                die("cannot create %s", buffer);
            }
            *at = '/';
        }
    }
    if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
    {
        die("cannot create %s", buffer);
    }
}

static char* read_text(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        size_t capacity = 4096;
        size_t length = 0;
        data = malloc(capacity + 1);
        bool ok = data != NULL;
        while (ok)
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity + 1);
                ok = grown != NULL;
                if (ok)
                {
                    data = grown;
                }
            }
            if (ok)
            {
                size_t got = fread(data + length, 1, capacity - length, file);
                length += got;
                if (got == 0)
                {
                    ok = !ferror(file);
                    break;
                }
            }
        }
        if (ok)
        {
            data[length] = 0;
        }
        else
        {
            free(data);
            data = NULL;
        }
        fclose(file);
    }
    return data;
}

static void make_result_directory(const char* requested)
{
    char resolved[PATH_MAX];
    char chosen[PATH_MAX];
    if (requested != NULL && requested[0] != 0)
    {
        char parent[PATH_MAX];
        format_text(parent, sizeof(parent), "%s", requested);
        char* slash = strrchr(parent, '/');
        if (slash != NULL)
        {
            if (slash == parent)
            {
                parent[1] = 0;
            }
            else
            {
                *slash = 0;
                make_directories(parent);
            }
        }
        if (mkdir(requested, 0777) != 0)
        {
            die("--out needs a new directory");
        }
        format_text(chosen, sizeof(chosen), "%s", requested);
    }
    else
    {
        make_directories("build/perf-runs");
        format_text(chosen, sizeof(chosen), "build/perf-runs/%s.XXXXXXXX", action_name);
        if (mkdtemp(chosen) == NULL)
        {
            die("cannot create results directory");
        }
    }
    if (realpath(chosen, resolved) == NULL)
    {
        die("cannot resolve results directory");
    }
    format_text(out_dir, sizeof(out_dir), "%s", resolved);
    fprintf(stderr, "Results: %s\n", out_dir);
}

static void write_context(int argc, char** argv)
{
    char context[PATH_MAX];
    format_text(context, sizeof(context), "%s/context.txt", out_dir);
    if (run_redirect((char*[]) { "git", "rev-parse", "HEAD", NULL }, context, false) != 0 ||
        run_redirect((char*[]) { "git", "status", "--short", NULL }, context, true) != 0 ||
        run_redirect((char*[]) { "uname", "-srnm", NULL }, context, true) != 0 ||
        run_redirect((char*[]) { "awk", "/^model name/ { print; exit }", "/proc/cpuinfo", NULL }, context, true) != 0)
    {
        die("cannot record the run context");
    }
    Text text = { 0 };
    for (int i = 1; i < argc; i += 1)
    {
        text_append_word(&text, argv[i]);
        text_append(&text, " ");
    }
    text_append(&text, "\n");
    FILE* file = fopen(context, "ab");
    if (file == NULL || fwrite(text.data, 1, text.length, file) != text.length || fclose(file) != 0)
    {
        text_free(&text);
        die("cannot append the command line to context.txt");
    }
    text_free(&text);
}

static bool file_newer(const char* left, const char* right)
{
    struct stat left_info;
    struct stat right_info;
    bool newer = false;
    if (stat(left, &left_info) == 0)
    {
        if (stat(right, &right_info) != 0)
        {
            newer = true;
        }
        else if (left_info.st_mtim.tv_sec != right_info.st_mtim.tv_sec)
        {
            newer = left_info.st_mtim.tv_sec > right_info.st_mtim.tv_sec;
        }
        else
        {
            newer = left_info.st_mtim.tv_nsec > right_info.st_mtim.tv_nsec;
        }
    }
    return newer;
}

static void append_extra_flags(StringList* list, const char* configured)
{
    if (configured != NULL)
    {
        char* copy = strdup(configured);
        if (copy == NULL)
        {
            die("out of memory");
        }
        char* save = NULL;
        for (char* token = strtok_r(copy, " \t\r\n", &save); token != NULL; token = strtok_r(NULL, " \t\r\n", &save))
        {
            list_add(list, token);
        }
        free(copy);
    }
}

static int ensure_function_tool(void)
{
    int result = 0;
    if (access("build/performance/function", X_OK) != 0 || file_newer("src/buster/tools/dev/performance/function.c", "build/performance/function"))
    {
        make_directories("build/performance");
        StringList command = { 0 };
        list_add(&command, "clang");
        list_add(&command, "-std=c17");
        list_add(&command, "-D_GNU_SOURCE");
        list_add(&command, "-O2");
        list_add(&command, "-g");
        list_add(&command, "-Wall");
        list_add(&command, "-Wextra");
        list_add(&command, "-Werror");
        append_extra_flags(&command, getenv("BUSTER_PERFORMANCE_CFLAGS"));
        list_add(&command, "src/buster/tools/dev/performance/function.c");
        list_add(&command, "-o");
        list_add(&command, "build/performance/function");
        result = run_inherit(command.items);
        list_free(&command);
    }
    return result;
}

static bool jobs_value_valid(const char* value)
{
    size_t length = strlen(value);
    bool valid = length >= 1 && length <= 4 && value[0] >= '1' && value[0] <= '9';
    for (size_t i = 1; valid && i < length; i += 1)
    {
        valid = value[i] >= '0' && value[i] <= '9';
    }
    return valid;
}

static int run_one(const char* kind, StringList* command, const char* tee_path, bool merge_stderr)
{
    StringList prefix = { 0 };
    bool cores_available = command_exists("cores");
    const char* cores_value = getenv("CORES");
    bool cores_empty = cores_value == NULL || cores_value[0] == 0;
    if (strcmp(kind, "build") == 0 && cores_available && cores_empty)
    {
        if (jobs != NULL && jobs[0] != 0)
        {
            list_add(&prefix, "cores");
            list_add(&prefix, "-n");
            list_add(&prefix, jobs);
            list_add(&prefix, "--");
        }
        else
        {
            list_add(&prefix, "cores");
            list_add(&prefix, "--all");
            list_add(&prefix, "--");
        }
    }
    else if (strcmp(kind, "single") == 0 && !benchpress && cores_empty && cores_available)
    {
        list_add(&prefix, "cores");
        list_add(&prefix, "-n");
        list_add(&prefix, "1");
        list_add(&prefix, "--");
    }
    if (benchpress)
    {
        const char* home = getenv("HOME");
        list_add_format(&prefix, "%s/buster-fast-bench/exclusive.sh", home != NULL ? home : "");
        list_add(&prefix, "bash");
        list_add(&prefix, "-c");
        list_add(&prefix, exclusive_script);
        list_add(&prefix, "bash");
        list_add_format(&prefix, "%s/host-load.txt", out_dir);
    }
    const char* limit = getenv("BUSTER_PERF_TIMEOUT");
    char limit_buffer[64];
    if (limit == NULL || limit[0] == 0)
    {
        if (benchpress)
        {
            format_text(limit_buffer, sizeof(limit_buffer), "%s", strcmp(kind, "build") == 0 ? "1800" : "300");
            limit = limit_buffer;
        }
        else
        {
            limit = "";
        }
    }
    if (limit[0] != 0)
    {
        list_add(&prefix, "timeout");
        list_add(&prefix, "-k");
        list_add(&prefix, "5");
        list_add(&prefix, limit);
    }
    if (strcmp(kind, "single") == 0)
    {
        list_add(&prefix, "bash");
        list_add(&prefix, "-c");
        list_add(&prefix, single_script);
        list_add(&prefix, "bash");
        list_add(&prefix, benchpress ? "2" : "");
    }
    StringList full = { 0 };
    for (size_t i = 0; i < prefix.count; i += 1)
    {
        list_add(&full, prefix.items[i]);
    }
    for (size_t i = 0; i < command->count; i += 1)
    {
        list_add(&full, command->items[i]);
    }
    Text logged = { 0 };
    for (size_t i = 0; i < full.count; i += 1)
    {
        text_append_word(&logged, full.items[i]);
        text_append(&logged, " ");
    }
    text_append(&logged, "\n");
    char commands_path[PATH_MAX];
    format_text(commands_path, sizeof(commands_path), "%s/commands.sh", out_dir);
    FILE* commands_file = fopen(commands_path, "ab");
    if (commands_file == NULL || fwrite(logged.data, 1, logged.length, commands_file) != logged.length ||
        fclose(commands_file) != 0)
    {
        text_free(&logged);
        list_free(&prefix);
        list_free(&full);
        die("cannot record the command");
    }
    text_free(&logged);
    int result = run_tee(full.items, tee_path, merge_stderr);
    list_free(&prefix);
    list_free(&full);
    return result;
}

static int run_build_action(int argc, char** argv, int start)
{
    bool trace = false;
    bool report = false;
    jobs = NULL;
    StringList arguments = { 0 };
    list_add(&arguments, "--config");
    list_add(&arguments, "Release");
    int index = start;
    while (index < argc)
    {
        const char* argument = argv[index];
        if (strcmp(argument, "--trace") == 0)
        {
            trace = true;
            index += 1;
        }
        else if (strcmp(argument, "--report") == 0)
        {
            report = true;
            index += 1;
        }
        else if (strcmp(argument, "--jobs") == 0 || strcmp(argument, "-j") == 0)
        {
            if (index + 1 >= argc)
            {
                list_free(&arguments);
                die("%s needs a count", argument);
            }
            jobs = argv[index + 1];
            index += 2;
        }
        else if (strcmp(argument, "--config") == 0 || strcmp(argument, "--target") == 0)
        {
            if (index + 1 >= argc)
            {
                list_free(&arguments);
                die("%s needs a value", argument);
            }
            list_add(&arguments, argument);
            list_add(&arguments, argv[index + 1]);
            index += 2;
        }
        else if (strcmp(argument, "--verbose") == 0 || strcmp(argument, "-v") == 0)
        {
            list_add(&arguments, argument);
            index += 1;
        }
        else
        {
            list_free(&arguments);
            die("unknown build option %s", argument);
        }
    }
    if (jobs != NULL && jobs[0] != 0)
    {
        if (!jobs_value_valid(jobs))
        {
            list_free(&arguments);
            die("--jobs needs a positive count");
        }
        list_add(&arguments, "--jobs");
        list_add(&arguments, jobs);
    }
    const char* timing = trace && report ? "both" : trace ? "trace" : report ? "report" : "off";
    StringList command = { 0 };
    list_add(&command, "env");
    list_add_format(&command, "BUSTER_BUILD_TIMINGS_DIR=%s", out_dir);
    list_add_format(&command, "BUSTER_CLANG_TIMING=%s", timing);
    list_add(&command, "bash");
    list_add(&command, "-c");
    list_add(&command, build_time_script);
    list_add(&command, "bash");
    list_add(&command, "./build.sh");
    for (size_t i = 0; i < arguments.count; i += 1)
    {
        list_add(&command, arguments.items[i]);
    }
    char build_log[PATH_MAX];
    format_text(build_log, sizeof(build_log), "%s/build.log", out_dir);
    int status = run_one("build", &command, build_log, true);
    list_free(&command);
    list_free(&arguments);
    char phases[PATH_MAX];
    format_text(phases, sizeof(phases), "%s/phases.tsv", out_dir);
    if (status == 0)
    {
        status = run_inherit((char*[]) { "cat", phases, NULL });
    }
    if (status == 0)
    {
        char edges[PATH_MAX];
        format_text(edges, sizeof(edges), "%s/edges.tsv", out_dir);
        struct stat info;
        if (stat(edges, &info) == 0 && info.st_size > 0)
        {
            puts("Longest Ninja steps (overlapping jobs, milliseconds)");
            (void)run_inherit((char*[]) { "head", "-1", edges, NULL });
            Text pipeline = { 0 };
            text_append(&pipeline, "tail -n +2 ");
            text_append_word(&pipeline, edges);
            text_append(&pipeline, " | sort -t $'\\t' -k3,3nr | sed -n '1,10p'");
            status = run_inherit((char*[]) { "bash", "-c", pipeline.data, NULL });
            text_free(&pipeline);
        }
    }
    return status;
}

static int run_asm_action(int argc, char** argv, int start)
{
    int status = ensure_function_tool();
    if (status == 0)
    {
        StringList command = { 0 };
        list_add(&command, "build/performance/function");
        for (int i = start; i < argc; i += 1)
        {
            list_add(&command, argv[i]);
        }
        char function_log[PATH_MAX];
        format_text(function_log, sizeof(function_log), "%s/function.txt", out_dir);
        status = run_one("single", &command, function_log, false);
        list_free(&command);
    }
    return status;
}

static int execute_remote(const char* remote, const char* action, int argc, char** argv, int start)
{
    char* uuid = read_text("/proc/sys/kernel/random/uuid");
    char remote_out[PATH_MAX];
    if (uuid == NULL)
    {
        die("cannot read /proc/sys/kernel/random/uuid");
    }
    char* newline = strchr(uuid, '\n');
    if (newline != NULL)
    {
        *newline = 0;
    }
    format_text(remote_out, sizeof(remote_out), "build/perf-runs/%s.%s", action, uuid);
    free(uuid);
    if (!command_exists("tailscale"))
    {
        die("--9700x needs tailscale on PATH");
    }
    const char* timeout = getenv("BUSTER_PERF_TIMEOUT");
    if (timeout == NULL)
    {
        timeout = "";
    }
    const char* owner = getenv("EXCLUSIVE_OWNER");
    char owner_default[512];
    if (owner == NULL || owner[0] == 0)
    {
        const char* user = getenv("USER");
        format_text(owner_default, sizeof(owner_default), "%s-dev", user != NULL && user[0] != 0 ? user : "developer");
        owner = owner_default;
    }
    const char* title = getenv("EXCLUSIVE_TITLE");
    char title_default[256];
    if (title == NULL || title[0] == 0)
    {
        format_text(title_default, sizeof(title_default), "Buster %s", action);
        title = title_default;
    }
    const char* link = getenv("EXCLUSIVE_LINK");
    if (link == NULL || link[0] == 0)
    {
        link = "https://github.com/buster14a/buster";
    }
    fprintf(stderr, "benchpress: %s/%s\n", remote, remote_out);
    Text change_directory = { 0 };
    text_append(&change_directory, "cd -- ");
    text_append_word(&change_directory, remote);
    Text command = { 0 };
    text_append_spaced_word(&command, "mkdir");
    text_append_spaced_word(&command, "-p");
    text_append_spaced_word(&command, "build/performance");
    text_append(&command, "&& ");
    text_append_spaced_word(&command, "cc");
    text_append_spaced_word(&command, "-std=c17");
    text_append_spaced_word(&command, "-O2");
    text_append_spaced_word(&command, "-Wall");
    text_append_spaced_word(&command, "-Wextra");
    text_append_spaced_word(&command, "-Werror");
    text_append_spaced_word(&command, "-fno-strict-aliasing");
    text_append_spaced_word(&command, "src/buster/tools/dev/performance/dev.c");
    text_append_spaced_word(&command, "-o");
    text_append_spaced_word(&command, "build/performance/dev");
    text_append(&command, "&& ");
    text_append_spaced_word(&command, "env");
    const char* entries[] = {
        "BUSTER_PERF_BENCHPRESS=1",
        NULL,
        NULL,
        NULL,
        NULL,
        "build/performance/dev",
        "--out",
        remote_out,
        action,
    };
    char timeout_entry[PATH_MAX];
    char owner_entry[1024];
    char title_entry[1024];
    char link_entry[PATH_MAX];
    format_text(timeout_entry, sizeof(timeout_entry), "BUSTER_PERF_TIMEOUT=%s", timeout);
    format_text(owner_entry, sizeof(owner_entry), "EXCLUSIVE_OWNER=%s", owner);
    format_text(title_entry, sizeof(title_entry), "EXCLUSIVE_TITLE=%s", title);
    format_text(link_entry, sizeof(link_entry), "EXCLUSIVE_LINK=%s", link);
    entries[1] = timeout_entry;
    entries[2] = owner_entry;
    entries[3] = title_entry;
    entries[4] = link_entry;
    for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i += 1)
    {
        text_append_spaced_word(&command, entries[i]);
    }
    for (int i = start; i < argc; i += 1)
    {
        text_append_spaced_word(&command, argv[i]);
    }
    Text transport_argument = { 0 };
    text_append_n(&transport_argument, change_directory.data, change_directory.length);
    text_append(&transport_argument, " && ");
    text_append_n(&transport_argument, command.data, command.length);
    StringList transport = { 0 };
    list_add(&transport, "tailscale");
    list_add(&transport, "ssh");
    list_add(&transport, "david@benchpress");
    list_add(&transport, transport_argument.data);
    int status = run_inherit(transport.items);
    list_free(&transport);
    Text archive = { 0 };
    text_append(&archive, "tar -C ");
    text_append_word(&archive, remote_out);
    text_append(&archive, " -cf - .");
    Text archive_argument = { 0 };
    text_append_n(&archive_argument, change_directory.data, change_directory.length);
    text_append(&archive_argument, " && ");
    text_append_n(&archive_argument, archive.data, archive.length);
    StringList producer = { 0 };
    list_add(&producer, "tailscale");
    list_add(&producer, "ssh");
    list_add(&producer, "david@benchpress");
    list_add(&producer, archive_argument.data);
    StringList consumer = { 0 };
    list_add(&consumer, "tar");
    list_add(&consumer, "-C");
    list_add(&consumer, out_dir);
    list_add(&consumer, "-xf");
    list_add(&consumer, "-");
    int pipeline_status = run_pipeline(producer.items, consumer.items);
    list_free(&producer);
    list_free(&consumer);
    text_free(&archive);
    text_free(&archive_argument);
    text_free(&command);
    text_free(&change_directory);
    text_free(&transport_argument);
    if (pipeline_status != 0 && status == 0)
    {
        die("could not retrieve results from %s/%s", remote, remote_out);
    }
    return status;
}

static void configure_benchpress(void)
{
    const char* configured = getenv("BUSTER_PERF_BENCHPRESS");
    benchpress = configured != NULL && strcmp(configured, "1") == 0;
    struct utsname name;
    if (uname(&name) == 0 && strcmp(name.nodename, "benchpress") == 0)
    {
        benchpress = true;
    }
    if (benchpress)
    {
        if (getenv("EXCLUSIVE_OWNER") == NULL || getenv("EXCLUSIVE_OWNER")[0] == 0)
        {
            const char* user = getenv("USER");
            char value[512];
            format_text(value, sizeof(value), "%s-dev", user != NULL && user[0] != 0 ? user : "developer");
            (void)setenv("EXCLUSIVE_OWNER", value, 1);
        }
        if (getenv("EXCLUSIVE_TITLE") == NULL || getenv("EXCLUSIVE_TITLE")[0] == 0)
        {
            char value[256];
            format_text(value, sizeof(value), "Buster %s", action_name);
            (void)setenv("EXCLUSIVE_TITLE", value, 1);
        }
        if (getenv("EXCLUSIVE_LINK") == NULL || getenv("EXCLUSIVE_LINK")[0] == 0)
        {
            (void)setenv("EXCLUSIVE_LINK", "https://github.com/buster14a/buster", 1);
        }
        if (getenv("BUSTER_HOST_ARCH") == NULL || getenv("BUSTER_HOST_ARCH")[0] == 0)
        {
            (void)setenv("BUSTER_HOST_ARCH", "znver5", 1);
        }
    }
}

int main(int argc, char** argv)
{
    if (!resolve_root())
    {
        die("cannot find the source tree; run from the checkout or set BUSTER_SOURCE_ROOT");
    }
    if (chdir(root) != 0)
    {
        die("cannot enter %s", root);
    }
    const char* remote = NULL;
    const char* requested_out = NULL;
    int index = 1;
    bool parsing = true;
    while (index < argc && parsing)
    {
        if (strcmp(argv[index], "--9700x") == 0 || strcmp(argv[index], "--out") == 0)
        {
            if (index + 1 >= argc || argv[index + 1][0] == 0)
            {
                die("%s needs a value", argv[index]);
            }
            if (strcmp(argv[index], "--9700x") == 0)
            {
                remote = argv[index + 1];
            }
            else
            {
                requested_out = argv[index + 1];
            }
            index += 2;
        }
        else if (strcmp(argv[index], "-h") == 0 || strcmp(argv[index], "--help") == 0)
        {
            usage(stdout);
            exit(0);
        }
        else
        {
            parsing = false;
        }
    }
    action_name = index < argc ? argv[index] : "";
    if (strcmp(action_name, "build") != 0 && strcmp(action_name, "asm") != 0)
    {
        usage(stderr);
        exit(2);
    }
    index += 1;
    if (index < argc && strcmp(argv[index], "--help") == 0 && strcmp(action_name, "asm") != 0)
    {
        usage(stdout);
        exit(0);
    }
    make_result_directory(requested_out);
    int result = 0;
    if (remote != NULL)
    {
        result = execute_remote(remote, action_name, argc, argv, index);
    }
    else
    {
        configure_benchpress();
        write_context(argc, argv);
        if (strcmp(action_name, "build") == 0)
        {
            result = run_build_action(argc, argv, index);
        }
        else
        {
            result = run_asm_action(argc, argv, index);
        }
    }
    return result;
}
