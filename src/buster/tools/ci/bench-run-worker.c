// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Native requested-benchmark worker glue for src/buster/tools/ci/bench-run.c. It validates the pinned controller and
// request, prepares the two worktrees under the runner's build budget, runs the recipe groups under the stray observer
// and writes the immutable evidence receipt. Planning and reporting stay in bench-run.c. All command text comes from
// the pinned controller checkout; artifact fields are data, never sourced.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <signal.h>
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
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"

// The Zen 5 version's flags, cmake/BusterSettings.cmake's for BUSTER_HOST_ARCH=znver5 (#5827);
// src/buster/tools/ci/changes.c's self-test keeps them in step.
#define BUSTER_BENCH_WORKER_ZEN5_FLAGS "-march=x86-64-v4", "-maes", "-mgfni", "-mvaes", "-mavx512vbmi", "-mavx512vbmi2", "-mavx512vpopcntdq", "-mavx512bitalg", "-mavx512vnni", "-mtune=znver5"
#define BUSTER_BENCH_WORKER_PATH 4096u

typedef struct GlueText GlueText;
struct GlueText
{
    char* bytes;
    size_t length;
    size_t capacity;
};

typedef struct GlueProcess GlueProcess;
struct GlueProcess
{
    int status;
    int exec_errno;
    int spawn_errno;
};

static volatile sig_atomic_t bench_worker_signal;

static void bench_worker_sighandler(int number)
{
    if (bench_worker_signal == 0)
    {
        bench_worker_signal = number;
    }
}

static void glue_text_free(GlueText* text)
{
    free(text->bytes);
    text->bytes = NULL;
    text->length = 0;
    text->capacity = 0;
}

static void glue_text_clear(GlueText* text)
{
    text->length = 0;
    if (text->bytes != NULL)
    {
        text->bytes[0] = 0;
    }
}

static bool glue_text_reserve(GlueText* text, size_t extra)
{
    bool result = false;
    if (extra <= SIZE_MAX - text->length && text->length <= SIZE_MAX - extra - 1)
    {
        const size_t required = text->length + extra + 1;
        if (required > text->capacity)
        {
            size_t capacity = text->capacity == 0 ? 256 : text->capacity;
            while (capacity < required && capacity <= SIZE_MAX / 2)
            {
                capacity *= 2;
            }
            if (capacity < required)
            {
                capacity = required;
            }
            char* grown = realloc(text->bytes, capacity);
            if (grown != NULL)
            {
                text->bytes = grown;
                text->capacity = capacity;
            }
        }
        if (text->capacity >= required)
        {
            text->bytes[text->length] = 0;
            result = true;
        }
    }
    return result;
}

static bool glue_text_append(GlueText* text, const void* bytes, size_t length)
{
    bool result = glue_text_reserve(text, length);
    if (result)
    {
        if (length != 0)
        {
            memcpy(text->bytes + text->length, bytes, length);
        }
        text->length += length;
        text->bytes[text->length] = 0;
    }
    return result;
}

static bool glue_text_append_format(GlueText* text, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    const int count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    bool result = count >= 0 && glue_text_reserve(text, (size_t)count);
    if (result)
    {
        vsnprintf(text->bytes + text->length, (size_t)count + 1, format, arguments);
        text->length += (size_t)count;
    }
    va_end(arguments);
    return result;
}

static bool glue_text_set(GlueText* text, const char* bytes, size_t length)
{
    glue_text_clear(text);
    bool result = glue_text_append(text, bytes, length);
    return result;
}

static bool glue_read_file(const char* path, GlueText* text)
{
    PerfBuffer buffer = { 0 };
    bool result = perf_read_file(path, &buffer);
    if (result)
    {
        result = glue_text_set(text, buffer.data != NULL ? (const char*)buffer.data : "", buffer.size);
    }
    free(buffer.data);
    return result;
}

static bool glue_write_file(const char* path, const char* bytes, size_t length, bool append)
{
    FILE* file = fopen(path, append ? "ab" : "wb");
    bool result = file != NULL;
    if (file != NULL)
    {
        result = length == 0 || fwrite(bytes, 1, length, file) == length;
        result = fclose(file) == 0 && result;
    }
    return result;
}

static bool glue_copy_file(const char* source, const char* destination)
{
    GlueText text = { 0 };
    bool result = glue_read_file(source, &text) && glue_write_file(destination, text.bytes, text.length, false);
    glue_text_free(&text);
    return result;
}

static bool glue_make_directories(const char* path)
{
    bool result = path[0] != 0 && strlen(path) < BUSTER_BENCH_WORKER_PATH;
    if (result)
    {
        char buffer[BUSTER_BENCH_WORKER_PATH];
        const size_t length = strlen(path);
        memcpy(buffer, path, length + 1);
        for (size_t i = 1; result && i <= length; i += 1)
        {
            if (i == length || buffer[i] == '/')
            {
                const char saved = buffer[i];
                buffer[i] = 0;
                if (buffer[0] != 0 && mkdir(buffer, 0755) != 0 && errno != EEXIST)
                {
                    result = false;
                }
                buffer[i] = saved;
            }
        }
    }
    return result;
}

static int glue_remove_callback(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    (void)status;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void glue_remove_tree(const char* path)
{
    (void)nftw(path, glue_remove_callback, 32, FTW_DEPTH | FTW_PHYS);
}

static bool glue_format_path(char* path, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int count = vsnprintf(path, capacity, format, arguments);
    va_end(arguments);
    bool result = count > 0 && (size_t)count < capacity;
    return result;
}

static bool glue_sha_bytes(const char* bytes, size_t length, char hex[65])
{
    PerfBytes value = {
        .data = (const unsigned char*)bytes,
        .size = length
    };
    bool result = perf_sha256(value, hex);
    return result;
}

static bool glue_sha_file(const char* path, char hex[65])
{
    PerfBuffer buffer = { 0 };
    bool result = perf_read_file(path, &buffer);
    if (result)
    {
        PerfBytes value = {
            .data = buffer.data != NULL ? buffer.data : (const unsigned char*)"",
            .size = buffer.size
        };
        result = perf_sha256(value, hex);
    }
    free(buffer.data);
    return result;
}

static bool glue_hex(const char* value, size_t length, bool allow_leading_zero, bool nonzero)
{
    bool result = length != 0 && (!nonzero || value[0] != '0');
    for (size_t i = 0; result && i < length; i += 1)
    {
        result = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
    }
    (void)allow_leading_zero;
    return result;
}

static bool glue_digits(const char* value, size_t length, bool positive)
{
    bool result = length != 0 && (!positive || value[0] != '0');
    for (size_t i = 0; result && i < length; i += 1)
    {
        result = value[i] >= '0' && value[i] <= '9';
    }
    return result;
}

static bool glue_strip_newlines(GlueText* text)
{
    bool result = text->bytes != NULL;
    if (result)
    {
        while (text->length != 0 && (text->bytes[text->length - 1] == '\n' || text->bytes[text->length - 1] == '\r'))
        {
            text->length -= 1;
        }
        text->bytes[text->length] = 0;
    }
    return result;
}

static void glue_close_fd(int* descriptor)
{
    if (*descriptor >= 0)
    {
        close(*descriptor);
        *descriptor = -1;
    }
}

static bool glue_process(char** argv, const char* cwd, const char* input, size_t input_length, GlueText* capture, const char* output_path, GlueProcess* process)
{
    *process = (GlueProcess) { 0 };
    if (capture != NULL)
    {
        glue_text_clear(capture);
    }
    bool result = false;
    int out_pipe[2] = { -1, -1 };
    int input_pipe[2] = { -1, -1 };
    int exec_pipe[2] = { -1, -1 };
    int null_fd = -1;
    bool setup = pipe2(exec_pipe, O_CLOEXEC) == 0;
    if (setup && input != NULL)
    {
        setup = pipe2(input_pipe, O_CLOEXEC) == 0;
    }
    if (setup && capture != NULL)
    {
        setup = pipe2(out_pipe, O_CLOEXEC) == 0;
    }
    if (setup && output_path != NULL)
    {
        null_fd = open(output_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        setup = null_fd >= 0;
    }
    if (!setup)
    {
        process->spawn_errno = errno != 0 ? errno : EIO;
    }
    const pid_t child = setup ? fork() : -1;
    if (setup && child < 0)
    {
        process->spawn_errno = errno;
    }
    if (child == 0)
    {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        bool ok = cwd == NULL || chdir(cwd) == 0;
        if (ok && input != NULL && dup2(input_pipe[0], STDIN_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && capture != NULL && dup2(out_pipe[1], STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && output_path != NULL)
        {
            if (dup2(null_fd, STDOUT_FILENO) < 0 || dup2(null_fd, STDERR_FILENO) < 0)
            {
                ok = false;
            }
        }
        glue_close_fd(&out_pipe[0]);
        glue_close_fd(&out_pipe[1]);
        glue_close_fd(&input_pipe[0]);
        glue_close_fd(&input_pipe[1]);
        glue_close_fd(&null_fd);
        close(exec_pipe[0]);
        if (ok)
        {
            execvp(argv[0], argv);
        }
        const int code = ok ? errno : EIO;
        const ssize_t written = write(exec_pipe[1], &code, sizeof(code));
        (void)written;
        close(exec_pipe[1]);
        _exit(127);
    }
    if (setup && child > 0)
    {
        glue_close_fd(&out_pipe[1]);
        glue_close_fd(&input_pipe[0]);
        glue_close_fd(&null_fd);
        glue_close_fd(&exec_pipe[1]);
        bool pipes_ok = true;
        if (input != NULL)
        {
            size_t offset = 0;
            while (offset < input_length)
            {
                const ssize_t written = write(input_pipe[1], input + offset, input_length - offset);
                if (written > 0)
                {
                    offset += (size_t)written;
                }
                else if (written < 0 && errno == EINTR)
                {
                    continue;
                }
                else if (written < 0 && (errno == EPIPE || errno == EAGAIN))
                {
                    break;
                }
                else
                {
                    pipes_ok = false;
                    break;
                }
            }
            glue_close_fd(&input_pipe[1]);
        }
        if (capture != NULL && pipes_ok)
        {
            char chunk[65536];
            bool done = false;
            while (!done && pipes_ok)
            {
                const ssize_t got = read(out_pipe[0], chunk, sizeof(chunk));
                if (got > 0)
                {
                    pipes_ok = glue_text_append(capture, chunk, (size_t)got);
                }
                else if (got == 0)
                {
                    done = true;
                }
                else if (errno != EINTR)
                {
                    pipes_ok = false;
                }
            }
        }
        glue_close_fd(&out_pipe[0]);
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            process->status = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
        }
        if (exec_pipe[0] >= 0)
        {
            int code = 0;
            const ssize_t got = read(exec_pipe[0], &code, sizeof(code));
            if (got == (ssize_t)sizeof(code))
            {
                process->exec_errno = code;
            }
        }
        result = pipes_ok && waited == child;
    }
    glue_close_fd(&out_pipe[0]);
    glue_close_fd(&out_pipe[1]);
    glue_close_fd(&input_pipe[0]);
    glue_close_fd(&input_pipe[1]);
    glue_close_fd(&exec_pipe[0]);
    glue_close_fd(&exec_pipe[1]);
    glue_close_fd(&null_fd);
    return result;
}

static bool glue_command(char** argv, const char* cwd, GlueText* capture)
{
    GlueProcess process = { 0 };
    const bool spawned = glue_process(argv, cwd, NULL, 0, capture, NULL, &process);
    bool result = spawned && process.exec_errno == 0 && process.status == 0;
    return result;
}

static bool glue_command_output(char** argv, const char* cwd, const char* output_path, const char* input, size_t input_length)
{
    GlueProcess process = { 0 };
    const bool spawned = glue_process(argv, cwd, input, input_length, NULL, output_path, &process);
    bool result = spawned && process.exec_errno == 0 && process.status == 0;
    return result;
}

typedef struct BenchRequest BenchRequest;
struct BenchRequest
{
    char head[65];
    char head_tree[65];
    char base[65];
    char base_tree[65];
    char controller[65];
    char key[65];
    char recipe[65];
    char selection[65];
    char mode[32];
    char pr[32];
    bool present[10];
};

static int bench_request_field(const char* name)
{
    static const char* const names[] = {
        "head", "head_tree", "base", "base_tree", "controller",
        "key", "recipe", "selection", "mode", "pr"
    };
    int result = -1;
    for (int i = 0; i < 10; i += 1)
    {
        if (strcmp(name, names[i]) == 0)
        {
            result = i;
        }
    }
    return result;
}

static bool bench_request_read(const char* path, BenchRequest* request)
{
    GlueText text = { 0 };
    bool result = glue_read_file(path, &text);
    memset(request, 0, sizeof(*request));
    size_t position = 0;
    while (result && position < text.length)
    {
        const char* line = text.bytes + position;
        const char* newline = strchr(line, '\n');
        const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
        position += length + (newline != NULL);
        if (length == 0)
        {
            continue;
        }
        const char* tab = memchr(line, '\t', length);
        result = tab != NULL && memchr(tab + 1, '\t', length - (size_t)(tab + 1 - line)) == NULL;
        if (result)
        {
            const size_t key_length = (size_t)(tab - line);
            const size_t value_length = length - key_length - 1;
            char name[32];
            if (key_length >= sizeof(name))
            {
                result = false;
            }
            else
            {
                memcpy(name, line, key_length);
                name[key_length] = 0;
                const int field = bench_request_field(name);
                if (field >= 0)
                {
                    result = !request->present[field] && value_length < 65;
                    if (result)
                    {
                        char* destination = field == 0 ? request->head : field == 1 ? request->head_tree : field == 2 ? request->base : field == 3 ? request->base_tree : field == 4 ? request->controller : field == 5 ? request->key : field == 6 ? request->recipe : field == 7 ? request->selection : field == 8 ? request->mode : request->pr;
                        memcpy(destination, tab + 1, value_length);
                        destination[value_length] = 0;
                        request->present[field] = true;
                    }
                }
            }
        }
    }
    for (int i = 0; result && i < 10; i += 1)
    {
        result = request->present[i];
    }
    glue_text_free(&text);
    return result;
}

static bool bench_validate_request(const BenchRequest* request, const char* selection_path, const char* control, const char* block, const char* output)
{
    bool result = strcmp(block, "block-0") >= 0 && strlen(block) == 7 && block[5] == '-' && block[6] >= '0' && block[6] <= '7';
    result = result && strchr(output, '\n') == NULL && strchr(output, '\r') == NULL;
    result = result && glue_digits(request->pr, strlen(request->pr), true);
    result = result && glue_hex(request->head, strlen(request->head), true, false) && strlen(request->head) == 40;
    result = result && glue_hex(request->head_tree, strlen(request->head_tree), true, false) && strlen(request->head_tree) == 40;
    result = result && glue_hex(request->base, strlen(request->base), true, false) && strlen(request->base) == 40;
    result = result && glue_hex(request->base_tree, strlen(request->base_tree), true, false) && strlen(request->base_tree) == 40;
    result = result && glue_hex(request->controller, strlen(request->controller), true, false) && strlen(request->controller) == 40;
    result = result && glue_hex(request->key, strlen(request->key), true, false) && strlen(request->key) == 64;
    result = result && glue_hex(request->recipe, strlen(request->recipe), true, false) && strlen(request->recipe) == 64;
    result = result && glue_hex(request->selection, strlen(request->selection), true, false) && strlen(request->selection) == 64;
    result = result && (strcmp(request->mode, "selected") == 0 || strcmp(request->mode, "named") == 0 || strcmp(request->mode, "compare") == 0 || strcmp(request->mode, "full") == 0);
    char digest[65];
    result = result && glue_sha_file(selection_path, digest) && strcmp(digest, request->selection) == 0;
    GlueText head = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "rev-parse", "HEAD", NULL }, NULL, &head) && glue_strip_newlines(&head) && strcmp(head.bytes, request->controller) == 0;
    glue_text_free(&head);
    GlueText status = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "status", "--porcelain", "--untracked-files=no", NULL }, NULL, &status);
    result = result && status.length == 0;
    glue_text_free(&status);
    GlueText tree = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "rev-parse", "HEAD^{tree}", NULL }, NULL, &tree) && glue_strip_newlines(&tree);
    char control_tree[65] = { 0 };
    if (result)
    {
        memcpy(control_tree, tree.bytes, tree.length + 1);
    }
    glue_text_free(&tree);
    GlueText listing = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "ls-tree", "-rz", (char*)request->controller, "--", ".github/workflows/9700x.yml", "src/buster/tools/ci", "src/buster/tools/dev/performance", "src/buster/tools/dev/profile.c", "src/buster/tools/dev/profile_order.h", NULL }, NULL, &listing);
    result = result && glue_sha_bytes(listing.bytes, listing.length, digest) && strcmp(digest, request->recipe) == 0;
    glue_text_free(&listing);
    (void)control_tree;
    return result;
}

static bool bench_write_groups(const char* blocks_path, const char* block, const char* groups_path)
{
    GlueText blocks = { 0 };
    GlueText groups = { 0 };
    bool result = glue_read_file(blocks_path, &blocks);
    size_t position = 0;
    while (result && position < blocks.length)
    {
        const char* line = blocks.bytes + position;
        const char* newline = strchr(line, '\n');
        const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
        position += length + (newline != NULL);
        const char* tab = memchr(line, '\t', length);
        if (tab != NULL && (size_t)(tab - line) == strlen(block) && memcmp(line, block, strlen(block)) == 0)
        {
            result = glue_text_append(&groups, tab + 1, length - (size_t)(tab + 1 - line)) && glue_text_append(&groups, "\n", 1);
        }
    }
    result = result && groups.length != 0 && glue_write_file(groups_path, groups.bytes, groups.length, false);
    glue_text_free(&blocks);
    glue_text_free(&groups);
    return result;
}

static bool bench_escape_json(FILE* file, const char* value)
{
    bool result = fputc('"', file) != EOF;
    for (size_t i = 0; result && value[i] != 0; i += 1)
    {
        const unsigned char c = (unsigned char)value[i];
        if (c == '"' || c == '\\')
        {
            result = fputc('\\', file) != EOF && fputc(c, file) != EOF;
        }
        else if (c < 0x20)
        {
            result = fprintf(file, "\\u%04x", c) > 0;
        }
        else
        {
            result = fputc(c, file) != EOF;
        }
    }
    result = result && fputc('"', file) != EOF;
    return result;
}

static bool bench_write_record(const char* output, const BenchRequest* request, const char* block, const char* control_tree, const char* status, int exit_status, const char* metrics_path)
{
    char path[BUSTER_BENCH_WORKER_PATH];
    bool result = glue_format_path(path, sizeof(path), "%s/record.json", output);
    GlueText metrics = { 0 };
    result = result && glue_read_file(metrics_path, &metrics);
    // The receipts say which flags each side's wavefront drivers have (#5964); a block that failed earlier has none.
    char receipts_path[BUSTER_BENCH_WORKER_PATH];
    GlueText receipts = { 0 };
    const bool receipted = result && glue_format_path(receipts_path, sizeof(receipts_path), "%s/receipts.tsv", output) &&
                           access(receipts_path, F_OK) == 0 && glue_read_file(receipts_path, &receipts);
    const char* head_flags = receipted && strstr(receipts.bytes, "\nhead_wavefront_flags\tfixed copy\n") != NULL ? "fixed copy" : "tree";
    const char* base_flags = receipted && strstr(receipts.bytes, "\nbase_wavefront_flags\tfixed copy\n") != NULL ? "fixed copy" : "tree";
    glue_text_free(&receipts);
    const char* bundle = getenv("BUSTER_REQUEST_RUNTIME_DIGEST");
    bundle = bundle != NULL ? bundle : "";
    FILE* file = result ? fopen(path, "w") : NULL;
    result = result && file != NULL;
    if (result)
    {
        result = fprintf(file, "{\"version\":1,\"key\":") > 0 && bench_escape_json(file, request->key) &&
                 fprintf(file, ",\"pr\":%s,\"group\":", request->pr) > 0 && bench_escape_json(file, block) &&
                 fprintf(file, ",\"head\":") > 0 && bench_escape_json(file, request->head) &&
                 fprintf(file, ",\"head_tree\":") > 0 && bench_escape_json(file, request->head_tree) &&
                 fprintf(file, ",\"base\":") > 0 && bench_escape_json(file, request->base) &&
                 fprintf(file, ",\"base_tree\":") > 0 && bench_escape_json(file, request->base_tree) &&
                 fprintf(file, ",\"controller\":") > 0 && bench_escape_json(file, request->controller) &&
                 fprintf(file, ",\"control_tree\":") > 0 && bench_escape_json(file, control_tree) &&
                 fprintf(file, ",\"recipe\":") > 0 && bench_escape_json(file, request->recipe) &&
                 fprintf(file, ",\"selection\":") > 0 && bench_escape_json(file, request->selection) &&
                 fprintf(file, ",\"mode\":") > 0 && bench_escape_json(file, request->mode) &&
                 fprintf(file, ",\"status\":") > 0 && bench_escape_json(file, status) &&
                 fprintf(file, ",\"exit_status\":%d,\"metrics\":", exit_status) > 0 && fwrite(metrics.bytes, 1, metrics.length, file) == metrics.length &&
                 fprintf(file, ",\"qualification\":") > 0 && bench_escape_json(file, strcmp(status, "complete") == 0 ? "bounded native smoke passed for both binaries" : "incomplete; no performance qualification") &&
                 fprintf(file, ",\"bundle_runtime_sha256\":") > 0 && bench_escape_json(file, bundle) &&
                 (!receipted || fprintf(file, ",\"wavefront_flags\":{\"head\":\"%s\",\"base\":\"%s\"}", head_flags, base_flags) > 0) &&
                 fputs(",\"limitations\":[", file) > 0;
        if (result && strcmp(bundle, "") == 0)
        {
            result = fputs("\"Host preparation repeats per block for this request\",", file) > 0;
        }
        if (result)
        {
            result = fputs("\"Interrupted blocks are incomplete; no resumable transport is claimed (#2036)\",\"The shared lock excludes cooperating jobs only; process snapshots cannot rule out transient interference\",\"An informational measurement does not replace hosted correctness or certify a regression budget\"]}", file) > 0;
        }
        result = fclose(file) == 0 && result;
    }
    glue_text_free(&metrics);
    return result;
}

static int bench_wait_child(pid_t child)
{
    int status = 0;
    int result = 1;
    bool stopped = false;
    for (;;)
    {
        const pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child)
        {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
            break;
        }
        if (waited < 0 && errno != EINTR)
        {
            result = 1;
            break;
        }
        if (bench_worker_signal != 0 && !stopped)
        {
            kill(child, SIGTERM);
            stopped = true;
        }
        const struct timespec pause = { .tv_nsec = 10000000 };
        nanosleep(&pause, NULL);
    }
    if (bench_worker_signal != 0)
    {
        result = 128 + bench_worker_signal;
    }
    return result;
}

static int bench_supervise(char** argv, const char* output_path)
{
    int result = 1;
    int output = open(output_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const pid_t child = output >= 0 ? fork() : -1;
    if (child == 0)
    {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        if (dup2(output, STDOUT_FILENO) < 0 || dup2(output, STDERR_FILENO) < 0)
        {
            _exit(125);
        }
        if (output > STDERR_FILENO)
        {
            close(output);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (output >= 0)
    {
        close(output);
    }
    if (child > 0)
    {
        result = bench_wait_child(child);
    }
    return result;
}

static int bench_string_compare(const void* left, const void* right)
{
    return strcmp(*(const char* const*)left, *(const char* const*)right);
}

static bool bench_sha256sums(const char* output)
{
    GlueText listing = { 0 };
    bool result = glue_command((char*[]) { "find", ".", "-type", "f", "!", "-name", "SHA256SUMS", "-print0", NULL }, output, &listing);
    char** paths = NULL;
    size_t count = 0;
    size_t capacity = 0;
    size_t position = 0;
    while (result && position < listing.length)
    {
        const char* path = listing.bytes + position;
        const size_t length = strlen(path);
        if (length != 0)
        {
            if (count == capacity)
            {
                capacity = capacity == 0 ? 32 : capacity * 2;
                char** grown = realloc(paths, capacity * sizeof(*paths));
                result = grown != NULL;
                paths = grown != NULL ? grown : paths;
            }
            if (result)
            {
                char* copy = malloc(length + 1);
                result = copy != NULL;
                if (result)
                {
                    memcpy(copy, path, length + 1);
                    paths[count++] = copy;
                }
            }
        }
        position += length + 1;
    }
    if (result && count > 1)
    {
        qsort(paths, count, sizeof(*paths), bench_string_compare);
    }
    char sums_path[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(sums_path, sizeof(sums_path), "%s/SHA256SUMS", output);
    FILE* sums = result ? fopen(sums_path, "w") : NULL;
    result = result && sums != NULL;
    for (size_t i = 0; result && i < count; i += 1)
    {
        char path[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(path, sizeof(path), "%s/%s", output, paths[i][2] == 0 ? "." : paths[i]);
        char hex[65];
        result = result && glue_sha_file(path, hex) && fprintf(sums, "%s  %s\n", hex, paths[i]) > 0;
    }
    if (sums != NULL)
    {
        result = fclose(sums) == 0 && result;
    }
    for (size_t i = 0; i < count; i += 1)
    {
        free(paths[i]);
    }
    free(paths);
    glue_text_free(&listing);
    return result;
}

static bool bench_verify_runtime(const char* builds, const char* digest)
{
    bool valid = digest != NULL && strlen(digest) == 64;
    for (size_t i = 0; valid && i < 64; i += 1)
    {
        valid = (digest[i] >= '0' && digest[i] <= '9') || (digest[i] >= 'a' && digest[i] <= 'f');
    }
    char manifest[BUSTER_BENCH_WORKER_PATH];
    if (valid)
    {
        valid = glue_format_path(manifest, sizeof(manifest), "%s/runtime.sha256", builds);
    }
    char actual[65];
    if (valid)
    {
        valid = glue_sha_file(manifest, actual) && strcmp(actual, digest) == 0;
    }
    if (valid)
    {
        char* arguments[] = { "sha256sum", "--check", "--status", manifest, NULL };
        GlueText capture = { 0 };
        valid = glue_command(arguments, NULL, &capture);
        glue_text_free(&capture);
    }
    return valid;
}

static bool bench_build_worker_tool(const char* control, const char* work, char tool[BUSTER_BENCH_WORKER_PATH]);
static bool bench_setup_benchpress_tool(const char* control, const char* work, char tool[BUSTER_BENCH_WORKER_PATH]);

static bool bench_outer(const BenchRequest* request, const char* request_path, const char* selection_path, const char* block, const char* output_path, bool validate)
{
    bool result = true;
    const char* runner_temp = getenv("RUNNER_TEMP");
    if (runner_temp == NULL || runner_temp[0] == 0)
    {
        runner_temp = "/tmp";
    }
    char work[BUSTER_BENCH_WORKER_PATH];
    const int work_size = snprintf(work, sizeof(work), "%s/bench-request.XXXXXXXX", runner_temp);
    result = work_size > 0 && (size_t)work_size < sizeof(work) && mkdtemp(work) != NULL;
    char plan[BUSTER_BENCH_WORKER_PATH];
    char blocks[BUSTER_BENCH_WORKER_PATH];
    char plan_tsv[BUSTER_BENCH_WORKER_PATH];
    char matrix[BUSTER_BENCH_WORKER_PATH];
    char groups[BUSTER_BENCH_WORKER_PATH];
    char control_path[BUSTER_BENCH_WORKER_PATH];
    const char* control = getenv("BENCH_CONTROL");
    if (control == NULL || control[0] == 0)
    {
        control = ".";
    }
    result = result && realpath(control, control_path) != NULL;
    const char* planner = getenv("BENCH_PLANNER");
    result = result && planner != NULL && planner[0] != 0;
    result = result && glue_format_path(plan, sizeof(plan), "%s/plan", work) &&
             glue_format_path(blocks, sizeof(blocks), "%s/blocks.tsv", plan) &&
             glue_format_path(plan_tsv, sizeof(plan_tsv), "%s/plan.tsv", plan) &&
             glue_format_path(matrix, sizeof(matrix), "%s/matrix.json", output_path) &&
             glue_format_path(groups, sizeof(groups), "%s/groups.txt", output_path);
    if (result)
    {
        GlueProcess process = { 0 };
        char workflow[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(workflow, sizeof(workflow), "%s/.github/workflows/9700x.yml", control_path);
        char* plan_args[] = {
            (char*)planner, "plan", "--mode", (char*)request->mode, "--selection", (char*)selection_path,
            "--workflow", workflow, "--directory", plan, NULL
        };
        GlueText matrix_text = { 0 };
        result = result && glue_command(plan_args, NULL, &matrix_text) && glue_write_file(matrix, matrix_text.bytes, matrix_text.length, false);
        glue_text_free(&matrix_text);
        (void)process;
    }
    if (result)
    {
        result = bench_write_groups(blocks, block, groups);
    }
    if (result)
    {
        char destination[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(destination, sizeof(destination), "%s/plan.tsv", output_path) && glue_copy_file(plan_tsv, destination);
        result = result && glue_format_path(destination, sizeof(destination), "%s/blocks.tsv", output_path) && glue_copy_file(blocks, destination);
    }
    if (result && validate)
    {
        glue_remove_tree(work);
    }
    if (result && !validate)
    {
    char budget[BUSTER_BENCH_WORKER_PATH];
    char native_log[BUSTER_BENCH_WORKER_PATH];
    char self[BUSTER_BENCH_WORKER_PATH];
    const ssize_t self_length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    result = result && self_length > 0 && (size_t)self_length < sizeof(self);
    if (result)
    {
        self[self_length] = 0;
        result = glue_format_path(budget, sizeof(budget), "%s/build-budget", work) &&
                 glue_format_path(native_log, sizeof(native_log), "%s/native.log", output_path);
        const char* compiler = getenv("CC");
        compiler = compiler != NULL && compiler[0] != 0 ? compiler : "clang";
        char source[BUSTER_BENCH_WORKER_PATH];
        result = result && glue_format_path(source, sizeof(source), "%s/src/buster/tools/ci/build-budget.c", control_path);
        result = result && glue_command((char*[]) { (char*)compiler, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", source, "-o", budget, NULL }, NULL, NULL);
    }
    const char* remove_names[] = {
        "GH_TOKEN", "GITHUB_TOKEN", "GH_ENTERPRISE_TOKEN", "GITHUB_ENTERPRISE_TOKEN", "ACTIONS_ID_TOKEN_REQUEST_TOKEN",
        "BASH_ENV", "ENV", "LD_PRELOAD", "BUSTER_PERFORMANCE_URL"
    };
    for (size_t i = 0; i < sizeof(remove_names) / sizeof(*remove_names); i += 1)
    {
        unsetenv(remove_names[i]);
    }
    int status = 1;
    struct sigaction action = { .sa_handler = bench_worker_sighandler };
    sigemptyset(&action.sa_mask);
    bool simple_ok = result && sigaction(SIGINT, &action, NULL) == 0 && sigaction(SIGTERM, &action, NULL) == 0 && sigaction(SIGHUP, &action, NULL) == 0;
    if (simple_ok)
    {
        bench_worker_signal = 0;
        setenv("BENCH_WORK", work, 1);
        const char* bound = strcmp(request->mode, "full") == 0 ? "1380s" : "1080s";
        char* arguments[] = {
            "timeout", "--kill-after=20s", (char*)bound, budget, "build", self, "--inside",
            (char*)request_path, (char*)selection_path, (char*)block, (char*)output_path, NULL
        };
        status = bench_supervise(arguments, native_log);
    }
    else
    {
        status = 1;
    }
    sigaction(SIGINT, NULL, NULL);
    if (result)
    {
        char build_directory[BUSTER_BENCH_WORKER_PATH];
        char build_outputs[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(build_directory, sizeof(build_directory), "%s/build-directory", work) &&
                 glue_format_path(build_outputs, sizeof(build_outputs), "%s/build.outputs", work);
        if (result && access(build_directory, F_OK) != 0 && access(build_outputs, F_OK) == 0)
        {
            GlueText outputs = { 0 };
            if (glue_read_file(build_outputs, &outputs))
            {
                GlueText directory = { 0 };
                size_t position = 0;
                while (position < outputs.length)
                {
                    const char* line = outputs.bytes + position;
                    const char* newline = strchr(line, '\n');
                    const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
                    position += length + (newline != NULL);
                    if (length > 10 && memcmp(line, "directory=", 10) == 0)
                    {
                        glue_text_set(&directory, line + 10, length - 10);
                    }
                }
                if (directory.length != 0)
                {
                    glue_write_file(build_directory, directory.bytes, directory.length, false);
                }
                glue_text_free(&directory);
            }
            glue_text_free(&outputs);
        }
        GlueText build_path_text = { 0 };
        if (glue_read_file(build_directory, &build_path_text) && build_path_text.length != 0)
        {
            char tool[BUSTER_BENCH_WORKER_PATH];
            char control_env[BUSTER_BENCH_WORKER_PATH + 64];
            char head_root[BUSTER_BENCH_WORKER_PATH];
            bool tool_ok = bench_build_worker_tool(control_path, work, tool) &&
                           glue_format_path(control_env, sizeof(control_env), "BUSTER_BUILD_BENCHMARKS_CONTROL=%s", control_path);
            glue_format_path(head_root, sizeof(head_root), "%s/head", work);
            GlueText log = { 0 };
            if (!glue_read_file(native_log, &log))
            {
                glue_write_file(native_log, "", 0, false);
            }
            char* cleanup[] = { "env", control_env, tool, "--source-root", head_root, "cleanup", build_path_text.bytes, NULL };
            GlueProcess process = { 0 };
            if (!tool_ok || !glue_process(cleanup, NULL, NULL, 0, &log, NULL, &process) || process.exec_errno != 0 || process.status != 0)
            {
                status = 1;
            }
            glue_write_file(native_log, log.bytes, log.length, false);
            glue_text_free(&log);
        }
        glue_text_free(&build_path_text);
        const char* trees[] = { "recipe", "head" };
        for (size_t i = 0; i < 2; i += 1)
        {
            char tree[BUSTER_BENCH_WORKER_PATH];
            char git_marker[BUSTER_BENCH_WORKER_PATH];
            glue_format_path(tree, sizeof(tree), "%s/%s", work, trees[i]);
            glue_format_path(git_marker, sizeof(git_marker), "%s/.git", tree);
            if (access(git_marker, F_OK) == 0)
            {
                GlueText log = { 0 };
                glue_read_file(native_log, &log);
                char* remove_args[] = { "git", "-C", control_path, "worktree", "remove", "--force", tree, NULL };
                GlueProcess process = { 0 };
                if (!glue_process(remove_args, NULL, NULL, 0, &log, NULL, &process) || process.exec_errno != 0 || process.status != 0)
                {
                    status = 1;
                }
                glue_write_file(native_log, log.bytes, log.length, false);
                glue_text_free(&log);
            }
        }
    }
    char metrics_path[BUSTER_BENCH_WORKER_PATH];
    bool metrics_ok = glue_format_path(metrics_path, sizeof(metrics_path), "%s/metrics.json", output_path) && access(metrics_path, F_OK) == 0;
    if (!metrics_ok)
    {
        glue_write_file(metrics_path, "[]\n", 3, false);
    }
    const char* status_name = status == 0 && metrics_ok ? "complete" : "invalid_incomplete";
    char control_path_text[BUSTER_BENCH_WORKER_PATH];
    GlueText control_tree = { 0 };
    glue_command((char*[]) { "git", "-C", (char*)control_path, "rev-parse", "HEAD^{tree}", NULL }, NULL, &control_tree);
    glue_strip_newlines(&control_tree);
    snprintf(control_path_text, sizeof(control_path_text), "%s", control_tree.bytes != NULL ? control_tree.bytes : "");
    glue_text_free(&control_tree);
    if (!bench_write_record(output_path, request, block, control_path_text, status_name, status, metrics_path) ||
        !bench_sha256sums(output_path))
    {
        status = status == 0 ? 1 : status;
    }
    char record_path[BUSTER_BENCH_WORKER_PATH];
    GlueText record_text = { 0 };
    if (glue_format_path(record_path, sizeof(record_path), "%s/record.json", output_path) && glue_read_file(record_path, &record_text))
    {
        fwrite(record_text.bytes, 1, record_text.length, stdout);
        fflush(stdout);
    }
    glue_text_free(&record_text);
    glue_remove_tree(work);
    result = status == 0;
    }
    return result;
}

static bool bench_build_worker_tool(const char* control, const char* work, char tool[BUSTER_BENCH_WORKER_PATH])
{
    bool result = glue_format_path(tool, BUSTER_BENCH_WORKER_PATH, "%s/build-benchmarks", work);
    if (result && access(tool, X_OK) != 0)
    {
        char source[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(source, sizeof(source), "%s/src/buster/tools/ci/build-benchmarks.c", control) &&
                 glue_command((char*[]) { "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", source, "-o", tool, NULL }, NULL, NULL);
    }
    return result;
}

static bool bench_setup_benchpress_tool(const char* control, const char* work, char tool[BUSTER_BENCH_WORKER_PATH])
{
    bool result = glue_format_path(tool, BUSTER_BENCH_WORKER_PATH, "%s/setup-benchpress", work);
    if (result && access(tool, X_OK) != 0)
    {
        char source[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(source, sizeof(source), "%s/src/buster/tools/ci/setup-benchpress.c", control) &&
                 glue_command((char*[]) { "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", source, "-o", tool, NULL }, NULL, NULL);
    }
    return result;
}

static bool bench_inner_read_env(const char* path, const char* first, const char* second, bool allow_other)
{
    GlueText text = { 0 };
    bool result = glue_read_file(path, &text);
    size_t position = 0;
    while (result && position < text.length)
    {
        const char* line = text.bytes + position;
        const char* newline = strchr(line, '\n');
        const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
        position += length + (newline != NULL);
        if (length == 0)
        {
            continue;
        }
        const char* equals = memchr(line, '=', length);
        result = equals != NULL;
        if (result)
        {
            const size_t name_length = (size_t)(equals - line);
            const char* name = line;
            if (name_length == strlen(first) && memcmp(name, first, name_length) == 0)
            {
                setenv(first, equals + 1, 1);
            }
            else if (second != NULL && name_length == strlen(second) && memcmp(name, second, name_length) == 0)
            {
                setenv(second, equals + 1, 1);
            }
            else if (!allow_other)
            {
                result = false;
            }
        }
    }
    glue_text_free(&text);
    return result;
}

static bool bench_inner_prepare(const char* control, const char* work, const BenchRequest* request, const char* output)
{
    bool result = true;
    GlueText value = { 0 };
    result = result && glue_command((char*[]) { "uname", "-s", NULL }, NULL, &value) && glue_strip_newlines(&value) && strcmp(value.bytes, "Linux") == 0;
    glue_text_free(&value);
    result = result && glue_command((char*[]) { "uname", "-m", NULL }, NULL, &value) && glue_strip_newlines(&value) && strcmp(value.bytes, "x86_64") == 0;
    glue_text_free(&value);
    GlueText cpuinfo = { 0 };
    result = result && glue_read_file("/proc/cpuinfo", &cpuinfo) && strstr(cpuinfo.bytes, "AMD Ryzen 7 9700X") != NULL;
    glue_text_free(&cpuinfo);
    char load_before[BUSTER_BENCH_WORKER_PATH];
    char processes_before[BUSTER_BENCH_WORKER_PATH];
    char lock_owner[BUSTER_BENCH_WORKER_PATH];
    char host_file[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(load_before, sizeof(load_before), "%s/load-before.txt", output) &&
             glue_format_path(processes_before, sizeof(processes_before), "%s/processes-before.txt", output) &&
             glue_format_path(lock_owner, sizeof(lock_owner), "%s/lock-owner.txt", output) &&
             glue_format_path(host_file, sizeof(host_file), "%s/host.txt", output);
    if (result)
    {
        GlueText load = { 0 };
        result = glue_read_file("/proc/loadavg", &load) && glue_write_file(load_before, load.bytes, load.length, false);
        glue_text_free(&load);
        result = result && glue_command_output((char*[]) { "ps", "-eo", "psr,pcpu,pid,etimes,user,comm", "--sort=-pcpu", NULL }, NULL, processes_before, NULL, 0);
    }
    if (result)
    {
        GlueText owner = { 0 };
        result = glue_read_file("/var/lib/buster-9700x/owner", &owner) && glue_write_file(lock_owner, owner.bytes, owner.length, false);
        glue_text_free(&owner);
    }
    setenv("BUSTER_HOST_ARCH", "znver5", 1);
    setenv("BUSTER_DEBUG_INFO", "0", 1);
    setenv("BUSTER_EXIT_HELPER", "0", 1);
    const char* cache = getenv("XDG_CACHE_HOME");
    if (cache == NULL || cache[0] == 0)
    {
        const char* home = getenv("HOME");
        home = home != NULL ? home : ".";
        char computed[BUSTER_BENCH_WORKER_PATH];
        glue_format_path(computed, sizeof(computed), "%s/.cache/buster/ci", home);
        setenv("BUSTER_CI_CACHE", computed, 1);
    }
    else
    {
        char computed[BUSTER_BENCH_WORKER_PATH];
        glue_format_path(computed, sizeof(computed), "%s/buster/ci", cache);
        setenv("BUSTER_CI_CACHE", computed, 1);
    }
    char env_path[BUSTER_BENCH_WORKER_PATH];
    char path_file[BUSTER_BENCH_WORKER_PATH];
    char outputs_file[BUSTER_BENCH_WORKER_PATH];
    char setup_tool[BUSTER_BENCH_WORKER_PATH];
    char setup_control_env[BUSTER_BENCH_WORKER_PATH + 64];
    result = result && glue_format_path(env_path, sizeof(env_path), "%s/setup.env", work) &&
             glue_format_path(path_file, sizeof(path_file), "%s/setup.path", work) &&
             glue_format_path(outputs_file, sizeof(outputs_file), "%s/build.outputs", work) &&
             bench_setup_benchpress_tool(control, work, setup_tool) &&
             glue_format_path(setup_control_env, sizeof(setup_control_env), "BUSTER_SOURCE_ROOT=%s", control);
    setenv("GITHUB_ENV", env_path, 1);
    setenv("GITHUB_PATH", path_file, 1);
    setenv("GITHUB_OUTPUT", outputs_file, 1);
    result = result && glue_write_file(env_path, "", 0, false) && glue_write_file(path_file, "", 0, false) && glue_write_file(outputs_file, "", 0, false);
    result = result && glue_command((char*[]) { "env", setup_control_env, setup_tool, NULL }, NULL, NULL);
    GlueText paths = { 0 };
    result = result && glue_read_file(path_file, &paths);
    if (result)
    {
        GlueText path = { 0 };
        const char* current_path = getenv("PATH");
        size_t position = 0;
        while (result && position < paths.length)
        {
            const char* line = paths.bytes + position;
            const char* newline = strchr(line, '\n');
            const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
            position += length + (newline != NULL);
            result = length > 0 && line[0] == '/' && memchr(line, '\r', length) == NULL;
            if (result)
            {
                glue_text_set(&path, line, length);
                glue_text_append_format(&path, ":%s", current_path != NULL ? current_path : "");
                setenv("PATH", path.bytes, 1);
                current_path = getenv("PATH");
            }
        }
        glue_text_free(&path);
    }
    glue_text_free(&paths);
    result = result && bench_inner_read_env(env_path, "BUSTER_CLANG_RESOURCE_DIR", "LD_LIBRARY_PATH", false);
    GlueText version = { 0 };
    result = result && glue_command((char*[]) { "clang", "-dumpversion", NULL }, NULL, &version) && glue_strip_newlines(&version) && strcmp(version.bytes, "23.1.4") == 0;
    glue_text_free(&version);
    char include[BUSTER_BENCH_WORKER_PATH];
    char source_path[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(include, sizeof(include), "%s/src/buster/isa.h", control) &&
             glue_format_path(source_path, sizeof(source_path), "%s/src", control) &&
             glue_command((char*[]) { "clang", BUSTER_BENCH_WORKER_ZEN5_FLAGS, "-I", source_path, "-E", "-include", include, "-x", "c", "/dev/null", "-o", "/dev/null", NULL }, NULL, NULL);
    (void)host_file;
    (void)request;
    return result;
}

static bool bench_inner_sources(const char* control, const char* work, const BenchRequest* request, const char* output)
{
    bool result = true;
    char head_root[BUSTER_BENCH_WORKER_PATH];
    char base_root[BUSTER_BENCH_WORKER_PATH];
    char recipe_root[BUSTER_BENCH_WORKER_PATH];
    char build_env[BUSTER_BENCH_WORKER_PATH];
    glue_format_path(head_root, sizeof(head_root), "%s/head", work);
    glue_format_path(base_root, sizeof(base_root), "%s/base", work);
    glue_format_path(recipe_root, sizeof(recipe_root), "%s/recipe", work);
    glue_format_path(build_env, sizeof(build_env), "%s/build.env", work);
    const char* commits[] = { request->head, request->base };
    for (size_t i = 0; result && i < 2; i += 1)
    {
        char lookup[96];
        snprintf(lookup, sizeof(lookup), "%s^{commit}", commits[i]);
        GlueText exists = { 0 };
        result = glue_command((char*[]) { "git", "-C", (char*)control, "cat-file", "-e", lookup, NULL }, NULL, &exists);
        glue_text_free(&exists);
        if (result)
        {
            continue;
        }
        result = true;
        setenv("GIT_TERMINAL_PROMPT", "0", 1);
        GlueText err = { 0 };
        result = glue_command_output((char*[]) { "timeout", "--kill-after=5s", "60s", "git", "-C", (char*)control, "-c", "credential.helper=", "-c", "http.extraHeader=", "fetch", "--no-tags", "--no-recurse-submodules", "--depth=1", "https://github.com/buster14a/buster.git", (char*)commits[i], NULL }, NULL, "/dev/null", NULL, 0);
        glue_text_free(&err);
    }
    GlueText tree = { 0 };
    char head_tree[65] = { 0 };
    char base_tree[65] = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "rev-parse", "HEAD^{tree}", NULL }, NULL, &tree);
    glue_text_free(&tree);
    (void)head_tree;
    (void)base_tree;
    const char* wrappers[] = { "worktree", "add", "--detach" };
    (void)wrappers;
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "worktree", "add", "--detach", recipe_root, (char*)request->controller, NULL }, NULL, NULL);
    setenv("GITHUB_ENV", build_env, 1);
    result = result && glue_write_file(build_env, "", 0, false);
    if (result && strcmp(getenv("BUSTER_REQUEST_BUNDLE") != NULL ? getenv("BUSTER_REQUEST_BUNDLE") : "false", "true") == 0)
    {
        const char* builds = getenv("BUSTER_REQUEST_RUNTIME");
        const char* digest = getenv("BUSTER_REQUEST_RUNTIME_DIGEST");
        result = builds != NULL && digest != NULL && bench_verify_runtime(builds, digest);
        if (result)
        {
            const char* slash = strrchr(builds, '/');
            if (slash != NULL)
            {
                char parent[BUSTER_BENCH_WORKER_PATH];
                const size_t parent_length = (size_t)(slash - builds);
                memcpy(parent, builds, parent_length);
                parent[parent_length] = 0;
                glue_format_path(head_root, sizeof(head_root), "%s/head", parent);
                glue_format_path(base_root, sizeof(base_root), "%s/base", builds);
                char* builds_base = getenv("BUSTER_BENCHMARK_BUILDS");
                if (builds_base == NULL)
                {
                    setenv("BUSTER_BENCHMARK_BUILDS", builds, 1);
                }
                setenv("BUSTER_BUNDLE_RUNTIME_DIGEST", digest, 1);
            }
        }
    }
    else if (result)
    {
        result = result && glue_command((char*[]) { "git", "-C", (char*)control, "worktree", "add", "--detach", head_root, (char*)request->head, NULL }, NULL, NULL);
        setenv("AB_BASE_SHA", request->base, 1);
        setenv("PAIRED_BASE", request->base, 1);
        setenv("GITHUB_EVENT_NAME", "workflow_dispatch", 1);
        char build_tool[BUSTER_BENCH_WORKER_PATH];
        char build_control_env[BUSTER_BENCH_WORKER_PATH + 64];
        result = result && bench_build_worker_tool(control, work, build_tool) &&
                 glue_format_path(build_control_env, sizeof(build_control_env), "BUSTER_BUILD_BENCHMARKS_CONTROL=%s", control);
        result = result && glue_command((char*[]) { "env", build_control_env, build_tool, "--source-root", head_root, NULL }, NULL, NULL);
        result = result && bench_inner_read_env(build_env, "BUSTER_COMPILER", "BUSTER_BENCHMARK_BUILDS", false);
        if (result)
        {
            const char* builds = getenv("BUSTER_BENCHMARK_BUILDS");
            char directory_file[BUSTER_BENCH_WORKER_PATH];
            glue_format_path(directory_file, sizeof(directory_file), "%s/build-directory", work);
            GlueText text = { 0 };
            result = builds != NULL && glue_text_append_format(&text, "%s\n", builds) && glue_write_file(directory_file, text.bytes, text.length, false);
            glue_text_free(&text);
            if (result)
            {
                glue_format_path(base_root, sizeof(base_root), "%s/base", builds);
            }
        }
    }
    if (result)
    {
        setenv("BENCH_HEAD_ROOT", head_root, 1);
        setenv("BENCH_BASE_ROOT", base_root, 1);
    }
    (void)output;
    return result;
}

// Builds the wavefront recipe's harness, wf_bench, into `tool` from the controller, whose recipe it runs: a head's own
// can be from before a mode the recipe asks for (--corpora, #5992), and doesn't supply its own measurements either way.
static bool bench_wavefront_harness(const char* control, const char* compiler, const char* tool)
{
    char source[BUSTER_BENCH_WORKER_PATH];
    return glue_format_path(source, sizeof(source), "%s/src/buster/tools/dev/bench.c", control) &&
           glue_command((char*[]) { (char*)compiler, "-O2", "-Wall", "-Wextra", "-Werror", source, "-o", (char*)tool, "-lm", NULL }, NULL, NULL);
}

static bool bench_inner_checks(const char* control, const char* work, const char* output, const BenchRequest* request, const char* common, const char* head_root, const char* base_root, const char* head_real, const char* base_real)
{
    (void)work;
    bool result = true;
    GlueText head_head = { 0 };
    GlueText base_head = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)head_root, "rev-parse", "HEAD", NULL }, NULL, &head_head) && glue_strip_newlines(&head_head) && strcmp(head_head.bytes, request->head) == 0;
    result = result && glue_command((char*[]) { "git", "-C", (char*)base_root, "rev-parse", "HEAD", NULL }, NULL, &base_head) && glue_strip_newlines(&base_head) && strcmp(base_head.bytes, request->base) == 0;
    glue_text_free(&head_head);
    glue_text_free(&base_head);
    // The harness that measures is the base's own. Both have today's places: a request for a revision from before #6269's move isn't admitted
    // (bench-request-worker.c, is_before_move).
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "diff", "--exit-code", (char*)request->base, (char*)request->controller, "--", "src/buster/tools/dev/profile.c", "src/buster/tools/dev/profile_order.h", NULL }, NULL, NULL);
    if (result && strcmp(request->mode, "compare") == 0)
    {
        result = glue_command((char*[]) { "git", "-C", (char*)control, "diff", "--exit-code", (char*)request->base, (char*)request->head, "--", "src/buster/tools/dev/*benchmark*.c", "src/buster/tools/dev/*measure*.c", "src/buster/tools/dev/profile.c", "src/buster/tools/dev/profile_order.h", NULL }, NULL, NULL);
    }
    char head_sha[65];
    char base_sha[65];
    result = result && glue_sha_file(head_real, head_sha) && glue_sha_file(base_real, base_sha);
    char config_tool[BUSTER_BENCH_WORKER_PATH];
    char config_control_env[BUSTER_BENCH_WORKER_PATH + 64];
    char config_head[BUSTER_BENCH_WORKER_PATH] = { 0 };
    char config_base[BUSTER_BENCH_WORKER_PATH] = { 0 };
    result = result && bench_build_worker_tool(control, work, config_tool) &&
             glue_format_path(config_control_env, sizeof(config_control_env), "BUSTER_BUILD_BENCHMARKS_CONTROL=%s", control);
    GlueText head_config = { 0 };
    GlueText base_config = { 0 };
    result = result && glue_command((char*[]) { "env", config_control_env, config_tool, "--source-root", (char*)head_root, "config-id", (char*)request->head, NULL }, NULL, &head_config) && glue_strip_newlines(&head_config);
    result = result && glue_command((char*[]) { "env", config_control_env, config_tool, "--source-root", (char*)head_root, "config-id", (char*)request->base, NULL }, NULL, &base_config) && glue_strip_newlines(&base_config);
    if (result)
    {
        memcpy(config_head, head_config.bytes, head_config.length + 1);
        memcpy(config_base, base_config.bytes, base_config.length + 1);
    }
    glue_text_free(&head_config);
    glue_text_free(&base_config);
    // Whether each side's wavefront drivers have its own flags or build-benchmarks' fixed copy (#5964).
    GlueText head_flags = { 0 };
    GlueText base_flags = { 0 };
    result = result && glue_command((char*[]) { config_tool, "driver-flags", (char*)head_root, NULL }, NULL, &head_flags) && glue_strip_newlines(&head_flags);
    result = result && glue_command((char*[]) { config_tool, "driver-flags", (char*)base_root, NULL }, NULL, &base_flags) && glue_strip_newlines(&base_flags);
    GlueText control_tree = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)control, "rev-parse", "HEAD^{tree}", NULL }, NULL, &control_tree) && glue_strip_newlines(&control_tree);
    GlueText receipts = { 0 };
    const char* exit_helper = getenv("BUSTER_EXIT_HELPER");
    exit_helper = exit_helper != NULL ? exit_helper : "0";
    result = result && glue_text_append_format(&receipts,
        "head\t%s\nhead_tree\t%s\nbase\t%s\nbase_tree\t%s\ncontroller\t%s\ncontrol_tree\t%s\nhead_binary\t%s\nbase_binary\t%s\nhead_config\t%s\nbase_config\t%s\ncollector\t%s\nrecipe\t%s\nexit_helper\t%s\nhead_wavefront_flags\t%s\nbase_wavefront_flags\t%s\n",
        request->head, request->head_tree, request->base, request->base_tree, request->controller, control_tree.bytes, head_sha, base_sha, config_head, config_base, request->base, request->recipe, exit_helper, head_flags.bytes, base_flags.bytes);
    glue_text_free(&head_flags);
    glue_text_free(&base_flags);
    char receipts_path[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(receipts_path, sizeof(receipts_path), "%s/receipts.tsv", output) && glue_write_file(receipts_path, receipts.bytes, receipts.length, false);
    glue_text_free(&receipts);
    glue_text_free(&control_tree);
    GlueText smoke = { 0 };
    char smoke_source[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(smoke_source, sizeof(smoke_source), "%s/src/buster/tools/ci/znver5-smoke.tests", control) && glue_read_file(smoke_source, &smoke);
    char build_dir[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(build_dir, sizeof(build_dir), "%s/build", common) &&
             glue_command((char*[]) { "mkdir", "-p", build_dir, NULL }, NULL, NULL);
    const char* binaries[2] = { head_real, base_real };
    const char* smoke_names[2] = { "smoke-head.txt", "smoke-base.txt" };
    for (size_t i = 0; result && i < 2; i += 1)
    {
        char smoke_output[BUSTER_BENCH_WORKER_PATH];
        result = glue_format_path(smoke_output, sizeof(smoke_output), "%s/%s", output, smoke_names[i]);
        setenv("BUSTER_COMPILER", binaries[i], 1);
        GlueProcess process = { 0 };
        char* args[] = { "timeout", "--kill-after=5s", "180s", "taskset", "-c", "0-7", (char*)binaries[i], "parallel", "--github", "--jobs", "8", "--timeout", "90", NULL };
        result = result && glue_process(args, common, smoke.bytes, smoke.length, NULL, smoke_output, &process) && process.exec_errno == 0 && process.status == 0;
    }
    glue_text_free(&smoke);
    return result;
}

static bool bench_inner_verify(const char* control, const char* work, const char* output, const BenchRequest* request, const char* common, const char* base_real)
{
    (void)control;
    bool result = true;
    if (strcmp(getenv("BUSTER_REQUEST_BUNDLE") != NULL ? getenv("BUSTER_REQUEST_BUNDLE") : "false", "true") == 0)
    {
        const char* builds = getenv("BUSTER_REQUEST_RUNTIME");
        const char* digest = getenv("BUSTER_REQUEST_RUNTIME_DIGEST");
        result = builds != NULL && digest != NULL && bench_verify_runtime(builds, digest);
    }
    char receipts_path[BUSTER_BENCH_WORKER_PATH];
    GlueText receipts = { 0 };
    result = result && glue_format_path(receipts_path, sizeof(receipts_path), "%s/receipts.tsv", output) && glue_read_file(receipts_path, &receipts);
    char head_sha[65];
    char base_sha[65];
    result = result && glue_sha_file(getenv("BENCH_HEAD_BINARY") != NULL ? getenv("BENCH_HEAD_BINARY") : "", head_sha) &&
             glue_sha_file(base_real, base_sha);
    char line[256];
    if (result)
    {
        snprintf(line, sizeof(line), "head_binary\t%s\n", head_sha);
        result = strstr(receipts.bytes, line) != NULL;
        snprintf(line, sizeof(line), "base_binary\t%s\n", base_sha);
        result = result && strstr(receipts.bytes, line) != NULL;
    }
    glue_text_free(&receipts);
    GlueText status = { 0 };
    result = result && glue_command((char*[]) { "git", "-C", (char*)common, "status", "--porcelain", "--untracked-files=no", NULL }, NULL, &status) && status.length == 0;
    glue_text_free(&status);
    char load_after[BUSTER_BENCH_WORKER_PATH];
    char processes_after[BUSTER_BENCH_WORKER_PATH];
    GlueText load = { 0 };
    result = result && glue_format_path(load_after, sizeof(load_after), "%s/load-after.txt", output) &&
             glue_format_path(processes_after, sizeof(processes_after), "%s/processes-after.txt", output) &&
             glue_read_file("/proc/loadavg", &load) && glue_write_file(load_after, load.bytes, load.length, false);
    glue_text_free(&load);
    result = result && glue_command_output((char*[]) { "ps", "-eo", "psr,pcpu,pid,etimes,user,comm", "--sort=-pcpu", NULL }, NULL, processes_after, NULL, 0);
    (void)work;
    (void)request;
    return result;
}

static bool bench_inner_measure(const char* control, const char* work, const char* output, const BenchRequest* request)
{
    char common[BUSTER_BENCH_WORKER_PATH];
    char head_root[BUSTER_BENCH_WORKER_PATH];
    char base_root[BUSTER_BENCH_WORKER_PATH];
    char head_real[BUSTER_BENCH_WORKER_PATH] = { 0 };
    char base_real[BUSTER_BENCH_WORKER_PATH] = { 0 };
    const char* prepared_head = getenv("BENCH_HEAD_ROOT");
    const char* prepared_base = getenv("BENCH_BASE_ROOT");
    bool result = prepared_head != NULL && prepared_head[0] != 0 && prepared_base != NULL && prepared_base[0] != 0;
    if (result)
    {
        glue_format_path(head_root, sizeof(head_root), "%s", prepared_head);
        glue_format_path(base_root, sizeof(base_root), "%s", prepared_base);
    }
    glue_format_path(common, sizeof(common), "%s/recipe", work);
    char head_binary[BUSTER_BENCH_WORKER_PATH];
    char base_binary[BUSTER_BENCH_WORKER_PATH];
    glue_format_path(head_binary, sizeof(head_binary), "%s/build/compiler", head_root);
    glue_format_path(base_binary, sizeof(base_binary), "%s/build/compiler", base_root);
    result = result && realpath(head_binary, head_real) != NULL && realpath(base_binary, base_real) != NULL &&
                  strncmp(head_real, head_root, strlen(head_root)) == 0 && strncmp(base_real, base_root, strlen(base_root)) == 0 &&
                  access(head_real, X_OK) == 0 && access(base_real, X_OK) == 0;
    result = result && bench_inner_checks(control, work, output, request, common, head_root, base_root, head_real, base_real);
    setenv("BENCH_COMMON_CWD", common, 1);
    setenv("BENCH_HEAD_BINARY", head_real, 1);
    setenv("BENCH_BASE_BINARY", base_real, 1);
    char summary_path[BUSTER_BENCH_WORKER_PATH];
    char metrics_path[BUSTER_BENCH_WORKER_PATH];
    char groups_path[BUSTER_BENCH_WORKER_PATH];
    char observe[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(summary_path, sizeof(summary_path), "%s/recipe-summary.md", output) &&
             glue_format_path(metrics_path, sizeof(metrics_path), "%s/metrics.json", output) &&
             glue_format_path(groups_path, sizeof(groups_path), "%s/groups.txt", output) &&
             glue_format_path(observe, sizeof(observe), "%s/bench-run-observe", work);
    setenv("GITHUB_STEP_SUMMARY", summary_path, 1);
    const char* compiler = getenv("CC");
    compiler = compiler != NULL && compiler[0] != 0 ? compiler : "clang";
    char observe_source[BUSTER_BENCH_WORKER_PATH];
    result = result && glue_format_path(observe_source, sizeof(observe_source), "%s/src/buster/tools/ci/bench-run-observe.c", control) &&
             glue_command((char*[]) { (char*)compiler, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", observe_source, "-lm", "-o", observe, NULL }, NULL, NULL) &&
             glue_write_file(metrics_path, "[ ]\n", 4, false);
    char plan_dir[BUSTER_BENCH_WORKER_PATH];
    glue_format_path(plan_dir, sizeof(plan_dir), "%s/plan", work);
    const char* planner = getenv("BENCH_PLANNER");
    result = result && planner != NULL;
    char rounds[8] = "3";
    if (strcmp(request->mode, "full") == 0)
    {
        strcpy(rounds, "1");
    }
    if (result)
    {
        GlueText groups = { 0 };
        result = glue_read_file(groups_path, &groups);
        size_t position = 0;
        while (result && position < groups.length)
        {
            const char* line = groups.bytes + position;
            const char* newline = strchr(line, '\n');
            const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
            position += length + (newline != NULL);
            if (length == 0)
            {
                continue;
            }
            char group[128];
            if (length >= sizeof(group))
            {
                result = false;
                break;
            }
            memcpy(group, line, length);
            group[length] = 0;
            bool valid = true;
            for (size_t i = 0; valid && i < length; i += 1)
            {
                const char c = group[i];
                valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            }
            char recipe[BUSTER_BENCH_WORKER_PATH];
            char group_output[BUSTER_BENCH_WORKER_PATH];
            char logs[BUSTER_BENCH_WORKER_PATH];
            char timing[BUSTER_BENCH_WORKER_PATH];
            char metric[BUSTER_BENCH_WORKER_PATH];
            char metric_tmp[BUSTER_BENCH_WORKER_PATH];
            char metrics_tmp[BUSTER_BENCH_WORKER_PATH];
            char stray[BUSTER_BENCH_WORKER_PATH];
            result = valid && glue_format_path(recipe, sizeof(recipe), "%s/%s.sh", plan_dir, group) &&
                     access(recipe, F_OK) == 0 &&
                     glue_format_path(group_output, sizeof(group_output), "%s/%s", output, group) &&
                     glue_format_path(logs, sizeof(logs), "%s/logs", group_output) &&
                     glue_format_path(timing, sizeof(timing), "%s/timing.txt", group_output) &&
                     glue_format_path(metric, sizeof(metric), "%s/metric.json", group_output) &&
                     glue_format_path(metric_tmp, sizeof(metric_tmp), "%s/metric.tmp", group_output) &&
                     glue_format_path(metrics_tmp, sizeof(metrics_tmp), "%s/metrics.tmp", output) &&
                     glue_format_path(stray, sizeof(stray), "%s/strays.txt", group_output) &&
                     glue_make_directories(logs);
            if (!result)
            {
                break;
            }
            setenv("BENCH_RECIPE", recipe, 1);
            setenv("BENCH_LOG_DIRECTORY", logs, 1);
            const bool wavefront = strcmp(group, "wavefront") == 0;
            char wrapper_head[BUSTER_BENCH_WORKER_PATH];
            char wrapper_main[BUSTER_BENCH_WORKER_PATH];
            char wrapper_again[BUSTER_BENCH_WORKER_PATH];
            glue_format_path(wrapper_head, sizeof(wrapper_head), "%s/wrapper-head", work);
            glue_format_path(wrapper_main, sizeof(wrapper_main), "%s/wrapper-main", work);
            glue_format_path(wrapper_again, sizeof(wrapper_again), "%s/wrapper-main-again", work);
            if (wavefront)
            {
                const char* head_root = getenv("BENCH_HEAD_ROOT");
                const char* base_root = getenv("BENCH_BASE_ROOT");
                char harness[BUSTER_BENCH_WORKER_PATH];
                char head_cc[BUSTER_BENCH_WORKER_PATH];
                char base_cc[BUSTER_BENCH_WORKER_PATH];
                char link_path[BUSTER_BENCH_WORKER_PATH];
                result = head_root != NULL && base_root != NULL &&
                         glue_format_path(harness, sizeof(harness), "%s/wf_bench", work) && bench_wavefront_harness(control, compiler, harness) &&
                         glue_format_path(head_cc, sizeof(head_cc), "%s/build/buster-cc", head_root) &&
                         glue_format_path(base_cc, sizeof(base_cc), "%s/build/buster-cc", base_root) &&
                         glue_format_path(link_path, sizeof(link_path), "%s/build/wf_bench", common) &&
                         access(head_cc, X_OK) == 0 && access(base_cc, X_OK) == 0 &&
                         (unlink(link_path) == 0 || errno == ENOENT) && symlink(harness, link_path) == 0;
                if (result)
                {
                    setenv("BENCH_WAVEFRONT_MODE", strcmp(request->mode, "compare") == 0 ? "compare" : "pair", 1);
                    setenv("BENCH_WAVEFRONT_REPS", "11", 1);
                    setenv("BENCH_PLAN_DIR", plan_dir, 1);
                }
            }
            else
            {
                const char* sides[] = { "main", "head", "main-again" };
                const char* wrappers[] = { wrapper_main, wrapper_head, wrapper_again };
                for (size_t i = 0; i < 3; i += 1)
                {
                    GlueText script = { 0 };
                    const bool is_head = strcmp(sides[i], "head") == 0;
                    result = glue_text_append_format(&script, "#!/usr/bin/env bash\nset -euo pipefail\nbinary=${%s:?}\ncd -- \"${BENCH_COMMON_CWD:?}\"\nln -sf -- \"$binary\" build/compiler\nexport BUSTER_COMPILER=\"$binary\"\nrun_dir=$(mktemp -d \"${BENCH_LOG_DIRECTORY:?}/%s.XXXXXXXX\")\nexport RUNNER_TEMP=\"$run_dir\" GITHUB_STEP_SUMMARY=\"$run_dir/summary.md\"\nexec bash --noprofile --norc \"${BENCH_RECIPE:?}\" > \"$run_dir/stdout.txt\" 2>&1\n", is_head ? "BENCH_HEAD_BINARY" : "BENCH_BASE_BINARY", sides[i]) &&
                             glue_write_file(wrappers[i], script.bytes, script.length, false) && chmod(wrappers[i], 0700) == 0;
                    glue_text_free(&script);
                }
            }
            if (!result)
            {
                break;
            }
            char* observe_args[32];
            int should_count = 0;
            observe_args[should_count++] = observe;
            observe_args[should_count++] = stray;
            observe_args[should_count++] = "--";
            if (wavefront)
            {
                observe_args[should_count++] = "bash";
                observe_args[should_count++] = "--noprofile";
                observe_args[should_count++] = "--norc";
                observe_args[should_count++] = recipe;
            }
            else
            {
                observe_args[should_count++] = base_real;
                observe_args[should_count++] = "time-runs";
                observe_args[should_count++] = "--uncounted";
                observe_args[should_count++] = "--runs";
                observe_args[should_count++] = rounds;
                observe_args[should_count++] = "--warmups";
                observe_args[should_count++] = "1";
                if (strcmp(request->mode, "compare") == 0)
                {
                    observe_args[should_count++] = "--build";
                    observe_args[should_count++] = "main";
                    observe_args[should_count++] = wrapper_main;
                    observe_args[should_count++] = "--build";
                    observe_args[should_count++] = "head";
                    observe_args[should_count++] = wrapper_head;
                    observe_args[should_count++] = "--build";
                    observe_args[should_count++] = "main-again";
                    observe_args[should_count++] = wrapper_again;
                }
                else
                {
                    observe_args[should_count++] = "--build";
                    observe_args[should_count++] = "head";
                    observe_args[should_count++] = wrapper_head;
                }
                observe_args[should_count++] = "--list";
            }
            observe_args[should_count] = NULL;
            GlueProcess observe_process = { 0 };
            const bool spawned_observe = glue_process(observe_args, common, NULL, 0, NULL, timing, &observe_process);
            const bool timing_ok = spawned_observe && observe_process.exec_errno == 0 && observe_process.status == 0;
            const int timing_status = spawned_observe ? observe_process.status : 127;
            char* report_args[] = {
                (char*)planner, "report", "--mode", (char*)request->mode, "--rounds", rounds,
                "--timing", timing, NULL
            };
            GlueText metric_text = { 0 };
            result = glue_command(report_args, NULL, &metric_text) && glue_write_file(metric, metric_text.bytes, metric_text.length, false);
            glue_text_free(&metric_text);
            if (!timing_ok)
            {
                result = false;
            }
            if (!result)
            {
                break;
            }
            char sha[65];
            struct stat info;
            result = glue_sha_file(timing, sha) && stat(timing, &info) == 0 && info.st_size >= 0;
            if (!result)
            {
                break;
            }
            char bytes[32];
            snprintf(bytes, sizeof(bytes), "%lld", (long long)info.st_size);
            char* jq_args1[] = {
                "jq", "--arg", "group", group, "--arg", "sha", sha, "--argjson", "bytes", bytes,
                ". + {group:$group,timing_path:($group + \"/timing.txt\"),timing_sha256:$sha,timing_bytes:$bytes}",
                metric, NULL
            };
            GlueText augmented = { 0 };
            result = glue_command(jq_args1, NULL, &augmented) && glue_write_file(metric_tmp, augmented.bytes, augmented.length, false) && rename(metric_tmp, metric) == 0;
            glue_text_free(&augmented);
            if (!result)
            {
                break;
            }
            char* jq_args2[] = {
                "jq", "--slurpfile", "metric", metric, ". + [$metric[0]]", metrics_path, NULL
            };
            GlueText metrics_text = { 0 };
            result = glue_command(jq_args2, NULL, &metrics_text) && glue_write_file(metrics_tmp, metrics_text.bytes, metrics_text.length, false) && rename(metrics_tmp, metrics_path) == 0;
            glue_text_free(&metrics_text);
            if (!result || timing_status != 0)
            {
                result = false;
                break;
            }
        }
        glue_text_free(&groups);
    }
    result = result && bench_inner_verify(control, work, output, request, common, base_real);
    return result;
}

static bool bench_inner(const char* request_path, const char* selection_path, const char* block, const char* output)
{
    (void)selection_path;
    (void)block;
    const char* work = getenv("BENCH_WORK");
    const char* control = getenv("BENCH_CONTROL");
    const char* planner = getenv("BENCH_PLANNER");
    bool result = work != NULL && control != NULL && planner != NULL && output != NULL;
    BenchRequest request = { 0 };
    result = result && bench_request_read(request_path, &request) && bench_inner_prepare(control, work, &request, output) && bench_inner_sources(control, work, &request, output) && bench_inner_measure(control, work, output, &request);
    return result;
}

int main(int argc, char** argv)
{
    (void)&perf_literal;
    (void)&perf_buffer_bytes;
    (void)&perf_bytes_equal;
    (void)&perf_json_quote;
    int result = 2;
    if (argc >= 3 && strcmp(argv[1], "--inside") == 0 && argc == 6)
    {
        result = bench_inner(argv[2], argv[3], argv[4], argv[5]) ? 0 : 1;
    }
    else if (argc >= 2 && strcmp(argv[1], "run") == 0 && (argc == 6 || (argc == 7 && strcmp(argv[2], "--validate") == 0)))
    {
        const bool validate = argc == 7;
        const char* request_path = argv[validate ? 3 : 2];
        const char* selection_path = argv[validate ? 4 : 3];
        const char* block = argv[validate ? 5 : 4];
        const char* output = argv[validate ? 6 : 5];
        char request_absolute[BUSTER_BENCH_WORKER_PATH];
        char selection_absolute[BUSTER_BENCH_WORKER_PATH];
        char output_absolute[BUSTER_BENCH_WORKER_PATH];
        char control[BUSTER_BENCH_WORKER_PATH];
        const char* control_value = getenv("BENCH_CONTROL");
        if (control_value == NULL || control_value[0] == 0)
        {
            control_value = ".";
        }
        BenchRequest request = { 0 };
        bool ok = realpath(control_value, control) != NULL && realpath(request_path, request_absolute) != NULL && realpath(selection_path, selection_absolute) != NULL;
        ok = ok && bench_request_read(request_absolute, &request);
        ok = ok && strcmp(block, "block-0") >= 0 && strlen(block) == 7 && block[5] == '-' && block[6] >= '0' && block[6] <= '7';
        ok = ok && strchr(output, '\n') == NULL && strchr(output, '\r') == NULL && glue_make_directories(output) && realpath(output, output_absolute) != NULL;
        ok = ok && bench_validate_request(&request, selection_absolute, control, block, output_absolute);
        result = ok ? (bench_outer(&request, request_absolute, selection_absolute, block, output_absolute, validate) ? 0 : 1) : 2;
    }
    else
    {
        fputs("usage: bench-run-worker run [--validate] REQUEST SELECTION BLOCK OUTPUT_DIR\n", stderr);
    }
    return result;
}
