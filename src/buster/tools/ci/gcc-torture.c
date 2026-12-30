// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The reusable harness for GCC's C torture execute slice (#5637): it scans the pinned gcc.c-torture/execute programs,
// honours their directives, runs both the original source and a patched copy through every named driver, and preserves
// both results side by side. The patch actions are the historical ones: write out implicit int, add libc prototypes,
// map libc builtins, map the tests' floating builtins to expressions, and drop options a driver refuses.
//
//   gcc-torture run --suite EXECUTE --output FILE --driver NAME=PATH... [--reference NAME=PATH...] [options]
//   gcc-torture verify FILE --suite EXECUTE [--driver NAME...] [--reference NAME...] [options]
//   gcc-torture --self-test
//
// `verify` refuses a result file that omits a program or driver, has an unknown, duplicate or contradictory row, or whose
// classes don't add up to the suite; `run` verifies its own output through it. `--self-test` proves both those refusals
// and the original-versus-patched patch path on a small temporary suite. The pinned fetch is fetch-pinned.c's
// gcc-torture command; this harness verifies the execute tree against gcc_torture_pin.h when asked with --require-pin.
//
// A TSV row is one program and one compiler:
//   program kind driver area options original patched class feature cause patch
// `original` and `patched` are pass, compile:refused, link:failed, run:exit:N, run:signal:N, run:timeout or
// excluded:FEATURE. `class` is pass, fails, refused, not-c17-or-gnu-only or reference-fails. Empty text is `-`.
// Layout: small utilities; processes; suite scanning; directives; patches; observations and verification; self-test; main.
#define _GNU_SOURCE
#include "gcc_torture_pin.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_GCC_TORTURE_TEXT_LIMIT (1u << 20)
#define BUSTER_GCC_TORTURE_DIAG_LIMIT 2048u
#define BUSTER_GCC_TORTURE_PATCH_LIMIT 48u
#define BUSTER_GCC_TORTURE_WORK_LIMIT 32u
#define BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT 8
#define BUSTER_GCC_TORTURE_COMPILE_TIMEOUT 30
#define BUSTER_GCC_TORTURE_HEADER "program\tkind\tdriver\tarea\toptions\texpect\toriginal\tpatched\tclass\tfeature\tcause\tpatch\n"

static void fatalf(const char* format, ...) __attribute__((noreturn, format(printf, 1, 2)));
static void fatalf(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("gcc-torture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

static void* xmalloc(size_t size)
{
    void* memory = malloc(size != 0 ? size : 1);
    if (memory == NULL)
    {
        fputs("gcc-torture: out of memory\n", stderr);
        exit(2);
    }
    return memory;
}

static void* xrealloc(void* memory, size_t size)
{
    void* grown = realloc(memory, size != 0 ? size : 1);
    if (grown == NULL)
    {
        fputs("gcc-torture: out of memory\n", stderr);
        exit(2);
    }
    return grown;
}

static char* xstrdup(const char* text)
{
    char* copy = strdup(text != NULL ? text : "");
    if (copy == NULL)
    {
        fputs("gcc-torture: out of memory\n", stderr);
        exit(2);
    }
    return copy;
}

static char* format_alloc(const char* format, ...) __attribute__((format(printf, 1, 2)));
static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fputs("gcc-torture: out of memory\n", stderr);
        exit(2);
    }
    return text;
}

typedef struct StringList StringList;
struct StringList
{
    char** items;
    size_t count;
    size_t capacity;
};

static void string_list_add(StringList* list, const char* text)
{
    if (list->count == list->capacity)
    {
        const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 16;
        list->items = xrealloc(list->items, capacity * sizeof(char*));
        list->capacity = capacity;
    }
    list->items[list->count] = xstrdup(text);
    list->count += 1;
}

static void string_list_add_take(StringList* list, char* text)
{
    if (list->count == list->capacity)
    {
        const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 16;
        list->items = xrealloc(list->items, capacity * sizeof(char*));
        list->capacity = capacity;
    }
    list->items[list->count] = text;
    list->count += 1;
}

static void string_list_clear(StringList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i]);
    }
    free(list->items);
    *list = (StringList){ 0 };
}

static bool string_list_contains(const StringList* list, const char* text)
{
    bool found = false;
    for (size_t i = 0; i < list->count && !found; i += 1)
    {
        found = strcmp(list->items[i], text) == 0;
    }
    return found;
}

static void string_list_remove(StringList* list, const char* text)
{
    bool removed = false;
    size_t at = 0;
    for (size_t i = 0; i < list->count; i += 1)
    {
        if (!removed && strcmp(list->items[i], text) == 0)
        {
            free(list->items[i]);
            removed = true;
        }
        else
        {
            list->items[at] = list->items[i];
            at += 1;
        }
    }
    list->count = at;
}

static void string_list_copy(StringList* destination, const StringList* source)
{
    for (size_t i = 0; i < source->count; i += 1)
    {
        string_list_add(destination, source->items[i]);
    }
}

static char* string_list_join(const StringList* list, const char* separator)
{
    size_t size = 1;
    for (size_t i = 0; i < list->count; i += 1)
    {
        size += strlen(list->items[i]) + (i != 0 ? strlen(separator) : 0);
    }
    char* text = xmalloc(size);
    text[0] = 0;
    for (size_t i = 0; i < list->count; i += 1)
    {
        if (i != 0)
        {
            strcat(text, separator);
        }
        strcat(text, list->items[i]);
    }
    return text;
}

static bool string_lists_equal(const StringList* left, const StringList* right)
{
    bool equal = left->count == right->count;
    for (size_t i = 0; equal && i < left->count; i += 1)
    {
        equal = strcmp(left->items[i], right->items[i]) == 0;
    }
    return equal;
}

typedef struct Buffer Buffer;
struct Buffer
{
    char* data;
    size_t length;
    size_t capacity;
};

static void buffer_reserve(Buffer* buffer, size_t extra)
{
    if (extra > SIZE_MAX - buffer->length - 1)
    {
        fatalf("text too large");
    }
    const size_t needed = buffer->length + extra + 1;
    if (needed > buffer->capacity)
    {
        size_t capacity = buffer->capacity != 0 ? buffer->capacity : 256;
        while (capacity < needed)
        {
            capacity = capacity > SIZE_MAX / 2 ? needed : capacity * 2;
        }
        buffer->data = xrealloc(buffer->data, capacity);
        buffer->capacity = capacity;
    }
    if (buffer->data == NULL)
    {
        buffer->data = xmalloc(1);
        buffer->data[0] = 0;
        buffer->capacity = 1;
    }
}

static void buffer_append(Buffer* buffer, const char* bytes, size_t length)
{
    buffer_reserve(buffer, length);
    if (length != 0)
    {
        memcpy(buffer->data + buffer->length, bytes, length);
        buffer->length += length;
    }
    buffer->data[buffer->length] = 0;
}

static void buffer_append_text(Buffer* buffer, const char* text)
{
    buffer_append(buffer, text, strlen(text));
}

static void buffer_append_format(Buffer* buffer, const char* format, ...) __attribute__((format(printf, 2, 3)));
static void buffer_append_format(Buffer* buffer, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fputs("gcc-torture: out of memory\n", stderr);
        exit(2);
    }
    buffer_append(buffer, text, (size_t)length);
    free(text);
}

static void buffer_clear(Buffer* buffer)
{
    free(buffer->data);
    *buffer = (Buffer){ 0 };
}

static char* read_text(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* text = NULL;
    if (file != NULL)
    {
        Buffer buffer = { 0 };
        unsigned char block[65536];
        size_t got = 0;
        while ((got = fread(block, 1, sizeof(block), file)) != 0)
        {
            buffer_append(&buffer, (const char*)block, got);
            if (buffer.length > BUSTER_GCC_TORTURE_TEXT_LIMIT * 4)
            {
                break;
            }
        }
        if (ferror(file) == 0 && feof(file) != 0)
        {
            if (buffer.data == NULL)
            {
                buffer_reserve(&buffer, 0);
            }
            text = buffer.data;
            if (length_out != NULL)
            {
                *length_out = buffer.length;
            }
        }
        else
        {
            free(buffer.data);
        }
        fclose(file);
    }
    return text;
}

static bool write_text(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL && (length == 0 || fwrite(data, 1, length, file) == length);
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool make_directory(const char* path)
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

static bool remove_path(const char* path)
{
    char* arguments[] = { "rm", "-rf", "--", (char*)path, NULL };
    pid_t child = fork();
    bool ok = false;
    if (child == 0)
    {
        execvp(arguments[0], arguments);
        _exit(127);
    }
    else if (child > 0)
    {
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR);
        ok = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    return ok;
}

static uint64_t monotonic_ms(void)
{
    struct timespec now = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

typedef struct ProcessResult ProcessResult;
struct ProcessResult
{
    bool launched;
    bool timed_out;
    bool harness_error;
    char harness_detail[192];
    int exit_code;
    int signal;
    char* output;
};

static bool command_available(const char* command)
{
    bool found = false;
    if (strchr(command, '/') != NULL)
    {
        found = access(command, X_OK) == 0;
    }
    else
    {
        const char* path = getenv("PATH");
        const char* cursor = path != NULL ? path : "";
        while (!found)
        {
            const char* colon = strchr(cursor, ':');
            const size_t length = colon != NULL ? (size_t)(colon - cursor) : strlen(cursor);
            char candidate[PATH_MAX];
            const int written = length != 0 ? snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)length, cursor, command)
                                            : snprintf(candidate, sizeof(candidate), "%s", command);
            found = written > 0 && (size_t)written < sizeof(candidate) && access(candidate, X_OK) == 0;
            if (colon == NULL)
            {
                break;
            }
            cursor = colon + 1;
        }
    }
    return found;
}

static void process_close_fd(int* descriptor)
{
    if (*descriptor >= 0)
    {
        close(*descriptor);
        *descriptor = -1;
    }
}

static void process_append_output(Buffer* buffer, const char* bytes, size_t length)
{
    if (buffer->length < BUSTER_GCC_TORTURE_TEXT_LIMIT)
    {
        const size_t room = BUSTER_GCC_TORTURE_TEXT_LIMIT - buffer->length;
        buffer_append(buffer, bytes, length < room ? length : room);
    }
}

static void process_set_harness_error(ProcessResult* result, const char* detail)
{
    result->harness_error = true;
    snprintf(result->harness_detail, sizeof(result->harness_detail), "%s", detail);
}

static void process_kill_group(pid_t child)
{
    (void)kill(-child, SIGKILL);
    (void)kill(child, SIGKILL);
}

static void process_reap_blocking(pid_t child, int* status, bool* harness_error)
{
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, status, 0);
    }
    while (waited < 0 && errno == EINTR);
    if (waited != child)
    {
        *harness_error = true;
        *status = 0;
    }
}

typedef struct ProcessExecFailure ProcessExecFailure;
struct ProcessExecFailure
{
    int stage;
    int error;
};

// Runs ARGV with CWD, a single timeout for the complete invocation (including draining captured output), and bounded
// output capture. A failed launch (including chdir or exec), failed wait, pipe failure or a descendant holding the
// capture pipe after the child exits is a harness error, never a successful exit or an ordinary compiler diagnostic.
static ProcessResult run_process(char* const argv[], const char* cwd, int timeout_ms, bool capture, long long stack_min)
{
    ProcessResult result = { .exit_code = -1 };
    int descriptors[2] = { -1, -1 };
    int exec_pipe[2] = { -1, -1 };
    bool exec_ok = pipe(exec_pipe) == 0;
    if (exec_ok)
    {
        exec_ok = fcntl(exec_pipe[1], F_SETFD, FD_CLOEXEC) == 0;
    }
    bool pipe_ok = !capture || pipe(descriptors) == 0;
    bool available = command_available(argv[0]);
    pid_t child = exec_ok && pipe_ok && available ? fork() : -1;
    if (!exec_ok)
    {
        process_set_harness_error(&result, "can't create the compiler launch-status pipe");
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
        if (pipe_ok)
        {
            process_close_fd(&descriptors[0]);
            process_close_fd(&descriptors[1]);
        }
    }
    else if (!pipe_ok)
    {
        process_set_harness_error(&result, "can't create the output pipe");
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
    }
    else if (!available)
    {
        char detail[192];
        snprintf(detail, sizeof(detail), "compiler command is not executable: %s", argv[0]);
        process_set_harness_error(&result, detail);
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
        process_close_fd(&descriptors[0]);
        process_close_fd(&descriptors[1]);
    }
    else if (child == 0)
    {
        close(exec_pipe[0]);
        (void)setpgid(0, 0);
        int input = open("/dev/null", O_RDONLY);
        if (input >= 0)
        {
            (void)dup2(input, STDIN_FILENO);
            if (input != STDIN_FILENO)
            {
                close(input);
            }
        }
        if (capture)
        {
            (void)dup2(descriptors[1], STDOUT_FILENO);
            (void)dup2(descriptors[1], STDERR_FILENO);
            close(descriptors[0]);
            close(descriptors[1]);
        }
        else
        {
            int null = open("/dev/null", O_WRONLY);
            if (null >= 0)
            {
                (void)dup2(null, STDOUT_FILENO);
                (void)dup2(null, STDERR_FILENO);
                if (null != STDOUT_FILENO && null != STDERR_FILENO)
                {
                    close(null);
                }
            }
        }
        struct rlimit core = { 0, 0 };
        (void)setrlimit(RLIMIT_CORE, &core);
        struct rlimit size = { UINT64_C(64) << 20, UINT64_C(64) << 20 };
        (void)setrlimit(RLIMIT_FSIZE, &size);
        if (stack_min > 0)
        {
            struct rlimit stack = { 0, 0 };
            if (getrlimit(RLIMIT_STACK, &stack) == 0)
            {
                const rlim_t wanted = (rlim_t)stack_min;
                const rlim_t maximum = stack.rlim_max == RLIM_INFINITY || stack.rlim_max > wanted ? wanted : stack.rlim_max;
                if (stack.rlim_cur != RLIM_INFINITY && stack.rlim_cur < maximum)
                {
                    stack.rlim_cur = maximum;
                    (void)setrlimit(RLIMIT_STACK, &stack);
                }
            }
        }
        if (cwd != NULL && chdir(cwd) != 0)
        {
            ProcessExecFailure failure = { .stage = 0, .error = errno };
            (void)write(exec_pipe[1], &failure, sizeof(failure));
            _exit(126);
        }
        execvp(argv[0], argv);
        ProcessExecFailure failure = { .stage = 1, .error = errno };
        (void)write(exec_pipe[1], &failure, sizeof(failure));
        _exit(127);
    }
    else if (child < 0)
    {
        process_set_harness_error(&result, "can't start the compiler process");
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
        process_close_fd(&descriptors[0]);
        process_close_fd(&descriptors[1]);
    }
    else
    {
        close(exec_pipe[1]);
        result.launched = true;
        if (capture)
        {
            close(descriptors[1]);
        }
        int read_fd = capture ? descriptors[0] : -1;
        Buffer output = { 0 };
        const uint64_t deadline = monotonic_ms() + (uint64_t)timeout_ms;
        int status = 0;
        bool reaped = false;
        bool wait_failed = false;
        bool finished = false;
        while (!finished)
        {
            const uint64_t now = monotonic_ms();
            if (now >= deadline)
            {
                if (!reaped)
                {
                    process_kill_group(child);
                    process_reap_blocking(child, &status, &wait_failed);
                    reaped = true;
                    result.timed_out = true;
                    process_close_fd(&read_fd);
                }
                else if (read_fd >= 0)
                {
                    process_kill_group(child);
                    process_close_fd(&read_fd);
                    process_set_harness_error(&result, "captured output pipe was held open after the compiler exited");
                }
                finished = true;
            }
            else
            {
                bool io_failed = false;
                if (read_fd >= 0)
                {
                    struct pollfd polled = { .fd = read_fd, .events = POLLIN | POLLHUP };
                    uint64_t remaining = deadline - now;
                    const int slice = remaining > 5 ? 5 : (int)remaining + 1;
                    const int ready = poll(&polled, 1, slice);
                    if (ready < 0 && errno != EINTR)
                    {
                        process_set_harness_error(&result, "polling compiler output failed");
                        io_failed = true;
                    }
                    else if (ready > 0 && (polled.revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                    {
                        char block[4096];
                        const ssize_t got = read(read_fd, block, sizeof(block));
                        if (got > 0)
                        {
                            process_append_output(&output, block, (size_t)got);
                        }
                        else if (got == 0)
                        {
                            process_close_fd(&read_fd);
                        }
                        else if (errno != EINTR)
                        {
                            process_set_harness_error(&result, "reading compiler output failed");
                            io_failed = true;
                        }
                    }
                }
                if (io_failed)
                {
                    process_close_fd(&read_fd);
                    if (!reaped)
                    {
                        process_kill_group(child);
                        process_reap_blocking(child, &status, &wait_failed);
                        reaped = true;
                    }
                    finished = true;
                }
                if (!finished && !reaped)
                {
                    const pid_t waited = waitpid(child, &status, WNOHANG);
                    if (waited == child)
                    {
                        reaped = true;
                    }
                    else if (waited < 0 && errno != EINTR)
                    {
                        process_set_harness_error(&result, "waiting for the compiler failed");
                        status = 0;
                        wait_failed = true;
                        reaped = true;
                    }
                }
                if (!finished && reaped && read_fd < 0)
                {
                    finished = true;
                }
                else if (!finished && (!reaped || read_fd >= 0))
                {
                    struct timespec pause = { .tv_sec = 0, .tv_nsec = read_fd >= 0 ? 100000 : 5000000 };
                    nanosleep(&pause, NULL);
                }
            }
        }
        process_close_fd(&read_fd);
        ProcessExecFailure launch_failure = { 0, 0 };
        ssize_t launch_got = -1;
        do
        {
            launch_got = read(exec_pipe[0], &launch_failure, sizeof(launch_failure));
        }
        while (launch_got < 0 && errno == EINTR);
        close(exec_pipe[0]);
        if (launch_got == (ssize_t)sizeof(launch_failure))
        {
            char detail[192];
            if (launch_failure.stage == 0)
            {
                snprintf(detail, sizeof(detail), "can't enter working directory %s: %s", cwd != NULL ? cwd : ".", strerror(launch_failure.error));
            }
            else
            {
                snprintf(detail, sizeof(detail), "can't execute compiler %s: %s", argv[0], strerror(launch_failure.error));
            }
            process_set_harness_error(&result, detail);
        }
        else if (launch_got < 0)
        {
            process_set_harness_error(&result, "reading the compiler launch status failed");
        }
        else if (launch_got > 0)
        {
            process_set_harness_error(&result, "incomplete compiler launch status");
        }
        if (capture)
        {
            if (output.data == NULL)
            {
                buffer_reserve(&output, 0);
            }
            result.output = output.data;
        }
        if (wait_failed)
        {
            result.harness_error = true;
        }
        if (!result.timed_out && !result.harness_error)
        {
            if (WIFEXITED(status))
            {
                result.exit_code = WEXITSTATUS(status);
            }
            else if (WIFSIGNALED(status))
            {
                result.exit_code = -1;
                result.signal = WTERMSIG(status);
            }
            else
            {
                process_set_harness_error(&result, "compiler ended without an exit status");
            }
        }
        if (result.timed_out || result.harness_error)
        {
            result.exit_code = -1;
        }
    }
    return result;
}

static void process_result_clear(ProcessResult* result)
{
    free(result->output);
    result->output = NULL;
}

typedef struct Program Program;
struct Program
{
    char* id;
    char* area;
    char* path;
    char* directory;
};

typedef struct ProgramList ProgramList;
struct ProgramList
{
    Program* items;
    size_t count;
    size_t capacity;
};

static void program_list_add(ProgramList* list, Program program)
{
    if (list->count == list->capacity)
    {
        const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 256;
        list->items = xrealloc(list->items, capacity * sizeof(Program));
        list->capacity = capacity;
    }
    list->items[list->count] = program;
    list->count += 1;
}

static void program_list_clear(ProgramList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i].id);
        free(list->items[i].area);
        free(list->items[i].path);
        free(list->items[i].directory);
    }
    free(list->items);
    *list = (ProgramList){ 0 };
}

static int compare_string_pointer(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static int compare_program(const void* a, const void* b)
{
    return strcmp(((const Program*)a)->id, ((const Program*)b)->id);
}

static bool scan_directory(const char* directory, const char* prefix, const char* area, ProgramList* programs)
{
    DIR* stream = opendir(directory);
    bool ok = stream != NULL;
    StringList names = { 0 };
    if (ok)
    {
        errno = 0;
        for (struct dirent* entry = readdir(stream); entry != NULL; entry = readdir(stream))
        {
            const size_t length = strlen(entry->d_name);
            if (length >= 2 && strcmp(entry->d_name + length - 2, ".c") == 0)
            {
                char* path = format_alloc("%s/%s", directory, entry->d_name);
                struct stat info;
                if (lstat(path, &info) == 0 && S_ISREG(info.st_mode))
                {
                    string_list_add(&names, entry->d_name);
                }
                free(path);
            }
        }
        if (errno != 0)
        {
            ok = false;
        }
        closedir(stream);
    }
    if (ok)
    {
        qsort(names.items, names.count, sizeof(names.items[0]), compare_string_pointer);
        for (size_t i = 0; i < names.count; i += 1)
        {
            const size_t base = strlen(names.items[i]) - 2;
            char* stem = xstrdup(names.items[i]);
            stem[base] = 0;
            Program program = {
                .id = format_alloc("%s%s", prefix, stem),
                .area = xstrdup(area),
                .path = format_alloc("%s/%s", directory, names.items[i]),
                .directory = xstrdup(directory),
            };
            program_list_add(programs, program);
            free(stem);
        }
    }
    string_list_clear(&names);
    return ok;
}

static bool scan_suite(const char* suite, ProgramList* programs, char** error_out)
{
    struct stat info;
    bool ok = stat(suite, &info) == 0 && S_ISDIR(info.st_mode);
    if (!ok)
    {
        *error_out = format_alloc("%s is not a directory", suite);
    }
    if (ok)
    {
        ok = scan_directory(suite, "", "execute", programs);
        if (!ok)
        {
            *error_out = format_alloc("can't read %s", suite);
        }
    }
    if (ok)
    {
        char* ieee = format_alloc("%s/ieee", suite);
        struct stat nested;
        if (lstat(ieee, &nested) == 0 && S_ISDIR(nested.st_mode))
        {
            ok = scan_directory(ieee, "ieee/", "ieee", programs);
            if (!ok)
            {
                *error_out = format_alloc("can't read %s", ieee);
            }
        }
        free(ieee);
    }
    if (ok)
    {
        qsort(programs->items, programs->count, sizeof(programs->items[0]), compare_program);
    }
    return ok;
}

static size_t find_program(const ProgramList* programs, const char* id)
{
    size_t low = 0;
    size_t high = programs->count;
    size_t found = SIZE_MAX;
    while (low < high && found == SIZE_MAX)
    {
        const size_t middle = low + (high - low) / 2;
        const int order = strcmp(programs->items[middle].id, id);
        if (order == 0)
        {
            found = middle;
        }
        else if (order < 0)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return found;
}

typedef enum GuardKind
{
    GUARD_SKIP,
    GUARD_XFAIL,
    GUARD_XFAIL_RUN,
} GuardKind;

typedef struct Guard Guard;
struct Guard
{
    char selector[512];
    char include_patterns[256];
    char exclude_patterns[256];
    char message[256];
    GuardKind kind;
};

typedef struct GuardList GuardList;
struct GuardList
{
    Guard* items;
    size_t count;
    size_t capacity;
};

static void guard_list_add(GuardList* list, Guard guard)
{
    if (list->count == list->capacity)
    {
        const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 8;
        list->items = xrealloc(list->items, capacity * sizeof(Guard));
        list->capacity = capacity;
    }
    list->items[list->count] = guard;
    list->count += 1;
}

static void guard_list_clear(GuardList* list)
{
    free(list->items);
    *list = (GuardList){ 0 };
}

typedef struct Directives Directives;
struct Directives
{
    StringList options;
    GuardList guards;
    bool excluded;
    char feature[128];
    char cause[512];
    long long stack_bytes;
};

typedef struct DirectiveDecision DirectiveDecision;
struct DirectiveDecision
{
    bool excluded;
    char feature[128];
    char cause[512];
    bool xfail;
    bool xfail_run;
    char xfail_reason[256];
};

static void directives_clear(Directives* directives)
{
    string_list_clear(&directives->options);
    guard_list_clear(&directives->guards);
    *directives = (Directives){ 0 };
}

static void directives_exclude(Directives* directives, const char* feature, const char* cause)
{
    if (!directives->excluded)
    {
        directives->excluded = true;
        snprintf(directives->feature, sizeof(directives->feature), "%.120s", feature);
        snprintf(directives->cause, sizeof(directives->cause), "%.480s", cause);
    }
}

// A brace-balanced group starting at `open` (which is `{`), ending after its matching `}`. Quotes and escapes inside
// are skipped so that a brace in a string doesn't end the group.
static const char* skip_brace_group(const char* open, const char** close_out)
{
    const char* cursor = open != NULL && *open == '{' ? open + 1 : NULL;
    int depth = cursor != NULL ? 1 : 0;
    char quote = 0;
    while (cursor != NULL && *cursor != 0 && depth > 0)
    {
        if (quote != 0)
        {
            if (*cursor == '\\' && cursor[1] != 0)
            {
                cursor += 2;
                continue;
            }
            if (*cursor == quote)
            {
                quote = 0;
            }
        }
        else if (*cursor == '"' || *cursor == '\'')
        {
            quote = *cursor;
        }
        else if (*cursor == '{')
        {
            depth += 1;
        }
        else if (*cursor == '}')
        {
            depth -= 1;
            if (depth == 0)
            {
                break;
            }
        }
        cursor += 1;
    }
    if (close_out != NULL)
    {
        *close_out = depth == 0 && cursor != NULL ? cursor : NULL;
    }
    return cursor;
}

static const char* skip_spaces(const char* text)
{
    while (text != NULL && (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r'))
    {
        text += 1;
    }
    return text;
}

static char* trim_copy(const char* start, size_t length)
{
    while (length != 0 && (start[0] == ' ' || start[0] == '\t' || start[0] == '\n' || start[0] == '\r'))
    {
        start += 1;
        length -= 1;
    }
    while (length != 0 && (start[length - 1] == ' ' || start[length - 1] == '\t' || start[length - 1] == '\n' || start[length - 1] == '\r'))
    {
        length -= 1;
    }
    char* result = xmalloc(length + 1);
    memcpy(result, start, length);
    result[length] = 0;
    return result;
}

// Reads a double-quoted string at `text`; advances past it. Returns NULL if it doesn't start with a quote.
static char* take_quoted(const char** text)
{
    const char* cursor = *text;
    char* result = NULL;
    if (cursor != NULL && *cursor == '"')
    {
        Buffer buffer = { 0 };
        cursor += 1;
        while (*cursor != 0 && *cursor != '"')
        {
            if (*cursor == '\\' && cursor[1] != 0)
            {
                cursor += 1;
                if (*cursor == 'n')
                {
                    buffer_append(&buffer, "\n", 1);
                }
                else if (*cursor == 't')
                {
                    buffer_append(&buffer, "\t", 1);
                }
                else
                {
                    buffer_append(&buffer, cursor, 1);
                }
            }
            else
            {
                buffer_append(&buffer, cursor, 1);
            }
            cursor += 1;
        }
        if (*cursor == '"')
        {
            cursor += 1;
        }
        if (buffer.data == NULL)
        {
            buffer_reserve(&buffer, 0);
        }
        result = buffer.data;
        *text = cursor;
    }
    return result;
}

// Splits a whitespace-separated option string, keeping backslash escapes as literal characters.
static void split_options(const char* text, StringList* options)
{
    const char* cursor = text != NULL ? text : "";
    while (*cursor != 0)
    {
        while (*cursor != 0 && isspace((unsigned char)*cursor))
        {
            cursor += 1;
        }
        if (*cursor != 0)
        {
            Buffer word = { 0 };
            char quote = 0;
            while (*cursor != 0 && (quote != 0 || !isspace((unsigned char)*cursor)))
            {
                if (quote != 0 && *cursor == quote)
                {
                    quote = 0;
                    cursor += 1;
                }
                else if (quote == 0 && (*cursor == '"' || *cursor == '\''))
                {
                    quote = *cursor;
                    cursor += 1;
                }
                else if (*cursor == '\\' && cursor[1] != 0)
                {
                    buffer_append(&word, cursor + 1, 1);
                    cursor += 2;
                }
                else
                {
                    buffer_append(&word, cursor, 1);
                    cursor += 1;
                }
            }
            if (word.data == NULL)
            {
                buffer_reserve(&word, 0);
            }
            string_list_add_take(options, word.data);
        }
    }
}

static bool glob_match(const char* pattern, const char* text)
{
    const char* star = NULL;
    const char* retry = NULL;
    bool matched = true;
    while ((*text != 0 || *pattern != 0) && matched)
    {
        if (*pattern == '*')
        {
            star = pattern;
            retry = text;
            pattern += 1;
        }
        else if (*pattern == '?' && *text != 0)
        {
            pattern += 1;
            text += 1;
        }
        else if (*pattern != 0 && *text != 0 && *pattern == *text)
        {
            pattern += 1;
            text += 1;
        }
        else if (star != NULL)
        {
            pattern = star + 1;
            retry += 1;
            text = retry;
        }
        else
        {
            matched = false;
        }
    }
    return matched && *pattern == 0;
}

static bool effective_target_true(const char* name)
{
    static const char* const true_names[] = {
        "alloca", "alias", "c99_runtime", "double64plus", "fileio", "fpic", "indirect_jumps",
        "int128", "int32", "int32plus", "label_values", "longlong64", "mmap", "return_address",
        "signal", "stack_size", "stdint_types", "trampolines", "untyped_assembly", "unwrapped", "weak"
    };
    bool found = false;
    for (size_t i = 0; i < sizeof(true_names) / sizeof(true_names[0]) && !found; i += 1)
    {
        found = strcmp(name, true_names[i]) == 0;
    }
    return found;
}

// A target selector or effective-target word on x86_64-pc-linux-gnu, the fixed Linux x86-64 ABI this harness uses.
static bool target_word_true(const char* word)
{
    static const char workspace[] = "x86_64-pc-linux-gnu";
    bool result = false;
    const bool pattern = strchr(word, '*') != NULL || strchr(word, '?') != NULL || strstr(word, "-*-") != NULL;
    if (pattern)
    {
        result = glob_match(word, workspace);
    }
    else
    {
        result = effective_target_true(word);
    }
    return result;
}

static bool evaluate_selector(const char** cursor, int depth);

static bool evaluate_unary(const char** cursor, int depth)
{
    const char* at = skip_spaces(*cursor);
    bool result = false;
    if (depth > 16)
    {
        result = false;
    }
    else if (*at == '!')
    {
        *cursor = at + 1;
        result = !evaluate_unary(cursor, depth + 1);
    }
    else if (*at == '{')
    {
        const char* close = NULL;
        skip_brace_group(at, &close);
        const char* end = close != NULL ? close : at;
        *cursor = at + 1;
        result = evaluate_selector(cursor, depth + 1);
        *cursor = end != NULL ? end + 1 : *cursor;
    }
    else if (*at == '(')
    {
        *cursor = at + 1;
        result = evaluate_selector(cursor, depth + 1);
        const char* after = skip_spaces(*cursor);
        *cursor = *after == ')' ? after + 1 : after;
    }
    else if (*at == '"')
    {
        char* quoted = take_quoted(&at);
        if (quoted != NULL)
        {
            result = target_word_true(quoted);
            free(quoted);
            *cursor = at;
        }
    }
    else if (*at != 0 && *at != '}' && *at != ')' && *at != '&' && *at != '|')
    {
        const char* end = at;
        while (*end != 0 && !isspace((unsigned char)*end) && *end != '{' && *end != '}' && *end != ')' && *end != '&' && *end != '|')
        {
            end += 1;
        }
        char* word = trim_copy(at, (size_t)(end - at));
        result = target_word_true(word);
        free(word);
        *cursor = end;
    }
    return result;
}

static bool evaluate_and(const char** cursor, int depth)
{
    bool result = evaluate_unary(cursor, depth);
    for (;;)
    {
        const char* at = skip_spaces(*cursor);
        if (at[0] == '&' && at[1] == '&')
        {
            *cursor = at + 2;
            const bool right = evaluate_unary(cursor, depth);
            result = result && right;
        }
        else
        {
            break;
        }
    }
    return result;
}

static bool evaluate_selector(const char** cursor, int depth)
{
    bool result = evaluate_and(cursor, depth);
    for (;;)
    {
        const char* at = skip_spaces(*cursor);
        if (at[0] == '|' && at[1] == '|')
        {
            *cursor = at + 2;
            const bool right = evaluate_and(cursor, depth);
            result = result || right;
        }
        else if (*at != 0 && *at != '}' && *at != ')' && !(at[0] == '&' && at[1] == '&'))
        {
            const bool right = evaluate_and(cursor, depth);
            result = result || right;
        }
        else
        {
            break;
        }
    }
    return result;
}

static bool selector_true(const char* selector)
{
    const char* cursor = selector;
    bool result = evaluate_selector(&cursor, 0);
    return result;
}

// First feature-like word of a selector, for the feature column when an exclusion names it.
static const char* selector_feature(const char* selector)
{
    const char* at = skip_spaces(selector);
    if (*at == '{')
    {
        at = skip_spaces(at + 1);
    }
    while (*at == '!')
    {
        at = skip_spaces(at + 1);
    }
    if (*at == '{')
    {
        at = skip_spaces(at + 1);
    }
    return at;
}

static long long parse_stack_size(const char* expression)
{
    long long total = 0;
    const char* cursor = expression;
    bool ok = true;
    while (ok)
    {
        while (*cursor == ' ' || *cursor == '\t')
        {
            cursor += 1;
        }
        if (*cursor == '+' || *cursor == 0)
        {
            if (*cursor == '+')
            {
                cursor += 1;
                continue;
            }
            break;
        }
        long long product = 1;
        for (;;)
        {
            while (*cursor == ' ' || *cursor == '\t')
            {
                cursor += 1;
            }
            char* end = NULL;
            errno = 0;
            const long long value = strtoll(cursor, &end, 0);
            ok = end != cursor && errno == 0;
            if (ok)
            {
                product *= value;
                cursor = end;
                while (*cursor == ' ' || *cursor == '\t')
                {
                    cursor += 1;
                }
                if (*cursor == '*')
                {
                    cursor += 1;
                }
                else
                {
                    break;
                }
            }
            else
            {
                break;
            }
        }
        if (ok)
        {
            total += product;
        }
        else
        {
            break;
        }
    }
    return ok ? total : 0;
}

static bool option_patterns_match(const char* patterns, const StringList* flags, bool empty_result)
{
    StringList tokens = { 0 };
    split_options(patterns, &tokens);
    size_t meaningful = 0;
    bool matched = false;
    for (size_t i = 0; i < tokens.count; i += 1)
    {
        if (tokens.items[i][0] != 0)
        {
            meaningful += 1;
            if (strcmp(tokens.items[i], "*") == 0)
            {
                matched = true;
            }
            for (size_t j = 0; j < flags->count; j += 1)
            {
                matched = matched || glob_match(tokens.items[i], flags->items[j]);
            }
        }
    }
    string_list_clear(&tokens);
    return meaningful == 0 ? empty_result : matched;
}

static void evaluate_directives(const Directives* directives, const StringList* flags, DirectiveDecision* decision)
{
    memset(decision, 0, sizeof(*decision));
    if (directives->excluded)
    {
        decision->excluded = true;
        snprintf(decision->feature, sizeof(decision->feature), "%s", directives->feature);
        snprintf(decision->cause, sizeof(decision->cause), "%s", directives->cause);
    }
    for (size_t i = 0; !decision->excluded && i < directives->guards.count; i += 1)
    {
        const Guard* guard = &directives->guards.items[i];
        if (!selector_true(guard->selector))
        {
            continue;
        }
        const bool included = option_patterns_match(guard->include_patterns, flags, true);
        const bool excluded = option_patterns_match(guard->exclude_patterns, flags, false);
        if (included && !excluded)
        {
            if (guard->kind == GUARD_SKIP)
            {
                decision->excluded = true;
                snprintf(decision->feature, sizeof(decision->feature), "skip:%.120s", guard->message[0] != 0 ? guard->message : "directive");
                snprintf(decision->cause, sizeof(decision->cause), "%.500s", guard->message);
            }
            else if (guard->kind == GUARD_XFAIL)
            {
                decision->xfail = true;
                snprintf(decision->xfail_reason, sizeof(decision->xfail_reason), "%.250s", guard->message);
            }
            else
            {
                decision->xfail_run = true;
                snprintf(decision->xfail_reason, sizeof(decision->xfail_reason), "%.250s", guard->message);
            }
        }
    }
}

// Takes a trailing `{ ... }` group and returns its inside text, or NULL and leaves CURSOR unchanged.
static char* take_group(const char** cursor)
{
    const char* at = skip_spaces(*cursor);
    const char* close = NULL;
    char* inside = NULL;
    if (*at == '{')
    {
        skip_brace_group(at, &close);
        if (close != NULL)
        {
            inside = trim_copy(at + 1, (size_t)(close - (at + 1)));
            *cursor = close + 1;
        }
    }
    return inside;
}

// If the group begins with `target`, returns the selector after it through *SELECTOR; true when it was a target guard.
static bool take_target_guard(const char* group, char** selector_out)
{
    bool is_target = false;
    if (group != NULL)
    {
        const char* at = skip_spaces(group);
        if (strncmp(at, "target", 6) == 0 && (at[6] == 0 || isspace((unsigned char)at[6]) || at[6] == '{'))
        {
            *selector_out = xstrdup(skip_spaces(at + 6));
            is_target = true;
        }
    }
    return is_target;
}

static void parse_options_directive(Directives* directives, const char* rest)
{
    const char* at = skip_spaces(rest);
    char* option_text = NULL;
    if (*at == '"')
    {
        option_text = take_quoted(&at);
    }
    else if (*at == '{')
    {
        char* group = take_group(&at);
        if (group != NULL)
        {
            const char* inner = skip_spaces(group);
            if (*inner == '"')
            {
                option_text = take_quoted(&inner);
            }
            free(group);
        }
    }
    if (option_text != NULL)
    {
        char* guard = take_group(&at);
        bool allow = true;
        if (guard != NULL)
        {
            char* selector = NULL;
            if (take_target_guard(guard, &selector))
            {
                allow = selector_true(selector);
                free(selector);
            }
            free(guard);
        }
        if (allow)
        {
            split_options(option_text, &directives->options);
        }
        free(option_text);
    }
}

static char* take_guard_patterns(const char** cursor)
{
    const char* at = skip_spaces(*cursor);
    char* text = NULL;
    if (*at == '{')
    {
        text = take_group(cursor);
    }
    else if (*at == '"')
    {
        text = take_quoted(cursor);
    }
    *cursor = skip_spaces(*cursor);
    return text;
}

static void parse_guard_directive(Directives* directives, const char* rest, GuardKind kind)
{
    const char* at = skip_spaces(rest);
    char* message = take_quoted(&at);
    at = skip_spaces(at);
    char* selector = take_group(&at);
    at = skip_spaces(at);
    char* include = take_guard_patterns(&at);
    char* exclude = take_guard_patterns(&at);
    Guard guard = { 0 };
    snprintf(guard.message, sizeof(guard.message), "%.250s", message != NULL ? message : "");
    snprintf(guard.selector, sizeof(guard.selector), "%.500s", selector != NULL ? selector : "");
    snprintf(guard.include_patterns, sizeof(guard.include_patterns), "%.250s", include != NULL ? include : "*");
    snprintf(guard.exclude_patterns, sizeof(guard.exclude_patterns), "%.250s", exclude != NULL ? exclude : "");
    guard.kind = kind;
    guard_list_add(&directives->guards, guard);
    free(message);
    free(selector);
    free(include);
    free(exclude);
}

static void parse_stack_directive(Directives* directives, const char* rest)
{
    const char* at = skip_spaces(rest);
    char* expression = take_quoted(&at);
    if (expression != NULL)
    {
        directives->stack_bytes = parse_stack_size(expression);
        free(expression);
    }
}

static void parse_add_options(Directives* directives, const char* rest)
{
    const char* at = skip_spaces(rest);
    const char* end = at;
    while (*end != 0 && !isspace((unsigned char)*end))
    {
        end += 1;
    }
    char* name = trim_copy(at, (size_t)(end - at));
    if (strcmp(name, "ieee") != 0 && strcmp(name, "stack_size") != 0)
    {
        char* feature = format_alloc("add-options:%s", name);
        directives_exclude(directives, feature, feature);
        free(feature);
    }
    free(name);
}

static void parse_directive(Directives* directives, const char* content)
{
    const char* at = skip_spaces(content);
    at += 3;
    const char* name_start = at;
    while (*at != 0 && (isalnum((unsigned char)*at) || *at == '-'))
    {
        at += 1;
    }
    char* name = trim_copy(name_start, (size_t)(at - name_start));
    const char* rest = at;
    if (strcmp(name, "options") == 0 || strcmp(name, "additional-options") == 0)
    {
        parse_options_directive(directives, rest);
    }
    else if (strcmp(name, "skip-if") == 0)
    {
        parse_guard_directive(directives, rest, GUARD_SKIP);
    }
    else if (strcmp(name, "xfail-if") == 0)
    {
        parse_guard_directive(directives, rest, GUARD_XFAIL);
    }
    else if (strcmp(name, "xfail-run-if") == 0)
    {
        parse_guard_directive(directives, rest, GUARD_XFAIL_RUN);
    }
    else if (strcmp(name, "require-stack-size") == 0)
    {
        parse_stack_directive(directives, rest);
    }
    else if (strcmp(name, "require-effective-target") == 0)
    {
        const char* feature_at = skip_spaces(rest);
        const char* end = feature_at;
        while (*end != 0 && !isspace((unsigned char)*end) && *end != '{' && *end != '}')
        {
            end += 1;
        }
        char* feature = trim_copy(feature_at, (size_t)(end - feature_at));
        const char* after = skip_spaces(end);
        char* optional = take_group(&after);
        bool apply = true;
        if (optional != NULL)
        {
            char* selector = NULL;
            if (take_target_guard(optional, &selector))
            {
                apply = selector_true(selector);
                free(selector);
            }
            free(optional);
        }
        if (apply && !selector_true(feature))
        {
            char* cause = format_alloc("requires effective target %s", feature);
            directives_exclude(directives, feature, cause);
            free(cause);
        }
        free(feature);
    }
    else if (strcmp(name, "require-alias") == 0 || strcmp(name, "require-weak") == 0 || strcmp(name, "prune-output") == 0)
    {
        // alias, weak and diagnostics pruning are available on this Linux x86-64 target.
    }
    else if (strcmp(name, "add-options") == 0)
    {
        parse_add_options(directives, rest);
    }
    else if (strcmp(name, "do") == 0)
    {
        const char* action = skip_spaces(rest);
        const char* end = action;
        while (*end != 0 && !isspace((unsigned char)*end) && *end != '{')
        {
            end += 1;
        }
        char* kind = trim_copy(action, (size_t)(end - action));
        const char* after = skip_spaces(end);
        char* guard = take_group(&after);
        if (strcmp(kind, "run") != 0)
        {
            char* feature = format_alloc("dg-do:%s", kind);
            directives_exclude(directives, feature, feature);
            free(feature);
        }
        else if (guard != NULL)
        {
            char* selector = NULL;
            if (take_target_guard(guard, &selector))
            {
                if (!selector_true(selector))
                {
                    const char* feature = selector_feature(selector);
                    char* copied = trim_copy(feature, strlen(feature));
                    char* cause = format_alloc("requires target %s", copied);
                    directives_exclude(directives, copied, cause);
                    free(cause);
                    free(copied);
                }
                free(selector);
            }
            free(guard);
        }
        free(kind);
    }
    else if (strcmp(name, "require") == 0)
    {
        // dg-require-... forms this slice does not use would be refused rather than guessed.
        const char* feature_at = skip_spaces(rest);
        const char* end = feature_at;
        while (*end != 0 && !isspace((unsigned char)*end))
        {
            end += 1;
        }
        char* feature = trim_copy(feature_at, (size_t)(end - feature_at));
        char* full = format_alloc("dg-require-%s", feature);
        directives_exclude(directives, full, full);
        free(full);
        free(feature);
    }
    else
    {
        char* feature = format_alloc("directive:%s", name);
        directives_exclude(directives, feature, feature);
        free(feature);
    }
    free(name);
}

static void apply_x_file_options(const char* source_path, Directives* directives)
{
    const size_t length = strlen(source_path);
    if (length > 2 && strcmp(source_path + length - 2, ".c") == 0)
    {
        char* x_path = xstrdup(source_path);
        x_path[length - 1] = 'x';
        char* text = read_text(x_path, NULL);
        if (text != NULL)
        {
            const char* cursor = text;
            while ((cursor = strstr(cursor, "additional_flags")) != NULL)
            {
                cursor += strlen("additional_flags");
                while (*cursor != 0 && *cursor != '\n' && *cursor != '\r')
                {
                    if (*cursor == '"')
                    {
                        char* flag = take_quoted(&cursor);
                        if (flag != NULL)
                        {
                            split_options(flag, &directives->options);
                            free(flag);
                        }
                    }
                    else
                    {
                        cursor += 1;
                    }
                }
            }
            free(text);
        }
        free(x_path);
    }
}

static void parse_directives(const Program* program, Directives* directives)
{
    *directives = (Directives){ 0 };
    size_t length = 0;
    char* text = read_text(program->path, &length);
    if (text != NULL)
    {
        const char* cursor = text;
        while (*cursor != 0)
        {
            if (*cursor == '{')
            {
                const char* close = NULL;
                skip_brace_group(cursor, &close);
                if (close != NULL)
                {
                    const char* inner = skip_spaces(cursor + 1);
                    if (strncmp(inner, "dg-", 3) == 0)
                    {
                        const size_t span = (size_t)(close - (inner));
                        char* content = trim_copy(inner, span);
                        parse_directive(directives, content);
                        free(content);
                    }
                    cursor = close + 1;
                    continue;
                }
            }
            cursor += 1;
        }
        free(text);
    }
    if (strcmp(program->area, "ieee") == 0)
    {
        string_list_add(&directives->options, "-fno-inline");
    }
    apply_x_file_options(program->path, directives);
}

typedef struct Driver Driver;
struct Driver
{
    char* name;
    char* path;
    bool reference;
    StringList args;
};

typedef struct DriverList DriverList;
struct DriverList
{
    Driver* items;
    size_t count;
    size_t capacity;
};

typedef struct RunConfig RunConfig;
struct RunConfig
{
    const char* suite;
    const char* output;
    const char* work;
    const char* clang;
    const char* linker;
    const char* summary;
    long long expected_programs;
    int timeout_seconds;
    int compile_timeout_seconds;
    int jobs;
    bool require_pin;
    bool quiet_summary;
    DriverList* drivers;
};

static void driver_list_add(DriverList* list, Driver driver)
{
    if (list->count == list->capacity)
    {
        const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 4;
        list->items = xrealloc(list->items, capacity * sizeof(Driver));
        list->capacity = capacity;
    }
    list->items[list->count] = driver;
    list->count += 1;
}

static void driver_list_clear(DriverList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i].name);
        free(list->items[i].path);
        string_list_clear(&list->items[i].args);
    }
    free(list->items);
    *list = (DriverList){ 0 };
}

static Driver* find_driver(DriverList* list, const char* name)
{
    Driver* found = NULL;
    for (size_t i = 0; i < list->count && found == NULL; i += 1)
    {
        if (strcmp(list->items[i].name, name) == 0)
        {
            found = &list->items[i];
        }
    }
    return found;
}

typedef struct LibcPrototype LibcPrototype;
struct LibcPrototype
{
    const char* name;
    const char* declaration;
};

static const LibcPrototype libc_prototypes[] = {
    { "abort", "void abort(void);" },
    { "exit", "void exit(int);" },
    { "memset", "void *memset(void *, int, unsigned long);" },
    { "memcpy", "void *memcpy(void *, const void *, unsigned long);" },
    { "memmove", "void *memmove(void *, const void *, unsigned long);" },
    { "mempcpy", "void *mempcpy(void *, const void *, unsigned long);" },
    { "memcmp", "int memcmp(const void *, const void *, unsigned long);" },
    { "memchr", "void *memchr(const void *, int, unsigned long);" },
    { "printf", "int printf(const char *, ...);" },
    { "sprintf", "int sprintf(char *, const char *, ...);" },
    { "snprintf", "int snprintf(char *, unsigned long, const char *, ...);" },
    { "puts", "int puts(const char *);" },
    { "putchar", "int putchar(int);" },
    { "strlen", "unsigned long strlen(const char *);" },
    { "strcmp", "int strcmp(const char *, const char *);" },
    { "strncmp", "int strncmp(const char *, const char *, unsigned long);" },
    { "strcpy", "char *strcpy(char *, const char *);" },
    { "strncpy", "char *strncpy(char *, const char *, unsigned long);" },
    { "strcat", "char *strcat(char *, const char *);" },
    { "stpcpy", "char *stpcpy(char *, const char *);" },
    { "strchr", "char *strchr(const char *, int);" },
    { "strrchr", "char *strrchr(const char *, int);" },
    { "strstr", "char *strstr(const char *, const char *);" },
    { "malloc", "void *malloc(unsigned long);" },
    { "calloc", "void *calloc(unsigned long, unsigned long);" },
    { "realloc", "void *realloc(void *, unsigned long);" },
    { "free", "void free(void *);" },
    { "abs", "int abs(int);" },
    { "labs", "long labs(long);" },
    { "llabs", "long long llabs(long long);" },
    { "ffs", "int ffs(int);" },
    { "ffsl", "int ffsl(long);" },
    { "ffsll", "int ffsll(long long);" },
    { "isprint", "int isprint(int);" },
    { "atoi", "int atoi(const char *);" },
    { "fabs", "double fabs(double);" },
    { "fabsf", "float fabsf(float);" },
    { "fabsl", "long double fabsl(long double);" },
    { "copysign", "double copysign(double, double);" },
    { "copysignf", "float copysignf(float, float);" },
    { "copysignl", "long double copysignl(long double, long double);" },
    { "sqrt", "double sqrt(double);" },
    { "floor", "double floor(double);" },
    { "floorf", "float floorf(float);" },
    { "ceil", "double ceil(double);" },
    { "pow", "double pow(double, double);" },
    { "nan", "double nan(const char *);" },
    { "nanf", "float nanf(const char *);" },
    { "nanl", "long double nanl(const char *);" },
    { "fmin", "double fmin(double, double);" },
    { "fmax", "double fmax(double, double);" },
    { "lrint", "long lrint(double);" },
    { "rand", "int rand(void);" },
    { "srand", "void srand(unsigned);" },
    { "isinff", "int isinff(float);" },
    { "sin", "double sin(double);" },
    { "log", "double log(double);" },
    { "exp", "double exp(double);" },
    { "sqrtf", "float sqrtf(float);" },
    { "round", "double round(double);" },
    { "trunc", "double trunc(double);" },
    { "rint", "double rint(double);" },
    { "strncasecmp", "int strncasecmp(const char *, const char *, unsigned long);" },
    { "strnlen", "unsigned long strnlen(const char *, unsigned long);" },
    { "index", "char *index(const char *, int);" },
    { "sigaction", "int sigaction(int, const void *, void *);" },
    { "fmaxf", "float fmaxf(float, float);" },
    { "fmaxl", "long double fmaxl(long double, long double);" },
    { "fminf", "float fminf(float, float);" },
    { "fminl", "long double fminl(long double, long double);" },
    { "clrsb", "int clrsb(int);" },
};

typedef struct BuiltinMacro BuiltinMacro;
struct BuiltinMacro
{
    const char* name;
    const char* definition;
};

static const BuiltinMacro builtin_macros[] = {
    { "isunordered", "#define __builtin_isunordered(a, b) ((a) != (a) || (b) != (b))" },
    { "isless", "#define __builtin_isless(a, b) ((a) < (b))" },
    { "isgreater", "#define __builtin_isgreater(a, b) ((a) > (b))" },
    { "islessequal", "#define __builtin_islessequal(a, b) ((a) <= (b))" },
    { "isgreaterequal", "#define __builtin_isgreaterequal(a, b) ((a) >= (b))" },
    { "islessgreater", "#define __builtin_islessgreater(a, b) ((a) < (b) || (a) > (b))" },
    { "isinf", "#define __builtin_isinf(x) ((x) == (x) && ((x) - (x)) != ((x) - (x)))" },
    { "isinff", "#define __builtin_isinff(x) ((x) == (x) && ((x) - (x)) != ((x) - (x)))" },
    { "isfinite", "#define __builtin_isfinite(x) (((x) - (x)) == ((x) - (x)))" },
    { "infl", "#define __builtin_infl() ((long double)__builtin_inf())" },
    { "huge_valf", "#define __builtin_huge_valf() __builtin_inff()" },
    { "huge_vall", "#define __builtin_huge_vall() ((long double)__builtin_inf())" },
    { "constant_p", "#define __builtin_constant_p(x) 0" },
    { "alloca", "#define alloca(n) malloc(n)" },
};

static const char* libc_prototype(const char* name)
{
    const char* result = NULL;
    for (size_t i = 0; i < sizeof(libc_prototypes) / sizeof(libc_prototypes[0]) && result == NULL; i += 1)
    {
        result = strcmp(libc_prototypes[i].name, name) == 0 ? libc_prototypes[i].declaration : NULL;
    }
    return result;
}

static const BuiltinMacro* builtin_macro(const char* name)
{
    const BuiltinMacro* result = NULL;
    for (size_t i = 0; i < sizeof(builtin_macros) / sizeof(builtin_macros[0]) && result == NULL; i += 1)
    {
        result = strcmp(builtin_macros[i].name, name) == 0 ? &builtin_macros[i] : NULL;
    }
    return result;
}

static bool declaration_add(StringList* declarations, const char* declaration)
{
    bool added = false;
    if (!string_list_contains(declarations, declaration))
    {
        string_list_add(declarations, declaration);
        added = true;
    }
    return added;
}

static bool patch_action_add(StringList* actions, const char* action)
{
    bool added = false;
    if (!string_list_contains(actions, action))
    {
        string_list_add(actions, action);
        added = true;
    }
    return added;
}

static void add_libc_declaration(StringList* declarations, StringList* actions, const char* name, const char* prefix)
{
    const char* prototype = libc_prototype(name);
    if (prototype != NULL)
    {
        declaration_add(declarations, prototype);
        char* action = format_alloc("%s %s", prefix, name);
        patch_action_add(actions, action);
        free(action);
    }
}

static void add_alloca_macro(StringList* declarations, StringList* actions)
{
    declaration_add(declarations, "void *malloc(unsigned long);");
    declaration_add(declarations, "#define alloca(n) malloc(n)");
    patch_action_add(actions, "macro alloca");
}

// Reads a token after a marker, up to a closing quote or non-identifier character.
static char* token_after(const char* start, const char* stop_chars)
{
    const char* end = start;
    while (*end != 0 && strchr(stop_chars, *end) == NULL)
    {
        end += 1;
    }
    char* token = xmalloc((size_t)(end - start) + 1);
    memcpy(token, start, (size_t)(end - start));
    token[end - start] = 0;
    return token;
}

static bool patch_from_builtin(const char* diagnostic, StringList* declarations, StringList* actions)
{
    bool progress = false;
    const char* cursor = diagnostic;
    while (!progress)
    {
        const char* at = strstr(cursor, "__builtin_");
        if (at == NULL)
        {
            break;
        }
        char* name = token_after(at + strlen("__builtin_"), " \t\r\n'\",;:()[]{}");
        if (name[0] != 0)
        {
            const BuiltinMacro* macro = builtin_macro(name);
            if (macro != NULL)
            {
                if (strcmp(name, "alloca") == 0)
                {
                    const bool before = string_list_contains(declarations, macro->definition);
                    add_alloca_macro(declarations, actions);
                    progress = !before;
                }
                else
                {
                    const bool before = string_list_contains(declarations, macro->definition);
                    declaration_add(declarations, macro->definition);
                    char* action = format_alloc("macro %s", name);
                    patch_action_add(actions, action);
                    free(action);
                    progress = !before;
                }
            }
            else if (libc_prototype(name) != NULL)
            {
                char* definition = format_alloc("#define __builtin_%s %s", name, name);
                const bool before = string_list_contains(declarations, definition);
                const char* prototype = libc_prototype(name);
                declaration_add(declarations, prototype);
                declaration_add(declarations, definition);
                char* action = format_alloc("map %s", name);
                patch_action_add(actions, action);
                free(action);
                progress = !before;
                free(definition);
            }
        }
        free(name);
        cursor = at + strlen("__builtin_");
    }
    return progress;
}

static bool patch_from_undeclared(const char* diagnostic, StringList* declarations, StringList* actions)
{
    static const char* const markers[] = {
        "call of undeclared function '",
        "undeclared function '",
        "implicit declaration of function '",
        "undeclared identifier '",
    };
    bool progress = false;
    const char* found = NULL;
    for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]) && found == NULL; i += 1)
    {
        found = strstr(diagnostic, markers[i]);
        if (found != NULL)
        {
            char* name = token_after(found + strlen(markers[i]), "'\" \t\r\n");
            if (strcmp(name, "alloca") == 0)
            {
                const bool before = string_list_contains(declarations, "#define alloca(n) malloc(n)");
                add_alloca_macro(declarations, actions);
                progress = !before;
            }
            else if (libc_prototype(name) != NULL)
            {
                const char* prototype = libc_prototype(name);
                const bool before = string_list_contains(declarations, prototype);
                add_libc_declaration(declarations, actions, name, "decl");
                progress = !before;
            }
            free(name);
        }
    }
    return progress;
}

static bool patch_from_option(const char* diagnostic, StringList* options, StringList* actions)
{
    static const char* const markers[] = {
        "unsupported option '",
        "unknown argument: '",
        "unrecognized command-line option '",
        "unknown option '",
    };
    bool progress = false;
    const char* found = NULL;
    const char* marker = NULL;
    for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]) && found == NULL; i += 1)
    {
        found = strstr(diagnostic, markers[i]);
        marker = markers[i];
    }
    if (found != NULL)
    {
        char* option = token_after(found + strlen(marker), "'\" \t\r\n");
        if (option[0] != 0 && string_list_contains(options, option))
        {
            string_list_remove(options, option);
            char* action = format_alloc("opt %s", option);
            patch_action_add(actions, action);
            free(action);
            progress = true;
        }
        free(option);
    }
    return progress;
}

static bool apply_diagnostic_patch(const char* diagnostic, StringList* options, StringList* declarations, StringList* actions)
{
    const bool option = patch_from_option(diagnostic, options, actions);
    const bool builtin = !option && patch_from_builtin(diagnostic, declarations, actions);
    const bool undeclared = !option && !builtin && patch_from_undeclared(diagnostic, declarations, actions);
    return option || builtin || undeclared;
}

static bool infrastructure_diagnostic(const char* output)
{
    static const char* const markers[] = {
        "internal compiler error", "out of memory", "cannot allocate", "failed to allocate",
        "cannot map", "no space left", "too many open files", "resource temporarily unavailable",
        "resource exhausted"
    };
    bool found = false;
    for (size_t i = 0; output != NULL && i < sizeof(markers) / sizeof(markers[0]) && !found; i += 1)
    {
        found = strcasestr(output, markers[i]) != NULL;
    }
    return found;
}

static bool diagnostic_present(const char* output)
{
    return output != NULL && !infrastructure_diagnostic(output) &&
           (strcasestr(output, "error:") != NULL || strcasestr(output, "fatal error") != NULL);
}

static void sanitize_diagnostic(const char* output, char* result, size_t capacity)
{
    result[0] = 0;
    if (output != NULL)
    {
        const char* cursor = output;
        const char* first = NULL;
        const char* error = NULL;
        while (*cursor != 0 && error == NULL)
        {
            const char* end = strchr(cursor, '\n');
            const size_t length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);
            if (length != 0)
            {
                if (first == NULL)
                {
                    first = cursor;
                }
                if (strcasestr(cursor, "error") != NULL)
                {
                    error = cursor;
                }
            }
            cursor = end != NULL ? end + 1 : cursor + length;
        }
        const char* chosen = error != NULL ? error : first;
        if (chosen != NULL)
        {
            const char* end = strchr(chosen, '\n');
            const size_t length = end != NULL ? (size_t)(end - chosen) : strlen(chosen);
            size_t used = 0;
            for (size_t i = 0; i < length && used + 1 < capacity; i += 1)
            {
                const unsigned char c = (unsigned char)chosen[i];
                result[used] = c == '\t' || c == '\r' ? ' ' : (c >= 32 && c < 127 ? (char)c : ' ');
                used += 1;
            }
            result[used] = 0;
            while (used != 0 && result[used - 1] == ' ')
            {
                used -= 1;
                result[used] = 0;
            }
        }
    }
}

static bool compile_source(const Driver* driver, const StringList* options, const char* source, const char* include_dir,
                           const char* workdir, const char* object, int timeout_seconds, ProcessResult* result)
{
    char* arguments[512];
    size_t count = 0;
    arguments[count++] = driver->path;
    arguments[count++] = "-w";
    for (size_t i = 0; i < options->count && count + 1 < sizeof(arguments) / sizeof(arguments[0]); i += 1)
    {
        arguments[count++] = options->items[i];
    }
    arguments[count++] = "-I";
    arguments[count++] = (char*)include_dir;
    arguments[count++] = "-c";
    arguments[count++] = (char*)source;
    arguments[count++] = "-o";
    arguments[count++] = (char*)object;
    arguments[count] = NULL;
    *result = run_process(arguments, workdir, timeout_seconds * 1000, true, 0);
    const bool ok = result->launched && !result->harness_error && !result->timed_out && result->signal == 0 && result->exit_code == 0;
    return ok;
}

typedef struct Observation Observation;
struct Observation
{
    char result[64];
    char cause[512];
};

static void observation_set(Observation* observation, const char* result, const char* cause)
{
    snprintf(observation->result, sizeof(observation->result), "%.63s", result);
    snprintf(observation->cause, sizeof(observation->cause), "%.500s", cause != NULL ? cause : "");
}

static void observation_copy(Observation* destination, const Observation* source)
{
    *destination = *source;
}

static bool result_starts(const char* result, const char* prefix)
{
    return strncmp(result, prefix, strlen(prefix)) == 0;
}

static bool abnormal_result(const char* result)
{
    return result_starts(result, "compile:timeout") || result_starts(result, "compile:signal:") || result_starts(result, "compile:exit:") ||
           result_starts(result, "link:timeout") || result_starts(result, "link:signal:") || result_starts(result, "link:exit:");
}

static void link_and_run(const char* linker, const char* object, const char* executable, const char* workdir, int timeout_seconds,
                         long long stack_bytes, Observation* observation)
{
    char* link_arguments[] = {
        (char*)linker, "-no-pie", (char*)object, "-lm", "-o", (char*)executable, NULL
    };
    ProcessResult link = run_process(link_arguments, workdir, BUSTER_GCC_TORTURE_COMPILE_TIMEOUT * 1000, true, 0);
    if (!link.launched || link.harness_error)
    {
        observation_set(observation, "harness:link", link.harness_detail[0] != 0 ? link.harness_detail : "linker did not run");
    }
    else if (link.timed_out)
    {
        observation_set(observation, "link:timeout", "link timeout");
    }
    else if (link.signal != 0)
    {
        char result[32];
        char cause[64];
        snprintf(result, sizeof(result), "link:signal:%d", link.signal);
        snprintf(cause, sizeof(cause), "link signal %d", link.signal);
        observation_set(observation, result, cause);
    }
    else if (link.exit_code != 0)
    {
        char cause[512];
        sanitize_diagnostic(link.output, cause, sizeof(cause));
        if (diagnostic_present(link.output))
        {
            observation_set(observation, "link:failed", cause);
        }
        else
        {
            char result[32];
            char detail[96];
            snprintf(result, sizeof(result), "link:exit:%d", link.exit_code);
            snprintf(detail, sizeof(detail), "linker exited %d without a diagnostic", link.exit_code);
            observation_set(observation, result, cause[0] != 0 ? cause : detail);
        }
    }
    else
    {
        char* run_arguments[] = { (char*)executable, NULL };
        ProcessResult run = run_process(run_arguments, workdir, timeout_seconds * 1000, false, stack_bytes);
        if (!run.launched || run.harness_error)
        {
            observation_set(observation, "harness:run", run.harness_detail[0] != 0 ? run.harness_detail : "test program did not start");
        }
        else if (run.timed_out)
        {
            char cause[64];
            snprintf(cause, sizeof(cause), "timeout after %d s", timeout_seconds);
            observation_set(observation, "run:timeout", cause);
        }
        else if (run.signal != 0)
        {
            char result[32];
            char cause[64];
            snprintf(result, sizeof(result), "run:signal:%d", run.signal);
            snprintf(cause, sizeof(cause), "signal %d", run.signal);
            observation_set(observation, result, cause);
        }
        else if (run.exit_code != 0)
        {
            char result[32];
            char cause[64];
            snprintf(result, sizeof(result), "run:exit:%d", run.exit_code);
            snprintf(cause, sizeof(cause), "exit status %d", run.exit_code);
            observation_set(observation, result, cause);
        }
        else
        {
            observation_set(observation, "pass", "");
        }
        process_result_clear(&run);
    }
    process_result_clear(&link);
}

static char* patched_text(const StringList* declarations, const char* body, const char* program_id)
{
    Buffer buffer = { 0 };
    for (size_t i = 0; i < declarations->count; i += 1)
    {
        buffer_append_text(&buffer, declarations->items[i]);
        buffer_append(&buffer, "\n", 1);
    }
    if (declarations->count != 0)
    {
        buffer_append_format(&buffer, "#line 1 \"%s.c\"\n", program_id);
    }
    buffer_append_text(&buffer, body);
    if (buffer.data == NULL)
    {
        buffer_reserve(&buffer, 0);
    }
    return buffer.data;
}

// What a patch puts into the program's text at byte AT: "int " in front of a declarator, or the declaration of the old-style parameter NAME in front
// of the function's body. ORDER keeps those at one place as clang names them.
typedef struct Insertion Insertion;
struct Insertion
{
    size_t at;
    size_t order;
    const char* name;
    size_t name_length;
};

static int compare_insertions(const void* a, const void* b)
{
    const Insertion* const left = a;
    const Insertion* const right = b;
    const int place = left->at < right->at ? -1 : left->at > right->at ? 1 : 0;
    return place != 0 ? place : left->order < right->order ? -1 : left->order > right->order ? 1 : 0;
}

// The byte of BODY that a diagnostic line `file:LINE:COLUMN: ...` names, or SIZE_MAX if it names none.
static size_t diagnostic_offset(const char* body, const char* line, size_t line_length)
{
    size_t result = SIZE_MAX;
    const char* colon = memchr(line, ':', line_length);
    if (colon != NULL)
    {
        const char* number = colon + 1;
        char* parsed = NULL;
        const long line_number = strtol(number, &parsed, 10);
        if (parsed != number && *parsed == ':')
        {
            const char* second = parsed + 1;
            const long column_number = strtol(second, &parsed, 10);
            if (parsed != second && *parsed == ':' && line_number >= 1 && column_number >= 1)
            {
                size_t line_start = 0;
                for (long at = 1; at < line_number; at += 1)
                {
                    const char* newline = strchr(body + line_start, '\n');
                    if (newline == NULL)
                    {
                        line_start = strlen(body);
                        break;
                    }
                    line_start = (size_t)(newline - body) + 1;
                }
                const char* line_end = strchr(body + line_start, '\n');
                const size_t line_end_offset = line_end != NULL ? (size_t)(line_end - body) : strlen(body);
                size_t column = (size_t)(column_number - 1);
                if (line_start + column > line_end_offset)
                {
                    column = line_end_offset > line_start ? line_end_offset - line_start : 0;
                }
                result = line_start + column;
            }
        }
    }
    return result;
}

static char* apply_implicit_int(const char* clang, const char* source, const char* include_dir, const char* body, bool* changed)
{
    static const char missing_type[] = "type specifier missing";
    static const char parameter[] = "parameter '";
    static const char undeclared[] = "' was not declared, defaults to 'int'";
    char* result = NULL;
    Insertion* insertions = NULL;
    size_t count = 0;
    size_t capacity = 0;
    ProcessResult query = { 0 };
    *changed = false;
    if (clang != NULL && clang[0] != 0)
    {
        char* arguments[] = {
            (char*)clang, "-std=gnu17", "-fsyntax-only", "-Wno-everything", "-Wimplicit-int",
            "-Wno-error=implicit-int", "-fno-caret-diagnostics", (char*)source, "-I", (char*)include_dir, NULL
        };
        query = run_process(arguments, NULL, BUSTER_GCC_TORTURE_COMPILE_TIMEOUT * 1000, true, 0);
        if (query.launched && !query.timed_out && query.output != NULL)
        {
            const char* cursor = query.output;
            while (*cursor != 0)
            {
                const char* end = strchr(cursor, '\n');
                const size_t line_length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);
                const char* name = memmem(cursor, line_length, parameter, strlen(parameter));
                const char* behind = name != NULL ? memmem(name, (size_t)(cursor + line_length - name), undeclared, strlen(undeclared)) : NULL;
                const bool typeless = memmem(cursor, line_length, missing_type, strlen(missing_type)) != NULL;
                size_t at = typeless || behind != NULL ? diagnostic_offset(body, cursor, line_length) : SIZE_MAX;
                if (at != SIZE_MAX && behind != NULL)
                {
                    const char* brace = strchr(body + at, '{');
                    at = brace != NULL ? (size_t)(brace - body) : SIZE_MAX;
                    name += strlen(parameter);
                }
                if (at != SIZE_MAX)
                {
                    if (count == capacity)
                    {
                        capacity = capacity != 0 ? capacity * 2 : 8;
                        insertions = xrealloc(insertions, capacity * sizeof(insertions[0]));
                    }
                    insertions[count] = (Insertion){
                        .at = at,
                        .order = count,
                        .name = behind != NULL ? name : NULL,
                        .name_length = behind != NULL ? (size_t)(behind - name) : 0,
                    };
                    count += 1;
                }
                cursor = end != NULL ? end + 1 : cursor + line_length;
            }
        }
    }
    if (count == 0)
    {
        result = xstrdup(body);
    }
    else
    {
        qsort(insertions, count, sizeof(insertions[0]), compare_insertions);
        Buffer buffer = { 0 };
        size_t copied = 0;
        for (size_t i = 0; i < count; i += 1)
        {
            const Insertion* const insertion = &insertions[i];
            const bool again = i != 0 && insertion->name == NULL && insertions[i - 1].name == NULL && insertions[i - 1].at == insertion->at;
            if (!again)
            {
                buffer_append(&buffer, body + copied, insertion->at - copied);
                buffer_append(&buffer, "int ", 4);
                if (insertion->name != NULL)
                {
                    buffer_append(&buffer, insertion->name, insertion->name_length);
                    buffer_append(&buffer, "; ", 2);
                }
                copied = insertion->at;
            }
        }
        buffer_append(&buffer, body + copied, strlen(body) - copied);
        result = buffer.data;
        *changed = true;
    }
    process_result_clear(&query);
    free(insertions);
    return result;
}

static void run_patched(const RunConfig* config, const Driver* driver, const Program* program, const Directives* directives,
                        const StringList* flags, const char* workdir, const char* object, const char* executable,
                        Observation* observation, char** patch_out)
{
    const char* original_source = program->path;
    size_t length = 0;
    char* source_text = read_text(original_source, &length);
    if (source_text == NULL)
    {
        observation_set(observation, "harness:read", "can't read source");
        *patch_out = xstrdup("-");
    }
    else
    {
        bool implicit_changed = false;
        char* body = apply_implicit_int(config->clang, original_source, program->directory, source_text, &implicit_changed);
        free(source_text);
        StringList declarations = { 0 };
        StringList actions = { 0 };
        if (implicit_changed)
        {
            string_list_add(&actions, "implicit-int");
        }
        StringList options = { 0 };
        string_list_copy(&options, flags);
        char* patched_source = format_alloc("%s/patched.c", workdir);
        Observation final = { 0 };
        bool compiled = false;
        bool finished = false;
        for (size_t iteration = 0; iteration < BUSTER_GCC_TORTURE_PATCH_LIMIT && !finished; iteration += 1)
        {
            char* text = patched_text(&declarations, body, program->id);
            write_text(patched_source, text, strlen(text));
            free(text);
            ProcessResult compile = { 0 };
            compiled = compile_source(driver, &options, patched_source, program->directory, workdir, object,
                                      config->compile_timeout_seconds, &compile);
            if (compiled)
            {
                finished = true;
            }
            else if (!compile.launched || compile.harness_error)
            {
                observation_set(&final, "harness:compile", compile.harness_detail[0] != 0 ? compile.harness_detail : "compiler did not run");
                finished = true;
            }
            else if (compile.timed_out)
            {
                char cause[64];
                snprintf(cause, sizeof(cause), "compile timeout after %d s", config->compile_timeout_seconds);
                observation_set(&final, "compile:timeout", cause);
                finished = true;
            }
            else if (compile.signal != 0)
            {
                char result[32];
                char cause[64];
                snprintf(result, sizeof(result), "compile:signal:%d", compile.signal);
                snprintf(cause, sizeof(cause), "signal %d", compile.signal);
                observation_set(&final, result, cause);
                finished = true;
            }
            else if (!diagnostic_present(compile.output))
            {
                char result[32];
                char cause[512];
                sanitize_diagnostic(compile.output, cause, sizeof(cause));
                snprintf(result, sizeof(result), "compile:exit:%d", compile.exit_code);
                if (cause[0] == 0)
                {
                    snprintf(cause, sizeof(cause), "compiler exited %d without a diagnostic", compile.exit_code);
                }
                observation_set(&final, result, cause);
                finished = true;
            }
            else
            {
                char diagnostic[512];
                sanitize_diagnostic(compile.output, diagnostic, sizeof(diagnostic));
                const bool progress = apply_diagnostic_patch(compile.output, &options, &declarations, &actions);
                observation_set(&final, "compile:refused", diagnostic);
                finished = !progress;
            }
            process_result_clear(&compile);
        }
        if (compiled)
        {
            link_and_run(config->linker, object, executable, workdir, config->timeout_seconds, directives->stack_bytes, observation);
        }
        else
        {
            observation_copy(observation, &final);
        }
        *patch_out = actions.count != 0 ? string_list_join(&actions, ";") : xstrdup("-");
        string_list_clear(&declarations);
        string_list_clear(&actions);
        string_list_clear(&options);
        free(patched_source);
        free(body);
    }
}

#define BUSTER_GCC_TORTURE_OPTION_TEXT 2048u
#define BUSTER_GCC_TORTURE_PATCH_TEXT 2048u

typedef struct Row Row;
struct Row
{
    size_t program;
    size_t driver;
    Observation original;
    Observation patched;
    char expect[32];
    char expect_reason[256];
    char class_name[32];
    char feature[128];
    char cause[512];
    char options[BUSTER_GCC_TORTURE_OPTION_TEXT];
    char patch[BUSTER_GCC_TORTURE_PATCH_TEXT];
};

static void safe_component(const char* text, char* out, size_t capacity)
{
    size_t used = 0;
    for (size_t i = 0; text[i] != 0 && used + 1 < capacity; i += 1)
    {
        const unsigned char c = (unsigned char)text[i];
        out[used] = (isalnum(c) || c == '_' || c == '-') ? (char)c : '_';
        used += 1;
    }
    out[used] = 0;
}

static void observe_original(const RunConfig* config, const Driver* driver, const Program* program, const Directives* directives,
                             const StringList* flags, const char* workdir, Observation* observation)
{
    char* object = format_alloc("%s/original.o", workdir);
    char* executable = format_alloc("%s/original", workdir);
    ProcessResult compile = { 0 };
    const bool compiled = compile_source(driver, flags, program->path, program->directory, workdir, object,
                                         config->compile_timeout_seconds, &compile);
    if (compiled)
    {
        link_and_run(config->linker, object, executable, workdir, config->timeout_seconds, directives->stack_bytes, observation);
    }
    else if (!compile.launched || compile.harness_error)
    {
        observation_set(observation, "harness:compile", compile.harness_detail[0] != 0 ? compile.harness_detail : "compiler did not run");
    }
    else if (compile.timed_out)
    {
        char cause[64];
        snprintf(cause, sizeof(cause), "compile timeout after %d s", config->compile_timeout_seconds);
        observation_set(observation, "compile:timeout", cause);
    }
    else if (compile.signal != 0)
    {
        char result[32];
        char cause[64];
        snprintf(result, sizeof(result), "compile:signal:%d", compile.signal);
        snprintf(cause, sizeof(cause), "signal %d", compile.signal);
        observation_set(observation, result, cause);
    }
    else if (diagnostic_present(compile.output))
    {
        char cause[512];
        sanitize_diagnostic(compile.output, cause, sizeof(cause));
        observation_set(observation, "compile:refused", cause);
    }
    else
    {
        char result[32];
        char cause[512];
        sanitize_diagnostic(compile.output, cause, sizeof(cause));
        snprintf(result, sizeof(result), "compile:exit:%d", compile.exit_code);
        if (cause[0] == 0)
        {
            snprintf(cause, sizeof(cause), "compiler exited %d without a diagnostic", compile.exit_code);
        }
        observation_set(observation, result, cause);
    }
    process_result_clear(&compile);
    free(object);
    free(executable);
}

#define BUSTER_GCC_TORTURE_CLASS_COUNT 9u
static const char* const class_names[] = {
    "pass", "fails", "refused", "not-c17-or-gnu-only", "reference-fails",
    "expected-fails", "unexpected-pass", "abnormal", "harness-error"
};

static int class_index(const char* name)
{
    int index = -1;
    for (size_t i = 0; i < sizeof(class_names) / sizeof(class_names[0]) && index < 0; i += 1)
    {
        index = strcmp(name, class_names[i]) == 0 ? (int)i : -1;
    }
    return index;
}

static bool verify_results_file(const char* path, const ProgramList* programs, const DriverList* expected, bool print_summary, bool pinned);
static bool write_results_file(const char* path, const Row* rows, const ProgramList* programs, const DriverList* drivers);
static void write_markdown_summary(FILE* file, const RunConfig* config, const Row* rows, const ProgramList* programs, const DriverList* drivers);

static bool harness_result(const char* result)
{
    return result_starts(result, "harness:");
}

static void classify_program(Row* rows, const DriverList* drivers)
{
    bool reference_any = false;
    bool reference_pass = false;
    for (size_t di = 0; di < drivers->count; di += 1)
    {
        if (drivers->items[di].reference)
        {
            reference_any = true;
            reference_pass = reference_pass || strcmp(rows[di].original.result, "pass") == 0;
        }
    }
    for (size_t di = 0; di < drivers->count; di += 1)
    {
        Row* row = &rows[di];
        const char* result = row->original.result;
        const bool expected_compile = strcmp(row->expect, "compile-xfail") == 0;
        const bool expected_run = strcmp(row->expect, "run-xfail") == 0;
        const bool excluded = result_starts(result, "excluded:");
        if (excluded)
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "not-c17-or-gnu-only");
            if (row->feature[0] == 0)
            {
                snprintf(row->feature, sizeof(row->feature), "%.120s", result + strlen("excluded:"));
            }
            if (row->cause[0] == 0)
            {
                snprintf(row->cause, sizeof(row->cause), "%.500s", row->feature);
            }
        }
        else if (harness_result(result))
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "harness-error");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            snprintf(row->cause, sizeof(row->cause), "%.500s", row->original.cause[0] != 0 ? row->original.cause : "-");
        }
        else if (abnormal_result(result))
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "abnormal");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            snprintf(row->cause, sizeof(row->cause), "%.500s", row->original.cause[0] != 0 ? row->original.cause : "-");
        }
        else if (strcmp(result, "pass") == 0)
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", expected_compile || expected_run ? "unexpected-pass" : "pass");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            if (expected_compile || expected_run)
            {
                snprintf(row->cause, sizeof(row->cause), "unexpected pass: %.200s",
                         row->expect_reason[0] != 0 ? row->expect_reason : "expected failure");
            }
            else
            {
                snprintf(row->cause, sizeof(row->cause), "%s", "-");
            }
        }
        else if ((expected_compile && strcmp(result, "compile:refused") == 0) ||
                 (expected_run && result_starts(result, "run:")))
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "expected-fails");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            snprintf(row->cause, sizeof(row->cause), "expected failure: %.200s",
                     row->expect_reason[0] != 0 ? row->expect_reason : "upstream xfail");
        }
        else if (!drivers->items[di].reference && reference_any && !reference_pass)
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "reference-fails");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            Buffer cause = { 0 };
            buffer_append_text(&cause, "references failed:");
            for (size_t ri = 0; ri < drivers->count; ri += 1)
            {
                if (drivers->items[ri].reference)
                {
                    buffer_append_format(&cause, " %s=%s", drivers->items[ri].name, rows[ri].original.result);
                }
            }
            snprintf(row->cause, sizeof(row->cause), "%.500s", cause.data != NULL ? cause.data : "references failed");
            buffer_clear(&cause);
        }
        else if (result_starts(result, "compile:"))
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "refused");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            snprintf(row->cause, sizeof(row->cause), "%.500s", row->original.cause[0] != 0 ? row->original.cause : "-");
        }
        else if (result_starts(result, "link:") || result_starts(result, "run:"))
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "fails");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            snprintf(row->cause, sizeof(row->cause), "%.500s", row->original.cause[0] != 0 ? row->original.cause : "-");
        }
        else
        {
            snprintf(row->class_name, sizeof(row->class_name), "%s", "abnormal");
            snprintf(row->feature, sizeof(row->feature), "%s", "-");
            snprintf(row->cause, sizeof(row->cause), "%.500s", row->original.cause[0] != 0 ? row->original.cause : "-");
        }
        if (row->cause[0] == 0)
        {
            snprintf(row->cause, sizeof(row->cause), "%s", "-");
        }
    }
}

static bool process_program(const RunConfig* config, const ProgramList* programs, size_t pi, Row* row_base, const char* work_real)
{
    bool ok = true;
    Directives directives;
    parse_directives(&programs->items[pi], &directives);
    for (size_t di = 0; di < config->drivers->count && ok; di += 1)
    {
        const Driver* driver = &config->drivers->items[di];
        Row* row = &row_base[di];
        memset(row, 0, sizeof(*row));
        row->program = pi;
        row->driver = di;
        StringList flags = { 0 };
        string_list_copy(&flags, &driver->args);
        for (size_t fi = 0; fi < directives.options.count; fi += 1)
        {
            string_list_add(&flags, directives.options.items[fi]);
        }
        char* options_text = flags.count != 0 ? string_list_join(&flags, " ") : xstrdup("-");
        snprintf(row->options, sizeof(row->options), "%.*s", (int)(sizeof(row->options) - 1), options_text);
        free(options_text);
        DirectiveDecision decision;
        evaluate_directives(&directives, &flags, &decision);
        if (decision.excluded)
        {
            snprintf(row->expect, sizeof(row->expect), "%s", "unsupported");
        }
        else if (decision.xfail)
        {
            snprintf(row->expect, sizeof(row->expect), "%s", "compile-xfail");
        }
        else if (decision.xfail_run)
        {
            snprintf(row->expect, sizeof(row->expect), "%s", "run-xfail");
        }
        else
        {
            snprintf(row->expect, sizeof(row->expect), "%s", "run");
        }
        snprintf(row->expect_reason, sizeof(row->expect_reason), "%s", decision.xfail_reason);
        snprintf(row->patch, sizeof(row->patch), "%s", "-");
        char safe[128];
        safe_component(programs->items[pi].id, safe, sizeof(safe));
        char* workdir = format_alloc("%s/%s/%s", work_real, safe, driver->name);
        ok = make_directory(workdir);
        if (!ok)
        {
            fprintf(stderr, "gcc-torture: can't make %s\n", workdir);
        }
        if (ok && decision.excluded)
        {
            char* result = format_alloc("excluded:%s", decision.feature);
            observation_set(&row->original, result, decision.cause);
            observation_copy(&row->patched, &row->original);
            snprintf(row->feature, sizeof(row->feature), "%.120s", decision.feature);
            snprintf(row->cause, sizeof(row->cause), "%.500s", decision.cause);
            free(result);
        }
        else if (ok)
        {
            observe_original(config, driver, &programs->items[pi], &directives, &flags, workdir, &row->original);
            if (strcmp(row->original.result, "pass") == 0)
            {
                observation_copy(&row->patched, &row->original);
            }
            else if (strcmp(row->original.result, "compile:refused") == 0)
            {
                char* object = format_alloc("%s/patched.o", workdir);
                char* executable = format_alloc("%s/patched", workdir);
                char* patch = NULL;
                run_patched(config, driver, &programs->items[pi], &directives, &flags, workdir, object, executable,
                            &row->patched, &patch);
                snprintf(row->patch, sizeof(row->patch), "%.*s", (int)(sizeof(row->patch) - 1), patch != NULL ? patch : "-");
                free(patch);
                free(object);
                free(executable);
            }
            else
            {
                observation_copy(&row->patched, &row->original);
            }
        }
        string_list_clear(&flags);
        free(workdir);
    }
    directives_clear(&directives);
    return ok;
}

static bool run_worker(const RunConfig* config, const ProgramList* programs, size_t worker, size_t workers, const char* work_real,
                       const char* rows_path)
{
    FILE* file = fopen(rows_path, "wb");
    bool ok = file != NULL;
    for (size_t pi = worker; pi < programs->count && ok; pi += workers)
    {
        Row* rows = xmalloc(config->drivers->count * sizeof(Row));
        memset(rows, 0, config->drivers->count * sizeof(Row));
        ok = process_program(config, programs, pi, rows, work_real);
        if (ok)
        {
            classify_program(rows, config->drivers);
            ok = fwrite(rows, sizeof(Row), config->drivers->count, file) == config->drivers->count;
        }
        free(rows);
    }
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool process_parallel(const RunConfig* config, const ProgramList* programs, Row* rows, const char* work_real)
{
    const size_t workers = (size_t)config->jobs < programs->count ? (size_t)config->jobs : programs->count;
    pid_t pids[BUSTER_GCC_TORTURE_WORK_LIMIT];
    char paths[BUSTER_GCC_TORTURE_WORK_LIMIT][PATH_MAX];
    memset(pids, 0, sizeof(pids));
    bool ok = workers <= BUSTER_GCC_TORTURE_WORK_LIMIT;
    for (size_t index = 0; ok && index < workers; index += 1)
    {
        snprintf(paths[index], sizeof(paths[index]), "%s/worker.%zu.bin", work_real, index);
        fflush(NULL);
        pids[index] = fork();
        if (pids[index] == 0)
        {
            const bool worker_ok = run_worker(config, programs, index, workers, work_real, paths[index]);
            _exit(worker_ok ? 0 : 1);
        }
        if (pids[index] < 0)
        {
            fprintf(stderr, "gcc-torture: can't start worker %zu\n", index);
            ok = false;
        }
    }
    for (size_t index = 0; index < workers; index += 1)
    {
        if (pids[index] > 0)
        {
            int status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(pids[index], &status, 0);
            }
            while (waited < 0 && errno == EINTR);
            if (waited != pids[index] || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
            {
                fprintf(stderr, "gcc-torture: worker %zu failed\n", index);
                ok = false;
            }
        }
    }
    for (size_t index = 0; ok && index < workers; index += 1)
    {
        FILE* file = fopen(paths[index], "rb");
        ok = file != NULL;
        if (ok)
        {
            Row record;
            while (ok && fread(&record, sizeof(Row), 1, file) == 1)
            {
                ok = record.program < programs->count && record.driver < config->drivers->count;
                if (ok)
                {
                    rows[record.program * config->drivers->count + record.driver] = record;
                }
            }
            if (ferror(file) != 0)
            {
                ok = false;
            }
            fclose(file);
        }
        if (ok)
        {
            unlink(paths[index]);
        }
    }
    return ok;
}

static bool run_suite(RunConfig* config)
{
    bool ok = true;
    char* suite_real = realpath(config->suite, NULL);
    if (suite_real == NULL)
    {
        fprintf(stderr, "gcc-torture: can't resolve suite %s: %s\n", config->suite, strerror(errno));
        ok = false;
    }
    char* work_real = NULL;
    if (ok)
    {
        if (config->work != NULL)
        {
            ok = make_directory(config->work);
            work_real = ok ? realpath(config->work, NULL) : NULL;
        }
        else
        {
            char template[] = "/tmp/gcc-torture.XXXXXX";
            work_real = mkdtemp(template);
        }
        if (work_real == NULL)
        {
            fprintf(stderr, "gcc-torture: can't make work directory %s\n", config->work != NULL ? config->work : "/tmp");
            ok = false;
        }
    }
    if (ok && config->require_pin && !gcc_torture_verify_execute(suite_real, false))
    {
        ok = false;
    }
    ProgramList programs = { 0 };
    char* scan_error = NULL;
    if (ok)
    {
        ok = scan_suite(suite_real, &programs, &scan_error);
        if (!ok)
        {
            fprintf(stderr, "gcc-torture: %s\n", scan_error != NULL ? scan_error : "can't scan suite");
        }
    }
    if (ok && config->expected_programs >= 0 && (long long)programs.count != config->expected_programs)
    {
        fprintf(stderr, "gcc-torture: found %zu programs, expected %lld\n", programs.count, config->expected_programs);
        ok = false;
    }
    bool have_driver = false;
    for (size_t i = 0; ok && i < config->drivers->count; i += 1)
    {
        have_driver = have_driver || !config->drivers->items[i].reference;
    }
    if (ok && (!have_driver || config->drivers->count == 0))
    {
        fputs("gcc-torture: run needs at least one --driver NAME=PATH\n", stderr);
        ok = false;
    }
    if (ok && (config->jobs < 1 || config->jobs > (int)BUSTER_GCC_TORTURE_WORK_LIMIT))
    {
        fputs("gcc-torture: --jobs must be 1 to 32\n", stderr);
        ok = false;
    }
    if (ok && (config->compile_timeout_seconds < 1 || config->compile_timeout_seconds > 600))
    {
        fputs("gcc-torture: compile timeout must be 1 to 600 seconds\n", stderr);
        ok = false;
    }
    Row* rows = NULL;
    size_t row_count = programs.count * config->drivers->count;
    if (ok)
    {
        rows = xmalloc((row_count != 0 ? row_count : 1) * sizeof(Row));
        memset(rows, 0, row_count * sizeof(Row));
        if (config->jobs > 1 && programs.count > 1)
        {
            ok = process_parallel(config, &programs, rows, work_real);
        }
        else
        {
            for (size_t pi = 0; pi < programs.count && ok; pi += 1)
            {
                Row* base = &rows[pi * config->drivers->count];
                ok = process_program(config, &programs, pi, base, work_real);
                if (ok)
                {
                    classify_program(base, config->drivers);
                }
            }
        }
    }
    if (ok)
    {
        ok = write_results_file(config->output, rows, &programs, config->drivers);
        if (!ok)
        {
            fprintf(stderr, "gcc-torture: can't write %s\n", config->output);
        }
    }
    size_t harness_errors = 0;
    for (size_t i = 0; ok && i < row_count; i += 1)
    {
        harness_errors += harness_result(rows[i].original.result) || harness_result(rows[i].patched.result) ? 1u : 0u;
    }
    if (ok && harness_errors != 0)
    {
        fprintf(stderr, "gcc-torture: %zu harness error observation(s); see %s\n", harness_errors, config->output);
    }
    if (ok)
    {
        if (!config->quiet_summary)
        {
            write_markdown_summary(stdout, config, rows, &programs, config->drivers);
        }
        if (config->summary != NULL)
        {
            FILE* summary = fopen(config->summary, "wb");
            bool wrote = summary != NULL;
            if (wrote)
            {
                write_markdown_summary(summary, config, rows, &programs, config->drivers);
                wrote = fclose(summary) == 0;
            }
            ok = wrote;
            if (!ok)
            {
                fprintf(stderr, "gcc-torture: can't write summary %s\n", config->summary);
            }
        }
    }
    if (ok)
    {
        ok = verify_results_file(config->output, &programs, config->drivers, !config->quiet_summary, config->require_pin);
    }
    if (harness_errors != 0)
    {
        ok = false;
    }
    free(rows);
    program_list_clear(&programs);
    free(scan_error);
    free(work_real);
    free(suite_real);
    return ok;
}

static void tsv_field(FILE* file, const char* text)
{
    if (text == NULL || text[0] == 0)
    {
        fputc('-', file);
    }
    else
    {
        for (const char* at = text; *at != 0; at += 1)
        {
            const unsigned char c = (unsigned char)*at;
            fputc(c == '\t' || c == '\n' || c == '\r' ? ' ' : (char)c, file);
        }
    }
}

static bool write_results_file(const char* path, const Row* rows, const ProgramList* programs, const DriverList* drivers)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL && fputs(BUSTER_GCC_TORTURE_HEADER, file) >= 0;
    if (ok)
    {
        for (size_t pi = 0; pi < programs->count && ok; pi += 1)
        {
            for (size_t di = 0; di < drivers->count && ok; di += 1)
            {
                const Row* row = &rows[pi * drivers->count + di];
                tsv_field(file, programs->items[pi].id);
                fputc('\t', file);
                tsv_field(file, drivers->items[di].reference ? "reference" : "driver");
                fputc('\t', file);
                tsv_field(file, drivers->items[di].name);
                fputc('\t', file);
                tsv_field(file, programs->items[pi].area);
                fputc('\t', file);
                tsv_field(file, row->options);
                fputc('\t', file);
                tsv_field(file, row->expect);
                fputc('\t', file);
                tsv_field(file, row->original.result);
                fputc('\t', file);
                tsv_field(file, row->patched.result);
                fputc('\t', file);
                tsv_field(file, row->class_name);
                fputc('\t', file);
                tsv_field(file, row->feature);
                fputc('\t', file);
                tsv_field(file, row->cause);
                fputc('\t', file);
                tsv_field(file, row->patch);
                fputc('\n', file);
                ok = ferror(file) == 0;
            }
        }
    }
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static void write_markdown_summary(FILE* file, const RunConfig* config, const Row* rows, const ProgramList* programs, const DriverList* drivers)
{
    (void)config;
    fprintf(file, "### GCC torture execute slice (opt-in)\n\n");
    fprintf(file, "GCC %s, %zu programs, %zu compilers; original and patched results are kept separately.\n\n",
            BUSTER_GCC_TORTURE_VERSION, programs->count, drivers->count);
    fprintf(file, "| Compiler | Kind | pass | fails | refused | not-c17-or-gnu-only | reference-fails | expected-fails | unexpected-pass | abnormal | harness-error | Total |\n");
    fprintf(file, "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n");
    for (size_t di = 0; di < drivers->count; di += 1)
    {
        size_t counts[BUSTER_GCC_TORTURE_CLASS_COUNT] = { 0 };
        for (size_t pi = 0; pi < programs->count; pi += 1)
        {
            const int index = class_index(rows[pi * drivers->count + di].class_name);
            if (index >= 0)
            {
                counts[index] += 1;
            }
        }
        size_t total = 0;
        for (size_t i = 0; i < BUSTER_GCC_TORTURE_CLASS_COUNT; i += 1)
        {
            total += counts[i];
        }
        fprintf(file, "| `%s` | %s", drivers->items[di].name, drivers->items[di].reference ? "reference" : "driver");
        for (size_t i = 0; i < BUSTER_GCC_TORTURE_CLASS_COUNT; i += 1)
        {
            fprintf(file, " | %zu", counts[i]);
        }
        fprintf(file, " | %zu |\n", total);
    }
    fprintf(file, "\n| Compiler | original pass | patched pass | original refused | patched pass after refusal | expected failures | unexpected passes | abnormal original | harness errors original |\n");
    fprintf(file, "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n");
    for (size_t di = 0; di < drivers->count; di += 1)
    {
        size_t original_pass = 0;
        size_t patched_pass = 0;
        size_t original_refused = 0;
        size_t patched_after_refusal = 0;
        size_t expected_failures = 0;
        size_t unexpected_passes = 0;
        size_t abnormal = 0;
        size_t harness = 0;
        for (size_t pi = 0; pi < programs->count; pi += 1)
        {
            const Row* row = &rows[pi * drivers->count + di];
            original_pass += strcmp(row->original.result, "pass") == 0 ? 1u : 0u;
            patched_pass += strcmp(row->patched.result, "pass") == 0 ? 1u : 0u;
            const bool refused = strcmp(row->original.result, "compile:refused") == 0;
            original_refused += refused ? 1u : 0u;
            patched_after_refusal += refused && strcmp(row->patched.result, "pass") == 0 ? 1u : 0u;
            expected_failures += strcmp(row->class_name, "expected-fails") == 0 ? 1u : 0u;
            unexpected_passes += strcmp(row->class_name, "unexpected-pass") == 0 ? 1u : 0u;
            abnormal += strcmp(row->class_name, "abnormal") == 0 ? 1u : 0u;
            harness += strcmp(row->class_name, "harness-error") == 0 ? 1u : 0u;
        }
        fprintf(file, "| `%s` | %zu | %zu | %zu | %zu | %zu | %zu | %zu | %zu |\n", drivers->items[di].name, original_pass,
                patched_pass, original_refused, patched_after_refusal, expected_failures, unexpected_passes, abnormal, harness);
    }
    fprintf(file, "\n| Compiler | expect run | expect compile-xfail | expect run-xfail | expect unsupported | \n");
    fprintf(file, "| --- | ---: | ---: | ---: | ---: |\n");
    for (size_t di = 0; di < drivers->count; di += 1)
    {
        size_t run_count = 0;
        size_t compile_xfail = 0;
        size_t run_xfail = 0;
        size_t unsupported = 0;
        for (size_t pi = 0; pi < programs->count; pi += 1)
        {
            const Row* row = &rows[pi * drivers->count + di];
            run_count += strcmp(row->expect, "run") == 0 ? 1u : 0u;
            compile_xfail += strcmp(row->expect, "compile-xfail") == 0 ? 1u : 0u;
            run_xfail += strcmp(row->expect, "run-xfail") == 0 ? 1u : 0u;
            unsupported += strcmp(row->expect, "unsupported") == 0 ? 1u : 0u;
        }
        fprintf(file, "| `%s` | %zu | %zu | %zu | %zu |\n", drivers->items[di].name, run_count, compile_xfail, run_xfail, unsupported);
    }
}

typedef struct ParsedRow ParsedRow;
struct ParsedRow
{
    size_t line;
    char* text;
    char* fields[12];
};

static void parsed_rows_clear(ParsedRow* rows, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        free(rows[i].text);
    }
    free(rows);
}

static bool split_tsv_line(char* line, char* fields[12])
{
    bool ok = true;
    char* at = line;
    for (size_t i = 0; i < 12 && ok; i += 1)
    {
        fields[i] = at;
        char* tab = i < 11 ? strchr(at, '\t') : NULL;
        if (i < 11)
        {
            ok = tab != NULL;
            if (ok)
            {
                *tab = 0;
                at = tab + 1;
            }
        }
        else
        {
            ok = strchr(at, '\t') == NULL;
        }
    }
    return ok;
}

static bool valid_digits(const char* text)
{
    bool any = text[0] != 0;
    for (size_t i = 0; text[i] != 0; i += 1)
    {
        any = any && isdigit((unsigned char)text[i]) != 0;
    }
    return any;
}

static bool numeric_token_in_range(const char* token, const char* prefix, unsigned long minimum, unsigned long maximum)
{
    bool valid = strncmp(token, prefix, strlen(prefix)) == 0;
    valid = valid && valid_digits(token + strlen(prefix));
    unsigned long value = 0;
    if (valid)
    {
        errno = 0;
        char* end = NULL;
        value = strtoul(token + strlen(prefix), &end, 10);
        valid = errno == 0 && end != NULL && *end == 0 && value >= minimum && value <= maximum;
    }
    return valid;
}

static bool valid_result_token(const char* token)
{
    bool valid = strcmp(token, "pass") == 0 || strcmp(token, "compile:refused") == 0 || strcmp(token, "compile:timeout") == 0 ||
                 strcmp(token, "link:failed") == 0 || strcmp(token, "link:timeout") == 0 || strcmp(token, "run:timeout") == 0 ||
                 strcmp(token, "harness:compile") == 0 || strcmp(token, "harness:link") == 0 ||
                 strcmp(token, "harness:run") == 0 || strcmp(token, "harness:read") == 0;
    if (!valid)
    {
        valid = numeric_token_in_range(token, "compile:signal:", 1, 64) || numeric_token_in_range(token, "link:signal:", 1, 64) ||
                numeric_token_in_range(token, "run:signal:", 1, 64) || numeric_token_in_range(token, "compile:exit:", 1, 255) ||
                numeric_token_in_range(token, "link:exit:", 1, 255) || numeric_token_in_range(token, "run:exit:", 1, 255);
    }
    if (!valid && strncmp(token, "excluded:", strlen("excluded:")) == 0)
    {
        valid = token[strlen("excluded:")] != 0;
    }
    return valid;
}

static bool valid_expect_token(const char* token)
{
    return strcmp(token, "run") == 0 || strcmp(token, "compile-xfail") == 0 || strcmp(token, "run-xfail") == 0 ||
           strcmp(token, "unsupported") == 0;
}

static bool valid_class_token(const char* token)
{
    return class_index(token) >= 0;
}

static bool same_driver(const Driver* left, const Driver* right)
{
    return strcmp(left->name, right->name) == 0 && left->reference == right->reference;
}

static void verify_summary(FILE* file, const ProgramList* programs, const DriverList* drivers, const size_t* counts)
{
    printf("gcc-torture verify: %zu programs, %zu compilers, 0 problems\n", programs->count, drivers->count);
    printf("| Compiler | Kind | pass | fails | refused | not-c17-or-gnu-only | reference-fails | expected-fails | unexpected-pass | abnormal | harness-error | Total |\n");
    printf("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n");
    for (size_t di = 0; di < drivers->count; di += 1)
    {
        const size_t* c = &counts[di * BUSTER_GCC_TORTURE_CLASS_COUNT];
        size_t total = 0;
        for (size_t i = 0; i < BUSTER_GCC_TORTURE_CLASS_COUNT; i += 1)
        {
            total += c[i];
        }
        printf("| %s | %s", drivers->items[di].name, drivers->items[di].reference ? "reference" : "driver");
        for (size_t i = 0; i < BUSTER_GCC_TORTURE_CLASS_COUNT; i += 1)
        {
            printf(" | %zu", c[i]);
        }
        printf(" | %zu |\n", total);
    }
    (void)file;
}

static bool verify_results_stream(const char* path, FILE* file, const ProgramList* programs, const DriverList* expected, bool print_summary,
                                  bool pinned)
{
    size_t failures = 0;
    char* header = NULL;
    size_t header_capacity = 0;
    ssize_t header_length = getline(&header, &header_capacity, file);
    const size_t wanted_header = strlen(BUSTER_GCC_TORTURE_HEADER) - 1;
    if (header_length < 0 || (size_t)header_length < wanted_header ||
        memcmp(header, BUSTER_GCC_TORTURE_HEADER, wanted_header) != 0 ||
        strcspn(header, "\r\n") != wanted_header)
    {
        fprintf(stderr, "gcc-torture verify: %s: wrong header\n", path);
        failures += 1;
    }
    free(header);
    ParsedRow* rows = NULL;
    size_t row_count = 0;
    size_t row_capacity = 0;
    char* line = NULL;
    size_t line_capacity = 0;
    ssize_t line_length = 0;
    size_t line_number = 1;
    while ((line_length = getline(&line, &line_capacity, file)) >= 0)
    {
        line_number += 1;
        while (line_length > 0 && (line[line_length - 1] == '\n' || line[line_length - 1] == '\r'))
        {
            line[line_length - 1] = 0;
            line_length -= 1;
        }
        if (row_count == row_capacity)
        {
            row_capacity = row_capacity != 0 ? row_capacity * 2 : 256;
            rows = xrealloc(rows, row_capacity * sizeof(ParsedRow));
        }
        rows[row_count] = (ParsedRow){ .line = line_number, .text = xstrdup(line) };
        if (!split_tsv_line(rows[row_count].text, rows[row_count].fields))
        {
            fprintf(stderr, "gcc-torture verify: line %zu: expected 12 tab-separated fields\n", line_number);
            failures += 1;
        }
        row_count += 1;
    }
    free(line);
    DriverList derived = { 0 };
    const DriverList* drivers = expected;
    if (expected == NULL || expected->count == 0)
    {
        if (pinned)
        {
            fprintf(stderr, "gcc-torture verify: pinned verification needs the exact --driver/--reference matrix\n");
            failures += 1;
        }
        for (size_t i = 0; i < row_count; i += 1)
        {
            if (rows[i].fields[11] == NULL)
            {
                continue;
            }
            bool seen = false;
            for (size_t j = 0; j < derived.count && !seen; j += 1)
            {
                seen = strcmp(derived.items[j].name, rows[i].fields[2]) == 0 && derived.items[j].reference == (strcmp(rows[i].fields[1], "reference") == 0);
            }
            if (!seen)
            {
                Driver driver = {
                    .name = xstrdup(rows[i].fields[2]),
                    .path = xstrdup(""),
                    .reference = strcmp(rows[i].fields[1], "reference") == 0,
                };
                driver_list_add(&derived, driver);
            }
        }
        drivers = &derived;
    }
    if (drivers->count == 0)
    {
        fprintf(stderr, "gcc-torture verify: %s has no compiler rows\n", path);
        failures += 1;
    }
    for (size_t left = 0; left < drivers->count; left += 1)
    {
        for (size_t right = left + 1; right < drivers->count; right += 1)
        {
            if (same_driver(&drivers->items[left], &drivers->items[right]))
            {
                fprintf(stderr, "gcc-torture verify: duplicate expected compiler %s\n", drivers->items[left].name);
                failures += 1;
            }
        }
    }
    Directives* directives = xmalloc((programs->count != 0 ? programs->count : 1) * sizeof(Directives));
    for (size_t pi = 0; pi < programs->count; pi += 1)
    {
        parse_directives(&programs->items[pi], &directives[pi]);
    }
    const size_t matrix = programs->count * drivers->count;
    bool* seen = xmalloc((matrix != 0 ? matrix : 1) * sizeof(bool));
    memset(seen, 0, (matrix != 0 ? matrix : 1) * sizeof(bool));
    size_t* counts = xmalloc((drivers->count != 0 ? drivers->count : 1) * BUSTER_GCC_TORTURE_CLASS_COUNT * sizeof(size_t));
    memset(counts, 0, (drivers->count != 0 ? drivers->count : 1) * BUSTER_GCC_TORTURE_CLASS_COUNT * sizeof(size_t));
    bool* reference_any = xmalloc((programs->count != 0 ? programs->count : 1) * sizeof(bool));
    bool* reference_pass = xmalloc((programs->count != 0 ? programs->count : 1) * sizeof(bool));
    memset(reference_any, 0, (programs->count != 0 ? programs->count : 1) * sizeof(bool));
    memset(reference_pass, 0, (programs->count != 0 ? programs->count : 1) * sizeof(bool));
    size_t* row_program = xmalloc((row_count != 0 ? row_count : 1) * sizeof(size_t));
    size_t* row_driver = xmalloc((row_count != 0 ? row_count : 1) * sizeof(size_t));
    for (size_t i = 0; i < row_count; i += 1)
    {
        row_program[i] = SIZE_MAX;
        row_driver[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < row_count; i += 1)
    {
        if (rows[i].fields[11] == NULL)
        {
            continue;
        }
        char** f = rows[i].fields;
        const size_t program_index = find_program(programs, f[0]);
        const bool kind_ok = strcmp(f[1], "driver") == 0 || strcmp(f[1], "reference") == 0;
        size_t driver_index = SIZE_MAX;
        for (size_t d = 0; d < drivers->count && driver_index == SIZE_MAX; d += 1)
        {
            if (strcmp(drivers->items[d].name, f[2]) == 0 && drivers->items[d].reference == (strcmp(f[1], "reference") == 0))
            {
                driver_index = d;
            }
        }
        bool valid = program_index != SIZE_MAX && kind_ok && driver_index != SIZE_MAX;
        if (!valid)
        {
            fprintf(stderr, "gcc-torture verify: line %zu: unknown program or compiler %s/%s\n", rows[i].line, f[1], f[2]);
            failures += 1;
        }
        if (valid && strcmp(f[3], programs->items[program_index].area) != 0)
        {
            fprintf(stderr, "gcc-torture verify: line %zu: %s area is %s, not %s\n", rows[i].line, f[0], f[3],
                    programs->items[program_index].area);
            failures += 1;
            valid = false;
        }
        if (valid && seen[program_index * drivers->count + driver_index])
        {
            fprintf(stderr, "gcc-torture verify: line %zu: duplicate row for %s/%s\n", rows[i].line, f[0], f[2]);
            failures += 1;
            valid = false;
        }
        if (valid && !valid_expect_token(f[5]))
        {
            fprintf(stderr, "gcc-torture verify: line %zu: invalid expectation %s\n", rows[i].line, f[5]);
            failures += 1;
            valid = false;
        }
        if (valid && (!valid_result_token(f[6]) || !valid_result_token(f[7])))
        {
            fprintf(stderr, "gcc-torture verify: line %zu: invalid result %s/%s\n", rows[i].line, f[6], f[7]);
            failures += 1;
            valid = false;
        }
        if (valid && !valid_class_token(f[8]))
        {
            fprintf(stderr, "gcc-torture verify: line %zu: invalid class %s\n", rows[i].line, f[8]);
            failures += 1;
            valid = false;
        }
        if (valid)
        {
            seen[program_index * drivers->count + driver_index] = true;
            row_program[i] = program_index;
            row_driver[i] = driver_index;
            if (drivers->items[driver_index].reference)
            {
                reference_any[program_index] = true;
                reference_pass[program_index] = reference_pass[program_index] || strcmp(f[6], "pass") == 0;
            }
        }
    }
    for (size_t pi = 0; pi < programs->count; pi += 1)
    {
        for (size_t di = 0; di < drivers->count; di += 1)
        {
            if (!seen[pi * drivers->count + di])
            {
                fprintf(stderr, "gcc-torture verify: missing result for program %s compiler %s (%s)\n",
                        programs->items[pi].id, drivers->items[di].name, drivers->items[di].reference ? "reference" : "driver");
                failures += 1;
            }
        }
    }
    for (size_t i = 0; i < row_count; i += 1)
    {
        if (row_program[i] == SIZE_MAX)
        {
            continue;
        }
        char** f = rows[i].fields;
        const size_t pi = row_program[i];
        const size_t di = row_driver[i];
        const bool is_reference = drivers->items[di].reference;
        StringList reported_flags = { 0 };
        if (strcmp(f[4], "-") != 0)
        {
            split_options(f[4], &reported_flags);
        }
        StringList flags = { 0 };
        string_list_copy(&flags, &drivers->items[di].args);
        for (size_t fi = 0; fi < directives[pi].options.count; fi += 1)
        {
            string_list_add(&flags, directives[pi].options.items[fi]);
        }
        const bool options_match = string_lists_equal(&reported_flags, &flags);
        if (!options_match)
        {
            fprintf(stderr, "gcc-torture verify: line %zu: %s/%s options do not match the frozen invocation flags\n",
                    rows[i].line, f[0], f[2]);
            failures += 1;
        }
        string_list_clear(&reported_flags);
        DirectiveDecision decision;
        evaluate_directives(&directives[pi], &flags, &decision);
        char expected_expect[32];
        if (decision.excluded)
        {
            snprintf(expected_expect, sizeof(expected_expect), "%s", "unsupported");
        }
        else if (decision.xfail)
        {
            snprintf(expected_expect, sizeof(expected_expect), "%s", "compile-xfail");
        }
        else if (decision.xfail_run)
        {
            snprintf(expected_expect, sizeof(expected_expect), "%s", "run-xfail");
        }
        else
        {
            snprintf(expected_expect, sizeof(expected_expect), "%s", "run");
        }
        bool consistent = options_match && strcmp(f[5], expected_expect) == 0;
        if (!consistent && options_match)
        {
            fprintf(stderr, "gcc-torture verify: line %zu: %s/%s expectation %s contradicts source directives (%s)\n",
                    rows[i].line, f[0], f[2], f[5], expected_expect);
            failures += 1;
        }
        const char* original = f[6];
        const char* patched = f[7];
        const char* class_name = f[8];
        const char* feature = f[9];
        const char* cause = f[10];
        const char* patch = f[11];
        const bool orig_pass = strcmp(original, "pass") == 0;
        const bool orig_harness = harness_result(original);
        const bool orig_abnormal = abnormal_result(original);
        const bool orig_excluded = result_starts(original, "excluded:");
        if (consistent && decision.excluded)
        {
            char* excluded = format_alloc("excluded:%s", decision.feature);
            consistent = strcmp(class_name, "not-c17-or-gnu-only") == 0 && strcmp(feature, decision.feature) == 0 &&
                         strcmp(original, excluded) == 0 && strcmp(patched, excluded) == 0 && strcmp(patch, "-") == 0;
            if (!consistent)
            {
                fprintf(stderr, "gcc-torture verify: line %zu: %s/%s exclusion does not match source directive feature %s\n",
                        rows[i].line, f[0], f[2], decision.feature);
            }
            free(excluded);
        }
        else if (consistent)
        {
            if (strcmp(class_name, "not-c17-or-gnu-only") == 0 || orig_excluded || result_starts(patched, "excluded:"))
            {
                fprintf(stderr, "gcc-torture verify: line %zu: %s/%s claims an exclusion the source directives do not give\n",
                        rows[i].line, f[0], f[2]);
                consistent = false;
            }
            else if (orig_harness)
            {
                consistent = strcmp(class_name, "harness-error") == 0 && strcmp(feature, "-") == 0 && strcmp(patch, "-") == 0 &&
                             strcmp(patched, original) == 0 && strcmp(cause, "-") != 0;
            }
            else if (orig_abnormal)
            {
                consistent = strcmp(class_name, "abnormal") == 0 && strcmp(feature, "-") == 0 && strcmp(patch, "-") == 0 &&
                             strcmp(patched, original) == 0 && strcmp(cause, "-") != 0;
            }
            else if (orig_pass)
            {
                const char* expected_class = decision.xfail || decision.xfail_run ? "unexpected-pass" : "pass";
                consistent = strcmp(class_name, expected_class) == 0 && strcmp(patched, "pass") == 0 &&
                             strcmp(feature, "-") == 0 && strcmp(patch, "-") == 0;
            }
            else if ((decision.xfail && strcmp(original, "compile:refused") == 0) ||
                     (decision.xfail_run && result_starts(original, "run:")))
            {
                consistent = strcmp(class_name, "expected-fails") == 0 && strcmp(feature, "-") == 0;
                if (decision.xfail_run && !decision.xfail)
                {
                    consistent = consistent && strcmp(patch, "-") == 0 && strcmp(patched, original) == 0;
                }
                else if (strcmp(patched, original) != 0)
                {
                    consistent = consistent && strcmp(patch, "-") != 0;
                }
            }
            else
            {
                const bool normal_refusal = strcmp(original, "compile:refused") == 0;
                const bool normal_failure = strcmp(original, "link:failed") == 0 || result_starts(original, "run:exit:") ||
                                            result_starts(original, "run:signal:") || strcmp(original, "run:timeout") == 0;
                consistent = normal_refusal || normal_failure;
                const bool reference_failure = !is_reference && reference_any[pi] && !reference_pass[pi];
                const char* expected_class = reference_failure ? "reference-fails" : (normal_refusal ? "refused" : "fails");
                consistent = consistent && strcmp(class_name, expected_class) == 0 && strcmp(feature, "-") == 0;
                if (consistent && !normal_refusal)
                {
                    consistent = strcmp(patch, "-") == 0 && strcmp(patched, original) == 0;
                }
                else if (consistent && strcmp(patched, original) != 0)
                {
                    consistent = strcmp(patch, "-") != 0;
                }
            }
            if (!consistent)
            {
                fprintf(stderr, "gcc-torture verify: line %zu: %s/%s is misclassified as %s or has inconsistent results\n",
                        rows[i].line, f[0], f[2], class_name);
            }
        }
        if (consistent && (harness_result(original) || harness_result(patched)))
        {
            fprintf(stderr, "gcc-torture verify: line %zu: %s/%s records a harness error (%s/%s)\n",
                    rows[i].line, f[0], f[2], original, patched);
            consistent = false;
        }
        if (!consistent)
        {
            failures += 1;
        }
        else
        {
            const int index = class_index(class_name);
            if (index >= 0)
            {
                counts[di * BUSTER_GCC_TORTURE_CLASS_COUNT + (size_t)index] += 1;
            }
        }
        string_list_clear(&flags);
    }
    if (failures == 0 && print_summary)
    {
        verify_summary(stdout, programs, drivers, counts);
    }
    free(row_program);
    free(row_driver);
    free(reference_pass);
    free(reference_any);
    free(counts);
    free(seen);
    for (size_t pi = 0; pi < programs->count; pi += 1)
    {
        directives_clear(&directives[pi]);
    }
    free(directives);
    if (expected == NULL || expected->count == 0)
    {
        driver_list_clear(&derived);
    }
    parsed_rows_clear(rows, row_count);
    return failures == 0;
}

static bool verify_results_file(const char* path, const ProgramList* programs, const DriverList* expected, bool print_summary, bool pinned)
{
    FILE* file = fopen(path, "rb");
    bool ok = file != NULL;
    if (!ok)
    {
        fprintf(stderr, "gcc-torture verify: can't read %s\n", path);
    }
    else
    {
        ok = verify_results_stream(path, file, programs, expected, print_summary, pinned);
        fclose(file);
    }
    return ok;
}

static bool verify_file_with_suite(const char* result_path, const char* suite, const DriverList* drivers, long long expected_programs,
                                   bool require_pin, bool print_summary)
{
    bool ok = true;
    char* suite_real = realpath(suite, NULL);
    if (suite_real == NULL)
    {
        fprintf(stderr, "gcc-torture verify: can't resolve suite %s\n", suite);
        ok = false;
    }
    if (ok && require_pin)
    {
        ok = gcc_torture_verify_execute(suite_real, false);
    }
    ProgramList programs = { 0 };
    char* scan_error = NULL;
    if (ok)
    {
        ok = scan_suite(suite_real, &programs, &scan_error);
        if (!ok)
        {
            fprintf(stderr, "gcc-torture verify: %s\n", scan_error != NULL ? scan_error : "can't scan suite");
        }
    }
    if (ok && expected_programs >= 0 && (long long)programs.count != expected_programs)
    {
        fprintf(stderr, "gcc-torture verify: suite has %zu programs, expected %lld\n", programs.count, expected_programs);
        ok = false;
    }
    if (ok)
    {
        ok = verify_results_file(result_path, &programs, drivers, print_summary, require_pin);
    }
    program_list_clear(&programs);
    free(scan_error);
    free(suite_real);
    return ok;
}

static bool selftest_write(const char* path, const char* text)
{
    return write_text(path, text, strlen(text));
}

static bool selftest_contains_count(const char* text, const char* needle, size_t minimum)
{
    size_t count = 0;
    const char* cursor = text;
    const char* found = NULL;
    while ((found = strstr(cursor, needle)) != NULL)
    {
        count += 1;
        cursor = found + strlen(needle);
    }
    return count >= minimum;
}

static void selftest_check(size_t* checks, size_t* failures, bool ok, const char* what)
{
    *checks += 1;
    if (!ok)
    {
        *failures += 1;
        fprintf(stderr, "gcc-torture --self-test: FAIL: %s\n", what);
    }
}

static char* selftest_filter_lines(const char* text, const char* must_not_contain)
{
    Buffer buffer = { 0 };
    const char* cursor = text;
    while (*cursor != 0)
    {
        const char* end = strchr(cursor, '\n');
        const size_t length = end != NULL ? (size_t)(end - cursor) + 1 : strlen(cursor);
        const char* found = memmem(cursor, length, must_not_contain, strlen(must_not_contain));
        if (found == NULL)
        {
            buffer_append(&buffer, cursor, length);
        }
        cursor += length;
    }
    if (buffer.data == NULL)
    {
        buffer_reserve(&buffer, 0);
    }
    return buffer.data;
}

static char* selftest_replace_first(const char* text, const char* needle, const char* replacement)
{
    const char* found = strstr(text, needle);
    Buffer buffer = { 0 };
    if (found == NULL)
    {
        buffer_append_text(&buffer, text);
    }
    else
    {
        buffer_append(&buffer, text, (size_t)(found - text));
        buffer_append_text(&buffer, replacement);
        buffer_append_text(&buffer, found + strlen(needle));
    }
    if (buffer.data == NULL)
    {
        buffer_reserve(&buffer, 0);
    }
    return buffer.data;
}

static char* selftest_replace_in_row(const char* text, const char* prefix, const char* needle, const char* replacement)
{
    Buffer buffer = { 0 };
    const char* cursor = text;
    while (*cursor != 0)
    {
        const char* end = strchr(cursor, '\n');
        const size_t length = end != NULL ? (size_t)(end - cursor) + 1 : strlen(cursor);
        if (strncmp(cursor, prefix, strlen(prefix)) == 0)
        {
            char* line = xmalloc(length + 1);
            memcpy(line, cursor, length);
            line[length] = 0;
            char* changed = selftest_replace_first(line, needle, replacement);
            buffer_append_text(&buffer, changed);
            free(changed);
            free(line);
        }
        else
        {
            buffer_append(&buffer, cursor, length);
        }
        cursor += length;
    }
    if (buffer.data == NULL)
    {
        buffer_reserve(&buffer, 0);
    }
    return buffer.data;
}

static char* selftest_replace_row(const char* text, const char* prefix, const char* replacement)
{
    Buffer buffer = { 0 };
    const char* cursor = text;
    while (*cursor != 0)
    {
        const char* end = strchr(cursor, '\n');
        const size_t length = end != NULL ? (size_t)(end - cursor) + 1 : strlen(cursor);
        if (strncmp(cursor, prefix, strlen(prefix)) == 0)
        {
            buffer_append_text(&buffer, replacement);
            if (replacement[0] != 0 && replacement[strlen(replacement) - 1] != '\n')
            {
                buffer_append(&buffer, "\n", 1);
            }
        }
        else
        {
            buffer_append(&buffer, cursor, length);
        }
        cursor += length;
    }
    if (buffer.data == NULL)
    {
        buffer_reserve(&buffer, 0);
    }
    return buffer.data;
}

static bool selftest_row_contains(const char* text, const char* prefix, const char* needle)
{
    bool found = false;
    const char* cursor = text;
    while (*cursor != 0 && !found)
    {
        const char* end = strchr(cursor, '\n');
        const size_t length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);
        if (strncmp(cursor, prefix, strlen(prefix)) == 0 &&
            memmem(cursor, length, needle, strlen(needle)) != NULL)
        {
            found = true;
        }
        cursor += length + (end != NULL ? 1 : 0);
    }
    return found;
}

static bool selftest_write_path(const char* root, const char* relative, const char* text)
{
    char* path = format_alloc("%s/%s", root, relative);
    bool ok = selftest_write(path, text);
    free(path);
    return ok;
}

static bool self_test(void)
{
    size_t checks = 0;
    size_t failures = 0;
    char template[] = "/tmp/gcc-torture-selftest.XXXXXX";
    char* root = mkdtemp(template);
    selftest_check(&checks, &failures, root != NULL, "make a temporary directory");
    bool ok = root != NULL;
    char* suite = ok ? format_alloc("%s/suite", root) : NULL;
    char* ieee = ok ? format_alloc("%s/suite/ieee", root) : NULL;
    char* work = ok ? format_alloc("%s/work", root) : NULL;
    char* fake = ok ? format_alloc("%s/fake-driver", root) : NULL;
    char* output = ok ? format_alloc("%s/results.tsv", root) : NULL;
    if (ok)
    {
        ok = make_directory(ieee);
        selftest_check(&checks, &failures, ok, "make the fixture suite");
    }
    if (ok)
    {
        ok = selftest_write_path(root, "suite/pass.c",
                                 "/* { dg-options \"-DSELFTEST_TARGET_OK=1\" { target x86_64-*-* } } */\n"
                                 "/* { dg-options \"-DSELFTEST_WRONG_TARGET=1\" { target powerpc*-*-* } } */\n"
                                 "int main(void) { return SELFTEST_TARGET_OK == 1 ? 0 : 1; }\n") &&
             selftest_write_path(root, "suite/refused.c",
                                 "/* requires_abort_proto */\n"
                                 "/* { dg-additional-options \"-DREFUSED_EXTRA=1\" } */\n"
                                 "int main(void) { return 0; }\n"
                                 "void unused_call(void) { abort(); }\n") &&
             selftest_write_path(root, "suite/fail.c",
                                 "#ifndef SELFTEST_REFERENCE\n"
                                 "int main(void) { return 7; }\n"
                                 "#else\n"
                                 "int main(void) { return 0; }\n"
                                 "#endif\n") &&
             selftest_write_path(root, "suite/reference-fail.c", "int main(void) { return 7; }\n") &&
             selftest_write_path(root, "suite/excluded.c",
                                 "/* { dg-require-effective-target selftest_missing_feature } */\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/crash.c", "/* requires_crash */\nint main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/crash-ref.c",
                                 "/* requires_crash */\n"
                                 "#error selftest reference failure\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/unknown-directive.c",
                                 "/* { dg-unknown-thing \"x\" } */\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/nodialog.c", "/* requires_nodialog */\nint main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/timeout.c", "/* requires_compile_timeout */\nint main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/ice.c", "/* requires_ice */\nint main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/oom.c", "/* requires_oom */\nint main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/xfail-compile.c",
                                 "/* requires_xfail */\n"
                                 "/* { dg-xfail-if \"selftest expected compile failure\" { *-*-* } { \"-DSELFTEST_XFAIL_OPT\" } { \"\" } } */\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/xfail-pass.c",
                                 "/* { dg-xfail-run-if \"selftest expected run failure\" { *-*-* } { \"-DSELFTEST_XFAIL_RUN\" } { \"\" } } */\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/skip-exclude.c",
                                 "/* { dg-skip-if \"selftest exclude guard\" { *-*-* } { \"*\" } { \"-DSELFTEST_KEEP\" } } */\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/skip-option.c",
                                 "/* { dg-skip-if \"selftest option guard\" { *-*-* } \"-DSELFTEST_SKIP\" \"\" } */\n"
                                 "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "suite/ieee/ieee-pass.c", "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "fake-driver",
                                 "#!/bin/sh\n"
                                 "src=\"\"\n"
                                 "for arg in \"$@\"; do\n"
                                 "    case \"$arg\" in *.c) src=$arg ;; esac\n"
                                 "done\n"
                                 "if grep -q requires_compile_timeout \"$src\" 2>/dev/null; then sleep 5; exit 0; fi\n"
                                 "if grep -q requires_ice \"$src\" 2>/dev/null; then echo \"$src:1:1: internal compiler error: selftest ICE\" >&2; exit 1; fi\n"
                                 "if grep -q requires_oom \"$src\" 2>/dev/null; then echo \"error: out of memory for selftest\" >&2; exit 1; fi\n"
                                 "if grep -q requires_pipe_holder \"$src\" 2>/dev/null; then (sleep 5) & exit 0; fi\n"
                                 "if grep -q requires_crash \"$src\" 2>/dev/null; then kill -SEGV $$; fi\n"
                                 "if grep -q requires_nodialog \"$src\" 2>/dev/null; then exit 1; fi\n"
                                 "if grep -q requires_xfail \"$src\" 2>/dev/null; then echo \"$src:1:1: error: selftest expected failure\" >&2; exit 1; fi\n"
                                 "if grep -q requires_patched_harness \"$src\" 2>/dev/null; then\n"
                                 "    if grep -q 'void abort(void);' \"$src\" 2>/dev/null; then (sleep 5) & exit 0; fi\n"
                                 "    echo \"$src:1:1: error: call of undeclared function 'abort'\" >&2; exit 1\n"
                                 "fi\n"
                                 "if grep -q requires_abort_proto \"$src\" 2>/dev/null && ! grep -q 'void abort(void);' \"$src\" 2>/dev/null; then\n"
                                 "    echo \"$src:1:1: error: call of undeclared function 'abort'\" >&2\n"
                                 "    exit 1\n"
                                 "fi\n"
                                 "exec clang -Wno-error=implicit-function-declaration \"$@\"\n");
        selftest_check(&checks, &failures, ok, "write the fixture programs and fake driver");
    }
    if (ok)
    {
        ok = chmod(fake, 0755) == 0;
        selftest_check(&checks, &failures, ok, "make the fake driver executable");
    }
    const size_t fixture_programs = 17;
    DriverList drivers = { 0 };
    if (ok)
    {
        Driver first = { .name = xstrdup("driver-a"), .path = xstrdup(fake), .reference = false };
        Driver second = { .name = xstrdup("driver-b"), .path = xstrdup(fake), .reference = false };
        Driver reference = { .name = xstrdup("clang"), .path = xstrdup("clang"), .reference = true };
        string_list_add(&first.args, "-DSELFTEST_XFAIL_OPT");
        string_list_add(&first.args, "-DSELFTEST_XFAIL_RUN");
        string_list_add(&first.args, "-DSELFTEST_SKIP");
        string_list_add(&second.args, "-DSELFTEST_KEEP");
        string_list_add(&reference.args, "-O0");
        string_list_add(&reference.args, "-Wno-error=implicit-function-declaration");
        string_list_add(&reference.args, "-Wno-error=implicit-int");
        string_list_add(&reference.args, "-DSELFTEST_REFERENCE");
        string_list_add(&reference.args, "-DSELFTEST_KEEP");
        driver_list_add(&drivers, first);
        driver_list_add(&drivers, second);
        driver_list_add(&drivers, reference);
    }
    RunConfig config = {
        .suite = suite,
        .output = output,
        .work = work,
        .clang = "clang",
        .linker = "clang",
        .expected_programs = (long long)fixture_programs,
        .timeout_seconds = BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT,
        .compile_timeout_seconds = 1,
        .jobs = 2,
        .quiet_summary = true,
        .drivers = &drivers,
    };
    if (ok)
    {
        ok = run_suite(&config);
        selftest_check(&checks, &failures, ok, "run the fixture suite through two drivers and a reference");
    }
    char* results = ok ? read_text(output, NULL) : NULL;
    if (ok)
    {
        ok = results != NULL;
        selftest_check(&checks, &failures, ok, "read the fixture results");
    }
    if (ok)
    {
        selftest_check(&checks, &failures, strstr(results, "refused\tdriver\tdriver-a\texecute\t") != NULL && strstr(results, "\trun\tcompile:refused\tpass\trefused\t-\t") != NULL &&
                                              strstr(results, "decl abort") != NULL,
                       "the refused fixture keeps its refusal and its patched pass apart");
        selftest_check(&checks, &failures, strstr(results, "refused\treference\tclang\t") != NULL,
                       "the reference's row is preserved beside the drivers");
        selftest_check(&checks, &failures, strstr(results, "fail\tdriver\tdriver-a\texecute\t") != NULL && strstr(results, "\trun\trun:exit:7\trun:exit:7\tfails\t-\t") != NULL,
                       "a failing original is classified fails when the reference passes");
        selftest_check(&checks, &failures, strstr(results, "reference-fail\tdriver\tdriver-a\t") != NULL &&
                                              strstr(results, "reference-fails") != NULL,
                       "a test that fails in every reference is reference-fails");
        selftest_check(&checks, &failures, strstr(results, "excluded\tdriver\tdriver-a\texecute\t") != NULL && strstr(results, "\tunsupported\texcluded:selftest_missing_feature\texcluded:selftest_missing_feature\tnot-c17-or-gnu-only\tselftest_missing_feature\t") != NULL,
                       "a failed effective-target directive names the feature and excludes the test");
        selftest_check(&checks, &failures, strstr(results, "-DSELFTEST_TARGET_OK=1") != NULL &&
                                              strstr(results, "-DSELFTEST_WRONG_TARGET=1") == NULL,
                       "directives honour matching target guards and ignore others");
        selftest_check(&checks, &failures, strstr(results, "ieee/ieee-pass\tdriver\tdriver-a\tieee\t") != NULL && strstr(results, "-fno-inline\trun\tpass\tpass\tpass\t-\t-\t-") != NULL,
                       "the ieee directory carries its -fno-inline default");
        selftest_check(&checks, &failures, strstr(results, "crash\tdriver\tdriver-a\texecute\t") != NULL && strstr(results, "\trun\tcompile:signal:11\tcompile:signal:11\tabnormal\t-") != NULL,
                       "a non-diagnostic crash is an abnormal observation, not a refusal");
        selftest_check(&checks, &failures,
                       selftest_row_contains(results, "crash-ref\tdriver\tdriver-a\t", "\trun\tcompile:signal:11\tcompile:signal:11\tabnormal\t-") &&
                           selftest_row_contains(results, "crash-ref\treference\tclang\t", "\tcompile:refused\tcompile:refused\trefused\t-"),
                       "a reference failure does not hide an abnormal compiler crash");
        selftest_check(&checks, &failures, strstr(results, "unknown-directive\tdriver\tdriver-a\texecute\t") != NULL &&
                                              strstr(results, "excluded:directive:unknown-thing") != NULL &&
                                              strstr(results, "not-c17-or-gnu-only\tdirective:unknown-thing\t") != NULL,
                       "an unmodelled directive is classified explicitly, not run as an upstream oracle");
        selftest_check(&checks, &failures, strstr(results, "nodialog\tdriver\tdriver-a\texecute\t") != NULL && strstr(results, "\trun\tcompile:exit:1\tcompile:exit:1\tabnormal\t-") != NULL,
                       "a silent nonzero compiler exit is abnormal, not a diagnosed refusal");
        selftest_check(&checks, &failures, strstr(results, "timeout\tdriver\tdriver-a\texecute\t") != NULL && strstr(results, "\trun\tcompile:timeout\tcompile:timeout\tabnormal\t-") != NULL,
                       "a compiler timeout is bounded and recorded as abnormal");
        selftest_check(&checks, &failures,
                       selftest_row_contains(results, "ice\tdriver\tdriver-a\texecute\t",
                                             "\trun\tcompile:exit:1\tcompile:exit:1\tabnormal\t-") &&
                           selftest_row_contains(results, "oom\tdriver\tdriver-a\texecute\t",
                                                 "\trun\tcompile:exit:1\tcompile:exit:1\tabnormal\t-") &&
                           selftest_row_contains(results, "ice\tdriver\tdriver-a\texecute\t", "internal compiler error") &&
                           selftest_row_contains(results, "oom\tdriver\tdriver-a\texecute\t", "out of memory"),
                       "an ICE or out-of-memory diagnostic is abnormal, not a diagnosed unsupported refusal");
        selftest_check(&checks, &failures, strstr(results, "xfail-compile\tdriver\tdriver-a\t") != NULL &&
                                              strstr(results, "\tcompile-xfail\tcompile:refused\tcompile:refused\texpected-fails\t-") != NULL,
                       "an option-dependent compile xfail is retained as expected-fails");
        selftest_check(&checks, &failures, strstr(results, "xfail-compile\tdriver\tdriver-b\t") != NULL &&
                                              strstr(results, "xfail-compile\tdriver\tdriver-b\texecute\t-DSELFTEST_KEEP\trun\tcompile:refused\tcompile:refused\trefused\t-") != NULL,
                       "the same compile refusal without the xfail option is an ordinary refusal");
        selftest_check(&checks, &failures, strstr(results, "xfail-pass\tdriver\tdriver-a\texecute\t") != NULL &&
                                              strstr(results, "\trun-xfail\tpass\tpass\tunexpected-pass\t-") != NULL,
                       "an option-dependent run xfail that passes is unexpected-pass");
        selftest_check(&checks, &failures, strstr(results, "skip-exclude\tdriver\tdriver-a\t") != NULL &&
                                              strstr(results, "excluded:skip:selftest exclude guard") != NULL &&
                                              strstr(results, "skip-exclude\tdriver\tdriver-b\texecute\t-DSELFTEST_KEEP\trun\tpass\tpass\tpass\t-\t") != NULL,
                       "an option-dependent skip honours its exclusion pattern");
        selftest_check(&checks, &failures, strstr(results, "skip-option\tdriver\tdriver-a\t") != NULL &&
                                              strstr(results, "excluded:skip:selftest option guard") != NULL &&
                                              strstr(results, "skip-option\tdriver\tdriver-b\texecute\t-DSELFTEST_KEEP\trun\tpass\tpass\tpass\t-\t") != NULL,
                       "a quoted option include pattern skips only the matching driver");
        selftest_check(&checks, &failures, strstr(results, "driver-b") != NULL &&
                                              selftest_contains_count(results, "driver-a", fixture_programs) &&
                                              selftest_contains_count(results, "driver-b", fixture_programs) &&
                                              selftest_contains_count(results, "reference\tclang", fixture_programs),
                       "both drivers and the reference cover every program");
    }
    if (ok)
    {
        char* missing = selftest_filter_lines(results, "\tdriver\tdriver-a\t");
        char* missing_path = format_alloc("%s/missing.tsv", root);
        ok = selftest_write(missing_path, missing);
        selftest_check(&checks, &failures, ok && !verify_file_with_suite(missing_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses a missing driver row");
        free(missing);
        free(missing_path);
    }
    if (ok)
    {
        const char* extra = "not-a-program\tdriver\tdriver-a\texecute\t-\trun\tpass\tpass\tpass\t-\t-\t-\n";
        char* text = format_alloc("%s%s", results, extra);
        char* extra_path = format_alloc("%s/extra.tsv", root);
        ok = selftest_write(extra_path, text);
        selftest_check(&checks, &failures, ok && !verify_file_with_suite(extra_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses an unknown program row");
        free(text);
        free(extra_path);
    }
    if (ok)
    {
        const char* needle = "\tfails\t-";
        char* misclassified = selftest_replace_in_row(results, "fail\tdriver\tdriver-a\t", needle, "\tpass\t-");
        char* mis_path = format_alloc("%s/misclassified.tsv", root);
        ok = selftest_write(mis_path, misclassified);
        selftest_check(&checks, &failures, ok && strstr(results, needle) != NULL &&
                                              !verify_file_with_suite(mis_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses a contradictory class");
        free(misclassified);
        free(mis_path);
    }
    if (ok)
    {
        const char* needle = "\trun\tpass\tpass\tpass\t-\t-\t-";
        const char* replacement = "\tunsupported\texcluded:invented\texcluded:invented\tnot-c17-or-gnu-only\tinvented\t-\t-";
        char* invented = selftest_replace_in_row(results, "pass\tdriver\tdriver-a\t", needle, replacement);
        char* invented_path = format_alloc("%s/invented.tsv", root);
        ok = selftest_write(invented_path, invented);
        selftest_check(&checks, &failures, ok && strstr(results, needle) != NULL &&
                                              !verify_file_with_suite(invented_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses an invented exclusion against the source directives");
        free(invented);
        free(invented_path);
    }
    if (ok)
    {
        const char* replacement = "skip-option\tdriver\tdriver-b\texecute\t-DSELFTEST_KEEP -DSELFTEST_SKIP\tunsupported\texcluded:skip:selftest option guard\texcluded:skip:selftest option guard\tnot-c17-or-gnu-only\tskip:selftest option guard\tselftest option guard\t-\n";
        char* changed = selftest_replace_row(results, "skip-option\tdriver\tdriver-b\t", replacement);
        char* changed_path = format_alloc("%s/changed-options.tsv", root);
        ok = selftest_write(changed_path, changed);
        selftest_check(&checks, &failures, ok && strstr(results, "skip-option\tdriver\tdriver-b\texecute\t-DSELFTEST_KEEP\trun\tpass\tpass\tpass\t-") != NULL &&
                                              !verify_file_with_suite(changed_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses changed invocation flags with a changed guard result");
        free(changed);
        free(changed_path);
    }
    if (ok)
    {
        const char* needle = "-DSELFTEST_XFAIL_OPT -DSELFTEST_XFAIL_RUN -DSELFTEST_SKIP -DSELFTEST_TARGET_OK=1";
        const char* replacement = "-DSELFTEST_XFAIL_OPT -DSELFTEST_XFAIL_RUN -DSELFTEST_SKIP";
        char* dropped = selftest_replace_in_row(results, "pass\tdriver\tdriver-a\t", needle, replacement);
        char* dropped_path = format_alloc("%s/dropped-options.tsv", root);
        ok = selftest_write(dropped_path, dropped);
        selftest_check(&checks, &failures, ok && strstr(results, needle) != NULL &&
                                              !verify_file_with_suite(dropped_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses a required dg-options flag missing from the row");
        free(dropped);
        free(dropped_path);
    }
    if (ok)
    {
        const char* needle = "compile:signal:11\tcompile:signal:11\tabnormal\t-";
        char* hidden = selftest_replace_in_row(results, "crash\tdriver\tdriver-a\t", needle,
                                               "compile:signal:11\tpass\tabnormal\t-");
        char* hidden_path = format_alloc("%s/hidden-crash.tsv", root);
        ok = selftest_write(hidden_path, hidden);
        selftest_check(&checks, &failures, ok && strstr(results, "\tcompile:signal:11\tcompile:signal:11\tabnormal\t-") != NULL &&
                                              !verify_file_with_suite(hidden_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses a patched success hiding a compiler crash");
        free(hidden);
        free(hidden_path);
    }
    if (ok)
    {
        const char* needle = "run:exit:7\trun:exit:7\tfails";
        char* impossible = selftest_replace_in_row(results, "fail\tdriver\tdriver-a\t", needle, "run:exit:0\trun:exit:0\tfails");
        char* impossible_path = format_alloc("%s/impossible.tsv", root);
        ok = selftest_write(impossible_path, impossible);
        selftest_check(&checks, &failures, ok && strstr(results, needle) != NULL &&
                                              !verify_file_with_suite(impossible_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify rejects impossible run:exit:0 tokens");
        free(impossible);
        free(impossible_path);
    }
    if (ok)
    {
        const char* needle = "run:exit:7\trun:exit:7\tfails\t-";
        char* wrong_ref = selftest_replace_in_row(results, "fail\tdriver\tdriver-a\t", needle, "run:exit:7\trun:exit:7\treference-fails\t-");
        char* wrong_ref_path = format_alloc("%s/wrong-ref.tsv", root);
        ok = selftest_write(wrong_ref_path, wrong_ref);
        selftest_check(&checks, &failures, ok && !verify_file_with_suite(wrong_ref_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses reference-fails when a reference passes");
        free(wrong_ref);
        free(wrong_ref_path);
    }
    if (ok)
    {
        const char* needle = "run:exit:7\trun:exit:7\treference-fails\t-";
        char* missing_ref = selftest_replace_in_row(results, "reference-fail\tdriver\tdriver-a\t", needle, "run:exit:7\trun:exit:7\tfails\t-");
        char* missing_ref_path = format_alloc("%s/missing-ref-class.tsv", root);
        ok = selftest_write(missing_ref_path, missing_ref);
        selftest_check(&checks, &failures, ok && strstr(results, needle) != NULL &&
                                              !verify_file_with_suite(missing_ref_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses fails when every reference fails");
        free(missing_ref);
        free(missing_ref_path);
    }
    if (ok)
    {
        char* missing_compiler = selftest_filter_lines(results, "\tdriver-b\t");
        char* missing_compiler_path = format_alloc("%s/missing-compiler-matrix.tsv", root);
        ok = selftest_write(missing_compiler_path, missing_compiler);
        selftest_check(&checks, &failures, ok && !verify_file_with_suite(missing_compiler_path, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses a whole deleted compiler from the expected matrix");
        free(missing_compiler);
        free(missing_compiler_path);
    }
    if (ok)
    {
        char* fault_missing = format_alloc("%s/missing-suite", root);
        char* fault_pipe = format_alloc("%s/pipe-suite", root);
        char* fault_work = format_alloc("%s/fault-work", root);
        char* missing_output = format_alloc("%s/missing-driver.tsv", root);
        char* pipe_output = format_alloc("%s/pipe-holder.tsv", root);
        ok = make_directory(fault_missing) && make_directory(fault_pipe) && make_directory(fault_work) &&
             selftest_write_path(root, "missing-suite/only.c", "int main(void) { return 0; }\n") &&
             selftest_write_path(root, "pipe-suite/pipe.c", "/* requires_pipe_holder */\nint main(void) { return 0; }\n");
        DriverList missing_drivers = { 0 };
        DriverList pipe_drivers = { 0 };
        Driver missing_driver = { .name = xstrdup("missing"), .path = xstrdup("/nonexistent/gcc-torture-driver"), .reference = false };
        Driver pipe_driver = { .name = xstrdup("pipe-driver"), .path = xstrdup(fake), .reference = false };
        driver_list_add(&missing_drivers, missing_driver);
        driver_list_add(&pipe_drivers, pipe_driver);
        RunConfig missing_config = {
            .suite = fault_missing,
            .output = missing_output,
            .work = fault_work,
            .clang = "clang",
            .linker = "clang",
            .expected_programs = 1,
            .timeout_seconds = BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT,
            .compile_timeout_seconds = 1,
            .jobs = 1,
            .quiet_summary = true,
            .drivers = &missing_drivers,
        };
        RunConfig pipe_config = {
            .suite = fault_pipe,
            .output = pipe_output,
            .work = fault_work,
            .clang = "clang",
            .linker = "clang",
            .expected_programs = 1,
            .timeout_seconds = BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT,
            .compile_timeout_seconds = 1,
            .jobs = 1,
            .quiet_summary = true,
            .drivers = &pipe_drivers,
        };
        const bool missing_failed = ok && !run_suite(&missing_config);
        char* missing_text = missing_failed ? read_text(missing_output, NULL) : NULL;
        selftest_check(&checks, &failures, missing_failed && missing_text != NULL &&
                                              strstr(missing_text, "harness:compile") != NULL &&
                                              strstr(missing_text, "harness-error") != NULL,
                       "a missing compiler is recorded as a harness error and fails the run");
        free(missing_text);
        const bool pipe_failed = ok && !run_suite(&pipe_config);
        char* pipe_text = pipe_failed ? read_text(pipe_output, NULL) : NULL;
        selftest_check(&checks, &failures, pipe_failed && pipe_text != NULL &&
                                              strstr(pipe_text, "harness:compile") != NULL &&
                                              strstr(pipe_text, "harness-error") != NULL,
                       "a compiler descendant holding captured output is bounded as a harness error");
        free(pipe_text);
        char* bad_driver = format_alloc("%s/bad-driver", root);
        char* bad_output = format_alloc("%s/bad-exec.tsv", root);
        bool bad_ready = ok && selftest_write(bad_driver, "#!/nonexistent/selftest-interpreter\nexit 0\n") &&
                         chmod(bad_driver, 0755) == 0;
        DriverList bad_drivers = { 0 };
        Driver bad_driver_entry = { .name = xstrdup("bad-driver"), .path = xstrdup(bad_driver), .reference = false };
        driver_list_add(&bad_drivers, bad_driver_entry);
        RunConfig bad_config = {
            .suite = fault_missing,
            .output = bad_output,
            .work = fault_work,
            .clang = "clang",
            .linker = "clang",
            .expected_programs = 1,
            .timeout_seconds = BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT,
            .compile_timeout_seconds = 1,
            .jobs = 1,
            .quiet_summary = true,
            .drivers = &bad_drivers,
        };
        const bool bad_failed = bad_ready && !run_suite(&bad_config);
        char* bad_text = bad_failed ? read_text(bad_output, NULL) : NULL;
        selftest_check(&checks, &failures, bad_failed && bad_text != NULL &&
                                              strstr(bad_text, "harness:compile") != NULL &&
                                              strstr(bad_text, "harness-error") != NULL &&
                                              strstr(bad_text, "can't execute compiler") != NULL,
                       "a failed child exec is recorded as a harness error, not a compiler result");
        free(bad_text);
        driver_list_clear(&bad_drivers);
        free(bad_driver);
        free(bad_output);
        ProcessResult bad_cwd = { 0 };
        if (bad_ready)
        {
            char* true_arguments[] = { "true", NULL };
            bad_cwd = run_process(true_arguments, "/nonexistent/selftest-cwd", 1000, true, 0);
        }
        selftest_check(&checks, &failures, bad_ready && bad_cwd.launched && bad_cwd.harness_error &&
                                              strstr(bad_cwd.harness_detail, "working directory") != NULL,
                       "a failed child chdir is recorded as a harness error");
        process_result_clear(&bad_cwd);
        ok = ok && missing_failed && pipe_failed && bad_failed && bad_ready;
        driver_list_clear(&missing_drivers);
        driver_list_clear(&pipe_drivers);
        free(fault_missing);
        free(fault_pipe);
        free(fault_work);
        free(missing_output);
        free(pipe_output);
    }
    if (ok)
    {
        char* patched_suite = format_alloc("%s/patched-harness-suite", root);
        char* patched_output = format_alloc("%s/patched-harness.tsv", root);
        ok = make_directory(patched_suite) &&
             selftest_write_path(root, "patched-harness-suite/patched.c",
                                 "/* requires_patched_harness */\nint main(void) { return 0; }\n");
        DriverList patched_drivers = { 0 };
        Driver patched_driver = { .name = xstrdup("patched-driver"), .path = xstrdup(fake), .reference = false };
        driver_list_add(&patched_drivers, patched_driver);
        RunConfig patched_config = {
            .suite = patched_suite,
            .output = patched_output,
            .work = work,
            .clang = "clang",
            .linker = "clang",
            .expected_programs = 1,
            .timeout_seconds = BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT,
            .compile_timeout_seconds = 1,
            .jobs = 1,
            .quiet_summary = true,
            .drivers = &patched_drivers,
        };
        const bool patched_failed = ok && !run_suite(&patched_config);
        char* patched_text = patched_failed ? read_text(patched_output, NULL) : NULL;
        selftest_check(&checks, &failures, patched_failed && patched_text != NULL &&
                                              selftest_row_contains(patched_text, "patched\tdriver\tpatched-driver\t",
                                                                    "\trun\tcompile:refused\tharness:compile\trefused\t-\t") &&
                                              strstr(patched_text, "decl abort") != NULL,
                       "a harness error in the patched observation fails the run and keeps the original class and outcomes");
        free(patched_text);
        ok = ok && patched_failed;
        driver_list_clear(&patched_drivers);
        free(patched_suite);
        free(patched_output);
    }
    if (ok)
    {
        struct rlimit old_limit = { 0, 0 };
        struct rlimit low_limit = { 0, 0 };
        bool limited = getrlimit(RLIMIT_NOFILE, &old_limit) == 0;
        if (limited)
        {
            low_limit = old_limit;
            low_limit.rlim_cur = old_limit.rlim_cur > 32 ? 32 : old_limit.rlim_cur;
            limited = setrlimit(RLIMIT_NOFILE, &low_limit) == 0;
        }
        size_t timeouts = 0;
        for (size_t i = 0; limited && i < 60; i += 1)
        {
            char* arguments[] = { "sleep", "1", NULL };
            ProcessResult timed = run_process(arguments, NULL, 10, true, 0);
            if (timed.timed_out && !timed.harness_error)
            {
                timeouts += 1;
            }
            process_result_clear(&timed);
        }
        if (limited)
        {
            (void)setrlimit(RLIMIT_NOFILE, &old_limit);
        }
        selftest_check(&checks, &failures, limited && timeouts == 60,
                       "repeated captured timeouts under a small fd limit stay bounded and close descriptors");
        ok = ok && limited && timeouts == 60;
    }
    if (ok)
    {
        char* fail_path = format_alloc("%s/suite/fail.c", root);
        unlink(fail_path);
        selftest_check(&checks, &failures, !verify_file_with_suite(output, suite, &drivers, (long long)fixture_programs, false, false),
                       "verify refuses a suite with an omitted program file");
        free(fail_path);
    }
    free(results);
    driver_list_clear(&drivers);
    free(suite);
    free(ieee);
    free(work);
    free(fake);
    free(output);
    remove_path(root);
    printf("gcc-torture --self-test: %zu checks, %zu failures\n", checks, failures);
    return failures == 0 && checks != 0;
}

static char* absolute_executable(const char* path)
{
    char* resolved = NULL;
    if (strchr(path, '/') != NULL)
    {
        resolved = realpath(path, NULL);
        if (resolved == NULL)
        {
            if (path[0] == '/')
            {
                resolved = xstrdup(path);
            }
            else
            {
                char* current = getcwd(NULL, 0);
                resolved = current != NULL ? format_alloc("%s/%s", current, path) : xstrdup(path);
                free(current);
            }
        }
    }
    else
    {
        resolved = xstrdup(path);
    }
    return resolved;
}

static void parse_named_spec(const char* option, const char* spec, char** name, char** path)
{
    const char* equals = strchr(spec, '=');
    if (equals == NULL)
    {
        *name = xstrdup(spec);
        *path = xstrdup("");
    }
    else
    {
        *name = xmalloc((size_t)(equals - spec) + 1);
        memcpy(*name, spec, (size_t)(equals - spec));
        (*name)[equals - spec] = 0;
        *path = xstrdup(equals + 1);
    }
    if ((*name)[0] == 0)
    {
        fatalf("%s needs a non-empty name", option);
    }
}

static void add_cli_driver(DriverList* list, const char* option, const char* spec, bool reference, bool need_path)
{
    char* name = NULL;
    char* path = NULL;
    parse_named_spec(option, spec, &name, &path);
    if (find_driver(list, name) != NULL)
    {
        fatalf("%s: duplicate compiler name %s", option, name);
    }
    if (need_path && path[0] == 0)
    {
        fatalf("%s needs NAME=PATH", option);
    }
    char* resolved = need_path ? absolute_executable(path) : xstrdup(path);
    Driver driver = {
        .name = name,
        .path = resolved,
        .reference = reference,
    };
    driver_list_add(list, driver);
    free(path);
}

static void add_cli_driver_arg(DriverList* list, const char* option, const char* spec)
{
    char* name = NULL;
    char* flag = NULL;
    parse_named_spec(option, spec, &name, &flag);
    Driver* driver = find_driver(list, name);
    if (driver == NULL)
    {
        fatalf("%s: no compiler named %s yet", option, name);
    }
    if (flag[0] == 0)
    {
        fatalf("%s needs NAME=FLAG", option);
    }
    string_list_add(&driver->args, flag);
    free(name);
    free(flag);
}

static long long parse_number_option(const char* option, const char* value)
{
    char* end = NULL;
    errno = 0;
    const long long number = strtoll(value, &end, 10);
    if (errno != 0 || end == value || *end != 0 || number < 0)
    {
        fatalf("%s needs a non-negative integer, not %s", option, value);
    }
    return number;
}

static int run_cli(int argc, char** argv)
{
    DriverList drivers = { 0 };
    const char* suite = NULL;
    const char* output = NULL;
    const char* work = NULL;
    const char* clang = "clang";
    const char* linker = "clang";
    const char* summary = NULL;
    long long expected = -1;
    long long timeout = BUSTER_GCC_TORTURE_DEFAULT_TIMEOUT;
    long long compile_timeout = BUSTER_GCC_TORTURE_COMPILE_TIMEOUT;
    long long jobs = 1;
    bool require_pin = false;
    bool valid = true;
    for (int i = 2; i < argc && valid; i += 1)
    {
        const char* argument = argv[i];
        if (strcmp(argument, "--require-pin") == 0)
        {
            require_pin = true;
        }
        else if (i + 1 < argc && strcmp(argument, "--suite") == 0)
        {
            suite = argv[++i];
        }
        else if (i + 1 < argc && strcmp(argument, "--output") == 0)
        {
            output = argv[++i];
        }
        else if (i + 1 < argc && strcmp(argument, "--work") == 0)
        {
            work = argv[++i];
        }
        else if (i + 1 < argc && strcmp(argument, "--clang") == 0)
        {
            clang = argv[++i];
        }
        else if (i + 1 < argc && strcmp(argument, "--linker") == 0)
        {
            linker = argv[++i];
        }
        else if (i + 1 < argc && strcmp(argument, "--summary") == 0)
        {
            summary = argv[++i];
        }
        else if (i + 1 < argc && strcmp(argument, "--expect-programs") == 0)
        {
            expected = parse_number_option(argument, argv[++i]);
        }
        else if (i + 1 < argc && strcmp(argument, "--timeout") == 0)
        {
            timeout = parse_number_option(argument, argv[++i]);
            if (timeout < 1 || timeout > 600)
            {
                fatalf("--timeout must be between 1 and 600 seconds");
            }
        }
        else if (i + 1 < argc && strcmp(argument, "--compile-timeout") == 0)
        {
            compile_timeout = parse_number_option(argument, argv[++i]);
            if (compile_timeout < 1 || compile_timeout > 600)
            {
                fatalf("--compile-timeout must be between 1 and 600 seconds");
            }
        }
        else if (i + 1 < argc && strcmp(argument, "--jobs") == 0)
        {
            jobs = parse_number_option(argument, argv[++i]);
            if (jobs < 1 || jobs > BUSTER_GCC_TORTURE_WORK_LIMIT)
            {
                fatalf("--jobs must be between 1 and %d", BUSTER_GCC_TORTURE_WORK_LIMIT);
            }
        }
        else if (i + 1 < argc && strcmp(argument, "--driver") == 0)
        {
            add_cli_driver(&drivers, argument, argv[++i], false, true);
        }
        else if (i + 1 < argc && strcmp(argument, "--driver-arg") == 0)
        {
            add_cli_driver_arg(&drivers, argument, argv[++i]);
        }
        else if (i + 1 < argc && strcmp(argument, "--reference") == 0)
        {
            add_cli_driver(&drivers, argument, argv[++i], true, true);
        }
        else if (i + 1 < argc && strcmp(argument, "--reference-arg") == 0)
        {
            add_cli_driver_arg(&drivers, argument, argv[++i]);
        }
        else
        {
            fprintf(stderr, "gcc-torture: unknown or incomplete run option %s\n", argument);
            valid = false;
        }
    }
    if (!valid || suite == NULL || output == NULL)
    {
        if (valid)
        {
            fputs("gcc-torture: run needs --suite EXECUTE and --output FILE\n", stderr);
        }
        valid = false;
    }
    if (valid)
    {
        RunConfig config = {
            .suite = suite,
            .output = output,
            .work = work,
            .clang = clang,
            .linker = linker,
            .summary = summary,
            .expected_programs = expected,
            .timeout_seconds = (int)timeout,
            .compile_timeout_seconds = (int)compile_timeout,
            .jobs = (int)jobs,
            .require_pin = require_pin,
            .quiet_summary = false,
            .drivers = &drivers,
        };
        valid = run_suite(&config);
    }
    driver_list_clear(&drivers);
    return valid ? 0 : 1;
}

static int verify_cli(int argc, char** argv)
{
    int result = 2;
    if (argc < 3)
    {
        fputs("usage: gcc-torture verify FILE --suite EXECUTE [--driver NAME...] [--reference NAME...]\n", stderr);
    }
    else
    {
        const char* result_path = argv[2];
        DriverList drivers = { 0 };
        const char* suite = NULL;
        long long expected = -1;
        bool require_pin = false;
        bool valid = true;
        for (int i = 3; i < argc && valid; i += 1)
        {
            const char* argument = argv[i];
            if (strcmp(argument, "--require-pin") == 0)
            {
                require_pin = true;
            }
            else if (strcmp(argument, "--quiet") == 0)
            {
                // Accepted for scripts; verify still prints failures.
            }
            else if (i + 1 < argc && strcmp(argument, "--suite") == 0)
            {
                suite = argv[++i];
            }
            else if (i + 1 < argc && strcmp(argument, "--expect-programs") == 0)
            {
                expected = parse_number_option(argument, argv[++i]);
            }
            else if (i + 1 < argc && strcmp(argument, "--driver") == 0)
            {
                add_cli_driver(&drivers, argument, argv[++i], false, false);
            }
            else if (i + 1 < argc && strcmp(argument, "--driver-arg") == 0)
            {
                add_cli_driver_arg(&drivers, argument, argv[++i]);
            }
            else if (i + 1 < argc && strcmp(argument, "--reference") == 0)
            {
                add_cli_driver(&drivers, argument, argv[++i], true, false);
            }
            else if (i + 1 < argc && strcmp(argument, "--reference-arg") == 0)
            {
                add_cli_driver_arg(&drivers, argument, argv[++i]);
            }
            else
            {
                fprintf(stderr, "gcc-torture: unknown or incomplete verify option %s\n", argument);
                valid = false;
            }
        }
        if (valid && suite == NULL)
        {
            fputs("gcc-torture: verify needs --suite EXECUTE\n", stderr);
            valid = false;
        }
        if (valid)
        {
            valid = verify_file_with_suite(result_path, suite, drivers.count != 0 ? &drivers : NULL, expected, require_pin, true);
            result = valid ? 0 : 1;
        }
        driver_list_clear(&drivers);
    }
    return result;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = self_test() ? 0 : 1;
    }
    else if (argc >= 2 && strcmp(argv[1], "run") == 0)
    {
        result = run_cli(argc, argv);
    }
    else if (argc >= 2 && strcmp(argv[1], "verify") == 0)
    {
        result = verify_cli(argc, argv);
    }
    else
    {
        fputs("usage: gcc-torture run --suite EXECUTE --output FILE --driver NAME=PATH... [options]\n"
              "       gcc-torture verify FILE --suite EXECUTE [--driver NAME...] [options]\n"
              "       gcc-torture --self-test\n", stderr);
    }
    return result;
}
