// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The setup re-run's tests (#2276; docs/commands/ci.md, "Setup failures re-run once"), without network access:
// src/buster/tools/ci/rerun.c's self-test, also under ASan and UBSan, with its allowlist against this tree's workflows
// and against mutants of them that must fail it; its decisions on runs recorded from the API
// (src/samples/tools/ci/rerun/cases.tsv), whose reports and Markdown must match NAME.expected and NAME.md; and `rerun
// run` against this executable's fake `gh` mode serving them, which must request a re-run and post its note exactly
// where the rule allows. `--update` rewrites NAME.expected and NAME.md from the classifier; read their difference
// before keeping it.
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
#include <unistd.h>

#define TEST_PATH_LIMIT 4096u

typedef struct TestBuffer TestBuffer;
struct TestBuffer
{
    char *data;
    size_t length;
    size_t capacity;
};

typedef struct RerunTest RerunTest;
struct RerunTest
{
    char work[TEST_PATH_LIMIT];
    char tool[TEST_PATH_LIMIT];
    char sanitized[TEST_PATH_LIMIT];
    char self[TEST_PATH_LIMIT];
    unsigned checks;
    unsigned failures;
    bool update;
};

static void test_buffer_free(TestBuffer *buffer)
{
    free(buffer->data);
    buffer->data = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
}

static bool test_buffer_reserve(TestBuffer *buffer, size_t extra)
{
    bool result = false;
    if (extra <= SIZE_MAX - buffer->length && buffer->length <= SIZE_MAX - extra - 1)
    {
        const size_t required = buffer->length + extra + 1;
        if (required > buffer->capacity)
        {
            size_t capacity = buffer->capacity == 0 ? 256 : buffer->capacity;
            while (capacity < required && capacity <= SIZE_MAX / 2)
            {
                capacity *= 2;
            }
            if (capacity < required)
            {
                capacity = required;
            }
            char *grown = realloc(buffer->data, capacity);
            if (grown != NULL)
            {
                buffer->data = grown;
                buffer->capacity = capacity;
            }
        }
        if (buffer->capacity >= required)
        {
            buffer->data[buffer->length] = 0;
            result = true;
        }
    }
    return result;
}

static bool test_buffer_append(TestBuffer *buffer, const void *bytes, size_t length)
{
    bool result = test_buffer_reserve(buffer, length);
    if (result)
    {
        if (length != 0)
        {
            memcpy(buffer->data + buffer->length, bytes, length);
        }
        buffer->length += length;
        buffer->data[buffer->length] = 0;
    }
    return result;
}

static bool test_buffer_format(TestBuffer *buffer, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    const int count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    bool result = count >= 0 && test_buffer_reserve(buffer, (size_t)count);
    if (result)
    {
        vsnprintf(buffer->data + buffer->length, (size_t)count + 1, format, arguments);
        buffer->length += (size_t)count;
    }
    va_end(arguments);
    return result;
}

static void test_fail(RerunTest *test, const char *format, ...)
{
    test->failures += 1;
    fputs("src/tests/tools/ci/rerun.c: ", stderr);
    va_list arguments;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    fputc('\n', stderr);
}

static void test_expect(RerunTest *test, bool condition, const char *what)
{
    test->checks += 1;
    if (!condition)
    {
        test_fail(test, "%s", what);
    }
}

static char *test_read_file(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    TestBuffer buffer = { 0 };
    bool ok = file != NULL;
    if (file != NULL)
    {
        char chunk[65536];
        size_t got = 0;
        while (ok && (got = fread(chunk, 1, sizeof(chunk), file)) != 0)
        {
            ok = test_buffer_append(&buffer, chunk, got);
        }
        ok = ok && !ferror(file);
        ok = fclose(file) == 0 && ok;
    }
    char *result = ok && test_buffer_append(&buffer, "", 0) ? buffer.data : NULL;
    if (result == NULL)
    {
        test_buffer_free(&buffer);
    }
    else if (length != NULL)
    {
        *length = buffer.length;
    }
    return result;
}

static bool test_write_file(const char *path, const void *bytes, size_t length)
{
    FILE *file = fopen(path, "wb");
    bool result = file != NULL;
    if (file != NULL)
    {
        result = length == 0 || fwrite(bytes, 1, length, file) == length;
        result = fclose(file) == 0 && result;
    }
    return result;
}

static bool test_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static bool test_path(char *path, size_t capacity, const char *a, const char *b)
{
    const int count = snprintf(path, capacity, "%s/%s", a, b);
    return count > 0 && (size_t)count < capacity;
}

static bool test_make_directories(const char *path)
{
    bool result = path[0] != 0 && strlen(path) < TEST_PATH_LIMIT;
    if (result)
    {
        char buffer[TEST_PATH_LIMIT];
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

static int test_remove_callback(const char *path, const struct stat *status, int kind, struct FTW *walk)
{
    (void)status;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void test_remove_tree(const char *path)
{
    (void)nftw(path, test_remove_callback, 32, FTW_DEPTH | FTW_PHYS);
}

static const void *test_find_bytes(const char *data, size_t length, const char *needle, size_t needle_length)
{
    const void *result = NULL;
    if (needle_length <= length)
    {
        for (size_t i = 0; result == NULL && i + needle_length <= length; i += 1)
        {
            if (memcmp(data + i, needle, needle_length) == 0)
            {
                result = data + i;
            }
        }
    }
    return result;
}

static bool test_contains(const char *data, size_t length, const char *needle)
{
    return test_find_bytes(data, length, needle, strlen(needle)) != NULL;
}

static bool test_file_contains(const char *path, const char *needle)
{
    size_t length = 0;
    char *data = test_read_file(path, &length);
    bool result = data != NULL && test_contains(data, length, needle);
    free(data);
    return result;
}

static int test_wait(pid_t child)
{
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    int result = 255;
    if (waited == child)
    {
        if (WIFEXITED(status))
        {
            result = WEXITSTATUS(status);
        }
        else if (WIFSIGNALED(status))
        {
            result = 128 + WTERMSIG(status);
        }
    }
    return result;
}

static int test_run(char **arguments, bool quiet, char **output, size_t *output_length)
{
    if (output != NULL)
    {
        *output = NULL;
    }
    int pipe_fds[2] = { -1, -1 };
    const bool capture = output != NULL;
    bool ok = !capture || pipe2(pipe_fds, O_CLOEXEC) == 0;
    const pid_t child = ok ? fork() : -1;
    ok = ok && child >= 0;
    if (child == 0)
    {
        signal(SIGPIPE, SIG_DFL);
        if (quiet)
        {
            const int null_fd = open("/dev/null", O_WRONLY);
            if (null_fd < 0 || dup2(null_fd, STDOUT_FILENO) < 0 || dup2(null_fd, STDERR_FILENO) < 0)
            {
                _exit(125);
            }
            if (null_fd > STDERR_FILENO)
            {
                close(null_fd);
            }
        }
        if (capture)
        {
            if (dup2(pipe_fds[1], STDOUT_FILENO) < 0)
            {
                _exit(125);
            }
            close(pipe_fds[0]);
            close(pipe_fds[1]);
        }
        execvp(arguments[0], arguments);
        _exit(127);
    }
    int status = 127;
    if (ok)
    {
        TestBuffer buffer = { 0 };
        if (capture)
        {
            close(pipe_fds[1]);
            char chunk[65536];
            bool read_ok = true;
            bool done = false;
            while (!done && read_ok)
            {
                const ssize_t got = read(pipe_fds[0], chunk, sizeof(chunk));
                if (got > 0)
                {
                    read_ok = test_buffer_append(&buffer, chunk, (size_t)got);
                }
                else if (got == 0)
                {
                    done = true;
                }
                else if (errno != EINTR)
                {
                    read_ok = false;
                }
            }
            close(pipe_fds[0]);
            if (!read_ok)
            {
                test_buffer_free(&buffer);
            }
            else if (test_buffer_append(&buffer, "", 0))
            {
                *output = buffer.data;
                if (output_length != NULL)
                {
                    *output_length = buffer.length;
                }
            }
            else
            {
                test_buffer_free(&buffer);
            }
        }
        status = test_wait(child);
    }
    return status;
}

static int test_run_compile(RerunTest *test, const char *compiler, bool sanitize, const char *output_path)
{
    TestBuffer option = { 0 };
    (void)test_buffer_format(&option, "%s", sanitize ? "-O1" : "-O2");
    char *arguments[20];
    int count = 0;
    arguments[count++] = (char *)compiler;
    arguments[count++] = "-std=c17";
    arguments[count++] = option.data;
    if (sanitize)
    {
        arguments[count++] = "-g";
    }
    arguments[count++] = "-Wall";
    arguments[count++] = "-Wextra";
    arguments[count++] = "-Werror";
    arguments[count++] = "-fno-strict-aliasing";
    if (sanitize)
    {
        arguments[count++] = "-fsanitize=address,undefined";
        arguments[count++] = "-fno-sanitize-recover=all";
    }
    arguments[count++] = "src/buster/tools/ci/rerun.c";
    arguments[count++] = "-o";
    arguments[count++] = (char *)output_path;
    arguments[count] = NULL;
    const int status = test_run(arguments, false, NULL, NULL);
    if (status != 0)
    {
        test_fail(test, "could not compile %s: status %d", "src/buster/tools/ci/rerun.c", status);
    }
    test_buffer_free(&option);
    return status;
}

static bool test_copy_file(const char *source, const char *destination)
{
    size_t length = 0;
    char *data = test_read_file(source, &length);
    bool result = data != NULL && test_write_file(destination, data, length);
    free(data);
    return result;
}

static bool test_copy_workflows(const char *source, const char *destination)
{
    char destination_dir[TEST_PATH_LIMIT];
    bool result = test_path(destination_dir, sizeof(destination_dir), destination, ".github/workflows") && test_make_directories(destination_dir);
    DIR *directory = result ? opendir(source) : NULL;
    result = result && directory != NULL;
    for (struct dirent *entry = directory != NULL ? readdir(directory) : NULL; result && entry != NULL; entry = readdir(directory))
    {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
        {
            char from[TEST_PATH_LIMIT];
            char to[TEST_PATH_LIMIT];
            result = test_path(from, sizeof(from), source, entry->d_name) && test_path(to, sizeof(to), destination_dir, entry->d_name) && test_copy_file(from, to);
        }
    }
    if (directory != NULL)
    {
        closedir(directory);
    }
    return result;
}

static bool test_mutate_replace(RerunTest *test, const char *root, const char *file, const char *old_text, const char *new_text)
{
    char path[TEST_PATH_LIMIT];
    size_t length = 0;
    bool result = test_path(path, sizeof(path), root, file);
    char *data = result ? test_read_file(path, &length) : NULL;
    result = result && data != NULL;
    const size_t old_length = strlen(old_text);
    const size_t new_length = strlen(new_text);
    TestBuffer output = { 0 };
    bool replaced = false;
    size_t position = 0;
    while (result && position < length)
    {
        const void *found = test_find_bytes(data + position, length - position, old_text, old_length);
        if (found == NULL)
        {
            result = test_buffer_append(&output, data + position, length - position);
            position = length;
        }
        else
        {
            const size_t offset = (size_t)((const char *)found - data);
            result = test_buffer_append(&output, data + position, offset - position) && test_buffer_append(&output, new_text, new_length);
            position = offset + old_length;
            replaced = true;
        }
    }
    result = result && replaced && test_write_file(path, output.data, output.length);
    if (!result)
    {
        test_fail(test, "the mutant doesn't change %s: %s", file, old_text);
    }
    test_buffer_free(&output);
    free(data);
    return result;
}

static bool test_mutate_delete_line(RerunTest *test, const char *root, const char *file, const char *needle)
{
    char path[TEST_PATH_LIMIT];
    size_t length = 0;
    bool result = test_path(path, sizeof(path), root, file);
    char *data = result ? test_read_file(path, &length) : NULL;
    result = result && data != NULL;
    TestBuffer output = { 0 };
    bool removed = false;
    size_t position = 0;
    while (result && position < length)
    {
        const char *newline = memchr(data + position, '\n', length - position);
        const size_t end = newline != NULL ? (size_t)(newline - data) : length;
        const size_t line_length = end - position;
        const bool drop = test_find_bytes(data + position, line_length, needle, strlen(needle)) != NULL;
        if (drop)
        {
            removed = true;
        }
        else
        {
            result = test_buffer_append(&output, data + position, line_length) && (newline == NULL || test_buffer_append(&output, "\n", 1));
        }
        position = newline != NULL ? end + 1 : length;
    }
    result = result && removed && test_write_file(path, output.data, output.length);
    if (!result)
    {
        test_fail(test, "the mutant doesn't remove a line from %s: %s", file, needle);
    }
    test_buffer_free(&output);
    free(data);
    return result;
}

static void test_prepare_mutant(RerunTest *test, char *mutant)
{
    char path[TEST_PATH_LIMIT];
    snprintf(path, sizeof(path), "%s/mutant", test->work);
    test_remove_tree(path);
    if (!test_copy_workflows(".github/workflows", path))
    {
        test_fail(test, "could not copy the workflows for a mutant");
    }
    snprintf(mutant, TEST_PATH_LIMIT, "%s", path);
}

static void test_expect_self_test_fails(RerunTest *test, const char *root, const char *what)
{
    char *arguments[] = { test->tool, "--self-test", "--root", (char *)root, NULL };
    const int status = test_run(arguments, true, NULL, NULL);
    if (status == 0)
    {
        test_fail(test, "the policy accepts a mutant: %s", what);
    }
    test->checks += 1;
}

static void test_mutants(RerunTest *test)
{
    char mutant[TEST_PATH_LIMIT];
    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/hosted-correctness.yml", "name: Install official Clang 23.1.4 and test tools\n", "name: Install official Clang 23.1.4 and the test tools\n");
    test_mutate_replace(test, mutant, ".github/workflows/drawn.yml", "name: Install official Clang 23.1.4 and test tools\n", "name: Install official Clang 23.1.4 and the test tools\n");
    test_mutate_replace(test, mutant, ".github/workflows/hosts.yml", "name: Install official Clang 23.1.4 and test tools\n", "name: Install official Clang 23.1.4 and the test tools\n");
    test_expect_self_test_fails(test, mutant, "a renamed setup step");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/hosted-correctness.yml", "name: Fetch the vector draw's script from this commit\n", "name: Fetch the script\n");
    test_mutate_replace(test, mutant, ".github/workflows/drawn.yml", "name: Fetch the vector draw's script from this commit\n", "name: Fetch the script\n");
    test_expect_self_test_fails(test, mutant, "a renamed draw's checkout");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/prepare-hosted-tools.yml", "name: Acquire missing inputs once and verify the complete set\n", "name: Acquire the inputs\n");
    test_expect_self_test_fails(test, mutant, "a renamed preparation");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/hosted-correctness.yml", "  draw-1:\n", "  compiler:\n    name: Build the compiler once for the row's shards\n    runs-on: ubuntu-26.04\n    steps:\n      - run: 'true'\n  draw-1:\n");
    test_expect_self_test_fails(test, mutant, "a shared row build again");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/hosted-correctness.yml", "name: Run correctness tests within the hosted CPU budget\n", "name: Run the correctness tests\n");
    test_expect_self_test_fails(test, mutant, "a renamed test step");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/9700x.yml", "name: Tests and Zen 5 benchmarks\n", "name: Tests and benchmarks\n");
    test_expect_self_test_fails(test, mutant, "a renamed caller");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/build.yml", "jobs:\n", "jobs:\n  rows:\n    uses: ./.github/workflows/hosted-correctness.yml\n");
    test_expect_self_test_fails(test, mutant, "another caller");

    test_prepare_mutant(test, mutant);
    test_mutate_delete_line(test, mutant, ".github/workflows/rerun.yml", "run_attempt == 1");
    test_expect_self_test_fails(test, mutant, "a re-run of every attempt");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/rerun.yml", "conclusion == 'failure'", "conclusion != 'success'");
    test_expect_self_test_fails(test, mutant, "a re-run of a success");

    test_prepare_mutant(test, mutant);
    test_mutate_delete_line(test, mutant, ".github/workflows/rerun.yml", "head_repository.full_name");
    test_expect_self_test_fails(test, mutant, "a re-run of forks");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/rerun.yml", "types: [completed]", "types: [requested, completed]");
    test_expect_self_test_fails(test, mutant, "a trigger on requests");

    test_prepare_mutant(test, mutant);
    test_mutate_replace(test, mutant, ".github/workflows/rerun.yml", "workflows: [\"Tests and Zen 5 benchmarks\"]", "workflows: [\"Tests and Zen 5 benchmarks\", \"Build\"]");
    test_expect_self_test_fails(test, mutant, "a watched workflow without rows");
}

static size_t test_count_json_fixtures(const char *directory)
{
    DIR *listing = opendir(directory);
    size_t count = 0;
    for (struct dirent *entry = listing != NULL ? readdir(listing) : NULL; entry != NULL; entry = readdir(listing))
    {
        const size_t length = strlen(entry->d_name);
        count += length > 5 && strcmp(entry->d_name + length - 5, ".json") == 0;
    }
    if (listing != NULL)
    {
        closedir(listing);
    }
    return count;
}

static bool test_same_file(const char *left, const char *right)
{
    size_t left_length = 0;
    size_t right_length = 0;
    char *left_data = test_read_file(left, &left_length);
    char *right_data = test_read_file(right, &right_length);
    bool result = left_data != NULL && right_data != NULL && left_length == right_length && memcmp(left_data, right_data, left_length) == 0;
    free(left_data);
    free(right_data);
    return result;
}

static void test_cases(RerunTest *test)
{
    size_t length = 0;
    char *cases = test_read_file("src/samples/tools/ci/rerun/cases.tsv", &length);
    if (cases == NULL)
    {
        test_fail(test, "could not read src/samples/tools/ci/rerun/cases.tsv");
        return;
    }
    size_t listed = 0;
    size_t position = 0;
    while (position < length)
    {
        const char *newline = memchr(cases + position, '\n', length - position);
        const size_t end = newline != NULL ? (size_t)(newline - cases) : length;
        const size_t line_length = end - position;
        if (line_length != 0 && cases[position] != '#')
        {
            char line[8192];
            if (line_length >= sizeof(line))
            {
                test_fail(test, "a cases.tsv line is too long");
            }
            else
            {
                memcpy(line, cases + position, line_length);
                line[line_length] = 0;
                char *fields[6] = { 0 };
                char *cursor = line;
                size_t field_count = 0;
                for (size_t i = 0; i < line_length && field_count < 6; i += 1)
                {
                    if (line[i] == '\t')
                    {
                        line[i] = 0;
                        fields[field_count++] = cursor;
                        cursor = line + i + 1;
                    }
                }
                if (field_count == 5)
                {
                    fields[field_count++] = cursor;
                }
                bool valid = field_count == 6 && fields[0][0] != 0 && fields[4][0] != 0 && fields[5][0] != 0 && (strcmp(fields[3], "push") == 0 || strcmp(fields[3], "pull_request") == 0);
                for (size_t f = 1; valid && f <= 2; f += 1)
                {
                    valid = fields[f][0] != 0;
                    for (size_t i = 0; fields[f][i] != 0; i += 1)
                    {
                        valid = fields[f][i] >= '0' && fields[f][i] <= '9';
                    }
                }
                if (!valid)
                {
                    test_fail(test, "%s: a malformed line in cases.tsv", fields[0]);
                }
                else
                {
                    listed += 1;
                    char input[TEST_PATH_LIMIT];
                    char expected[TEST_PATH_LIMIT];
                    char markdown_fixture[TEST_PATH_LIMIT];
                    char markdown[TEST_PATH_LIMIT];
                    char json_name[64];
                    char base[TEST_PATH_LIMIT];
                    char expected_name[64];
                    char markdown_name[64];
                    snprintf(json_name, sizeof(json_name), "%s.json", fields[0]);
                    snprintf(expected_name, sizeof(expected_name), "%s.expected", fields[0]);
                    snprintf(markdown_name, sizeof(markdown_name), "%s.md", fields[0]);
                    snprintf(base, sizeof(base), "%s/%s", test->work, fields[0]);
                    bool paths_ok = test_path(input, sizeof(input), "src/samples/tools/ci/rerun", json_name) &&
                                    test_path(expected, sizeof(expected), "src/samples/tools/ci/rerun", expected_name) &&
                                    test_path(markdown_fixture, sizeof(markdown_fixture), "src/samples/tools/ci/rerun", markdown_name) &&
                                    snprintf(markdown, sizeof(markdown), "%s.md", base) > 0;
                    if (!paths_ok || !test_exists(input))
                    {
                        test_fail(test, "%s: no %s", fields[0], input);
                    }
                    else
                    {
                        char *arguments[] = { test->sanitized, "classify", "--markdown", markdown, input, NULL };
                        size_t output_length = 0;
                        char *output = NULL;
                        const int status = test_run(arguments, false, &output, &output_length);
                        if (status != 0 || output == NULL)
                        {
                            test_fail(test, "%s: classify exited %d", fields[0], status);
                        }
                        else
                        {
                            size_t expected_length = 0;
                            char *expected_data = test_read_file(expected, &expected_length);
                            if (test->update)
                            {
                                test_expect(test, test_write_file(expected, output, output_length), "write expected");
                                size_t md_length = 0;
                                char *md_data = test_read_file(markdown, &md_length);
                                test_expect(test, md_data != NULL && test_write_file(markdown_fixture, md_data, md_length), "write markdown");
                                free(md_data);
                            }
                            else
                            {
                                test_expect(test, expected_data != NULL && expected_length == output_length && memcmp(expected_data, output, output_length) == 0, "the report matches its recorded .expected");
                                test_expect(test, test_same_file(markdown_fixture, markdown), "the Markdown matches its recorded .md");
                            }
                            free(expected_data);
                            const char *decision_line = output;
                            const char *decision_end = strchr(decision_line, '\n');
                            const bool decision_prefix = strncmp(decision_line, "decision\t", 9) == 0;
                            const size_t decision_length = decision_end != NULL ? (size_t)(decision_end - decision_line - 9) : 0;
                            const bool decision_match = decision_prefix && decision_length == strlen(fields[4]) && memcmp(decision_line + 9, fields[4], decision_length) == 0;
                            test_expect(test, decision_match, "the decision matches cases.tsv");
                            free(output);
                        }
                    }
                }
            }
        }
        position = newline != NULL ? end + 1 : length;
    }
    free(cases);
    test_expect(test, listed == test_count_json_fixtures("src/samples/tools/ci/rerun"), "cases.tsv lists every recorded fixture");
}

static bool test_next_json_document(const char *data, size_t length, size_t *position, const char **document, size_t *document_length)
{
    while (*position < length && (data[*position] == ' ' || data[*position] == '\t' || data[*position] == '\n' || data[*position] == '\r'))
    {
        *position += 1;
    }
    bool result = *position < length;
    if (result)
    {
        const size_t start = *position;
        const char open = data[start];
        const char close = open == '{' ? '}' : open == '[' ? ']' : 0;
        if (close == 0)
        {
            result = false;
        }
        else
        {
            char stack[128];
            size_t depth = 0;
            bool done = false;
            bool ok = true;
            while (ok && !done && *position < length)
            {
                const char c = data[*position];
                if (c == '"')
                {
                    *position += 1;
                    bool closed = false;
                    while (ok && !closed && *position < length)
                    {
                        if (data[*position] == '\\')
                        {
                            *position += 2;
                            ok = *position <= length;
                        }
                        else if (data[*position] == '"')
                        {
                            *position += 1;
                            closed = true;
                        }
                        else
                        {
                            *position += 1;
                        }
                    }
                    ok = ok && closed;
                }
                else
                {
                    if (c == '{' || c == '[')
                    {
                        ok = depth < sizeof(stack);
                        if (ok)
                        {
                            stack[depth++] = c == '{' ? '}' : ']';
                        }
                    }
                    else if (c == '}' || c == ']')
                    {
                        ok = depth != 0 && stack[depth - 1] == c;
                        depth -= ok ? 1 : 0;
                        done = ok && depth == 0;
                    }
                    *position += 1;
                }
            }
            result = ok && done;
            if (result)
            {
                *document = data + start;
                *document_length = *position - start;
            }
        }
    }
    return result;
}

static bool test_json_find_key(const char *document, size_t length, const char *key, const char **value, size_t *value_length)
{
    char pattern[256];
    const int pattern_length = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    bool result = pattern_length > 0 && (size_t)pattern_length < sizeof(pattern);
    const char *found = result ? test_find_bytes(document, length, pattern, (size_t)pattern_length) : NULL;
    result = result && found != NULL;
    if (result)
    {
        size_t position = (size_t)(found - document) + (size_t)pattern_length;
        while (position < length && (document[position] == ' ' || document[position] == '\t' || document[position] == '\n' || document[position] == '\r'))
        {
            position += 1;
        }
        result = position < length && document[position] == ':';
        if (result)
        {
            position += 1;
            while (position < length && (document[position] == ' ' || document[position] == '\t' || document[position] == '\n' || document[position] == '\r'))
            {
                position += 1;
            }
            const size_t start = position;
            if (position < length && document[position] == '"')
            {
                position += 1;
                bool closed = false;
                while (!closed && position < length)
                {
                    if (document[position] == '\\')
                    {
                        position += 2;
                    }
                    else if (document[position] == '"')
                    {
                        position += 1;
                        closed = true;
                    }
                    else
                    {
                        position += 1;
                    }
                }
                result = closed;
            }
            else
            {
                while (position < length && document[position] != ',' && document[position] != '}' && document[position] != ']' && document[position] != ' ' && document[position] != '\t' && document[position] != '\n' && document[position] != '\r')
                {
                    position += 1;
                }
                result = position > start;
            }
            if (result)
            {
                *value = document + start;
                *value_length = position - start;
            }
        }
    }
    return result;
}

static bool test_parse_uint(const char *data, size_t length, uint64_t *value)
{
    bool result = length > 0;
    uint64_t parsed = 0;
    for (size_t i = 0; result && i < length; i += 1)
    {
        result = data[i] >= '0' && data[i] <= '9';
        if (result)
        {
            parsed = parsed * 10 + (uint64_t)(data[i] - '0');
        }
    }
    if (result)
    {
        *value = parsed;
    }
    return result;
}

static bool test_append_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "ab");
    bool result = file != NULL;
    if (file != NULL)
    {
        result = fputs(text, file) >= 0;
        result = fclose(file) == 0 && result;
    }
    return result;
}

static int test_fake_gh(const RerunTest *test, int argc, char **argv)
{
    (void)test;
    const char *fixture = getenv("RERUN_TEST_FAKE_FIXTURE");
    const char *state_name = getenv("RERUN_TEST_FAKE_STATE");
    const char *attempts = getenv("RERUN_TEST_FAKE_ATTEMPTS");
    const char *conclusion = getenv("RERUN_TEST_FAKE_CONCLUSION");
    int status = 1;
    if (argc >= 3 && strcmp(argv[1], "api") == 0 && fixture != NULL && state_name != NULL && attempts != NULL && conclusion != NULL)
    {
        int index = 2;
        const char *method = "GET";
        if (index + 1 < argc && strcmp(argv[index], "-X") == 0)
        {
            method = argv[index + 1];
            index += 2;
        }
        const char *endpoint = index < argc ? argv[index++] : "";
        const char *body_path = NULL;
        while (index < argc)
        {
            if (strcmp(argv[index], "-F") == 0 && index + 2 <= argc)
            {
                if (strncmp(argv[index + 1], "body=@", 6) == 0)
                {
                    body_path = argv[index + 1] + 6;
                }
                index += 2;
            }
            else
            {
                index += 1;
            }
        }
        char calls_path[TEST_PATH_LIMIT];
        char log_path[TEST_PATH_LIMIT];
        char annotations_path[TEST_PATH_LIMIT];
        char note_path[TEST_PATH_LIMIT];
        test_path(calls_path, sizeof(calls_path), state_name, "calls");
        test_path(log_path, sizeof(log_path), state_name, "log");
        test_path(annotations_path, sizeof(annotations_path), state_name, "annotations");
        test_path(note_path, sizeof(note_path), state_name, "note.md");
        if (strcmp(method, "GET") == 0 && strcmp(endpoint, "repos/buster14a/buster/actions/runs/7") == 0)
        {
            size_t count_length = 0;
            char *count_text = test_read_file(calls_path, &count_length);
            uint64_t calls = 0;
            if (count_text != NULL)
            {
                (void)test_parse_uint(count_text, count_length > 0 && count_text[count_length - 1] == '\n' ? count_length - 1 : count_length, &calls);
            }
            free(count_text);
            calls += 1;
            char number[32];
            snprintf(number, sizeof(number), "%llu", (unsigned long long)calls);
            test_write_file(calls_path, number, strlen(number));
            size_t attempt_count = 0;
            const char *chosen = NULL;
            const char *cursor = attempts;
            while (*cursor != 0)
            {
                while (*cursor == ' ')
                {
                    cursor += 1;
                }
                const char *end = cursor;
                while (*end != 0 && *end != ' ')
                {
                    end += 1;
                }
                if (end > cursor)
                {
                    attempt_count += 1;
                    if (calls <= attempt_count)
                    {
                        chosen = cursor;
                    }
                    cursor = end;
                }
            }
            if (chosen == NULL && attempt_count != 0)
            {
                const char *last = attempts + strlen(attempts);
                while (last > attempts && last[-1] == ' ')
                {
                    last -= 1;
                }
                const char *start = last;
                while (start > attempts && start[-1] != ' ')
                {
                    start -= 1;
                }
                chosen = start;
            }
            if (chosen != NULL)
            {
                const char *end = chosen;
                while (*end != 0 && *end != ' ')
                {
                    end += 1;
                }
                printf("{\"id\":7,\"run_attempt\":%.*s,\"status\":\"completed\",\"conclusion\":\"%s\"}\n", (int)(end - chosen), chosen, conclusion);
                status = 0;
            }
        }
        else if (strcmp(method, "GET") == 0 && strncmp(endpoint, "repos/buster14a/buster/actions/runs/7/attempts/1/jobs?per_page=", strlen("repos/buster14a/buster/actions/runs/7/attempts/1/jobs?per_page=")) == 0)
        {
            const char *page_text = strstr(endpoint, "&page=");
            const uint64_t page = page_text != NULL ? strtoull(page_text + 6, NULL, 10) : 0;
            size_t fixture_length = 0;
            char *data = test_read_file(fixture, &fixture_length);
            if (data != NULL && page > 0)
            {
                size_t position = 0;
                uint64_t page_index = 0;
                const char *document = NULL;
                size_t document_length = 0;
                bool done = false;
                while (!done && test_next_json_document(data, fixture_length, &position, &document, &document_length))
                {
                    if (test_contains(document, document_length, "\"jobs\""))
                    {
                        page_index += 1;
                        if (page_index == page)
                        {
                            fwrite(document, 1, document_length, stdout);
                            fputc('\n', stdout);
                            done = true;
                            status = 0;
                        }
                    }
                }
            }
            free(data);
        }
        else if (strcmp(method, "GET") == 0 && strncmp(endpoint, "repos/buster14a/buster/check-runs/", strlen("repos/buster14a/buster/check-runs/")) == 0 && strstr(endpoint, "/annotations?per_page=100&page=") != NULL)
        {
            const char *id_start = endpoint + strlen("repos/buster14a/buster/check-runs/");
            const char *id_end = strstr(id_start, "/annotations");
            if (id_end != NULL)
            {
                char id_text[32];
                const size_t id_length = (size_t)(id_end - id_start);
                if (id_length > 0 && id_length < sizeof(id_text))
                {
                    memcpy(id_text, id_start, id_length);
                    id_text[id_length] = 0;
                    uint64_t job = 0;
                    if (test_parse_uint(id_text, id_length, &job))
                    {
                        char id_line[64];
                        snprintf(id_line, sizeof(id_line), "%llu\n", (unsigned long long)job);
                        test_append_text(annotations_path, id_line);
                        size_t fixture_length = 0;
                        char *data = test_read_file(fixture, &fixture_length);
                        if (data != NULL)
                        {
                            fputc('[', stdout);
                            size_t position = 0;
                            const char *document = NULL;
                            size_t document_length = 0;
                            bool first = true;
                            while (test_next_json_document(data, fixture_length, &position, &document, &document_length))
                            {
                                const char *job_value = NULL;
                                size_t job_length = 0;
                                uint64_t doc_job = 0;
                                if (test_json_find_key(document, document_length, "job_id", &job_value, &job_length) && test_parse_uint(job_value, job_length, &doc_job) && doc_job == job)
                                {
                                    const char *message = NULL;
                                    size_t message_length = 0;
                                    if (test_json_find_key(document, document_length, "message", &message, &message_length))
                                    {
                                        if (!first)
                                        {
                                            fputc(',', stdout);
                                        }
                                        fputs("{\"message\":", stdout);
                                        fwrite(message, 1, message_length, stdout);
                                        fputs(",\"annotation_level\":\"failure\"}", stdout);
                                        first = false;
                                    }
                                }
                            }
                            fputs("]\n", stdout);
                            status = 0;
                        }
                        free(data);
                    }
                }
            }
        }
        else if (strcmp(method, "POST") == 0 && strcmp(endpoint, "repos/buster14a/buster/actions/runs/7/rerun-failed-jobs") == 0)
        {
            status = test_append_text(log_path, "rerun\n") ? 0 : 1;
        }
        else if (strcmp(method, "POST") == 0 && (strncmp(endpoint, "repos/buster14a/buster/issues/", strlen("repos/buster14a/buster/issues/")) == 0 || strncmp(endpoint, "repos/buster14a/buster/commits/", strlen("repos/buster14a/buster/commits/")) == 0) && strstr(endpoint, "/comments") != NULL && body_path != NULL)
        {
            const char *target = endpoint + strlen("repos/buster14a/buster/");
            char line[1024];
            snprintf(line, sizeof(line), "note %.*s\n", (int)(strlen(target) - strlen("/comments")), target);
            status = test_append_text(log_path, line) && test_copy_file(body_path, note_path) ? 0 : 1;
        }
        else
        {
            fprintf(stderr, "fake gh: unexpected %s %s\n", method, endpoint);
        }
    }
    return status;
}

static void test_glue(RerunTest *test, const char *name, const char *fixture_name, const char *event, const char *attempts, const char *expected_log, size_t expected_annotations, const char *per_page)
{
    char state_dir[TEST_PATH_LIMIT];
    char fixture_path[TEST_PATH_LIMIT];
    char out_dir[TEST_PATH_LIMIT];
    char log_path[TEST_PATH_LIMIT];
    char annotations_path[TEST_PATH_LIMIT];
    char summary_path[TEST_PATH_LIMIT];
    snprintf(state_dir, sizeof(state_dir), "%s/glue-%s", test->work, name);
    test_remove_tree(state_dir);
    bool setup = test_make_directories(state_dir) && test_path(fixture_path, sizeof(fixture_path), "src/samples/tools/ci/rerun", fixture_name) && snprintf(out_dir, sizeof(out_dir), "%s/out", state_dir) > 0;
    char empty[TEST_PATH_LIMIT];
    test_path(empty, sizeof(empty), state_dir, "log");
    setup = setup && test_write_file(empty, "", 0);
    test_path(empty, sizeof(empty), state_dir, "annotations");
    setup = setup && test_write_file(empty, "", 0);
    test_path(empty, sizeof(empty), state_dir, "step-summary");
    setup = setup && test_write_file(empty, "", 0);
    test_path(log_path, sizeof(log_path), state_dir, "log");
    test_path(annotations_path, sizeof(annotations_path), state_dir, "annotations");
    test_path(summary_path, sizeof(summary_path), state_dir, "step-summary");
    if (!setup)
    {
        test_fail(test, "glue %s: could not prepare its state", name);
        return;
    }
    setenv("RERUN_TEST_FAKE_FIXTURE", fixture_path, 1);
    setenv("RERUN_TEST_FAKE_STATE", state_dir, 1);
    setenv("RERUN_TEST_FAKE_ATTEMPTS", attempts, 1);
    setenv("RERUN_TEST_FAKE_CONCLUSION", "failure", 1);
    setenv("GH", test->self, 1);
    setenv("GITHUB_REPOSITORY", "buster14a/buster", 1);
    setenv("GITHUB_STEP_SUMMARY", summary_path, 1);
    setenv("GITHUB_SERVER_URL", "https://github.com", 1);
    setenv("GITHUB_RUN_ID", "99", 1);
    setenv("RERUN_EVENT", event, 1);
    setenv("RERUN_SHA", "0123456789abcdef0123456789abcdef01234567", 1);
    setenv("RERUN_URL", "https://github.com/buster14a/buster/actions/runs/7", 1);
    setenv("RERUN_NUMBER", "6372", 1);
    setenv("RERUN_PULL_REQUEST", strcmp(event, "pull_request") == 0 ? "2276" : "", 1);
    setenv("RERUN_PER_PAGE", per_page != NULL ? per_page : "100", 1);
    setenv("ASAN_OPTIONS", "detect_leaks=1:abort_on_error=1", 1);
    setenv("UBSAN_OPTIONS", "halt_on_error=1", 1);
    char *arguments[] = { test->sanitized, "run", "7", out_dir, NULL };
    size_t stdout_length = 0;
    char *stdout_data = NULL;
    const int status = test_run(arguments, false, &stdout_data, &stdout_length);
    if (status != 0 || stdout_data == NULL)
    {
        test_fail(test, "glue %s: rerun run failed: %d", name, status);
    }
    else
    {
        size_t log_length = 0;
        char *log_data = test_read_file(log_path, &log_length);
        TestBuffer normalized = { 0 };
        for (size_t i = 0; log_data != NULL && i < log_length; i += 1)
        {
            test_buffer_append(&normalized, log_data[i] == '\n' ? " " : log_data + i, 1);
        }
        if (normalized.length > 0 && normalized.data[normalized.length - 1] == ' ')
        {
            normalized.length -= 1;
            normalized.data[normalized.length] = 0;
        }
        const bool log_matches = normalized.data == NULL ? expected_log[0] == 0 : (normalized.length == strlen(expected_log) && memcmp(normalized.data, expected_log, normalized.length) == 0);
        if (!log_matches)
        {
            test_fail(test, "glue %s: asked for '%s', not '%s'", name, normalized.data != NULL ? normalized.data : "", expected_log);
        }
        size_t annotation_count = 0;
        size_t annotation_length = 0;
        char *annotation_data = test_read_file(annotations_path, &annotation_length);
        for (size_t i = 0; annotation_data != NULL && i < annotation_length; i += 1)
        {
            annotation_count += annotation_data[i] == '\n';
        }
        if (annotation_count != expected_annotations)
        {
            test_fail(test, "glue %s: fetched %zu jobs' annotations, not %zu", name, annotation_count, expected_annotations);
        }
        size_t summary_length = 0;
        char *summary_data = test_read_file(summary_path, &summary_length);
        if (summary_data == NULL || stdout_length != summary_length || memcmp(stdout_data, summary_data, summary_length) != 0)
        {
            test_fail(test, "glue %s: the step summary isn't what it printed", name);
        }
        free(summary_data);
        free(annotation_data);
        free(log_data);
        free(stdout_data);
        test_buffer_free(&normalized);
    }
    test->checks += 1;
}

static void test_glues(RerunTest *test)
{
    test_glue(test, "outage-push", "outage-push.json", "push", "1", "rerun note commits/0123456789abcdef0123456789abcdef01234567", 0, "20");
    char path[TEST_PATH_LIMIT];
    snprintf(path, sizeof(path), "%s/glue-outage-push/step-summary", test->work);
    test_expect(test, test_file_contains(path, "### Re-ran the failed jobs of [run 6372](https://github.com/buster14a/buster/actions/runs/7), once"), "glue outage-push: no headline");
    snprintf(path, sizeof(path), "%s/glue-outage-push/note.md", test->work);
    test_expect(test, test_file_contains(path, "- `Install official Clang 23.1.4 and test tools` (5 jobs). Setup: a setup step."), "glue outage-push: the note lacks the setup step");
    test_expect(test, test_file_contains(path, "- `Require this row's compiler product` (4 jobs). Follows setup: its row's compiler build stopped in setup."), "glue outage-push: the note lacks the shards' step");
    test_expect(test, test_file_contains(path, "[Re-run hosted setup failures](https://github.com/buster14a/buster/actions/runs/99)"), "glue outage-push: the note lacks its link");
    test_glue(test, "outage-pull-request", "outage-pull-request.json", "pull_request", "1", "rerun note issues/2276", 0, NULL);
    test_glue(test, "fail-fast-draws", "fail-fast-draws.json", "pull_request", "1", "rerun note issues/2276", 2, NULL);
    snprintf(path, sizeof(path), "%s/glue-fail-fast-draws/note.md", test->work);
    test_expect(test, test_file_contains(path, "(2 jobs). Cancelled: fail-fast cancelled it after another job failed."), "glue fail-fast-draws: the annotations went unread");
    test_glue(test, "test-failure-fail-fast", "test-failure-fail-fast.json", "pull_request", "1", "", 0, NULL);
    snprintf(path, sizeof(path), "%s/glue-test-failure-fail-fast/step-summary", test->work);
    test_expect(test, test_file_contains(path, "### Kept [run 6372]"), "glue test-failure-fail-fast: no headline");
    test_glue(test, "timeout", "timeout.json", "push", "1", "", 0, NULL);
    snprintf(path, sizeof(path), "%s/glue-timeout/step-summary", test->work);
    test_expect(test, test_file_contains(path, "(1 job). Not setup: interrupted outside setup, not by fail-fast."), "glue timeout: an unread timeout was excused");
    test_glue(test, "rerun-meanwhile", "outage-push.json", "push", "2", "", 0, "20");
    snprintf(path, sizeof(path), "%s/glue-rerun-meanwhile/step-summary", test->work);
    test_expect(test, test_file_contains(path, "only a failed first attempt is re-run, once"), "glue rerun-meanwhile: no reason");
}

static bool test_record_one(RerunTest *test, const char *run, const char *attempt, const char *name, const char *per_page)
{
    (void)test;
    char temporary_path[TEST_PATH_LIMIT];
    char output_path[TEST_PATH_LIMIT];
    snprintf(temporary_path, sizeof(temporary_path), "%s/record-%s.tmp", test->work, name);
    snprintf(output_path, sizeof(output_path), "src/samples/tools/ci/rerun/%s.json", name);
    if (!test_write_file(temporary_path, "", 0))
    {
        return false;
    }
    uint64_t pages = 1;
    bool ok = true;
    for (uint64_t page = 1; ok && page <= pages; page += 1)
    {
        char endpoint[1024];
        snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/attempts/%s/jobs?per_page=%s&page=%llu", run, attempt, per_page, (unsigned long long)page);
        char *arguments[] = { "gh", "api", endpoint, NULL };
        size_t page_length = 0;
        char *page_data = NULL;
        if (test_run(arguments, false, &page_data, &page_length) != 0 || page_data == NULL)
        {
            free(page_data);
            ok = false;
            break;
        }
        const char *total_value = NULL;
        size_t total_length = 0;
        uint64_t total = 0;
        if (!test_json_find_key(page_data, page_length, "total_count", &total_value, &total_length) || !test_parse_uint(total_value, total_length, &total))
        {
            free(page_data);
            ok = false;
            break;
        }
        pages = (total + strtoull(per_page, NULL, 10) - 1) / strtoull(per_page, NULL, 10);
        char *page_path = NULL;
        (void)page_path;
        char page_file[TEST_PATH_LIMIT];
        snprintf(page_file, sizeof(page_file), "%s/%s-page.json", test->work, name);
        test_write_file(page_file, page_data, page_length);
        free(page_data);
        char *jq_arguments[] = {
            "jq", "-r",
            "\"{\"total_count\": \\(.total_count), \"jobs\": [\", ([.jobs[] | if .conclusion == \"success\" or .conclusion == \"skipped\" then {id, name, status, conclusion} else {id, name, status, conclusion, html_url, labels, steps: [.steps[]? | {name, conclusion}]} end | tojson] | join(\",\\n\")), \"]}\"",
            page_file, NULL
        };
        size_t transformed_length = 0;
        char *transformed = NULL;
        if (test_run(jq_arguments, false, &transformed, &transformed_length) != 0 || transformed == NULL)
        {
            free(transformed);
            ok = false;
            break;
        }
        ok = test_append_text(temporary_path, transformed) && test_append_text(temporary_path, "\n");
        free(transformed);
    }
    if (ok)
    {
        char *jq_arguments[] = { "jq", "-r", ".jobs[] | select(.conclusion == \"cancelled\") | .id", temporary_path, NULL };
        size_t ids_length = 0;
        char *ids = NULL;
        ok = test_run(jq_arguments, false, &ids, &ids_length) == 0 && ids != NULL;
        size_t position = 0;
        while (ok && ids != NULL && position < ids_length)
        {
            const char *line = ids + position;
            const char *newline = strchr(line, '\n');
            const size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
            position += length + (newline != NULL);
            if (length == 0)
            {
                continue;
            }
            char id[64];
            memcpy(id, line, length);
            id[length] = 0;
            char endpoint[1024];
            snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/check-runs/%s/annotations?per_page=100", id);
            char *arguments[] = { "gh", "api", "--paginate", endpoint, NULL };
            size_t annotation_length = 0;
            char *annotations = NULL;
            if (test_run(arguments, false, &annotations, &annotation_length) != 0 || annotations == NULL)
            {
                free(annotations);
                ok = false;
                break;
            }
            char annotation_file[TEST_PATH_LIMIT];
            snprintf(annotation_file, sizeof(annotation_file), "%s/%s-annotations.json", test->work, name);
            test_write_file(annotation_file, annotations, annotation_length);
            free(annotations);
            char *transform[] = { "jq", "-c", "--argjson", "id", id, ".[] | {job_id: $id, message: .message}", annotation_file, NULL };
            size_t transformed_length = 0;
            char *transformed = NULL;
            if (test_run(transform, false, &transformed, &transformed_length) != 0 || transformed == NULL)
            {
                free(transformed);
                ok = false;
                break;
            }
            ok = test_append_text(temporary_path, transformed);
            free(transformed);
        }
        free(ids);
    }
    if (ok)
    {
        ok = rename(temporary_path, output_path) == 0;
    }
    if (ok)
    {
        size_t length = 0;
        char *data = test_read_file(output_path, &length);
        printf("%s: %zu bytes\n", output_path, length);
        free(data);
    }
    else
    {
        unlink(temporary_path);
    }
    return ok;
}

int main(int argc, char **argv)
{
    RerunTest test = { 0 };
    const ssize_t self_length = readlink("/proc/self/exe", test.self, sizeof(test.self) - 1);
    bool valid = self_length > 0 && (size_t)self_length < sizeof(test.self);
    if (valid)
    {
        test.self[self_length] = 0;
    }
    if (getenv("RERUN_TEST_FAKE_FIXTURE") != NULL && getenv("RERUN_TEST_FAKE_STATE") != NULL)
    {
        return test_fake_gh(&test, argc, argv);
    }
    if (argc == 2 && strcmp(argv[1], "--update") == 0)
    {
        test.update = true;
    }
    else if (argc >= 5 && strcmp(argv[1], "--record") == 0 && (argc == 5 || argc == 6))
    {
        if (mkdtemp(strcpy(test.work, "/tmp/rerun-record.XXXXXX")) == NULL)
        {
            return 1;
        }
        bool recorded = test_record_one(&test, argv[2], argv[3], argv[4], argc == 6 ? argv[5] : "100");
        test_remove_tree(test.work);
        return recorded ? 0 : 1;
    }
    else if (argc != 1)
    {
        fputs("usage: rerun-test [--update] | rerun-test --record RUN ATTEMPT NAME [PER_PAGE]\n", stderr);
        return 2;
    }
    const char *compiler = getenv("CC");
    if (compiler == NULL || compiler[0] == 0)
    {
        compiler = "clang";
    }
    if (!valid || mkdtemp(strcpy(test.work, "/tmp/rerun-test.XXXXXX")) == NULL)
    {
        fprintf(stderr, "src/tests/tools/ci/rerun.c: could not create a work directory\n");
        return 1;
    }
    test_path(test.tool, sizeof(test.tool), test.work, "rerun");
    test_path(test.sanitized, sizeof(test.sanitized), test.work, "rerun-sanitize");
    if (test_run_compile(&test, compiler, false, test.tool) != 0 || test_run_compile(&test, compiler, true, test.sanitized) != 0)
    {
        test_remove_tree(test.work);
        return 1;
    }
    char *self_test[] = { test.tool, "--self-test", "--root", ".", NULL };
    test_expect(&test, test_run(self_test, false, NULL, NULL) == 0, "rerun --self-test");
    setenv("ASAN_OPTIONS", "detect_leaks=1:abort_on_error=1", 1);
    setenv("UBSAN_OPTIONS", "halt_on_error=1", 1);
    char *sanitize_test[] = { test.sanitized, "--self-test", "--root", ".", NULL };
    test_expect(&test, test_run(sanitize_test, false, NULL, NULL) == 0, "rerun-sanitize --self-test");
    test_mutants(&test);
    test_cases(&test);
    test_glues(&test);
    if (test.failures != 0)
    {
        fprintf(stderr, "src/tests/tools/ci/rerun.c: %u failures\n", test.failures);
    }
    else
    {
        printf("src/tests/tools/ci/rerun.c: the policy and its mutants, the recorded runs and the glue passed\n");
    }
    test_remove_tree(test.work);
    return test.failures != 0 ? 1 : 0;
}
