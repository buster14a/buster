// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fixed fatal sanitizer policy, detector canaries, host diagnostics and report audit for hosted CI.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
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
#include <sys/wait.h>
#include <sys/utsname.h>
#include <unistd.h>

typedef struct ReportList ReportList;
struct ReportList
{
    char** items;
    size_t count;
    size_t capacity;
};

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("sanitizers: path or command too long\n", stderr);
        exit(1);
    }
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_command(char** arguments, int stdout_mode, int stderr_mode)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDOUT_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
        if (ok && stderr_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDERR_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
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
    return run_command(arguments, -1, -1);
}

static char* capture_command(char** arguments, int stderr_mode, int* status_out, size_t* length_out)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        if (child_ok && stderr_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            child_ok = fd >= 0 && dup2(fd, STDERR_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
        close(descriptors[1]);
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

static char* capture_text(char** arguments, int stderr_mode, int* status_out)
{
    size_t length = 0;
    char* data = capture_command(arguments, stderr_mode, status_out, &length);
    if (data != NULL)
    {
        while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
        {
            data[--length] = 0;
        }
    }
    return data;
}

static char* trim_dup(const char* data, size_t length)
{
    while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
    {
        length -= 1;
    }
    char* result = malloc(length + 1);
    if (result != NULL)
    {
        memcpy(result, data, length);
        result[length] = 0;
    }
    return result;
}

static char* read_file_with_length(const char* path, size_t* length_out)
{
    int descriptor = open(path, O_RDONLY);
    size_t capacity = 4096;
    size_t length = 0;
    char* data = descriptor >= 0 ? malloc(capacity) : NULL;
    bool ok = data != NULL;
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
            ssize_t got = read(descriptor, data + length, capacity - length - 1);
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
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    if (!ok)
    {
        free(data);
        data = NULL;
        length = 0;
    }
    else
    {
        data[length] = 0;
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static char* read_file_text(const char* path, bool* ok)
{
    char* data = read_file_with_length(path, NULL);
    if (ok != NULL)
    {
        *ok = data != NULL;
    }
    return data;
}

static bool path_is_directory(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool make_directories(const char* path)
{
    char buffer[PATH_MAX];
    bool ok = strlen(path) < sizeof(buffer);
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
        ok = ok && path_is_directory(buffer);
    }
    return ok;
}

static char* find_on_path(const char* name)
{
    const char* path = getenv("PATH");
    path = path != NULL ? path : "/usr/bin:/bin";
    char* copy = strdup(path);
    char* found = NULL;
    char* save = NULL;
    for (char* directory = copy != NULL ? strtok_r(copy, ":", &save) : NULL;
         found == NULL && directory != NULL; directory = strtok_r(NULL, ":", &save))
    {
        char candidate[PATH_MAX];
        int length = snprintf(candidate, sizeof(candidate), "%s/%s", directory, name);
        if (length > 0 && (size_t)length < sizeof(candidate) && access(candidate, X_OK) == 0)
        {
            found = strdup(candidate);
        }
    }
    free(copy);
    return found;
}

static bool set_export(const char* name, const char* value)
{
    return setenv(name, value, 1) == 0;
}

static int sanitizer_options(const char* reports)
{
    bool valid = reports[0] == '/' && strchr(reports, '\n') == NULL && strchr(reports, ':') == NULL;
    int status = 0;
    if (!valid)
    {
        fputs("sanitizers: report path must be absolute, without newlines or colons\n", stderr);
        status = 1;
    }
    else if (!make_directories(reports))
    {
        status = 1;
    }
    else
    {
        char* symbolizer = find_on_path("llvm-symbolizer");
        if (symbolizer == NULL)
        {
            status = 1;
        }
        else
        {
            char log_path[PATH_MAX];
            format_text(log_path, sizeof(log_path), "%s/report", reports);
            char value[PATH_MAX * 2];
            bool ok = set_export("ASAN_SYMBOLIZER_PATH", symbolizer) && set_export("MSAN_SYMBOLIZER_PATH", symbolizer);
            format_text(value, sizeof(value),
                        "halt_on_error=1:abort_on_error=0:exitcode=86:detect_leaks=1:detect_stack_use_after_return=1:"
                        "strict_string_checks=1:check_initialization_order=1:symbolize=1:log_path=%s",
                        log_path);
            ok = ok && set_export("ASAN_OPTIONS", value);
            format_text(value, sizeof(value), "exitcode=86:print_suppressions=1:log_path=%s", log_path);
            ok = ok && set_export("LSAN_OPTIONS", value);
            format_text(value, sizeof(value),
                        "halt_on_error=1:exitcode=86:print_stacktrace=1:symbolize=1:external_symbolizer_path=%s:log_path=%s",
                        symbolizer, log_path);
            ok = ok && set_export("UBSAN_OPTIONS", value);
            format_text(value, sizeof(value),
                        "halt_on_error=1:exitcode=86:second_deadlock_stack=1:external_symbolizer_path=%s:log_path=%s",
                        symbolizer, log_path);
            ok = ok && set_export("TSAN_OPTIONS", value);
            format_text(value, sizeof(value),
                        "halt_on_error=1:exitcode=86:symbolize=1:external_symbolizer_path=%s:log_path=%s",
                        symbolizer, log_path);
            ok = ok && set_export("MSAN_OPTIONS", value);
            status = ok ? 0 : 1;
            free(symbolizer);
        }
    }
    return status;
}

static bool append_environment(const char* path, const char* line)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL && fputs(line, file) >= 0 && fputc('\n', file) != EOF;
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool directory_contains_text(const char* directory, const char* text)
{
    DIR* handle = opendir(directory);
    bool found = false;
    if (handle != NULL)
    {
        struct dirent* entry = readdir(handle);
        while (!found && entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[PATH_MAX];
                format_text(path, sizeof(path), "%s/%s", directory, entry->d_name);
                struct stat info;
                if (lstat(path, &info) == 0)
                {
                    if (S_ISDIR(info.st_mode))
                    {
                        found = directory_contains_text(path, text);
                    }
                    else if (S_ISREG(info.st_mode))
                    {
                        bool read_ok = false;
                        char* data = read_file_text(path, &read_ok);
                        found = data != NULL && strstr(data, text) != NULL;
                        free(data);
                    }
                }
            }
            if (!found)
            {
                entry = readdir(handle);
            }
        }
        closedir(handle);
    }
    return found;
}

static bool list_push(ReportList* list, const char* item)
{
    bool ok = list->count < list->capacity;
    if (!ok)
    {
        size_t capacity = list->capacity == 0 ? 16 : list->capacity * 2;
        char** grown = realloc(list->items, capacity * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            list->items = grown;
            list->capacity = capacity;
        }
    }
    if (ok)
    {
        char* copy = strdup(item);
        ok = copy != NULL;
        if (ok)
        {
            list->items[list->count++] = copy;
        }
    }
    return ok;
}

static int compare_paths(const void* left, const void* right)
{
    const char* a = *(const char* const*)left;
    const char* b = *(const char* const*)right;
    return strcmp(a, b);
}

static bool scan_reports(const char* directory, ReportList* list)
{
    DIR* handle = opendir(directory);
    bool ok = handle != NULL;
    if (handle != NULL)
    {
        struct dirent* entry = readdir(handle);
        while (ok && entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[PATH_MAX];
                format_text(path, sizeof(path), "%s/%s", directory, entry->d_name);
                struct stat info;
                ok = lstat(path, &info) == 0;
                if (ok && S_ISDIR(info.st_mode))
                {
                    ok = scan_reports(path, list);
                }
                else if (ok && S_ISREG(info.st_mode) && info.st_size > 0)
                {
                    ok = list_push(list, path);
                }
            }
            entry = readdir(handle);
        }
        closedir(handle);
    }
    return ok;
}

static void free_reports(ReportList* list)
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

static void print_directory_files(const char* directory)
{
    DIR* handle = opendir(directory);
    if (handle != NULL)
    {
        struct dirent* entry = readdir(handle);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[PATH_MAX];
                format_text(path, sizeof(path), "%s/%s", directory, entry->d_name);
                struct stat info;
                if (lstat(path, &info) == 0)
                {
                    if (S_ISDIR(info.st_mode))
                    {
                        print_directory_files(path);
                    }
                    else if (S_ISREG(info.st_mode))
                    {
                        size_t length = 0;
                        char* data = read_file_with_length(path, &length);
                        if (data != NULL)
                        {
                            (void)fwrite(data, 1, length, stdout);
                            free(data);
                        }
                    }
                }
            }
            entry = readdir(handle);
        }
        closedir(handle);
    }
}

static void host_report(void)
{
    struct utsname system_info;
    if (uname(&system_info) == 0)
    {
        printf("kernel: %s\n", system_info.release);
    }
    else
    {
        puts("kernel: unavailable");
    }
    bool ok = false;
    char* cpu_data = read_file_with_length("/proc/cpuinfo", NULL);
    char* cpu_model = NULL;
    char* cpu_flags = NULL;
    if (cpu_data != NULL)
    {
        char* save = NULL;
        for (char* line = strtok_r(cpu_data, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            if (cpu_model == NULL && strncmp(line, "model name", 10) == 0)
            {
                char* colon = strchr(line, ':');
                if (colon != NULL)
                {
                    colon += 1;
                    while (*colon == ' ' || *colon == '\t')
                    {
                        colon += 1;
                    }
                    cpu_model = strdup(colon);
                }
            }
            else if (cpu_flags == NULL && strncmp(line, "flags", 5) == 0)
            {
                char* colon = strchr(line, ':');
                if (colon != NULL)
                {
                    colon += 1;
                    while (*colon == ' ' || *colon == '\t')
                    {
                        colon += 1;
                    }
                    cpu_flags = strdup(colon);
                }
            }
        }
    }
    printf("cpu model: %s\n", cpu_model != NULL && cpu_model[0] != 0 ? cpu_model : "unavailable");
    printf("cpu flags: %s\n", cpu_flags != NULL && cpu_flags[0] != 0 ? cpu_flags : "unavailable");
    free(cpu_data);
    free(cpu_model);
    free(cpu_flags);
    int status = 1;
    char* nproc = capture_text((char*[]) { "nproc", NULL }, -2, &status);
    printf("cpus: %s\n", status == 0 && nproc != NULL && nproc[0] != 0 ? nproc : "unavailable");
    free(nproc);
    char* value = read_file_text("/sys/devices/system/cpu/cpu0/topology/thread_siblings_list", &ok);
    char* trimmed = value != NULL ? trim_dup(value, strlen(value)) : NULL;
    printf("cpu 0's core's threads: %s\n", trimmed != NULL && trimmed[0] != 0 ? trimmed : "unavailable");
    free(value);
    free(trimmed);
    value = read_file_text("/proc/meminfo", &ok);
    char* memory_line = NULL;
    if (value != NULL)
    {
        char* save = NULL;
        for (char* line = strtok_r(value, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            if (strncmp(line, "MemTotal:", 9) == 0)
            {
                char* colon = line + 9;
                while (*colon == ' ' || *colon == '\t')
                {
                    colon += 1;
                }
                memory_line = strdup(colon);
                break;
            }
        }
    }
    printf("memory: %s\n", memory_line != NULL && memory_line[0] != 0 ? memory_line : "unavailable");
    free(value);
    free(memory_line);
    value = read_file_text("/sys/kernel/mm/transparent_hugepage/enabled", &ok);
    trimmed = value != NULL ? trim_dup(value, strlen(value)) : NULL;
    printf("transparent huge pages: %s\n", trimmed != NULL && trimmed[0] != 0 ? trimmed : "unavailable");
    free(value);
    free(trimmed);
    const char* field_names[] = { "Seccomp", "Seccomp_filters", "NoNewPrivs" };
    for (size_t i = 0; i < 3; i += 1)
    {
        bool read_ok = false;
        char* status_data = read_file_text("/proc/self/status", &read_ok);
        char* found = NULL;
        if (status_data != NULL)
        {
            size_t name_len = strlen(field_names[i]);
            char* at = status_data;
            while (*at != 0)
            {
                char* newline = strchr(at, '\n');
                if (newline != NULL)
                {
                    *newline = 0;
                }
                if (strncmp(at, field_names[i], name_len) == 0 && at[name_len] == ':')
                {
                    char* colon = at + name_len + 1;
                    while (*colon == ' ' || *colon == '\t')
                    {
                        colon += 1;
                    }
                    found = strdup(colon);
                    break;
                }
                if (newline == NULL)
                {
                    break;
                }
                at = newline + 1;
            }
        }
        printf("%s: %s\n", field_names[i], found != NULL && found[0] != 0 ? found : "unavailable");
        free(status_data);
        free(found);
    }
    value = read_file_text("/proc/sys/kernel/yama/ptrace_scope", &ok);
    trimmed = value != NULL ? trim_dup(value, strlen(value)) : NULL;
    printf("kernel.yama.ptrace_scope: %s\n", trimmed != NULL && trimmed[0] != 0 ? trimmed : "unavailable");
    free(value);
    free(trimmed);
    char* container = capture_text((char*[]) { "systemd-detect-virt", "--container", NULL }, -2, NULL);
    printf("container (systemd-detect-virt): %s\n", container != NULL && container[0] != 0 ? container : "unavailable");
    free(container);
    char* machine = capture_text((char*[]) { "systemd-detect-virt", "--vm", NULL }, -2, NULL);
    printf("virtual machine (systemd-detect-virt): %s\n", machine != NULL && machine[0] != 0 ? machine : "unavailable");
    free(machine);
    char markers[512] = { 0 };
    const char* marker_paths[] = { "/.dockerenv", "/run/.containerenv" };
    for (size_t i = 0; i < 2; i += 1)
    {
        if (access(marker_paths[i], F_OK) == 0 && strlen(markers) + strlen(marker_paths[i]) + 2 < sizeof(markers))
        {
            strcat(markers, " ");
            strcat(markers, marker_paths[i]);
        }
    }
    printf("container markers:%s\n", markers[0] != 0 ? markers : " none");
    size_t environ_length = 0;
    char* environ = read_file_with_length("/proc/1/environ", &environ_length);
    char* found_container = NULL;
    if (environ != NULL)
    {
        for (size_t i = 0; i < environ_length; i += 1)
        {
            if (environ[i] == 0)
            {
                environ[i] = ' ';
            }
        }
        char* match = strstr(environ, "container=");
        if (match != NULL)
        {
            match += 10;
            size_t end = 0;
            while (match[end] != 0 && match[end] != ' ')
            {
                end += 1;
            }
            found_container = malloc(end + 1);
            if (found_container != NULL)
            {
                memcpy(found_container, match, end);
                found_container[end] = 0;
            }
        }
    }
    printf("pid 1 container variable: %s\n", found_container != NULL && found_container[0] != 0 ? found_container : "none or unreadable");
    free(environ);
    free(found_container);
}

static bool parse_nul_values(char* data, size_t length, char*** values, size_t* count_out)
{
    size_t count = 0;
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
            count += 1;
        }
        offset = end + 1;
    }
    char** list = calloc(count + 1, sizeof(char*));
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
    *values = list;
    *count_out = at;
    return ok;
}

static int run_configure(const char* reports)
{
    int result = 1;
    if (sanitizer_options(reports) == 0)
    {
        const char* environment = getenv("GITHUB_ENV");
        if (environment != NULL && environment[0] != 0)
        {
            char line[PATH_MAX + 256];
            format_text(line, sizeof(line), "BUSTER_SANITIZER_REPORTS=%s", reports);
            bool ok = append_environment(environment, line);
            const char* names[] = {
                "ASAN_SYMBOLIZER_PATH", "MSAN_SYMBOLIZER_PATH", "ASAN_OPTIONS", "LSAN_OPTIONS",
                "UBSAN_OPTIONS", "TSAN_OPTIONS", "MSAN_OPTIONS"
            };
            for (size_t i = 0; ok && i < sizeof(names) / sizeof(names[0]); i += 1)
            {
                const char* value = getenv(names[i]);
                format_text(line, sizeof(line), "%s=%s", names[i], value != NULL ? value : "");
                ok = append_environment(environment, line);
            }
            result = ok ? 0 : 1;
        }
    }
    return result;
}

static int run_audit(const char* reports);

// The audit's answer without its words, which hold `::error::` lines: 0 for no report, and 1 for any.
static int audit_quietly(const char* reports)
{
    (void)fflush(stdout);
    int raw = 0;
    const pid_t child = fork();
    if (child == 0)
    {
        const int nothing = open("/dev/null", O_WRONLY);
        const int status = nothing >= 0 && dup2(nothing, STDOUT_FILENO) >= 0 ? run_audit(reports) : 2;
        (void)fflush(stdout);
        _exit(status);
    }
    return child > 0 && waitpid(child, &raw, 0) == child ? status_code(raw) : 2;
}

static int run_probe(const char* directory)
{
    int result = 1;
    do
    {
    bool ok = make_directories(directory);
    if (!ok)
    {
        break;
    }
    char* flag_arguments[] = { "./build.sh", "print-sanitizer-flags", NULL };
    size_t flag_length = 0;
    int flag_status = 1;
    char* flag_data = capture_command(flag_arguments, -1, &flag_status, &flag_length);
    char** flags = NULL;
    size_t flag_count = 0;
    ok = flag_data != NULL && flag_status == 0 && parse_nul_values(flag_data, flag_length, &flags, &flag_count);
    free(flag_data);
    if (!ok || flag_count == 0)
    {
        fputs("sanitizers: probe requires BUSTER_SANITIZER\n", stderr);
        for (size_t i = 0; i < flag_count; i += 1)
        {
            free(flags[i]);
        }
        free(flags);
        break;
    }
    char probe_path[PATH_MAX];
    format_text(probe_path, sizeof(probe_path), "%s/probe", directory);
    char** compile = calloc(flag_count + 12, sizeof(char*));
    bool compiled = compile != NULL;
    if (compiled)
    {
        size_t count = 0;
        compile[count++] = "clang";
        compile[count++] = "-std=c17";
        compile[count++] = "-Wall";
        compile[count++] = "-Wextra";
        compile[count++] = "-Werror";
        compile[count++] = "-pthread";
        for (size_t i = 0; i < flag_count; i += 1)
        {
            compile[count++] = flags[i];
        }
        compile[count++] = "src/samples/tools/ci/sanitizers/probe.c";
        compile[count++] = "-o";
        compile[count++] = probe_path;
        compile[count] = NULL;
        int status = run_simple(compile);
        compiled = status == 0;
        if (!compiled)
        {
            result = status == 0 ? 1 : status;
        }
        free(compile);
    }
    for (size_t i = 0; i < flag_count; i += 1)
    {
        free(flags[i]);
    }
    free(flags);
    if (compiled)
    {
        char clean[PATH_MAX];
        format_text(clean, sizeof(clean), "%s/clean", directory);
        if (sanitizer_options(clean) != 0)
        {
            result = 1;
        }
        else
        {
            char* clean_arguments[] = { probe_path, "clean", NULL };
            int clean_status = run_simple(clean_arguments);
            if (clean_status != 0)
            {
                result = clean_status;
            }
            else if (audit_quietly(clean) != 0)
            {
                puts("::error::the report audit refuses a program that has no fault");
                result = 1;
            }
            else
            {
                const char* sanitizer = getenv("BUSTER_SANITIZER");
                const char* names[8];
                const char* expected[8];
                const char* diagnostics[8];
                size_t test_count = 0;
                if (sanitizer != NULL && strcmp(sanitizer, "address") == 0)
                {
                    const char* table[][3] = {
                        { "heap-overflow", "86", "AddressSanitizer: heap-buffer-overflow" },
                        { "use-after-free", "86", "AddressSanitizer: heap-use-after-free" },
                        { "use-after-return", "86", "AddressSanitizer: stack-use-after-return" },
                        { "use-after-scope", "86", "AddressSanitizer: stack-use-after-scope" },
                        { "leak", "86", "LeakSanitizer: detected memory leaks" },
                        { "undefined-shift", "86", "runtime error:" },
                        { "bounds", "86", "runtime error:" },
                        { "function-type", "86", "incorrect function type" }
                    };
                    test_count = 8;
                    for (size_t i = 0; i < test_count; i += 1)
                    {
                        names[i] = table[i][0];
                        expected[i] = table[i][1];
                        diagnostics[i] = table[i][2];
                    }
                }
                else if (sanitizer != NULL && strcmp(sanitizer, "undefined") == 0)
                {
                    const char* table[][3] = {
                        { "undefined-shift", "86", "runtime error:" },
                        { "bounds", "86", "runtime error:" },
                        { "function-type", "86", "incorrect function type" }
                    };
                    test_count = 3;
                    for (size_t i = 0; i < test_count; i += 1)
                    {
                        names[i] = table[i][0];
                        expected[i] = table[i][1];
                        diagnostics[i] = table[i][2];
                    }
                }
                else if (sanitizer != NULL && strcmp(sanitizer, "thread") == 0)
                {
                    names[0] = "race";
                    expected[0] = "86";
                    diagnostics[0] = "ThreadSanitizer: data race";
                    test_count = 1;
                }
                else if (sanitizer != NULL && strcmp(sanitizer, "memory") == 0)
                {
                    names[0] = "uninitialized";
                    expected[0] = "86";
                    diagnostics[0] = "MemorySanitizer: use-of-uninitialized-value";
                    test_count = 1;
                }
                else
                {
                    fputs("sanitizers: unknown probe mode\n", stderr);
                    test_count = 0;
                    result = 1;
                }
                if (test_count > 0)
                {
                    bool all_ok = true;
                    for (size_t i = 0; all_ok && i < test_count; i += 1)
                    {
                        char reports[PATH_MAX];
                        format_text(reports, sizeof(reports), "%s/%s", directory, names[i]);
                        all_ok = sanitizer_options(reports) == 0;
                        // What the program itself prints is no report, and the audit would refuse it as one.
                        char output[PATH_MAX];
                        format_text(output, sizeof(output), "%s/output-%s", directory, names[i]);
                        all_ok = all_ok && make_directories(output);
                        char stdout_path[PATH_MAX];
                        char stderr_path[PATH_MAX];
                        format_text(stdout_path, sizeof(stdout_path), "%s/stdout", output);
                        format_text(stderr_path, sizeof(stderr_path), "%s/stderr", output);
                        int stdout_fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                        int stderr_fd = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                        int probe_status = 1;
                        if (all_ok && stdout_fd >= 0 && stderr_fd >= 0)
                        {
                            pid_t child = fork();
                            if (child == 0)
                            {
                                (void)dup2(stdout_fd, STDOUT_FILENO);
                                (void)dup2(stderr_fd, STDERR_FILENO);
                                char* probe_arguments[] = { probe_path, (char*)names[i], NULL };
                                execvp(probe_arguments[0], probe_arguments);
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
                                probe_status = waited == child ? status_code(raw) : 1;
                            }
                        }
                        if (stdout_fd >= 0)
                        {
                            close(stdout_fd);
                        }
                        if (stderr_fd >= 0)
                        {
                            close(stderr_fd);
                        }
                        int expected_status = atoi(expected[i]);
                        if (probe_status != expected_status || !directory_contains_text(reports, diagnostics[i]))
                        {
                            printf("::error::%s probe: expected exit %s and %s; got exit %d\n",
                                   names[i], expected[i], diagnostics[i], probe_status);
                            print_directory_files(reports);
                            print_directory_files(output);
                            all_ok = false;
                        }
                        else if (!directory_contains_text(reports, "src/samples/tools/ci/sanitizers/probe.c:"))
                        {
                            all_ok = false;
                        }
                        else if (audit_quietly(reports) != 1)
                        {
                            printf("::error::the report audit doesn't refuse the report of %s\n", names[i]);
                            all_ok = false;
                        }
                        else
                        {
                            printf("Detected %s (exit %s, symbolized report, which the audit refuses)\n", names[i], expected[i]);
                        }
                    }
                    result = all_ok ? 0 : 1;
                }
            }
        }
    }
    } while (0);
    return result;
}

static int run_audit(const char* reports)
{
    int result = 1;
    bool ok = path_is_directory(reports);
    ReportList list = { 0 };
    if (ok)
    {
        ok = scan_reports(reports, &list);
    }
    if (ok)
    {
        qsort(list.items, list.count, sizeof(char*), compare_paths);
        char list_path[PATH_MAX];
        format_text(list_path, sizeof(list_path), "%s/../sanitizer-report-files.txt", reports);
        FILE* listing = fopen(list_path, "wb");
        bool listed = listing != NULL;
        for (size_t i = 0; listed && i < list.count; i += 1)
        {
            listed = fputs(list.items[i], listing) >= 0 && fputc('\n', listing) != EOF;
        }
        if (listing != NULL)
        {
            listed = fclose(listing) == 0 && listed;
        }
        if (!listed)
        {
            result = 1;
        }
        else if (list.count > 0)
        {
            puts("::error::Sanitizer diagnostics were emitted, including by child processes. See the uploaded reports.");
            for (size_t i = 0; i < list.count; i += 1)
            {
                printf("\n%s\n", list.items[i]);
                size_t length = 0;
                char* data = read_file_with_length(list.items[i], &length);
                if (data != NULL)
                {
                    (void)fwrite(data, 1, length, stdout);
                    free(data);
                }
            }
            result = 1;
        }
        else
        {
            puts("No sanitizer reports from the compiler, test runner or child processes.");
            result = 0;
        }
    }
    free_reports(&list);
    return result;
}

int main(int argc, char** argv)
{
    int result = 1;
    if (argc >= 2 && strcmp(argv[1], "host") == 0)
    {
        host_report();
        result = 0;
    }
    else if (argc >= 3 && strcmp(argv[1], "configure") == 0)
    {
        result = run_configure(argv[2]);
    }
    else if (argc >= 3 && strcmp(argv[1], "probe") == 0)
    {
        result = run_probe(argv[2]);
    }
    else if (argc >= 3 && strcmp(argv[1], "audit") == 0)
    {
        result = run_audit(argv[2]);
    }
    else
    {
        fputs("usage: sanitizers host | configure|probe|audit ABSOLUTE_DIRECTORY\n", stderr);
    }
    return result;
}
