// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Select and run the CI glue fixture suites without rerunning compiler-free evidence for verified source-only
// pull requests, and with explicit force for full fixture runs.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char root_directory[PATH_MAX];
static char scratch_directory[PATH_MAX];
static char fixture_reason[256];

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("evidence-fixtures: path or command too long\n", stderr);
        exit(1);
    }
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

static void cleanup_scratch(void)
{
    if (scratch_directory[0] != 0)
    {
        (void)remove_tree(scratch_directory);
    }
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_argv(char** arguments, int* status_out)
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
    *status_out = result;
    return result;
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

static char* capture_text(char** arguments, int* status_out)
{
    size_t length = 0;
    char* data = capture_command(arguments, -2, status_out, &length);
    if (data != NULL)
    {
        while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
        {
            data[--length] = 0;
        }
    }
    return data;
}

static char* read_file_bytes(const char* path, size_t* length_out)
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

static bool write_bytes(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (ok)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool valid_hex40(const char* text, size_t length)
{
    bool valid = length == 40;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        valid = (text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f');
    }
    return valid;
}

static bool allowed_change_path(const char* path, size_t length)
{
    bool required = (length >= 7 && memcmp(path, "docs/ci", 7) == 0) ||
                    (length >= 16 && memcmp(path, "docs/commands/ci", 16) == 0);
    bool allowed = false;
    if (!required)
    {
        // The tools, the tests and the samples are below src/ too.
        static const char* const infrastructure[] = { "src/buster/tools/", "src/tests/", "src/samples/" };
        bool product = true;
        for (size_t i = 0; i < sizeof(infrastructure) / sizeof(infrastructure[0]); i += 1)
        {
            const size_t prefix = strlen(infrastructure[i]);
            product = product && !(length >= prefix && memcmp(path, infrastructure[i], prefix) == 0);
        }
        bool source = product && length >= 4 && memcmp(path, "src/", 4) == 0 &&
                      ((length >= 2 && memcmp(path + length - 2, ".c", 2) == 0) ||
                       (length >= 2 && memcmp(path + length - 2, ".h", 2) == 0));
        bool docs = length >= 5 && memcmp(path, "docs/", 5) == 0 &&
                    length >= 3 && memcmp(path + length - 3, ".md", 3) == 0;
        bool readme = length == 9 && memcmp(path, "README.md", 9) == 0;
        allowed = source || docs || readme;
    }
    return !required && allowed;
}

static bool fixture_paths_required(const char* path)
{
    size_t length = 0;
    char* data = read_file_bytes(path, &length);
    bool required = data == NULL || length == 0 || data[length - 1] != 0;
    size_t count = 0;
    if (!required)
    {
        size_t offset = 0;
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && data[end] != 0)
            {
                end += 1;
            }
            count += 1;
            if (!allowed_change_path(data + offset, end - offset))
            {
                required = true;
            }
            offset = end + 1;
        }
        required = required || count == 0;
    }
    free(data);
    return required;
}

static bool git_check(char** arguments)
{
    int status = 1;
    char* output = capture_command(arguments, -2, &status, NULL);
    free(output);
    return status == 0;
}

static bool fixture_required(const char* scratch, bool force)
{
    format_text(fixture_reason, sizeof(fixture_reason), "full fixtures requested, or not a verified pull-request checkout");
    bool required = true;
    if (force)
    {
        required = true;
    }
    else
    {
        const char* actions = getenv("GITHUB_ACTIONS");
        const char* event = getenv("GITHUB_EVENT_NAME");
        const char* event_path = getenv("GITHUB_EVENT_PATH");
        const char* expected_commit = getenv("GITHUB_SHA");
        bool candidate = actions != NULL && strcmp(actions, "true") == 0 &&
                         event != NULL && strcmp(event, "pull_request") == 0 &&
                         event_path != NULL && event_path[0] != 0 && access(event_path, R_OK) == 0;
        char* jq_filter = (char*)"[.pull_request.base.sha, .pull_request.head.sha] | "
                                "if all(.[]; type == \"string\" and test(\"^[0-9a-f]{40}$\")) then join(\" \") else error(\"invalid PR commits\") end";
        char* jq_arguments[] = { "jq", "-er", jq_filter, (char*)event_path, NULL };
        int jq_status = 1;
        char* metadata = candidate ? capture_command(jq_arguments, -2, &jq_status, NULL) : NULL;
        bool metadata_ok = metadata != NULL && jq_status == 0;
        char base[64] = { 0 };
        char head[64] = { 0 };
        if (metadata_ok)
        {
            char* newline = strchr(metadata, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            newline = strchr(metadata, '\r');
            if (newline != NULL)
            {
                *newline = 0;
            }
            char* space = strchr(metadata, ' ');
            metadata_ok = space != NULL && valid_hex40(metadata, (size_t)(space - metadata)) &&
                          valid_hex40(space + 1, strlen(space + 1)) && strchr(space + 1, ' ') == NULL;
            if (metadata_ok)
            {
                memcpy(base, metadata, 40);
                memcpy(head, space + 1, 40);
            }
        }
        free(metadata);
        char* actual = NULL;
        bool actual_ok = false;
        if (metadata_ok)
        {
            int actual_status = 1;
            char* verify_arguments[] = { "git", "rev-parse", "--verify", "HEAD", NULL };
            actual = capture_text(verify_arguments, &actual_status);
            actual_ok = actual != NULL && actual_status == 0 &&
                        strcmp(actual, expected_commit != NULL ? expected_commit : "") == 0;
        }
        char* parents = NULL;
        bool parents_ok = false;
        if (actual_ok)
        {
            int parents_status = 1;
            char* parent_arguments[] = { "git", "show", "-s", "--format=%P", "HEAD", NULL };
            parents = capture_text(parent_arguments, &parents_status);
            char expected_parents[128];
            format_text(expected_parents, sizeof(expected_parents), "%s %s", base, head);
            parents_ok = parents != NULL && parents_status == 0 && strcmp(parents, expected_parents) == 0;
        }
        char base_commit[128];
        char head_commit[128];
        format_text(base_commit, sizeof(base_commit), "%s^{commit}", base);
        format_text(head_commit, sizeof(head_commit), "%s^{commit}", head);
        char* base_exists_args[] = { "git", "cat-file", "-e", base_commit, NULL };
        char* head_exists_args[] = { "git", "cat-file", "-e", head_commit, NULL };
        char* clean_args[] = { "git", "diff", "--quiet", "--no-ext-diff", "--no-textconv", "HEAD", "--", NULL };
        bool objects_ok = parents_ok && git_check(base_exists_args) && git_check(head_exists_args) && git_check(clean_args);
        if (metadata_ok && actual_ok && objects_ok)
        {
            char* list_args[] = {
                "git", "diff", "--no-ext-diff", "--no-textconv", "--no-renames", "--name-only", "-z", base,
                actual, "--", NULL
            };
            int list_status = 1;
            size_t list_length = 0;
            char* list = capture_command(list_args, -2, &list_status, &list_length);
            char paths_path[PATH_MAX];
            format_text(paths_path, sizeof(paths_path), "%s/paths", scratch);
            bool list_ok = list != NULL && list_status == 0 && write_bytes(paths_path, list, list_length);
            free(list);
            if (list_ok)
            {
                format_text(fixture_reason, sizeof(fixture_reason), "infrastructure, unknown, empty or incomplete change list");
                required = fixture_paths_required(paths_path);
                if (!required)
                {
                    format_text(fixture_reason, sizeof(fixture_reason),
                                "verified PR changes only compiler C/headers or unrelated Markdown; infrastructure is unchanged");
                }
            }
            else
            {
                required = true;
            }
        }
        else
        {
            required = true;
        }
        free(actual);
        free(parents);
    }
    return required;
}

static int fixture_run(const char* name, char** arguments)
{
    const char* actions = getenv("GITHUB_ACTIONS");
    bool github = actions != NULL && strcmp(actions, "true") == 0;
    if (github)
    {
        printf("::group::%s fixtures\n", name);
    }
    printf("fixtures: %s: starting\n", name);
    time_t started = time(NULL);
    int status = 1;
    (void)run_argv(arguments, &status);
    long long elapsed = (long long)(time(NULL) - started);
    printf("fixtures: %s: completed in %llds including cleanup (status=%d)\n", name, elapsed, status);
    if (github)
    {
        puts("::endgroup::");
    }
    return status;
}

static int compile_tool(const char* source, const char* output)
{
    char* arguments[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", (char*)source, "-o", (char*)output, NULL
    };
    int status = 1;
    (void)run_argv(arguments, &status);
    return status;
}

static bool source_file(const char* root)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/src/tests/tools/ci/evidence-fixtures.c", root);
    struct stat info;
    return length > 0 && (size_t)length < sizeof(path) && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool resolve_root(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    if (configured != NULL && configured[0] != 0 && source_file(configured))
    {
        format_text(root_directory, sizeof(root_directory), "%s", configured);
        found = true;
    }
    char current[PATH_MAX];
    if (!found && getcwd(current, sizeof(current)) != NULL && source_file(current))
    {
        format_text(root_directory, sizeof(root_directory), "%s", current);
        found = true;
    }
    if (!found)
    {
        char executable[PATH_MAX];
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            while (!found && slash != NULL && slash > executable)
            {
                *slash = 0;
                if (source_file(executable))
                {
                    format_text(root_directory, sizeof(root_directory), "%s", executable);
                    found = true;
                }
                else
                {
                    slash = strrchr(executable, '/');
                }
            }
        }
    }
    return found;
}

static char* host_model(void)
{
    FILE* file = fopen("/proc/cpuinfo", "r");
    char* model = NULL;
    if (file != NULL)
    {
        char* line = NULL;
        size_t capacity = 0;
        ssize_t length = 0;
        while (model == NULL && (length = getline(&line, &capacity, file)) >= 0)
        {
            if (length >= 10 && strncmp(line, "model name", 10) == 0)
            {
                char* colon = strchr(line, ':');
                if (colon != NULL)
                {
                    colon += 1;
                    while (*colon == ' ' || *colon == '\t')
                    {
                        colon += 1;
                    }
                    char* newline = strchr(colon, '\n');
                    if (newline != NULL)
                    {
                        *newline = 0;
                    }
                    char* carriage = strchr(colon, '\r');
                    if (carriage != NULL)
                    {
                        *carriage = 0;
                    }
                    model = strdup(colon);
                }
            }
        }
        free(line);
        fclose(file);
    }
    return model != NULL ? model : strdup("");
}

static char* host_cpus(void)
{
    int status = 1;
    char* cpus = capture_text((char*[]) { "nproc", NULL }, &status);
    if (cpus == NULL || status != 0)
    {
        free(cpus);
        cpus = strdup("");
    }
    return cpus;
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc == 3 && strcmp(argv[1], "--fixture-paths-required") == 0)
    {
        result = fixture_paths_required(argv[2]) ? 0 : 1;
    }
    else if (argc >= 3 && strcmp(argv[1], "--fixture-required") == 0)
    {
        bool force = argc >= 4 && strcmp(argv[3], "false") != 0;
        result = fixture_required(argv[2], force) ? 0 : 1;
    }
    else if (argc >= 4 && strcmp(argv[1], "--fixture-run") == 0)
    {
        result = fixture_run(argv[2], argv + 3);
    }
    else
    {
        const char* suite = argc >= 2 ? argv[1] : "";
        bool valid = strcmp(suite, "nightly") == 0 || strcmp(suite, "caches") == 0 || strcmp(suite, "build-benchmarks") == 0;
        if (!valid)
        {
            fputs("usage: evidence-fixtures nightly|caches|build-benchmarks [--all]\n", stderr);
            result = 2;
        }
        else
        {
            int index = 2;
            bool force = false;
            if (index < argc && strcmp(argv[index], "--all") == 0)
            {
                force = true;
                index += 1;
            }
            if (index != argc)
            {
                fputs("unexpected fixture argument\n", stderr);
                result = 2;
            }
            else if (!resolve_root() || chdir(root_directory) != 0)
            {
                result = 1;
            }
            else
            {
                char template[] = "/tmp/evidence-fixtures.XXXXXX";
                if (mkdtemp(template) == NULL)
                {
                    result = 1;
                }
                else
                {
                    format_text(scratch_directory, sizeof(scratch_directory), "%s", template);
                    atexit(cleanup_scratch);
                    char* model = host_model();
                    char* cpus = host_cpus();
                    printf("fixtures: %s: host %s, %s CPUs\n", suite, model, cpus);
                    free(model);
                    free(cpus);
                    bool failure = false;
                    if (strcmp(suite, "nightly") == 0)
                    {
                        char tool[PATH_MAX];
                        format_text(tool, sizeof(tool), "%s/evidence-fixtures-test", scratch_directory);
                        int status = compile_tool("src/tests/tools/ci/evidence-fixtures-test.c", tool);
                        if (status != 0)
                        {
                            result = status;
                            failure = true;
                        }
                        else
                        {
                            char* test_arguments[] = { tool, NULL };
                            status = fixture_run("fixture selection", test_arguments);
                            if (status != 0)
                            {
                                result = status;
                                failure = true;
                            }
                        }
                    }
                    bool required = !failure && fixture_required(scratch_directory, force);
                    if (!failure)
                    {
                        if (required)
                        {
                            printf("fixtures: %s: %s\n", suite, fixture_reason);
                            if (strcmp(suite, "nightly") == 0)
                            {
                                char nightly[PATH_MAX];
                                format_text(nightly, sizeof(nightly), "%s/nightly-fixtures", scratch_directory);
                                int status = compile_tool("src/tests/tools/ci/nightly-fixtures.c", nightly);
                                if (status != 0)
                                {
                                    result = status;
                                    failure = true;
                                }
                                else
                                {
                                    char* nightly_arguments[] = { nightly, NULL };
                                    status = fixture_run(suite, nightly_arguments);
                                    if (status != 0)
                                    {
                                        result = status;
                                        failure = true;
                                    }
                                }
                            }
                            else if (strcmp(suite, "caches") == 0)
                            {
                                char retry[PATH_MAX];
                                format_text(retry, sizeof(retry), "%s/cached-download-retry", scratch_directory);
                                int status = compile_tool("src/tests/tools/ci/cached-download-retry.c", retry);
                                if (status != 0)
                                {
                                    result = status;
                                    failure = true;
                                }
                                else
                                {
                                    char* retry_arguments[] = { retry, NULL };
                                    status = fixture_run("download retry policy", retry_arguments);
                                    if (status != 0)
                                    {
                                        result = status;
                                        failure = true;
                                    }
                                }
                                if (!failure)
                                {
                                    char caches[PATH_MAX];
                                    format_text(caches, sizeof(caches), "%s/caches-fixtures", scratch_directory);
                                    status = compile_tool("src/tests/tools/ci/caches-fixtures.c", caches);
                                    if (status != 0)
                                    {
                                        result = status;
                                        failure = true;
                                    }
                                    else
                                    {
                                        char* cache_arguments[] = { caches, NULL };
                                        status = fixture_run(suite, cache_arguments);
                                        if (status != 0)
                                        {
                                            result = status;
                                            failure = true;
                                        }
                                    }
                                }
                            }
                            else
                            {
                                char build[PATH_MAX];
                                format_text(build, sizeof(build), "%s/build-benchmarks-fixtures", scratch_directory);
                                int status = compile_tool("src/tests/tools/ci/build-benchmarks-fixtures.c", build);
                                if (status != 0)
                                {
                                    result = status;
                                    failure = true;
                                }
                                else
                                {
                                    char* build_arguments[] = { build, NULL };
                                    status = fixture_run(suite, build_arguments);
                                    if (status != 0)
                                    {
                                        result = status;
                                        failure = true;
                                    }
                                }
                            }
                            if (!failure && strcmp(suite, "nightly") == 0)
                            {
                                char observe[PATH_MAX];
                                format_text(observe, sizeof(observe), "%s/nightly-observe", scratch_directory);
                                int status = compile_tool("src/tests/tools/ci/nightly-observe.c", observe);
                                if (status == 0)
                                {
                                    char* observe_arguments[] = { observe, "--glue-only", NULL };
                                    status = fixture_run("nightly observer", observe_arguments);
                                }
                                if (status != 0)
                                {
                                    result = status;
                                    failure = true;
                                }
                            }
                        }
                        else
                        {
                            printf("fixtures: %s: skipped: %s\n", suite, fixture_reason);
                        }
                    }
                }
            }
        }
    }
    return result;
}
