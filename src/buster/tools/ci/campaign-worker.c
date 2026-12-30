// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Git, artifact and environment transport for campaign.c. The runner hook owns
// the machine lock; this script never acquires or releases that lock.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char controller[4096];
static char job_temp[4096];
static char directory[4096];
static char prepared_path[4096];
static char contract_path[4096];
static char campaign_digest[65];
static char tree_path[4096];

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("campaign: path or command too long\n", stderr);
        exit(1);
    }
}

static void fail_status(int status)
{
    exit(status == 0 ? 1 : status);
}

static const char* require_env(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        exit(1);
    }
    return value;
}

static const char* require_defined_env(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL)
    {
        exit(1);
    }
    return value;
}

static const char* env_default(const char* name, const char* fallback)
{
    const char* value = getenv(name);
    return value != NULL && value[0] != 0 ? value : fallback;
}

static char* shell_quote(const char* value)
{
    size_t length = strlen(value);
    char* quoted = malloc(length * 4 + 3);
    if (quoted != NULL)
    {
        size_t at = 0;
        quoted[at++] = '\'';
        for (size_t i = 0; i < length; i += 1)
        {
            if (value[i] == '\'')
            {
                memcpy(quoted + at, "'\\''", 4);
                at += 4;
            }
            else
            {
                quoted[at++] = value[i];
            }
        }
        quoted[at++] = '\'';
        quoted[at] = 0;
    }
    return quoted;
}

static int run_argv(char** argv, const char* cwd, char** out, size_t* out_len)
{
    int result = 1;
    if (out != NULL)
    {
        *out = NULL;
    }
    if (out_len != NULL)
    {
        *out_len = 0;
    }
    int fds[2] = { -1, -1 };
    bool piped = out != NULL;
    if (!piped || pipe(fds) == 0)
    {
        pid_t child = fork();
        if (child == 0)
        {
            if (cwd != NULL && chdir(cwd) != 0)
            {
                _exit(127);
            }
            if (piped)
            {
                (void)close(fds[0]);
                if (dup2(fds[1], STDOUT_FILENO) < 0)
                {
                    _exit(127);
                }
                (void)close(fds[1]);
            }
            execvp(argv[0], argv);
            _exit(127);
        }
        if (child > 0)
        {
            if (piped)
            {
                (void)close(fds[1]);
            }
            char* buffer = NULL;
            size_t length = 0;
            size_t capacity = 0;
            if (piped)
            {
                bool reading = true;
                while (reading)
                {
                    if (capacity - length < 4096)
                    {
                        size_t next = capacity == 0 ? 8192 : capacity * 2;
                        char* grown = realloc(buffer, next);
                        if (grown == NULL)
                        {
                            reading = false;
                        }
                        else
                        {
                            buffer = grown;
                            capacity = next;
                        }
                    }
                    if (reading)
                    {
                        ssize_t got = read(fds[0], buffer + length, capacity - length - 1);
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
                            reading = false;
                        }
                    }
                }
                (void)close(fds[0]);
                if (buffer == NULL)
                {
                    buffer = calloc(1, 1);
                }
                else
                {
                    buffer[length] = 0;
                }
            }
            int status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(child, &status, 0);
            }
            while (waited < 0 && errno == EINTR);
            if (waited == child)
            {
                result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
            }
            if (piped)
            {
                if (out != NULL)
                {
                    *out = buffer;
                }
                else
                {
                    free(buffer);
                }
                if (out_len != NULL)
                {
                    *out_len = length;
                }
            }
        }
        else if (piped)
        {
            (void)close(fds[0]);
            (void)close(fds[1]);
        }
    }
    return result;
}

static void trim_newlines(char* value)
{
    if (value != NULL)
    {
        size_t length = strlen(value);
        while (length > 0 && (value[length - 1] == '\n' || value[length - 1] == '\r'))
        {
            length -= 1;
        }
        value[length] = 0;
    }
}

static char* argv_text_status(char** argv, const char* cwd, int* status)
{
    char* out = NULL;
    size_t length = 0;
    int code = run_argv(argv, cwd, &out, &length);
    if (status != NULL)
    {
        *status = code;
    }
    if (out == NULL)
    {
        out = strdup("");
    }
    else
    {
        trim_newlines(out);
    }
    return out;
}

static char* bash_value_status(int* status, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    int code = 1;
    if (size >= 0 && command != NULL)
    {
        char* full = NULL;
        if (asprintf(&full, "set -euo pipefail; %s", command) >= 0 && full != NULL)
        {
            char* arguments_list[] = { "bash", "-c", full, NULL };
            char* out = NULL;
            size_t length = 0;
            code = run_argv(arguments_list, NULL, &out, &length);
            if (out == NULL)
            {
                result = strdup("");
            }
            else
            {
                trim_newlines(out);
                result = out;
            }
            free(full);
        }
        else
        {
            result = strdup("");
        }
    }
    else
    {
        result = strdup("");
    }
    free(command);
    if (status != NULL)
    {
        *status = code;
    }
    if (result == NULL)
    {
        result = strdup("");
    }
    return result;
}

static int bash_run_status(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && command != NULL)
    {
        char* full = NULL;
        if (asprintf(&full, "set -euo pipefail; %s", command) >= 0 && full != NULL)
        {
            char* arguments_list[] = { "bash", "-c", full, NULL };
            status = run_argv(arguments_list, NULL, NULL, NULL);
            free(full);
        }
    }
    free(command);
    return status;
}

static bool exists_path(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static bool is_regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool is_directory(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool is_symlink(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0 && S_ISLNK(info.st_mode);
}

static char* read_file_bytes(const char* path, size_t* length)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t count = 0;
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
                    count = fread(data, 1, (size_t)size, file);
                    data[count] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length != NULL)
    {
        *length = count;
    }
    return data;
}

static char* read_trimmed(const char* path)
{
    char* data = read_file_bytes(path, NULL);
    trim_newlines(data);
    return data;
}

static bool first_line_equals(const char* path, const char* expected)
{
    FILE* file = fopen(path, "r");
    bool equal = false;
    if (file != NULL)
    {
        char buffer[4096];
        if (fgets(buffer, sizeof(buffer), file) != NULL)
        {
            size_t length = strlen(buffer);
            while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r'))
            {
                length -= 1;
            }
            buffer[length] = 0;
            equal = strcmp(buffer, expected) == 0;
        }
        fclose(file);
    }
    return equal;
}

static bool write_bytes(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool append_bytes(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool write_text(const char* path, const char* text)
{
    return write_bytes(path, text, strlen(text));
}

static bool copy_file(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_bytes(source, &length);
    bool ok = data != NULL && write_bytes(destination, data, length);
    free(data);
    return ok;
}

static bool same_file(const char* left, const char* right)
{
    size_t left_length = 0;
    size_t right_length = 0;
    char* left_data = read_file_bytes(left, &left_length);
    char* right_data = read_file_bytes(right, &right_length);
    bool same = left_data != NULL && right_data != NULL && left_length == right_length &&
                (left_length == 0 || memcmp(left_data, right_data, left_length) == 0);
    free(left_data);
    free(right_data);
    return same;
}

#define BUSTER_CAMPAIGN_COMPARE_BLOCK 65536u

typedef struct FileComparison FileComparison;
struct FileComparison
{
    int status;
    uint64_t difference;
    int error;
    const char* error_path;
};

static int open_for_comparison(const char* path)
{
    int descriptor;
    do
    {
        descriptor = open(path, O_RDONLY | O_CLOEXEC);
    }
    while (descriptor < 0 && errno == EINTR);
    return descriptor;
}

static bool read_comparison_block(int descriptor, unsigned char* buffer, size_t capacity, size_t* count, int* error)
{
    size_t filled = 0;
    bool ok = true;
    while (ok && filled < capacity)
    {
        ssize_t got = read(descriptor, buffer + filled, capacity - filled);
        if (got > 0)
        {
            filled += (size_t)got;
        }
        else if (got == 0)
        {
            break;
        }
        else if (errno != EINTR)
        {
            ok = false;
            *error = errno;
        }
    }
    *count = filled;
    return ok;
}

static FileComparison compare_file_bytes(const char* left, const char* right)
{
    FileComparison result = { 0 };
    int left_descriptor = open_for_comparison(left);
    int right_descriptor = -1;
    if (left_descriptor < 0)
    {
        result.status = 2;
        result.error = errno;
        result.error_path = left;
    }
    else
    {
        right_descriptor = open_for_comparison(right);
        if (right_descriptor < 0)
        {
            result.status = 2;
            result.error = errno;
            result.error_path = right;
        }
    }
    unsigned char left_buffer[BUSTER_CAMPAIGN_COMPARE_BLOCK];
    unsigned char right_buffer[BUSTER_CAMPAIGN_COMPARE_BLOCK];
    uint64_t offset = 0;
    while (result.status == 0)
    {
        size_t left_count = 0;
        size_t right_count = 0;
        int error = 0;
        bool left_ok = read_comparison_block(left_descriptor, left_buffer, sizeof(left_buffer), &left_count, &error);
        if (!left_ok)
        {
            result.status = 2;
            result.error = error;
            result.error_path = left;
        }
        else
        {
            bool right_ok = read_comparison_block(right_descriptor, right_buffer, sizeof(right_buffer), &right_count, &error);
            if (!right_ok)
            {
                result.status = 2;
                result.error = error;
                result.error_path = right;
            }
            else
            {
                size_t common = left_count < right_count ? left_count : right_count;
                if (memcmp(left_buffer, right_buffer, common) != 0)
                {
                    size_t position = 0;
                    while (left_buffer[position] == right_buffer[position])
                    {
                        position += 1;
                    }
                    result.status = 1;
                    result.difference = offset + (uint64_t)position;
                }
                else if (left_count != right_count)
                {
                    result.status = 1;
                    result.difference = offset + (uint64_t)common;
                }
                else if (left_count == 0)
                {
                    break;
                }
                else
                {
                    offset += (uint64_t)left_count;
                }
            }
        }
    }
    if (left_descriptor >= 0)
    {
        (void)close(left_descriptor);
    }
    if (right_descriptor >= 0)
    {
        (void)close(right_descriptor);
    }
    return result;
}

static bool hash_file(const char* path, char hex[65])
{
    char* arguments[] = { "sha256sum", (char*)path, NULL };
    int status = 1;
    char* out = argv_text_status(arguments, NULL, &status);
    bool ok = status == 0 && out != NULL && strlen(out) >= 64;
    if (ok)
    {
        memcpy(hex, out, 64);
        hex[64] = 0;
    }
    else
    {
        hex[0] = 0;
    }
    free(out);
    return ok;
}

static bool mkdir_p_mode(const char* path, mode_t mode)
{
    char buffer[4096];
    bool ok = strlen(path) < sizeof(buffer);
    if (ok)
    {
        strcpy(buffer, path);
        size_t length = strlen(buffer);
        for (size_t i = 1; ok && i <= length; i += 1)
        {
            if (i == length || buffer[i] == '/')
            {
                char saved = buffer[i];
                buffer[i] = 0;
                if (buffer[0] != 0 && mkdir(buffer, mode) != 0 && errno != EEXIST)
                {
                    ok = false;
                }
                else if (buffer[0] != 0 && !is_directory(buffer))
                {
                    ok = false;
                }
                buffer[i] = saved;
            }
        }
    }
    return ok;
}

static void append_environment_line(const char* variable, const char* key, const char* value)
{
    if (value == NULL || strpbrk(value, "\n\r") != NULL)
    {
        exit(1);
    }
    const char* path = require_env(variable);
    FILE* file = fopen(path, "ab");
    if (file == NULL)
    {
        exit(1);
    }
    if (fprintf(file, "%s=%s\n", key, value) < 0 || fclose(file) != 0)
    {
        exit(1);
    }
}

static void output_value(const char* key, const char* value)
{
    append_environment_line("GITHUB_OUTPUT", key, value);
}

static void environment_value(const char* key, const char* value)
{
    append_environment_line("GITHUB_ENV", key, value);
}

static void publish_file(const char* temporary, const char* destination)
{
    if (exists_path(destination))
    {
        FileComparison comparison = compare_file_bytes(temporary, destination);
        if (comparison.status == 1)
        {
            fprintf(stderr, "campaign: %s %s differ: byte %llu\n", temporary, destination,
                    (unsigned long long)(comparison.difference + 1));
            fail_status(1);
        }
        if (comparison.status != 0)
        {
            fprintf(stderr, "campaign: %s: %s\n",
                    comparison.error_path != NULL ? comparison.error_path : temporary,
                    strerror(comparison.error));
            fail_status(comparison.status);
        }
        if (unlink(temporary) != 0)
        {
            exit(1);
        }
    }
    else
    {
        if (link(temporary, destination) != 0 || unlink(temporary) != 0)
        {
            exit(1);
        }
    }
}

static void compile_tool(const char* destination)
{
    char source[4096];
    char include_path[4096];
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/campaign.c", controller);
    format_text(include_path, sizeof(include_path), "-I%s/src", controller);
    char* arguments[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", include_path, "-pthread",
        source, "-lm", "-o", (char*)destination, NULL
    };
    int status = run_argv(arguments, NULL, NULL, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
}

static int source_entries_to_file(const char* tree, const char* path)
{
    char* tree_quoted = shell_quote(tree);
    char* path_quoted = shell_quote(path);
    char command[8192];
    format_text(command, sizeof(command),
        "set -euo pipefail; (cd %s && for entry in src tests examples tools cmake .github .githooks; do if [ -e \"$entry\" ]; then find \"$entry\" -printf '%%y\\t%%p\\t%%l\\0'; fi; done) | LC_ALL=C sort -z > %s",
        tree_quoted, path_quoted);
    free(tree_quoted);
    free(path_quoted);
    char* arguments[] = { "bash", "-c", command, NULL };
    return run_argv(arguments, NULL, NULL, NULL);
}

static int verify_contract_inputs(const char* contract)
{
    char* quoted = shell_quote(contract);
    char command[8192];
    format_text(command, sizeof(command), "set -o pipefail; jq -r '.inputs[] | \"\\(.sha256)  \\(.path)\"' %s | sha256sum --check --status", quoted);
    free(quoted);
    char* arguments[] = { "bash", "-c", command, NULL };
    return run_argv(arguments, NULL, NULL, NULL);
}

static bool check_source(void)
{
    char template[4096];
    format_text(template, sizeof(template), "%s/source-current.XXXXXX", job_temp);
    int descriptor = mkstemp(template);
    bool valid = descriptor >= 0;
    if (descriptor >= 0)
    {
        (void)close(descriptor);
        if (source_entries_to_file(tree_path, template) != 0)
        {
            valid = false;
        }
        char entries_path[4096];
        format_text(entries_path, sizeof(entries_path), "%s/source.entries", directory);
        if (!same_file(template, entries_path))
        {
            valid = false;
        }
        char sha_path[4096];
        format_text(sha_path, sizeof(sha_path), "%s/source.sha256", directory);
        char* sha_arguments[] = { "sha256sum", "--check", "--status", sha_path, NULL };
        if (run_argv(sha_arguments, tree_path, NULL, NULL) != 0)
        {
            valid = false;
        }
        (void)unlink(template);
    }
    return valid;
}

static bool verify_bundle_runtime(const char* builds, const char* digest)
{
    bool valid = digest != NULL && strlen(digest) == 64;
    for (size_t i = 0; valid && i < 64; i += 1)
    {
        valid = (digest[i] >= '0' && digest[i] <= '9') || (digest[i] >= 'a' && digest[i] <= 'f');
    }
    char manifest[4096];
    format_text(manifest, sizeof(manifest), "%s/runtime.sha256", builds);
    if (!valid)
    {
        fputs("campaign: bundle runtime digest is not a SHA-256\n", stderr);
    }
    if (valid)
    {
        char actual[65];
        valid = hash_file(manifest, actual) && strcmp(actual, digest) == 0;
        if (!valid)
        {
            fputs("campaign: bundle runtime manifest differs from the prepared digest\n", stderr);
        }
    }
    if (valid)
    {
        char ownership[4096];
        format_text(ownership, sizeof(ownership), "%s/provenance/ownership", builds);
        valid = first_line_equals(ownership, "passed");
        if (!valid)
        {
            fputs("campaign: bundle runtime has no passed unity fixture ownership provenance\n", stderr);
        }
    }
    if (valid)
    {
        char* arguments[] = { "sha256sum", "--check", "--status", manifest, NULL };
        valid = run_argv(arguments, NULL, NULL, NULL) == 0;
        if (!valid)
        {
            fputs("campaign: bundle runtime changed or is incomplete\n", stderr);
        }
    }
    return valid;
}

static bool check_bundle(void)
{
    char* digest_args[] = { "jq", "-r", ".environment.BUSTER_BUNDLE_RUNTIME_DIGEST // empty", prepared_path, NULL };
    int digest_status = 1;
    char* digest = argv_text_status(digest_args, NULL, &digest_status);
    bool result = digest_status == 0 && digest != NULL;
    if (result && digest[0] != 0)
    {
        char* builds_args[] = { "jq", "-er", ".environment.BUSTER_BENCHMARK_BUILDS", prepared_path, NULL };
        int builds_status = 1;
        char* builds = argv_text_status(builds_args, NULL, &builds_status);
        result = builds_status == 0 && builds != NULL;
        if (result)
        {
            result = verify_bundle_runtime(builds, digest);
        }
        free(builds);
    }
    free(digest);
    return result;
}

static void load_prepared(bool verify)
{
    const char* directory_env = require_env("BUSTER_CAMPAIGN_DIRECTORY");
    format_text(directory, sizeof(directory), "%s", directory_env);
    if (directory[0] != '/' || is_symlink(directory) || !is_directory(directory))
    {
        exit(1);
    }
    format_text(prepared_path, sizeof(prepared_path), "%s/prepared.json", directory);
    format_text(contract_path, sizeof(contract_path), "%s/contract.json", directory);
    char complete_marker[4096];
    char prepared_sha[4096];
    format_text(complete_marker, sizeof(complete_marker), "%s/prepared.complete", directory);
    format_text(prepared_sha, sizeof(prepared_sha), "%s/prepared.sha256", directory);
    if (!is_regular_file(complete_marker) || !is_regular_file(prepared_path) || !is_regular_file(contract_path))
    {
        exit(1);
    }
    char expected_hash[65];
    if (!hash_file(prepared_sha, expected_hash))
    {
        exit(1);
    }
    char* marker_text = read_trimmed(complete_marker);
    bool marker_ok = marker_text != NULL && strcmp(marker_text, expected_hash) == 0;
    free(marker_text);
    if (!marker_ok)
    {
        exit(1);
    }
    char* sha_arguments[] = { "sha256sum", "--check", "--status", "prepared.sha256", NULL };
    if (run_argv(sha_arguments, directory, NULL, NULL) != 0)
    {
        exit(1);
    }
    if (!hash_file(contract_path, campaign_digest))
    {
        exit(1);
    }
    const char* configured = getenv("BUSTER_CAMPAIGN_ID");
    if (configured != NULL && configured[0] != 0 && strcmp(configured, campaign_digest) != 0)
    {
        exit(1);
    }
    char* campaign_args[] = { "jq", "-r", ".campaign", prepared_path, NULL };
    int campaign_status = 1;
    char* campaign_value = argv_text_status(campaign_args, NULL, &campaign_status);
    bool campaign_ok = campaign_status == 0 && campaign_value != NULL && strcmp(campaign_value, campaign_digest) == 0;
    free(campaign_value);
    if (!campaign_ok)
    {
        exit(1);
    }
    char* environment_args[] = { "jq", "-S", "{host,native,environment}", prepared_path, NULL };
    char* environment_json = NULL;
    size_t environment_length = 0;
    int environment_status = run_argv(environment_args, NULL, &environment_json, &environment_length);
    char* environment_file = NULL;
    size_t environment_file_length = 0;
    char environment_path[4096];
    format_text(environment_path, sizeof(environment_path), "%s/environment.json", directory);
    environment_file = read_file_bytes(environment_path, &environment_file_length);
    bool environment_ok = environment_status == 0 && environment_json != NULL && environment_file != NULL &&
                          environment_length == environment_file_length &&
                          (environment_length == 0 || memcmp(environment_json, environment_file, environment_length) == 0);
    free(environment_json);
    free(environment_file);
    if (!environment_ok)
    {
        exit(1);
    }
    if (verify && verify_contract_inputs(contract_path) != 0)
    {
        exit(1);
    }
    char* tree_args[] = { "jq", "-er", ".tree", prepared_path, NULL };
    int tree_status = 1;
    char* tree_value = argv_text_status(tree_args, NULL, &tree_status);
    if (tree_status != 0 || tree_value == NULL)
    {
        free(tree_value);
        exit(1);
    }
    format_text(tree_path, sizeof(tree_path), "%s", tree_value);
    free(tree_value);
    char expected_tree[4096];
    format_text(expected_tree, sizeof(expected_tree), "%s/tree", directory);
    if (strcmp(tree_path, expected_tree) != 0)
    {
        exit(1);
    }
    if (verify)
    {
        char* head_arguments[] = { "git", "-C", tree_path, "rev-parse", "HEAD", NULL };
        int head_status = 1;
        char* head = argv_text_status(head_arguments, NULL, &head_status);
        char* source_arguments[] = { "jq", "-r", ".source", contract_path, NULL };
        int source_status = 1;
        char* source = argv_text_status(source_arguments, NULL, &source_status);
        bool head_ok = head_status == 0 && source_status == 0 && strcmp(head, source) == 0;
        free(head);
        free(source);
        if (!head_ok)
        {
            exit(1);
        }
        if (!check_source())
        {
            exit(1);
        }
        if (!check_bundle())
        {
            exit(1);
        }
    }
}

static void export_environment(void)
{
    char* arguments[] = { "jq", "-r", ".environment | to_entries[] | [.key,.value] | @tsv", prepared_path, NULL };
    char* output = NULL;
    size_t length = 0;
    int status = run_argv(arguments, NULL, &output, &length);
    if (status == 0 && output != NULL)
    {
        size_t offset = 0;
        while (offset < length)
        {
            char* newline = memchr(output + offset, '\n', length - offset);
            size_t line_length = newline != NULL ? (size_t)(newline - (output + offset)) : length - offset;
            char* line = strndup(output + offset, line_length);
            if (line != NULL)
            {
                char* tab = strchr(line, '\t');
                bool key_ok = tab != NULL && tab > line;
                if (key_ok)
                {
                    if (strncmp(line, "BUSTER_", 7) != 0 || tab == line + 7)
                    {
                        key_ok = false;
                    }
                    for (char* at = line + 7; key_ok && at < tab; at += 1)
                    {
                        key_ok = (*at >= 'A' && *at <= 'Z') || *at == '_';
                    }
                }
                if (!key_ok)
                {
                    free(line);
                    free(output);
                    exit(1);
                }
                *tab = 0;
                environment_value(line, tab + 1);
                free(line);
            }
            offset += line_length + (newline != NULL ? 1 : 0);
            if (newline == NULL)
            {
                break;
            }
        }
    }
    free(output);
    environment_value("BUSTER_CAMPAIGN_DIRECTORY", directory);
    environment_value("BUSTER_CAMPAIGN_TREE", tree_path);
    environment_value("BUSTER_CAMPAIGN_ID", campaign_digest);
    char tool[4096];
    format_text(tool, sizeof(tool), "%s/campaign", directory);
    environment_value("BUSTER_CAMPAIGN_TOOL", tool);
}

static bool find_regular_named(const char* root, const char* name)
{
    DIR* directory_handle = opendir(root);
    bool found = false;
    if (directory_handle != NULL)
    {
        for (struct dirent* entry = readdir(directory_handle); !found && entry != NULL; entry = readdir(directory_handle))
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[4096];
                format_text(path, sizeof(path), "%s/%s", root, entry->d_name);
                struct stat info;
                if (lstat(path, &info) == 0)
                {
                    if (S_ISDIR(info.st_mode))
                    {
                        found = find_regular_named(path, name);
                    }
                    else if (S_ISREG(info.st_mode) && strcmp(entry->d_name, name) == 0)
                    {
                        found = true;
                    }
                }
            }
        }
        closedir(directory_handle);
    }
    return found;
}

static char* find_in_path(const char* name)
{
    const char* path = getenv("PATH");
    if (path == NULL || path[0] == 0)
    {
        path = "/usr/bin:/bin";
    }
    char* result = NULL;
    const char* start = path;
    bool finished = false;
    while (!finished && result == NULL)
    {
        const char* colon = strchr(start, ':');
        size_t length = colon != NULL ? (size_t)(colon - start) : strlen(start);
        char directory_part[4096];
        if (length == 0)
        {
            strcpy(directory_part, ".");
        }
        else if (length < sizeof(directory_part))
        {
            memcpy(directory_part, start, length);
            directory_part[length] = 0;
        }
        else
        {
            directory_part[0] = 0;
        }
        if (directory_part[0] != 0)
        {
            char candidate[4096];
            format_text(candidate, sizeof(candidate), "%s/%s", directory_part, name);
            if (access(candidate, X_OK) == 0 && !is_directory(candidate))
            {
                result = strdup(candidate);
            }
        }
        if (colon == NULL)
        {
            finished = true;
        }
        else
        {
            start = colon + 1;
        }
    }
    return result;
}

static bool valid_run_suffix(const char* value)
{
    size_t length = strlen(value);
    bool valid = length >= 1 && length <= 9 && value[0] >= '1' && value[0] <= '9';
    for (size_t i = 1; valid && i < length; i += 1)
    {
        valid = value[i] >= '0' && value[i] <= '9';
    }
    return valid;
}

static char* latest_artifact(const char* evidence, const char* prefix)
{
    char* result = NULL;
    const char* attempt = getenv("GITHUB_RUN_ATTEMPT");
    bool valid = attempt != NULL && attempt[0] != 0 && valid_run_suffix(attempt);
    unsigned long current = valid ? strtoul(attempt, NULL, 10) : 0;
    DIR* handle = valid ? opendir(evidence) : NULL;
    valid = valid && handle != NULL;
    unsigned long highest = 0;
    if (handle != NULL)
    {
        size_t prefix_length = strlen(prefix);
        for (struct dirent* entry = readdir(handle); valid && entry != NULL; entry = readdir(handle))
        {
            if (strncmp(entry->d_name, prefix, prefix_length) == 0)
            {
                char candidate[4096];
                format_text(candidate, sizeof(candidate), "%s/%s", evidence, entry->d_name);
                struct stat info;
                if (lstat(candidate, &info) != 0 || !S_ISDIR(info.st_mode))
                {
                    valid = false;
                    break;
                }
                const char* suffix = entry->d_name + prefix_length;
                if (!valid_run_suffix(suffix))
                {
                    valid = false;
                    break;
                }
                unsigned long number = strtoul(suffix, NULL, 10);
                if (number > current)
                {
                    valid = false;
                    break;
                }
                if (number > highest)
                {
                    free(result);
                    result = strdup(candidate);
                    highest = number;
                }
            }
        }
        closedir(handle);
    }
    if (!valid || result == NULL)
    {
        free(result);
        result = NULL;
    }
    return result;
}

static bool verify_preparation_artifact(const char* preparation, const char* report)
{
    char contract_copy[4096];
    char prepared_copy[4096];
    format_text(contract_copy, sizeof(contract_copy), "%s/contract.json", report);
    format_text(prepared_copy, sizeof(prepared_copy), "%s/prepared.json", report);
    char preparations_contract[4096];
    char preparations_prepared[4096];
    format_text(preparations_contract, sizeof(preparations_contract), "%s/contract.json", preparation);
    format_text(preparations_prepared, sizeof(preparations_prepared), "%s/prepared.json", preparation);
    bool result = copy_file(preparations_contract, contract_copy) && copy_file(preparations_prepared, prepared_copy);
    char digest[65];
    char* prepared_digest = NULL;
    if (result && hash_file(contract_copy, digest))
    {
        char* args[] = { "jq", "-er", ".campaign", prepared_copy, NULL };
        int status = 1;
        prepared_digest = argv_text_status(args, NULL, &status);
        result = status == 0 && prepared_digest != NULL && strcmp(digest, prepared_digest) == 0;
    }
    else
    {
        result = false;
    }
    free(prepared_digest);
    const char* configured = getenv("BUSTER_CAMPAIGN_ID");
    if (result && configured != NULL && configured[0] != 0 && strcmp(digest, configured) != 0)
    {
        result = false;
    }
    char* environment_digest = NULL;
    if (result)
    {
        char* args[] = {
            "jq", "-er", ".inputs[] | select(.path|endswith(\"/environment.json\")) | .sha256",
            contract_copy, NULL
        };
        int status = 1;
        environment_digest = argv_text_status(args, NULL, &status);
        result = status == 0 && environment_digest != NULL && environment_digest[0] != 0;
    }
    char environment_hash[65];
    char preparation_environment[4096];
    format_text(preparation_environment, sizeof(preparation_environment), "%s/environment.json", preparation);
    if (result)
    {
        result = hash_file(preparation_environment, environment_hash) && strcmp(environment_hash, environment_digest) == 0;
    }
    free(environment_digest);
    char report_environment[4096];
    format_text(report_environment, sizeof(report_environment), "%s/environment.json", report);
    if (result)
    {
        char* args[] = { "jq", "-S", "{host,native,environment}", prepared_copy, NULL };
        char* data = NULL;
        size_t length = 0;
        int status = run_argv(args, NULL, &data, &length);
        result = status == 0 && data != NULL && write_bytes(report_environment, data, length);
        free(data);
    }
    if (result)
    {
        result = same_file(report_environment, preparation_environment);
    }
    return result;
}

static void prepare_tree(size_t extra, char** arguments)
{
    (void)arguments;
    if (extra != 0)
    {
        exit(1);
    }
    if (chdir(controller) != 0)
    {
        exit(1);
    }
    char* source_args[] = { "git", "rev-parse", "HEAD", NULL };
    int source_status = 1;
    char* source = argv_text_status(source_args, NULL, &source_status);
    const char* expected_source = require_env("GITHUB_SHA");
    if (source_status != 0 || source == NULL || strcmp(source, expected_source) != 0)
    {
        exit(1);
    }
    const char* request_env = getenv("BUSTER_CAMPAIGN_REQUEST");
    const char* initial_request = request_env != NULL ? request_env : "";
    const char* nightly = getenv("BUSTER_NIGHTLY_REQUEST");
    char cycle[16] = { 0 };
    const char* purpose = env_default("BUSTER_CAMPAIGN_PURPOSE", "full");
    const char* purpose_raw = getenv("BUSTER_CAMPAIGN_PURPOSE");
    const char* purpose_prefix = purpose_raw != NULL ? purpose_raw : "";
    bool nightly_cycle = (strcmp(purpose_prefix, "backlog") == 0 || strcmp(purpose_prefix, "snapshot") == 0) && nightly != NULL && strlen(nightly) > 8;
    if (nightly_cycle)
    {
        bool first_digits = true;
        for (size_t i = 0; i < 8; i += 1)
        {
            first_digits = first_digits && nightly[i] >= '0' && nightly[i] <= '9';
        }
        nightly_cycle = first_digits && nightly[8] == '.';
        size_t position = 9;
        bool first_field = false;
        while (nightly[position] >= '0' && nightly[position] <= '9')
        {
            first_field = true;
            position += 1;
        }
        nightly_cycle = nightly_cycle && first_field;
        if (nightly_cycle)
        {
            if (nightly[position] != '.')
            {
                nightly_cycle = false;
            }
            else
            {
                position += 1;
                bool second_field = false;
                while (nightly[position] >= '0' && nightly[position] <= '9')
                {
                    second_field = true;
                    position += 1;
                }
                const char* tail = nightly + position;
                nightly_cycle = second_field && tail[0] == '.' && tail[1] != 0 &&
                    (strcmp(tail + 1, "admit") == 0 || strcmp(tail + 1, "defer") == 0);
            }
        }
    }
    char* request = NULL;
    if (nightly_cycle)
    {
        memcpy(cycle, nightly, 8);
        cycle[8] = 0;
        if (initial_request[0] == 0)
        {
            const char* snapshot = getenv("BUSTER_CAMPAIGN_SNAPSHOT");
            if (asprintf(&request, "nightly:%s:%s:%s:%s", cycle, purpose_prefix, source, snapshot != NULL ? snapshot : "") < 0)
            {
                exit(1);
            }
        }
    }
    if (request == NULL)
    {
        if (initial_request[0] != 0)
        {
            request = strdup(initial_request);
        }
        else
        {
            request = strdup(require_env("GITHUB_RUN_ID"));
        }
    }
    if (request == NULL || request[0] == 0 || strlen(request) > 256 || strpbrk(request, "\n\r") != NULL)
    {
        exit(1);
    }
    const char* repository = require_env("GITHUB_REPOSITORY");
    char* repository_quoted = shell_quote(repository);
    char* request_quoted = shell_quote(request);
    int key_status = 1;
    char* key = bash_value_status(&key_status, "printf '%%s\\n%%s\\n' %s %s | sha256sum | cut -d' ' -f1", repository_quoted, request_quoted);
    free(repository_quoted);
    free(request_quoted);
    if (key_status != 0 || key == NULL || strlen(key) != 64)
    {
        exit(1);
    }
    char cache[4096];
    const char* cache_env = getenv("BUSTER_CI_CACHE");
    if (cache_env != NULL && cache_env[0] != 0)
    {
        format_text(cache, sizeof(cache), "%s", cache_env);
    }
    else
    {
        const char* xdg = getenv("XDG_CACHE_HOME");
        if (xdg != NULL && xdg[0] != 0)
        {
            format_text(cache, sizeof(cache), "%s/buster/ci", xdg);
        }
        else
        {
            const char* home = require_env("HOME");
            format_text(cache, sizeof(cache), "%s/.cache/buster/ci", home);
        }
    }
    format_text(directory, sizeof(directory), "%s/campaigns-v1/%s", cache, key);
    char* mkdir_args[] = { "mkdir", "-p", "-m", "700", directory, NULL };
    if (run_argv(mkdir_args, NULL, NULL, NULL) != 0 || is_symlink(directory))
    {
        exit(1);
    }
    char lock_path[4096];
    format_text(lock_path, sizeof(lock_path), "%s/preparation.lock", directory);
    int lock_fd = open(lock_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (lock_fd < 0 || flock(lock_fd, LOCK_EX) != 0)
    {
        exit(1);
    }
    const char* selector_raw = getenv("BUSTER_CAMPAIGN_SELECTOR");
    const char* selector_input = selector_raw != NULL && selector_raw[0] != 0 ? selector_raw : "{}";
    char* selector_quoted = shell_quote(selector_input);
    int selector_status = 1;
    char* selector = bash_value_status(&selector_status, "printf '%%s\\n' %s | jq -Sc .", selector_quoted);
    free(selector_quoted);
    if (selector_status != 0 || selector == NULL)
    {
        exit(1);
    }
    const char* native_mode = require_env("BUSTER_CAMPAIGN_NATIVE_MODE");
    if (strcmp(native_mode, "full") != 0 && strcmp(native_mode, "smoke") != 0)
    {
        exit(1);
    }
    int recipe_status = 1;
    char* recipe = bash_value_status(&recipe_status, "git ls-tree -rz HEAD -- src/buster/tools/ci src/buster/tools/dev/performance .github/workflows/9700x.yml | sha256sum | cut -d' ' -f1");
    if (recipe_status != 0 || recipe == NULL || strlen(recipe) != 64)
    {
        exit(1);
    }
    char* controller_quoted = shell_quote(controller);
    char* source_quoted = shell_quote(source);
    int config_status = 1;
    char* config = bash_value_status(&config_status,
        "git -C %s ls-tree -rz %s -- build.sh CMakeLists.txt CMakePresets.json cmake {src/buster/,}tools/codegen {src/buster/,}tools/ci/{session-toolchain,hosted-release,setup-build-tools,install-hosted-tools}.c {src/buster/,}tools/ci/hosted-tools.lock | sha256sum | cut -d' ' -f1",
        controller_quoted, source_quoted);
    free(controller_quoted);
    free(source_quoted);
    if (config_status != 0 || config == NULL || strlen(config) != 64)
    {
        exit(1);
    }
    const char* jq_program =
        "{version:1,request:$request,source:$source,purpose:$purpose,snapshot:$snapshot,"
        "measure:$measure,recipe:$recipe,config:$config,selector:$selector,native_mode:$native_mode,cycle:$cycle,"
        "host_arch:\"znver5\",debug_info:\"0\"} + (if $bundle == \"yes\" then {measurement_bundle:\"hosted\"} else {} end)";
    char* specification_args[] = {
        "jq", "-S", "-n",
        "--arg", "request", key,
        "--arg", "source", source,
        "--arg", "purpose", (char*)purpose,
        "--arg", "snapshot", (char*)env_default("BUSTER_CAMPAIGN_SNAPSHOT", ""),
        "--arg", "measure", (char*)env_default("MEASURE", "all"),
        "--arg", "recipe", recipe,
        "--arg", "config", config,
        "--argjson", "selector", selector,
        "--arg", "native_mode", (char*)native_mode,
        "--arg", "cycle", cycle,
        "--arg", "bundle", (char*)env_default("BUSTER_CAMPAIGN_BUNDLE", ""),
        (char*)jq_program, NULL
    };
    char* specification_data = NULL;
    size_t specification_length = 0;
    int specification_status = run_argv(specification_args, NULL, &specification_data, &specification_length);
    char specification_tmp[4096];
    format_text(specification_tmp, sizeof(specification_tmp), "%s/specification.tmp", directory);
    char specification_path[4096];
    format_text(specification_path, sizeof(specification_path), "%s/specification.json", directory);
    bool specification_written = specification_status == 0 && specification_data != NULL &&
                                 write_bytes(specification_tmp, specification_data, specification_length);
    free(specification_data);
    free(selector);
    free(recipe);
    free(config);
    free(key);
    if (!specification_written)
    {
        exit(specification_status == 0 ? 1 : specification_status);
    }
    publish_file(specification_tmp, specification_path);
    environment_value("BUSTER_CAMPAIGN_DIRECTORY", directory);
    char tree_candidate[4096];
    format_text(tree_candidate, sizeof(tree_candidate), "%s/tree", directory);
    environment_value("BUSTER_CAMPAIGN_TREE", tree_candidate);
    char prepared_marker[4096];
    format_text(prepared_marker, sizeof(prepared_marker), "%s/prepared.complete", directory);
    if (is_regular_file(prepared_marker))
    {
        if (setenv("BUSTER_CAMPAIGN_DIRECTORY", directory, 1) != 0)
        {
            exit(1);
        }
        load_prepared(true);
        export_environment();
        output_value("prepare", "false");
    }
    else
    {
        char prepared_candidate[4096];
        char state_candidate[4096];
        format_text(prepared_candidate, sizeof(prepared_candidate), "%s/prepared.json", directory);
        format_text(state_candidate, sizeof(state_candidate), "%s/state", directory);
        if (exists_path(tree_candidate) || exists_path(prepared_candidate) || exists_path(state_candidate))
        {
            char blocks_directory[4096];
            format_text(blocks_directory, sizeof(blocks_directory), "%s/state/blocks", directory);
            if (is_directory(blocks_directory) && find_regular_named(blocks_directory, "complete.json"))
            {
                fputs("campaign: preparation marker missing after accepted evidence\n", stderr);
                exit(1);
            }
            char preparations[4096];
            format_text(preparations, sizeof(preparations), "%s/preparations", directory);
            if (!mkdir_p_mode(preparations, 0755))
            {
                exit(1);
            }
            char old_directory[4096];
            format_text(old_directory, sizeof(old_directory), "%s/incomplete.XXXXXXXX", preparations);
            if (mkdtemp(old_directory) == NULL)
            {
                exit(1);
            }
            const char* provisional[] = {
                "tree", "prepare-tmp", "bundle-runtime", "state", "contract.json", "contract.tmp", "prepared.json",
                "prepared.tmp", "prepared.sha256", "prepared.sha256.tmp", "source.sha256", "source.entries",
                "environment.json", "inputs.json", "inputs.jsonl", "blocks.json", "campaign", "preparation.started",
                "prepared.complete.tmp"
            };
            for (size_t i = 0; i < sizeof(provisional) / sizeof(provisional[0]); i += 1)
            {
                char source_path[4096];
                format_text(source_path, sizeof(source_path), "%s/%s", directory, provisional[i]);
                if (exists_path(source_path))
                {
                    char destination_path[4096];
                    format_text(destination_path, sizeof(destination_path), "%s/%s", old_directory, provisional[i]);
                    char* move_args[] = { "mv", "--", source_path, destination_path, NULL };
                    int status = run_argv(move_args, NULL, NULL, NULL);
                    if (status != 0)
                    {
                        fail_status(status);
                    }
                }
            }
        }
        char* clone_args[] = {
            "git", "clone", "--quiet", "--no-hardlinks", "--no-checkout", "--template=", controller, tree_candidate, NULL
        };
        int clone_status = run_argv(clone_args, NULL, NULL, NULL);
        if (clone_status != 0)
        {
            fail_status(clone_status);
        }
        char* remote_args[] = { "git", "-C", tree_candidate, "remote", "set-url", "origin", "https://github.com/buster14a/buster.git", NULL };
        int remote_status = run_argv(remote_args, NULL, NULL, NULL);
        if (remote_status != 0)
        {
            fail_status(remote_status);
        }
        char* checkout_args[] = { "git", "-C", tree_candidate, "checkout", "--quiet", "--detach", source, NULL };
        int checkout_status = run_argv(checkout_args, NULL, NULL, NULL);
        if (checkout_status != 0)
        {
            fail_status(checkout_status);
        }
        char prepare_tmp[4096];
        format_text(prepare_tmp, sizeof(prepare_tmp), "%s/prepare-tmp", directory);
        if (!mkdir_p_mode(prepare_tmp, 0755))
        {
            exit(1);
        }
        char started_path[4096];
        format_text(started_path, sizeof(started_path), "%s/preparation.started", directory);
        char started_text[64];
        format_text(started_text, sizeof(started_text), "%lld\n", (long long)time(NULL));
        if (!write_text(started_path, started_text))
        {
            exit(1);
        }
        output_value("prepare", "true");
    }
    output_value("directory", directory);
    free(source);
    free(request);
}

static int open_preparation_lock(void)
{
    char lock_path[4096];
    format_text(lock_path, sizeof(lock_path), "%s/preparation.lock", directory);
    int descriptor = open(lock_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (descriptor < 0 || flock(descriptor, LOCK_EX) != 0)
    {
        exit(1);
    }
    return descriptor;
}

// What the hosted collector reads of a block (collect_campaign), in DESTINATION: first what its steps ended with and whose attempt it is,
static void retain_attempt(const char* destination, const char* block, const char* outcomes)
{
    if (!mkdir_p_mode(destination, 0755))
    {
        exit(1);
    }
    char outcomes_path[4096];
    format_text(outcomes_path, sizeof(outcomes_path), "%s/outcomes.json", destination);
    char* outcomes_text = NULL;
    if (asprintf(&outcomes_text, "%s\n", outcomes) < 0 || outcomes_text == NULL || !write_text(outcomes_path, outcomes_text))
    {
        free(outcomes_text);
        exit(1);
    }
    free(outcomes_text);
    const char* window = env_default("BUSTER_CAMPAIGN_WINDOW", "unknown");
    const char* run_id = require_env("GITHUB_RUN_ID");
    const char* run_attempt = require_env("GITHUB_RUN_ATTEMPT");
    const char* job_program = "{block:$block,window:$window,run:$run,attempt:$attempt}";
    char* job_args[] = {
        "jq", "-n", "--arg", "block", (char*)block, "--arg", "window", (char*)window,
        "--arg", "run", (char*)run_id, "--arg", "attempt", (char*)run_attempt,
        (char*)job_program, NULL
    };
    char* job_data = NULL;
    size_t job_length = 0;
    int job_status = run_argv(job_args, NULL, &job_data, &job_length);
    char job_path[4096];
    format_text(job_path, sizeof(job_path), "%s/job.json", destination);
    bool job_written = job_status == 0 && job_data != NULL && write_bytes(job_path, job_data, job_length);
    free(job_data);
    if (!job_written)
    {
        fail_status(job_status == 0 ? 1 : job_status);
    }
}

// then the campaign that it belongs to,
static void retain_contract(const char* destination)
{
    char* copy_args[] = { "cp", "--", contract_path, prepared_path, (char*)destination, NULL };
    int copy_status = run_argv(copy_args, NULL, NULL, NULL);
    if (copy_status != 0)
    {
        fail_status(copy_status);
    }
}

// and once the block is sealed, its receipts and what its steps wrote.
static void retain_state(const char* destination, const char* block)
{
    char destination_state[4096];
    char destination_blocks[4096];
    format_text(destination_state, sizeof(destination_state), "%s/state", destination);
    format_text(destination_blocks, sizeof(destination_blocks), "%s/state/blocks", destination);
    if (!mkdir_p_mode(destination_blocks, 0755))
    {
        exit(1);
    }
    char source_contract[4096];
    format_text(source_contract, sizeof(source_contract), "%s/state/contract.json", directory);
    char* state_copy_args[] = { "cp", "--", source_contract, destination_state, NULL };
    int state_copy_status = run_argv(state_copy_args, NULL, NULL, NULL);
    if (state_copy_status != 0)
    {
        fail_status(state_copy_status);
    }
    char block_state[4096];
    format_text(block_state, sizeof(block_state), "%s/state/blocks/%s", directory, block);
    if (is_directory(block_state))
    {
        char* block_copy_args[] = { "cp", "-a", "--", block_state, destination_blocks, NULL };
        int block_copy_status = run_argv(block_copy_args, NULL, NULL, NULL);
        if (block_copy_status != 0)
        {
            fail_status(block_copy_status);
        }
    }
    char attempt_directory[4096];
    format_text(attempt_directory, sizeof(attempt_directory), "%s/attempt-tmp/%s", directory, block);
    if (is_directory(attempt_directory))
    {
        char raw_destination[4096];
        format_text(raw_destination, sizeof(raw_destination), "%s/raw", destination);
        char* raw_args[] = { "cp", "-a", "--", attempt_directory, raw_destination, NULL };
        int raw_status = run_argv(raw_args, NULL, NULL, NULL);
        if (raw_status != 0)
        {
            fail_status(raw_status);
        }
    }
}

// Has the campaign's own program begin or finish a block, and gives its status. What a job of the block hands on to its steps isn't wanted here.
static int campaign_block(const char* command, const char* block, const char* outcomes_path)
{
    char attempt[256];
    char campaign_binary[4096];
    char state_path[4096];
    format_text(attempt, sizeof(attempt), "%s-%s", require_env("GITHUB_RUN_ID"), require_env("GITHUB_RUN_ATTEMPT"));
    format_text(campaign_binary, sizeof(campaign_binary), "%s/campaign", directory);
    format_text(state_path, sizeof(state_path), "%s/state", directory);
    char* args[] = {
        campaign_binary, (char*)command, contract_path, state_path, (char*)block, attempt, (char*)outcomes_path, NULL
    };
    return run_argv(args, NULL, NULL, NULL);
}

static int finish_campaign(size_t extra, char** arguments)
{
    int result = 0;
    if (extra != 2)
    {
        exit(1);
    }
    const char* block = arguments[0];
    const char* outcomes = arguments[1];
    char destination[4096];
    char outcomes_path[4096];
    format_text(destination, sizeof(destination), "%s/campaign-block", job_temp);
    format_text(outcomes_path, sizeof(outcomes_path), "%s/outcomes.json", destination);
    retain_attempt(destination, block, outcomes);
    load_prepared(false);
    retain_contract(destination);
    const char* window_setting = getenv("BUSTER_CAMPAIGN_WINDOW");
    bool ok = window_setting == NULL || strcmp(window_setting, "closed") != 0;
    if (ok && verify_contract_inputs(contract_path) != 0)
    {
        ok = false;
    }
    if (ok && !check_source())
    {
        ok = false;
    }
    if (ok && !check_bundle())
    {
        ok = false;
    }
    result = ok ? campaign_block("finish", block, outcomes_path) : 1;
    retain_state(destination, block);
    return result;
}

// Whether none of a block's cases, separated by commas, has anything to measure. The preparation's step says it of each case in
// BUSTER_CAMPAIGN_CASE_c013 and so on, by the condition of the case's own step. Only a plain `false` counts, so a case that nothing is said of
// is measured.
static bool block_is_idle(char* cases)
{
    bool idle = cases[0] != 0;
    char* save = NULL;
    for (char* id = strtok_r(cases, ",", &save); id != NULL; id = strtok_r(NULL, ",", &save))
    {
        char name[64];
        format_text(name, sizeof(name), "BUSTER_CAMPAIGN_CASE_%s", id);
        idle = idle && strcmp(env_default(name, ""), "false") == 0;
    }
    return idle;
}

// Seals a block of which every case is skipped, as its own job would, and retains it in RUNNER_TEMP/campaign-idle/BLOCK. Whether it's complete.
static bool seal_idle_block(const char* block)
{
    char* outcomes_args[] = {
        "jq", "-c", "--arg", "block", (char*)block,
        "[.blocks[] | select(.id == $block).cases[] | {key:., value:{outcome:\"skipped\", conclusion:\"skipped\"}}] | from_entries", contract_path, NULL
    };
    int outcomes_status = 1;
    char* outcomes = argv_text_status(outcomes_args, NULL, &outcomes_status);
    if (outcomes_status != 0 || outcomes == NULL)
    {
        exit(1);
    }
    char destination[4096];
    char outcomes_path[4096];
    format_text(destination, sizeof(destination), "%s/campaign-idle/%s", job_temp, block);
    format_text(outcomes_path, sizeof(outcomes_path), "%s/outcomes.json", destination);
    retain_attempt(destination, block, outcomes);
    free(outcomes);
    retain_contract(destination);
    const bool complete = campaign_block("begin", block, NULL) == 0 && campaign_block("finish", block, outcomes_path) == 0;
    retain_state(destination, block);
    return complete;
}

// Seals the blocks that have nothing to measure, in the preparation, which has the machine already. Their jobs run on GitHub's machines and
// hand this evidence on, so they don't wait for the 9700X (docs/ci-campaigns.md has what that cost). Gives the blocks' names as a JSON array. A block that can't be
// sealed isn't among them: its job runs on the 9700X as before and says why. Only a backlog's run is asked: the snapshot measures everything, and
// its wavefront block has more to do than its case.
static char* seal_idle_blocks(void)
{
    char* idle = strdup("[");
    char* list_args[] = { "jq", "-r", ".blocks[] | [.id, (.cases | join(\",\"))] | @tsv", contract_path, NULL };
    int list_status = 1;
    char* list = argv_text_status(list_args, NULL, &list_status);
    if (idle == NULL || list == NULL || list_status != 0)
    {
        exit(1);
    }
    const bool backlog = strcmp(env_default("BUSTER_CAMPAIGN_PURPOSE", "full"), "backlog") == 0;
    char* save = NULL;
    for (char* line = strtok_r(list, "\n", &save); backlog && line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        char* tab = strchr(line, '\t');
        if (tab == NULL)
        {
            exit(1);
        }
        *tab = 0;
        if (block_is_idle(tab + 1) && seal_idle_block(line))
        {
            char* more = NULL;
            if (asprintf(&more, "%s%s\"%s\"", idle, idle[1] != 0 ? "," : "", line) < 0 || more == NULL)
            {
                exit(1);
            }
            free(idle);
            idle = more;
        }
    }
    free(list);
    char* result = NULL;
    if (asprintf(&result, "%s]", idle) < 0 || result == NULL)
    {
        exit(1);
    }
    free(idle);
    return result;
}

static void save_campaign(size_t extra, char** arguments)
{
    (void)arguments;
    if (extra != 0)
    {
        exit(1);
    }
    format_text(directory, sizeof(directory), "%s", require_env("BUSTER_CAMPAIGN_DIRECTORY"));
    format_text(tree_path, sizeof(tree_path), "%s/tree", directory);
    format_text(prepared_path, sizeof(prepared_path), "%s/prepared.json", directory);
    format_text(contract_path, sizeof(contract_path), "%s/contract.json", directory);
    int lock_descriptor = open_preparation_lock();
    (void)lock_descriptor;
    char marker[4096];
    format_text(marker, sizeof(marker), "%s/prepared.complete", directory);
    if (!is_regular_file(marker))
    {
        const char* native = require_env("BUSTER_CAMPAIGN_NATIVE");
        if (strcmp(native, "passed") != 0)
        {
            exit(1);
        }
        const char* host = require_env("BUSTER_CAMPAIGN_HOST");
        const char* native_mode = require_env("BUSTER_CAMPAIGN_NATIVE_MODE");
        char specification_path[4096];
        format_text(specification_path, sizeof(specification_path), "%s/specification.json", directory);
        char* spec_args[] = { "jq", "-r", ".native_mode", specification_path, NULL };
        int spec_status = 1;
        char* spec_mode = argv_text_status(spec_args, NULL, &spec_status);
        bool mode_ok = spec_status == 0 && spec_mode != NULL && strcmp(native_mode, spec_mode) == 0;
        free(spec_mode);
        if (!mode_ok)
        {
            exit(1);
        }
        if (chdir(tree_path) != 0)
        {
            exit(1);
        }
        char* head_args[] = { "git", "rev-parse", "HEAD", NULL };
        int head_status = 1;
        char* head = argv_text_status(head_args, NULL, &head_status);
        const char* expected_head = require_env("GITHUB_SHA");
        bool head_ok = head_status == 0 && head != NULL && strcmp(head, expected_head) == 0;
        free(head);
        if (!head_ok)
        {
            exit(1);
        }
        char* diff_args[] = { "git", "diff", "--exit-code", "HEAD", "--", NULL };
        int diff_status = run_argv(diff_args, NULL, NULL, NULL);
        if (diff_status != 0)
        {
            fail_status(diff_status);
        }
        const char* bundle_env = getenv("BUSTER_BUNDLE_RUNTIME_DIGEST");
        const char* bundle_digest = bundle_env != NULL ? bundle_env : "";
        char source_sha[4096];
        char source_entries[4096];
        char tool_path[4096];
        char environment_path[4096];
        format_text(source_sha, sizeof(source_sha), "%s/source.sha256", directory);
        format_text(source_entries, sizeof(source_entries), "%s/source.entries", directory);
        format_text(tool_path, sizeof(tool_path), "%s/campaign", directory);
        format_text(environment_path, sizeof(environment_path), "%s/environment.json", directory);
        char* source_sha_quoted = shell_quote(source_sha);
        int ls_status = bash_run_status("git ls-files -z | xargs -0 sha256sum > %s", source_sha_quoted);
        free(source_sha_quoted);
        if (ls_status != 0)
        {
            fail_status(ls_status);
        }
        int entries_status = source_entries_to_file(tree_path, source_entries);
        if (entries_status != 0)
        {
            fail_status(entries_status);
        }
        compile_tool(tool_path);
        if (bundle_digest[0] != 0)
        {
            const char* builds = require_defined_env("BUSTER_BENCHMARK_BUILDS");
            if (!verify_bundle_runtime(builds, bundle_digest))
            {
                fail_status(1);
            }
        }
        const char* compiler = require_defined_env("BUSTER_COMPILER");
        const char* builds = require_defined_env("BUSTER_BENCHMARK_BUILDS");
        const char* environment_program =
            "{host:$host,native:\"passed\",environment:{BUSTER_COMPILER:$compiler,BUSTER_BENCHMARK_BUILDS:$ab,"
            "BUSTER_CAMPAIGN_NATIVE_MODE:$native_mode}} | "
            "if $bundle != \"\" then .environment += {BUSTER_BUNDLE_RUNTIME_DIGEST:$bundle} else . end";
        char* environment_args[] = {
            "jq", "-S", "-n",
            "--arg", "host", (char*)host,
            "--arg", "native_mode", (char*)native_mode,
            "--arg", "compiler", (char*)compiler,
            "--arg", "ab", (char*)builds,
            "--arg", "bundle", (char*)bundle_digest,
            (char*)environment_program, NULL
        };
        char* environment_data = NULL;
        size_t environment_length = 0;
        int environment_status = run_argv(environment_args, NULL, &environment_data, &environment_length);
        bool environment_written = environment_status == 0 && environment_data != NULL &&
                                   write_bytes(environment_path, environment_data, environment_length);
        free(environment_data);
        if (!environment_written)
        {
            fail_status(environment_status == 0 ? 1 : environment_status);
        }
        const char* compiler_required = require_env("BUSTER_COMPILER");
        const char* builds_required = require_env("BUSTER_BENCHMARK_BUILDS");
        char* files[32];
        size_t file_count = 0;
        files[file_count++] = (char*)compiler_required;
        char tree_compiler[4096];
        format_text(tree_compiler, sizeof(tree_compiler), "%s/build/compiler", tree_path);
        files[file_count++] = tree_compiler;
        static const char* const wavefront_binaries[] = {
            "buster-ld", "buster-wf", "buster-cc", "wf_gates", "wf_bench"
        };
        char tree_wavefront[sizeof(wavefront_binaries) / sizeof(wavefront_binaries[0])][4096];
        for (size_t i = 0; i < sizeof(wavefront_binaries) / sizeof(wavefront_binaries[0]); i += 1)
        {
            format_text(tree_wavefront[i], sizeof(tree_wavefront[i]), "%s/build/%s", tree_path, wavefront_binaries[i]);
            files[file_count++] = tree_wavefront[i];
        }
        files[file_count++] = tool_path;
        files[file_count++] = source_sha;
        files[file_count++] = source_entries;
        files[file_count++] = specification_path;
        files[file_count++] = environment_path;
        const char* tools[] = { "clang", "ld", "gcc", "perf" };
        for (size_t i = 0; i < 4; i += 1)
        {
            char* tool = find_in_path(tools[i]);
            if (tool == NULL)
            {
                exit(1);
            }
            files[file_count++] = tool;
        }
        if (bundle_digest[0] != 0)
        {
            char* runtime_file = NULL;
            if (asprintf(&runtime_file, "%s/runtime.sha256", builds_required) < 0 || runtime_file == NULL)
            {
                exit(1);
            }
            files[file_count++] = runtime_file;
        }
        char inputs_jsonl[4096];
        char inputs_json[4096];
        char blocks_json[4096];
        format_text(inputs_jsonl, sizeof(inputs_jsonl), "%s/inputs.jsonl", directory);
        format_text(inputs_json, sizeof(inputs_json), "%s/inputs.json", directory);
        format_text(blocks_json, sizeof(blocks_json), "%s/blocks.json", directory);
        if (!write_bytes(inputs_jsonl, "", 0))
        {
            exit(1);
        }
        for (size_t i = 0; i < file_count; i += 1)
        {
            char resolved[PATH_MAX];
            if (realpath(files[i], resolved) == NULL || !is_regular_file(resolved))
            {
                exit(1);
            }
            char digest[65];
            if (!hash_file(resolved, digest))
            {
                exit(1);
            }
            char* line_args[] = {
                "jq", "-cn", "--arg", "path", resolved, "--arg", "sha256", digest,
                "{path:$path,sha256:$sha256}", NULL
            };
            char* line = NULL;
            size_t line_length = 0;
            int line_status = run_argv(line_args, NULL, &line, &line_length);
            bool appended = line_status == 0 && line != NULL && append_bytes(inputs_jsonl, line, line_length);
            free(line);
            if (!appended)
            {
                fail_status(line_status == 0 ? 1 : line_status);
            }
        }
        char* unique_args[] = { "jq", "-s", "unique_by(.path)", inputs_jsonl, NULL };
        char* unique_data = NULL;
        size_t unique_length = 0;
        int unique_status = run_argv(unique_args, NULL, &unique_data, &unique_length);
        bool unique_written = unique_status == 0 && unique_data != NULL && write_bytes(inputs_json, unique_data, unique_length);
        free(unique_data);
        if (!unique_written)
        {
            fail_status(unique_status == 0 ? 1 : unique_status);
        }
        char inventory_path[4096];
        format_text(inventory_path, sizeof(inventory_path), "%s/src/buster/tools/ci/campaign-inventory.tsv", tree_path);
        char* inventory_quoted = shell_quote(inventory_path);
        char* blocks_quoted = shell_quote(blocks_json);
        int blocks_status = bash_run_status(
            "jq -Rn '[inputs | select(startswith(\"#\") | not) | select(length>0) | split(\"\\t\") | "
            "{id:.[0],seconds:(.[1]|tonumber),case:.[2]}] | group_by(.id) | "
            "map({id:.[0].id,seconds:.[0].seconds,cases:map(.case)})' < %s > %s",
            inventory_quoted, blocks_quoted);
        free(inventory_quoted);
        free(blocks_quoted);
        if (blocks_status != 0)
        {
            fail_status(blocks_status);
        }
        int bound = strcmp(env_default("BUSTER_CAMPAIGN_PURPOSE", "full"), "backlog") == 0 ? 1200 : 1500;
        char bound_text[32];
        format_text(bound_text, sizeof(bound_text), "%d", bound);
        const char* contract_program =
            "{version:1,request,source,harness:.recipe,config:.config,"
            "campaign_seconds:$bound,inputs:$inputs[0],blocks:$blocks[0]}";
        char* contract_args[] = {
            "jq", "-S", "--argjson", "bound", bound_text, "--slurpfile", "inputs", inputs_json,
            "--slurpfile", "blocks", blocks_json, (char*)contract_program, specification_path, NULL
        };
        char* contract_data = NULL;
        size_t contract_length = 0;
        int contract_status = run_argv(contract_args, NULL, &contract_data, &contract_length);
        char contract_tmp[4096];
        format_text(contract_tmp, sizeof(contract_tmp), "%s/contract.tmp", directory);
        bool contract_written = contract_status == 0 && contract_data != NULL &&
                                write_bytes(contract_tmp, contract_data, contract_length);
        free(contract_data);
        if (!contract_written)
        {
            fail_status(contract_status == 0 ? 1 : contract_status);
        }
        publish_file(contract_tmp, contract_path);
        if (!hash_file(contract_path, campaign_digest))
        {
            exit(1);
        }
        char state_path[4096];
        format_text(state_path, sizeof(state_path), "%s/state", directory);
        char* init_args[] = { tool_path, "init", contract_path, state_path, NULL };
        int init_status = run_argv(init_args, NULL, NULL, NULL);
        if (init_status != 0)
        {
            fail_status(init_status);
        }
        char started_path[4096];
        format_text(started_path, sizeof(started_path), "%s/preparation.started", directory);
        char* started = read_trimmed(started_path);
        long long started_seconds = started != NULL ? strtoll(started, NULL, 10) : 0;
        free(started);
        long long elapsed = (long long)time(NULL) - started_seconds;
        char seconds_text[32];
        format_text(seconds_text, sizeof(seconds_text), "%lld", elapsed);
        const char* prepared_program =
            ". + {version:1,campaign:$campaign,tree:$tree,preparation_seconds:$seconds}";
        char* prepared_args[] = {
            "jq", "-S", "--arg", "campaign", campaign_digest, "--arg", "tree", tree_path,
            "--argjson", "seconds", seconds_text, (char*)prepared_program, environment_path, NULL
        };
        char* prepared_data = NULL;
        size_t prepared_length = 0;
        int prepared_status = run_argv(prepared_args, NULL, &prepared_data, &prepared_length);
        char prepared_tmp[4096];
        format_text(prepared_tmp, sizeof(prepared_tmp), "%s/prepared.tmp", directory);
        bool prepared_written = prepared_status == 0 && prepared_data != NULL &&
                                write_bytes(prepared_tmp, prepared_data, prepared_length);
        free(prepared_data);
        if (!prepared_written)
        {
            fail_status(prepared_status == 0 ? 1 : prepared_status);
        }
        publish_file(prepared_tmp, prepared_path);
        char sha_list_tmp[4096];
        char prepared_sha[4096];
        format_text(sha_list_tmp, sizeof(sha_list_tmp), "%s/prepared.sha256.tmp", directory);
        format_text(prepared_sha, sizeof(prepared_sha), "%s/prepared.sha256", directory);
        char* sha_list_args[] = {
            "sha256sum", "contract.json", "prepared.json", "source.sha256", "source.entries",
            "specification.json", "environment.json", NULL
        };
        char* sha_data = NULL;
        size_t sha_length = 0;
        int sha_status = run_argv(sha_list_args, directory, &sha_data, &sha_length);
        bool sha_written = sha_status == 0 && sha_data != NULL && write_bytes(sha_list_tmp, sha_data, sha_length);
        free(sha_data);
        if (!sha_written)
        {
            fail_status(sha_status == 0 ? 1 : sha_status);
        }
        publish_file(sha_list_tmp, prepared_sha);
        char* sync_dir_args[] = { "sync", "-f", directory, NULL };
        int sync_status = run_argv(sync_dir_args, NULL, NULL, NULL);
        if (sync_status != 0)
        {
            fail_status(sync_status);
        }
        char complete_hash[65];
        if (!hash_file(prepared_sha, complete_hash))
        {
            exit(1);
        }
        char complete_tmp[4096];
        format_text(complete_tmp, sizeof(complete_tmp), "%s/prepared.complete.tmp", directory);
        char complete_text[80];
        format_text(complete_text, sizeof(complete_text), "%s\n", complete_hash);
        if (!write_text(complete_tmp, complete_text))
        {
            exit(1);
        }
        char* sync_file_args[] = { "sync", "-d", complete_tmp, NULL };
        int sync_file_status = run_argv(sync_file_args, NULL, NULL, NULL);
        if (sync_file_status != 0)
        {
            fail_status(sync_file_status);
        }
        publish_file(complete_tmp, marker);
        int sync_final = run_argv(sync_dir_args, NULL, NULL, NULL);
        if (sync_final != 0)
        {
            fail_status(sync_final);
        }
    }
    load_prepared(true);
    const char* host = require_env("BUSTER_CAMPAIGN_HOST");
    char* host_args[] = { "jq", "-r", ".host", prepared_path, NULL };
    int host_status = 1;
    char* host_value = argv_text_status(host_args, NULL, &host_status);
    bool host_ok = host_status == 0 && host_value != NULL && strcmp(host_value, host) == 0;
    free(host_value);
    if (!host_ok)
    {
        exit(1);
    }
    export_environment();
    // Each block is in one of the two matrices. An empty one is an empty output, on which the workflow leaves its job out. The key of the name
    // is the name of a job that is left out, so each has its own.
    char* idle = seal_idle_blocks();
    static const char* const matrices[2][2] = { { "matrix", "name" }, { "idle", "idle_name" } };
    for (size_t i = 0; i < 2; i += 1)
    {
        const char* matrix_program =
            "[.blocks[] | select((.id as $id | $idle | index($id) != null) == ($which == \"idle\")) | "
            "{block:.id,($name):(\"Native measurement block (\" + .id + \")\"),seconds,minutes:((.seconds/60|ceil)+2+$lock_wait_minutes)}] | "
            "if length == 0 then \"\" else ({include:.} | tojson) end";
        char* matrix_args[] = {
            "jq", "-r", "--argjson", "lock_wait_minutes", "10", "--argjson", "idle", idle, "--arg", "which", (char*)matrices[i][0],
            "--arg", "name", (char*)matrices[i][1],
            (char*)matrix_program, contract_path, NULL
        };
        int matrix_status = 1;
        char* matrix = argv_text_status(matrix_args, NULL, &matrix_status);
        if (matrix_status != 0 || matrix == NULL)
        {
            exit(1);
        }
        output_value(matrices[i][0], matrix);
        free(matrix);
    }
    free(idle);
    output_value("directory", directory);
    output_value("campaign", campaign_digest);
    output_value("native", "passed");
    char prepare_directory[4096];
    format_text(prepare_directory, sizeof(prepare_directory), "%s/campaign-prepare", job_temp);
    if (!mkdir_p_mode(prepare_directory, 0755))
    {
        exit(1);
    }
    char specification_path[4096];
    char prepared_sha[4096];
    char environment_path[4096];
    format_text(specification_path, sizeof(specification_path), "%s/specification.json", directory);
    format_text(prepared_sha, sizeof(prepared_sha), "%s/prepared.sha256", directory);
    format_text(environment_path, sizeof(environment_path), "%s/environment.json", directory);
    char* copy_args[] = {
        "cp", "--", contract_path, prepared_path, prepared_sha, specification_path, environment_path,
        prepare_directory, NULL
    };
    int copy_status = run_argv(copy_args, NULL, NULL, NULL);
    if (copy_status != 0)
    {
        fail_status(copy_status);
    }
    char evidence_directory[4096];
    format_text(evidence_directory, sizeof(evidence_directory), "%s/bundle-runtime/evidence", directory);
    if (is_directory(evidence_directory))
    {
        char bundle_destination[4096];
        format_text(bundle_destination, sizeof(bundle_destination), "%s/bundle", prepare_directory);
        char* evidence_args[] = { "cp", "-a", "--", evidence_directory, bundle_destination, NULL };
        int evidence_status = run_argv(evidence_args, NULL, NULL, NULL);
        if (evidence_status != 0)
        {
            fail_status(evidence_status);
        }
        char ownership_source[4096];
        char ownership_destination[4096];
        format_text(ownership_source, sizeof(ownership_source), "%s/bundle-runtime/provenance/ownership", directory);
        format_text(ownership_destination, sizeof(ownership_destination), "%s/bundle/head-ownership", prepare_directory);
        char* ownership_args[] = { "cp", "--", ownership_source, ownership_destination, NULL };
        int ownership_status = run_argv(ownership_args, NULL, NULL, NULL);
        if (ownership_status != 0)
        {
            fail_status(ownership_status);
        }
    }
}

static void begin_campaign(size_t extra, char** arguments)
{
    if (extra != 1)
    {
        exit(1);
    }
    const char* block = arguments[0];
    load_prepared(true);
    const char* host = require_env("BUSTER_CAMPAIGN_HOST");
    char* host_args[] = { "jq", "-r", ".host", prepared_path, NULL };
    int host_status = 1;
    char* host_value = argv_text_status(host_args, NULL, &host_status);
    bool host_ok = host_status == 0 && host_value != NULL && strcmp(host_value, host) == 0;
    free(host_value);
    if (!host_ok)
    {
        exit(1);
    }
    const char* run_id = require_env("GITHUB_RUN_ID");
    const char* run_attempt = require_env("GITHUB_RUN_ATTEMPT");
    char attempt[256];
    format_text(attempt, sizeof(attempt), "%s-%s", run_id, run_attempt);
    export_environment();
    environment_value("BUSTER_CAMPAIGN_BLOCK", block);
    environment_value("BUSTER_CAMPAIGN_ATTEMPT", attempt);
    char temporary[4096];
    format_text(temporary, sizeof(temporary), "%s/attempt-tmp/%s/%s", directory, block, attempt);
    if (!mkdir_p_mode(temporary, 0755))
    {
        exit(1);
    }
    environment_value("BUSTER_CAMPAIGN_TEMP", temporary);
    const char* output_path = require_env("GITHUB_OUTPUT");
    char campaign_binary[4096];
    char state_path[4096];
    format_text(campaign_binary, sizeof(campaign_binary), "%s/campaign", directory);
    format_text(state_path, sizeof(state_path), "%s/state", directory);
    char* begin_args[] = { campaign_binary, "begin", contract_path, state_path, (char*)block, attempt, NULL };
    char* output = NULL;
    size_t length = 0;
    int status = run_argv(begin_args, NULL, &output, &length);
    if (output != NULL)
    {
        (void)fwrite(output, 1, length, stdout);
        (void)fflush(stdout);
        FILE* file = fopen(output_path, "ab");
        if (file == NULL)
        {
            free(output);
            exit(1);
        }
        if (length != 0 && fwrite(output, 1, length, file) != length)
        {
            fclose(file);
            free(output);
            exit(1);
        }
        if (fclose(file) != 0)
        {
            free(output);
            exit(1);
        }
        free(output);
    }
    if (status != 0)
    {
        fail_status(status);
    }
}

static void report_error(const char* errors_path, const char* message)
{
    fputs(message, stderr);
    if (!append_bytes(errors_path, message, strlen(message)))
    {
        exit(1);
    }
}

static bool case_log_name(const char* name)
{
    return strlen(name) == 8 && name[0] == 'c' &&
           name[1] >= '0' && name[1] <= '9' && name[2] >= '0' && name[2] <= '9' &&
           name[3] >= '0' && name[3] <= '9' && strcmp(name + 4, ".log") == 0;
}

static int compare_strings(const void* left, const void* right)
{
    const char* left_text = *(const char* const*)left;
    const char* right_text = *(const char* const*)right;
    return strcmp(left_text, right_text);
}

static char** list_case_logs(const char* attempt_directory, size_t* count)
{
    char** result = NULL;
    size_t items = 0;
    DIR* handle = opendir(attempt_directory);
    if (handle != NULL)
    {
        for (struct dirent* entry = readdir(handle); entry != NULL; entry = readdir(handle))
        {
            if (case_log_name(entry->d_name))
            {
                char path[4096];
                format_text(path, sizeof(path), "%s/%s", attempt_directory, entry->d_name);
                char** grown = realloc(result, (items + 1) * sizeof(char*));
                if (grown == NULL)
                {
                    closedir(handle);
                    free(result);
                    *count = 0;
                    exit(1);
                }
                result = grown;
                result[items++] = strdup(path);
            }
        }
        closedir(handle);
    }
    if (items > 1)
    {
        qsort(result, items, sizeof(char*), compare_strings);
    }
    *count = items;
    return result;
}

static bool valid_measure(const char* value)
{
    bool valid = value[0] != 0;
    for (size_t i = 0; valid && value[i] != 0; i += 1)
    {
        valid = (value[i] >= 'a' && value[i] <= 'z') || (value[i] >= '0' && value[i] <= '9') || value[i] == '-';
    }
    return valid;
}

static bool valid_verdict(const char* value)
{
    bool valid = value[0] != 0;
    for (size_t i = 0; valid && value[i] != 0; i += 1)
    {
        valid = (value[i] >= 'a' && value[i] <= 'z') || (value[i] >= '0' && value[i] <= '9') ||
                value[i] == '.' || value[i] == '+' || value[i] == '%' || value[i] == '-';
    }
    return valid;
}

typedef struct MoveList MoveList;
struct MoveList
{
    char** items;
    size_t count;
    size_t capacity;
};

static void move_list_append(MoveList* list, const char* item)
{
    if (list->count == list->capacity)
    {
        size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
        char** grown = realloc(list->items, next * sizeof(char*));
        if (grown == NULL)
        {
            exit(1);
        }
        list->items = grown;
        list->capacity = next;
    }
    list->items[list->count] = strdup(item);
    if (list->items[list->count] == NULL)
    {
        exit(1);
    }
    list->count += 1;
}

static void collect_log_moves(const char* log_path, const char* case_id, const char* block, const char* errors_path, MoveList* moves, bool* complete)
{
    size_t length = 0;
    char* data = read_file_bytes(log_path, &length);
    if (data != NULL)
    {
        size_t offset = 0;
        while (offset < length)
        {
            char* newline = memchr(data + offset, '\n', length - offset);
            size_t line_length = newline != NULL ? (size_t)(newline - (data + offset)) : length - offset;
            if (line_length >= 12 && memcmp(data + offset, "BUSTER_MOVE ", 12) == 0)
            {
                char* line = strndup(data + offset, line_length);
                if (line == NULL)
                {
                    free(data);
                    exit(1);
                }
                size_t trimmed = strlen(line);
                while (trimmed > 0 && (line[trimmed - 1] == ' ' || line[trimmed - 1] == '\t'))
                {
                    line[--trimmed] = 0;
                }
                char* tokens[5] = { 0 };
                size_t token_count = 0;
                char* at = line;
                bool tokenizing = true;
                while (tokenizing)
                {
                    while (*at == ' ' || *at == '\t')
                    {
                        at += 1;
                    }
                    if (*at == 0)
                    {
                        tokenizing = false;
                    }
                    else
                    {
                        char* start = at;
                        while (*at != 0 && *at != ' ' && *at != '\t')
                        {
                            at += 1;
                        }
                        if (*at != 0)
                        {
                            *at++ = 0;
                        }
                        if (token_count < 5)
                        {
                            tokens[token_count] = start;
                        }
                        token_count += 1;
                    }
                }
                bool valid = token_count == 4 && tokens[0] != NULL && strcmp(tokens[0], "BUSTER_MOVE") == 0 &&
                             tokens[1] != NULL && strcmp(tokens[1], case_id) == 0 &&
                             tokens[2] != NULL && valid_measure(tokens[2]) &&
                             tokens[3] != NULL && valid_verdict(tokens[3]);
                if (valid)
                {
                    char* item = NULL;
                    if (asprintf(&item, "%s:%s:%s", tokens[1], tokens[2], tokens[3]) < 0 || item == NULL)
                    {
                        free(line);
                        free(data);
                        exit(1);
                    }
                    move_list_append(moves, item);
                    free(item);
                }
                else
                {
                    char* message = NULL;
                    if (asprintf(&message,
                            "Block %s case %s has a move that is not CASE MEASURE VERDICT of its own case.\n",
                            block, case_id) < 0 || message == NULL)
                    {
                        free(line);
                        free(data);
                        exit(1);
                    }
                    report_error(errors_path, message);
                    free(message);
                    *complete = false;
                }
                free(line);
            }
            offset += line_length + (newline != NULL ? 1 : 0);
            if (newline == NULL)
            {
                break;
            }
        }
        free(data);
    }
}

static char* join_moves(const MoveList* moves)
{
    size_t total = 0;
    for (size_t i = 0; i < moves->count; i += 1)
    {
        total += strlen(moves->items[i]);
        if (i != 0)
        {
            total += 1;
        }
    }
    char* result = malloc(total + 1);
    if (result == NULL)
    {
        exit(1);
    }
    size_t offset = 0;
    for (size_t i = 0; i < moves->count; i += 1)
    {
        if (i != 0)
        {
            result[offset++] = ',';
        }
        size_t length = strlen(moves->items[i]);
        memcpy(result + offset, moves->items[i], length);
        offset += length;
    }
    result[offset] = 0;
    return result;
}

static int collect_preparation_error(const char* report, const char* reason)
{
    char report_path[4096];
    format_text(report_path, sizeof(report_path), "%s/report.json", report);
    const char* result_value = env_default("BUSTER_CAMPAIGN_PREPARE_RESULT", "unknown");
    const char* program =
        "{version:1,status:\"incomplete\",complete:false,completed_blocks:0,blocks:[],"
        "preparation_result:$preparation_result,reason:$reason}";
    char* arguments[] = {
        "jq", "-n", "--arg", "preparation_result", (char*)result_value, "--arg", "reason", (char*)reason,
        (char*)program, NULL
    };
    char* output = NULL;
    size_t length = 0;
    int status = run_argv(arguments, NULL, &output, &length);
    bool written = status == 0 && output != NULL && write_bytes(report_path, output, length);
    if (output != NULL)
    {
        (void)fwrite(output, 1, length, stdout);
        free(output);
    }
    if (!written)
    {
        fail_status(status == 0 ? 1 : status);
    }
    return 1;
}

static int collect_campaign(size_t extra, char** arguments)
{
    (void)arguments;
    int result = 0;
    if (extra != 1)
    {
        exit(1);
    }
    const char* evidence = arguments[0];
    char report[4096];
    format_text(report, sizeof(report), "%s/campaign-report", job_temp);
    if (mkdir(report, 0777) != 0)
    {
        exit(1);
    }
    char errors_path[4096];
    format_text(errors_path, sizeof(errors_path), "%s/errors.txt", report);
    const char* preparation_error = NULL;
    char* preparation = latest_artifact(evidence, "campaign-prepare-");
    if (preparation == NULL)
    {
        preparation_error = "missing or ambiguous preparation artifact";
    }
    else if (!verify_preparation_artifact(preparation, report))
    {
        preparation_error = "unverifiable preparation artifact";
    }
    else
    {
        char report_blocks[4096];
        format_text(report_blocks, sizeof(report_blocks), "%s/state/blocks", report);
        if (!mkdir_p_mode(report_blocks, 0755))
        {
            exit(1);
        }
        char campaign_binary[4096];
        format_text(campaign_binary, sizeof(campaign_binary), "%s/campaign", report);
        compile_tool(campaign_binary);
        char report_contract[4096];
        char report_state[4096];
        format_text(report_contract, sizeof(report_contract), "%s/contract.json", report);
        format_text(report_state, sizeof(report_state), "%s/state", report);
        char* init_args[] = { campaign_binary, "init", report_contract, report_state, NULL };
        if (run_argv(init_args, NULL, NULL, NULL) != 0)
        {
            preparation_error = "unverifiable preparation artifact";
        }
    }
    free(preparation);
    if (preparation_error != NULL)
    {
        result = collect_preparation_error(report, preparation_error);
    }
    else
    {
        bool complete = true;
        char report_contract[4096];
        char report_prepared[4096];
        format_text(report_contract, sizeof(report_contract), "%s/contract.json", report);
        format_text(report_prepared, sizeof(report_prepared), "%s/prepared.json", report);
        char* block_args[] = { "jq", "-r", ".blocks[].id", report_contract, NULL };
        int block_status = 1;
        char* blocks = argv_text_status(block_args, NULL, &block_status);
        if (blocks == NULL || block_status != 0)
        {
            free(blocks);
            blocks = strdup("");
        }
        char* block_save = NULL;
        for (char* block = strtok_r(blocks, "\n", &block_save); block != NULL; block = strtok_r(NULL, "\n", &block_save))
        {
            if (block[0] == 0)
            {
                continue;
            }
            char* prefix = NULL;
            if (asprintf(&prefix, "campaign-block-%s-", block) < 0 || prefix == NULL)
            {
                free(blocks);
                exit(1);
            }
            char* artifact = latest_artifact(evidence, prefix);
            free(prefix);
            if (artifact == NULL)
            {
                char* message = NULL;
                if (asprintf(&message, "Block %s has missing or ambiguous attempt artifacts.\n", block) < 0 || message == NULL)
                {
                    free(blocks);
                    exit(1);
                }
                report_error(errors_path, message);
                free(message);
                complete = false;
            }
            else
            {
                char job_path[4096];
                format_text(job_path, sizeof(job_path), "%s/job.json", artifact);
                if (is_regular_file(job_path))
                {
                    char* window_args[] = { "jq", "-r", ".window", job_path, NULL };
                    int window_status = 1;
                    char* window = argv_text_status(window_args, NULL, &window_status);
                    if (window_status == 0 && window != NULL && strcmp(window, "closed") == 0)
                    {
                        output_value("window", "closed");
                        complete = false;
                    }
                    free(window);
                }
                char artifact_contract[4096];
                char artifact_prepared[4096];
                format_text(artifact_contract, sizeof(artifact_contract), "%s/contract.json", artifact);
                format_text(artifact_prepared, sizeof(artifact_prepared), "%s/prepared.json", artifact);
                char block_state[4096];
                format_text(block_state, sizeof(block_state), "%s/state/blocks/%s", artifact, block);
                if (same_file(report_contract, artifact_contract) && same_file(report_prepared, artifact_prepared) &&
                    is_directory(block_state))
                {
                    char report_blocks[4096];
                    format_text(report_blocks, sizeof(report_blocks), "%s/state/blocks", report);
                    char* copy_args[] = { "cp", "-a", "--", block_state, report_blocks, NULL };
                    int copy_status = run_argv(copy_args, NULL, NULL, NULL);
                    if (copy_status != 0)
                    {
                        free(artifact);
                        free(blocks);
                        fail_status(copy_status);
                    }
                }
                else
                {
                    char* message = NULL;
                    if (asprintf(&message, "Block %s has missing or incompatible evidence.\n", block) < 0 || message == NULL)
                    {
                        free(artifact);
                        free(blocks);
                        exit(1);
                    }
                    report_error(errors_path, message);
                    free(message);
                    complete = false;
                }
                free(artifact);
            }
        }
        free(blocks);
        char campaign_binary[4096];
        char report_state[4096];
        char report_path[4096];
        format_text(campaign_binary, sizeof(campaign_binary), "%s/campaign", report);
        format_text(report_state, sizeof(report_state), "%s/state", report);
        format_text(report_path, sizeof(report_path), "%s/report.json", report);
        char* report_args[] = { campaign_binary, "report", report_contract, report_state, NULL };
        char* report_data = NULL;
        size_t report_length = 0;
        int report_status = run_argv(report_args, NULL, &report_data, &report_length);
        bool report_written = report_data != NULL && write_bytes(report_path, report_data, report_length);
        if (report_data != NULL)
        {
            (void)fwrite(report_data, 1, report_length, stdout);
            free(report_data);
        }
        if (report_status != 0 || !report_written)
        {
            complete = false;
        }
        if (strcmp(env_default("BUSTER_CAMPAIGN_PREPARE_RESULT", "success"), "success") != 0 ||
            strcmp(env_default("BUSTER_CAMPAIGN_BLOCKS_RESULT", "success"), "success") != 0 ||
            strcmp(env_default("BUSTER_CAMPAIGN_IDLE_RESULT", "success"), "success") != 0)
        {
            complete = false;
        }
        MoveList moves = { 0 };
        char* complete_args[] = {
            "jq", "-r", ".blocks[] | select(.status == \"complete\") | [.id, .attempt] | @tsv",
            report_path, NULL
        };
        int complete_status = 1;
        char* complete_blocks = argv_text_status(complete_args, NULL, &complete_status);
        if (complete_blocks == NULL || complete_status != 0)
        {
            free(complete_blocks);
            complete_blocks = strdup("");
        }
        char* complete_save = NULL;
        for (char* line = strtok_r(complete_blocks, "\n", &complete_save); line != NULL; line = strtok_r(NULL, "\n", &complete_save))
        {
            char* tab = strchr(line, '\t');
            if (tab == NULL)
            {
                continue;
            }
            char* block = strndup(line, (size_t)(tab - line));
            const char* attempt = tab + 1;
            if (block == NULL)
            {
                free(complete_blocks);
                exit(1);
            }
            char attempt_directory[4096];
            format_text(attempt_directory, sizeof(attempt_directory), "%s/state/blocks/%s/attempts/%s", report, block, attempt);
            size_t log_count = 0;
            char** logs = list_case_logs(attempt_directory, &log_count);
            for (size_t i = 0; i < log_count; i += 1)
            {
                const char* name = strrchr(logs[i], '/');
                name = name != NULL ? name + 1 : logs[i];
                char* case_id = strndup(name, 4);
                if (case_id == NULL)
                {
                    exit(1);
                }
                collect_log_moves(logs[i], case_id, block, errors_path, &moves, &complete);
                free(case_id);
                free(logs[i]);
            }
            free(logs);
            free(block);
        }
        free(complete_blocks);
        char* joined = join_moves(&moves);
        for (size_t i = 0; i < moves.count; i += 1)
        {
            free(moves.items[i]);
        }
        free(moves.items);
        if (strlen(joined) >= 512)
        {
            char* message = NULL;
            if (asprintf(&message, "The moves are longer than a coverage record holds: %s\n", joined) < 0 || message == NULL)
            {
                free(joined);
                exit(1);
            }
            report_error(errors_path, message);
            free(message);
            complete = false;
            free(joined);
            joined = strdup("");
        }
        output_value("moves", joined);
        free(joined);
        result = complete ? 0 : 1;
    }
    return result;
}

static void resolve_controller(void)
{
    bool resolved = false;
    char self[4096];
    ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (length > 0 && (size_t)length < sizeof(self))
    {
        self[length] = 0;
        const char* marker = "/src/buster/tools/ci/";
        char* last = NULL;
        char* scan = self;
        for (char* found = strstr(scan, marker); found != NULL; found = strstr(scan, marker))
        {
            last = found;
            scan = found + 1;
        }
        if (last != NULL && last > self)
        {
            char candidate[4096];
            size_t prefix = (size_t)(last - self);
            if (prefix < sizeof(candidate))
            {
                memcpy(candidate, self, prefix);
                candidate[prefix] = 0;
                char tools[4096];
                format_text(tools, sizeof(tools), "%s/src/buster/tools/ci", candidate);
                if (is_directory(tools) && realpath(candidate, controller) != NULL)
                {
                    resolved = true;
                }
            }
        }
    }
    if (!resolved && getcwd(controller, sizeof(controller)) == NULL)
    {
        exit(1);
    }
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc < 2)
    {
        fputs("usage: campaign-worker prepare-tree|save|begin BLOCK|finish BLOCK OUTCOMES|collect DIRECTORY\n", stderr);
        result = 1;
    }
    else
    {
        resolve_controller();
        format_text(job_temp, sizeof(job_temp), "%s", require_env("RUNNER_TEMP"));
        const char* action = argv[1];
        size_t extra = (size_t)(argc - 2);
        char** arguments = argv + 2;
        if (strcmp(action, "prepare-tree") == 0)
        {
            prepare_tree(extra, arguments);
        }
        else if (strcmp(action, "save") == 0)
        {
            save_campaign(extra, arguments);
        }
        else if (strcmp(action, "begin") == 0)
        {
            begin_campaign(extra, arguments);
        }
        else if (strcmp(action, "finish") == 0)
        {
            result = finish_campaign(extra, arguments);
        }
        else if (strcmp(action, "collect") == 0)
        {
            result = collect_campaign(extra, arguments);
        }
        else
        {
            fputs("campaign: unknown transport command\n", stderr);
            result = 2;
        }
    }
    return result;
}
