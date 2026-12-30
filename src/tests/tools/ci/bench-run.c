// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// No network, compiler execution, native runner or host lock. Tests trusted recipe extraction and evidence readers,
// and validates the worker's immutable receipt handling in an isolated tiny Git repository.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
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

#define TEST_PATH 4096u

typedef struct Buffer Buffer;
struct Buffer
{
    char *data;
    size_t length;
    size_t capacity;
};

typedef struct Test Test;
struct Test
{
    char root[TEST_PATH];
    char work[TEST_PATH];
    unsigned checks;
    unsigned failures;
};

static void buf_free(Buffer *buffer)
{
    free(buffer->data);
    buffer->data = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
}

static bool buf_reserve(Buffer *buffer, size_t extra)
{
    bool ok = false;
    if (extra <= SIZE_MAX - buffer->length && buffer->length <= SIZE_MAX - extra - 1)
    {
        size_t need = buffer->length + extra + 1;
        if (need > buffer->capacity)
        {
            size_t cap = buffer->capacity == 0 ? 256 : buffer->capacity;
            while (cap < need && cap <= SIZE_MAX / 2)
            {
                cap *= 2;
            }
            if (cap < need)
            {
                cap = need;
            }
            char *grown = realloc(buffer->data, cap);
            if (grown != NULL)
            {
                buffer->data = grown;
                buffer->capacity = cap;
            }
        }
        if (buffer->capacity >= need)
        {
            buffer->data[buffer->length] = 0;
            ok = true;
        }
    }
    return ok;
}

static bool buf_append(Buffer *buffer, const void *data, size_t length)
{
    bool ok = buf_reserve(buffer, length);
    if (ok)
    {
        if (length != 0)
        {
            memcpy(buffer->data + buffer->length, data, length);
        }
        buffer->length += length;
        buffer->data[buffer->length] = 0;
    }
    return ok;
}

static char *read_file(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    Buffer buffer = { 0 };
    bool ok = file != NULL;
    if (file != NULL)
    {
        char chunk[65536];
        size_t got = 0;
        while (ok && (got = fread(chunk, 1, sizeof(chunk), file)) != 0)
        {
            ok = buf_append(&buffer, chunk, got);
        }
        ok = ok && !ferror(file);
        ok = fclose(file) == 0 && ok;
    }
    char *result = ok && buf_append(&buffer, "", 0) ? buffer.data : NULL;
    if (result == NULL)
    {
        buf_free(&buffer);
    }
    else if (length != NULL)
    {
        *length = buffer.length;
    }
    return result;
}

static bool write_file(const char *path, const char *data, size_t length)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool copy_file(const char *source, const char *destination)
{
    size_t length = 0;
    char *data = read_file(source, &length);
    bool ok = data != NULL && write_file(destination, data, length);
    free(data);
    return ok;
}

static bool path_join(char *path, size_t cap, const char *a, const char *b)
{
    int n = snprintf(path, cap, "%s/%s", a, b);
    return n > 0 && (size_t)n < cap;
}

static bool make_dirs(const char *path)
{
    char buffer[TEST_PATH];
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
                if (buffer[0] != 0 && mkdir(buffer, 0755) != 0 && errno != EEXIST)
                {
                    ok = false;
                }
                buffer[i] = saved;
            }
        }
    }
    return ok;
}

static int remove_callback(const char *path, const struct stat *status, int kind, struct FTW *walk)
{
    (void)status;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void remove_tree(const char *path)
{
    (void)nftw(path, remove_callback, 32, FTW_DEPTH | FTW_PHYS);
}

static void fail(Test *test, const char *format, ...)
{
    test->failures += 1;
    fputs("src/tests/tools/ci/bench-run.c: ", stderr);
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}

static void check(Test *test, bool condition, const char *what)
{
    test->checks += 1;
    if (!condition)
    {
        fail(test, "%s", what);
    }
}

static int proc(const char *cwd, char **argv, bool capture, char **output, size_t *output_length)
{
    int pipe_fds[2] = { -1, -1 };
    bool ok = !capture || pipe2(pipe_fds, O_CLOEXEC) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        if (capture && dup2(pipe_fds[1], STDOUT_FILENO) < 0)
        {
            _exit(125);
        }
        if (capture)
        {
            close(pipe_fds[0]);
            close(pipe_fds[1]);
        }
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(125);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 127;
    if (child > 0)
    {
        Buffer buffer = { 0 };
        if (capture)
        {
            close(pipe_fds[1]);
            char chunk[65536];
            bool read_ok = true;
            for (;;)
            {
                ssize_t got = read(pipe_fds[0], chunk, sizeof(chunk));
                if (got > 0)
                {
                    read_ok = buf_append(&buffer, chunk, (size_t)got);
                }
                else if (got == 0)
                {
                    break;
                }
                else if (errno != EINTR)
                {
                    read_ok = false;
                    break;
                }
            }
            close(pipe_fds[0]);
            if (!read_ok || !buf_append(&buffer, "", 0))
            {
                buf_free(&buffer);
            }
            else
            {
                *output = buffer.data;
                if (output_length != NULL)
                {
                    *output_length = buffer.length;
                }
            }
        }
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            status = WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
        }
    }
    return status;
}

static bool contains(const char *data, size_t length, const char *needle)
{
    size_t n = strlen(needle);
    bool found = false;
    for (size_t i = 0; !found && n <= length && i + n <= length; i += 1)
    {
        found = memcmp(data + i, needle, n) == 0;
    }
    return found;
}

static bool file_contains(const char *path, const char *needle)
{
    size_t length = 0;
    char *data = read_file(path, &length);
    bool ok = data != NULL && contains(data, length, needle);
    free(data);
    return ok;
}

static bool same_text(const char *path, const char *expected)
{
    size_t length = 0;
    char *data = read_file(path, &length);
    bool ok = data != NULL && length == strlen(expected) && memcmp(data, expected, length) == 0;
    free(data);
    return ok;
}

static bool dir_contains(const char *directory, const char *needle)
{
    DIR *listing = opendir(directory);
    bool found = false;
    for (struct dirent *entry = listing != NULL ? readdir(listing) : NULL; !found && entry != NULL; entry = readdir(listing))
    {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
        {
            char path[TEST_PATH];
            struct stat info;
            path_join(path, sizeof(path), directory, entry->d_name);
            if (stat(path, &info) == 0)
            {
                found = S_ISDIR(info.st_mode) ? dir_contains(path, needle) : file_contains(path, needle);
            }
        }
    }
    if (listing != NULL)
    {
        closedir(listing);
    }
    return found;
}

static int compile_tool(Test *test, const char *compiler, const char *source, const char *output, bool math, bool sanitize)
{
    char *args[24];
    int count = 0;
    args[count++] = (char *)compiler;
    args[count++] = "-std=c17";
    args[count++] = sanitize ? "-O1" : "-O2";
    args[count++] = "-Wall";
    args[count++] = "-Wextra";
    args[count++] = "-Werror";
    args[count++] = "-fno-strict-aliasing";
    if (sanitize)
    {
        args[count++] = "-g";
        args[count++] = "-fsanitize=address,undefined";
        args[count++] = "-fno-sanitize-recover=all";
    }
    args[count++] = (char *)source;
    if (math)
    {
        args[count++] = "-lm";
    }
    args[count++] = "-o";
    args[count++] = (char *)output;
    args[count] = NULL;
    int status = proc(NULL, args, false, NULL, NULL);
    if (status != 0)
    {
        fail(test, "could not compile %s", source);
    }
    return status;
}

static bool jq_check(const char *filter, const char *file)
{
    char *args[] = { "jq", "-e", (char *)filter, (char *)file, NULL };
    return proc(NULL, args, false, NULL, NULL) == 0;
}

static size_t count_lines(const char *path)
{
    size_t length = 0;
    char *data = read_file(path, &length);
    size_t count = 0;
    for (size_t i = 0; data != NULL && i < length; i += 1)
    {
        count += data[i] == '\n';
    }
    free(data);
    return count;
}

static unsigned unique_second_fields(const char *path)
{
    size_t length = 0;
    char *data = read_file(path, &length);
    char *values[256];
    size_t count = 0;
    size_t position = 0;
    while (data != NULL && position < length)
    {
        const char *line = data + position;
        const char *newline = strchr(line, '\n');
        size_t len = newline != NULL ? (size_t)(newline - line) : strlen(line);
        position += len + (newline != NULL);
        const char *tab = memchr(line, '\t', len);
        if (tab != NULL && count < 256)
        {
            char value[128];
            size_t vl = len - (size_t)(tab + 1 - line);
            if (vl < sizeof(value))
            {
                memcpy(value, tab + 1, vl);
                value[vl] = 0;
                bool seen = false;
                for (size_t i = 0; i < count; i += 1)
                {
                    seen = strcmp(values[i], value) == 0;
                }
                if (!seen)
                {
                    values[count] = strdup(value);
                    count += 1;
                }
            }
        }
        (void)len;
    }
    for (size_t i = 0; i < count; i += 1)
    {
        free(values[i]);
    }
    free(data);
    return (unsigned)count;
}

static void make_lanes(Test *test)
{
    char path[TEST_PATH];
    char script[] = "#!/usr/bin/env bash\nset -euo pipefail\ncase \"$1\" in\n    benchmark-lanes)\n        set -o noclobber\n        printf 'fixture\\n' > \"$RUNNER_TEMP/lanes-scratch\" ;;\n    *) exit 2 ;;\nesac\n";
    make_dirs(test->work);
    path_join(path, sizeof(path), test->work, "lanes/build");
    make_dirs(path);
    path_join(path, sizeof(path), test->work, "lanes/build/compiler");
    check(test, write_file(path, script, strlen(script)) && chmod(path, 0755) == 0, "write lanes fixture compiler");
    char full[TEST_PATH];
    path_join(full, sizeof(full), test->work, "full");
    for (int i = 0; i < 2; i += 1)
    {
        const char *invocation = i == 0 ? "warmup" : "sample";
        char temp[TEST_PATH];
        char scratch[TEST_PATH];
        snprintf(temp, sizeof(temp), "%s/lanes-%s", test->work, invocation);
        make_dirs(temp);
        snprintf(scratch, sizeof(scratch), "%s/lanes-scratch", temp);
        unlink(scratch);
        setenv("RUNNER_TEMP", temp, 1);
        setenv("BENCH_PLAN_DIR", full, 1);
        char script_path[TEST_PATH];
        path_join(script_path, sizeof(script_path), full, "lanes.sh");
        char *args[] = { "bash", script_path, NULL };
        char cwd[TEST_PATH];
        path_join(cwd, sizeof(cwd), test->work, "lanes");
        check(test, proc(cwd, args, false, NULL, NULL) == 0, "lanes script runs");
        check(test, same_text(scratch, "fixture\n"), "lanes scratch was not created in its invocation's RUNNER_TEMP");
    }
}

static void test_wavefront_recipe(Test *test, const char *plan)
{
    char workspace[TEST_PATH];
    char path[TEST_PATH];
    snprintf(workspace, sizeof(workspace), "%s/wavefront-workspace", test->work);
    snprintf(path, sizeof(path), "%s/build", workspace);
    check(test, make_dirs(path), "create wavefront workspace build");
    const char *fake_bench =
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        // The recipe's own mode is the real tool's, which runs this stand-in for each corpus.
        "if [ \"$1\" = --corpora ]; then exec -a ./build/wf_bench ./build/wf_bench-tool --corpora; fi\n"
        "cwd=$PWD\n"
        "cmd=\n"
        "expect_cwd=0\n"
        "expect_cmd=0\n"
        "pair=no\n"
        "for arg in \"$@\"; do\n"
        "    if [ \"$expect_cwd\" = 1 ]; then cwd=$arg; expect_cwd=0; continue; fi\n"
        "    if [ \"$expect_cmd\" = 1 ]; then cmd=$arg; expect_cmd=0; continue; fi\n"
        "    case \"$arg\" in\n"
        "        -C) expect_cwd=1 ;;\n"
        "        --) expect_cmd=1 ;;\n"
        "        --pair) pair=yes ;;\n"
        "    esac\n"
        "done\n"
        "case \"$cmd\" in /*) ;; *) printf 'compiler path is not absolute: %s\\n' \"$cmd\" >&2; exit 1 ;; esac\n"
        "(cd \"$cwd\" && test -x \"$cmd\") || { printf 'compiler %s is not executable from %s\\n' \"$cmd\" \"$cwd\" >&2; exit 1; }\n"
        "printf '%s\\t%s\\t%s\\n' \"$cwd\" \"$cmd\" \"$pair\" >> \"$WAVEFRONT_FIXTURE_LOG\"\n";
    char bench[TEST_PATH];
    char compiler[TEST_PATH];
    path_join(bench, sizeof(bench), path, "wf_bench");
    path_join(compiler, sizeof(compiler), path, "buster-cc");
    check(test, write_file(bench, fake_bench, strlen(fake_bench)) && chmod(bench, 0755) == 0, "write fake wavefront harness");
    char tool[TEST_PATH];
    path_join(tool, sizeof(tool), path, "wf_bench-tool");
    char *compile_harness[] = { "clang", "-O2", "-Wall", "-Wextra", "-Werror", "src/buster/tools/dev/bench.c", "-o", tool, "-lm", NULL };
    check(test, proc(NULL, compile_harness, false, NULL, NULL) == 0, "compile wavefront harness");
    const char *fake_cc = "#!/usr/bin/env bash\nexit 0\n";
    check(test, write_file(compiler, fake_cc, strlen(fake_cc)) && chmod(compiler, 0755) == 0, "write fake wavefront compiler");
    snprintf(path, sizeof(path), "%s/lua", workspace);
    check(test, make_dirs(path), "create fake lua corpus");
    for (unsigned i = 0; i < 33; i += 1)
    {
        char file[TEST_PATH];
        snprintf(file, sizeof(file), "%s/u%02u.c", path, i);
        check(test, write_file(file, "", 0), "write fake lua unit");
    }
    snprintf(path, sizeof(path), "%s/ctest", workspace);
    check(test, make_dirs(path), "create fake c-test corpus");
    for (unsigned i = 0; i < 220; i += 1)
    {
        char file[TEST_PATH];
        snprintf(file, sizeof(file), "%s/t%03u.c", path, i);
        check(test, write_file(file, "", 0), "write fake c-test unit");
    }
    snprintf(path, sizeof(path), "%s/corpus/libc/musl/src/a/x86_64", workspace);
    check(test, make_dirs(path), "create fake musl corpus");
    for (unsigned i = 0; i < 1336; i += 1)
    {
        char file[TEST_PATH];
        snprintf(file, sizeof(file), "%s/f%04u.c", path, i);
        check(test, write_file(file, "", 0), "write fake musl unit");
    }
    snprintf(path, sizeof(path), "%s/rad/raddebugger/build", workspace);
    check(test, make_dirs(path), "create fake RAD build directory");
    char corpus[TEST_PATH];
    char lua[TEST_PATH];
    char ctest[TEST_PATH];
    char rad[TEST_PATH];
    char log[TEST_PATH];
    char wrapper[TEST_PATH];
    snprintf(corpus, sizeof(corpus), "%s/corpus", workspace);
    snprintf(lua, sizeof(lua), "%s/lua", workspace);
    snprintf(ctest, sizeof(ctest), "%s/ctest", workspace);
    snprintf(rad, sizeof(rad), "%s/rad", workspace);
    snprintf(log, sizeof(log), "%s/calls.log", workspace);
    path_join(wrapper, sizeof(wrapper), plan, "wavefront.sh");
    unlink(log);
    setenv("BUSTER_WAVEFRONT_CORPUS", corpus, 1);
    setenv("BUSTER_WAVEFRONT_LUA", lua, 1);
    setenv("BUSTER_WAVEFRONT_CTEST", ctest, 1);
    setenv("BUSTER_WAVEFRONT_RAD", rad, 1);
    setenv("WAVEFRONT_FIXTURE_LOG", log, 1);
    setenv("BENCH_PLAN_DIR", plan, 1);
    unsetenv("BENCH_HEAD_BINARY");
    unsetenv("BENCH_BASE_BINARY");
    unsetenv("BENCH_WAVEFRONT_MODE");
    unsetenv("BENCH_WAVEFRONT_REPS");
    unsetenv("BUSTER_WAVEFRONT_REPS");
    char *args[] = { "bash", wrapper, NULL };
    // These corpora are empty files. The tool as it is refuses them before it times anything. Only a build for this test takes
    // them, and that one refuses them too as soon as one file isn't empty.
    check(test, proc(workspace, args, false, NULL, NULL) != 0 && access(log, F_OK) != 0, "wavefront recipe refuses corpora that aren't the pinned ones");
    char *compile_for_empty_units[] = { "clang", "-O2", "-Wall", "-Wextra", "-Werror", "-DBUSTER_WF_CORPORA_EMPTY_UNITS=1", "src/buster/tools/dev/bench.c", "-o", tool, "-lm", NULL };
    check(test, proc(NULL, compile_for_empty_units, false, NULL, NULL) == 0, "compile wavefront harness for empty units");
    char unit[TEST_PATH];
    snprintf(unit, sizeof(unit), "%s/u00.c", lua);
    check(test, write_file(unit, "int x;\n", strlen("int x;\n")) && proc(workspace, args, false, NULL, NULL) != 0 && access(log, F_OK) != 0, "wavefront recipe refuses a wrong corpus that isn't empty");
    check(test, write_file(unit, "", 0), "empty that unit again");
    check(test, proc(workspace, args, false, NULL, NULL) == 0, "wavefront recipe runs outside the checkout");
    check(test, count_lines(log) == 7, "wavefront recipe runs each corpus once unpaired");
    char expected_cc[TEST_PATH];
    snprintf(expected_cc, sizeof(expected_cc), "%s/build/buster-cc", workspace);
    check(test, file_contains(log, expected_cc), "wavefront recipe resolves the compiler to an absolute path");
    check(test, !file_contains(log, "./build/buster-cc"), "wavefront recipe keeps no relative compiler path");
    check(test, !file_contains(log, "\tyes\n"), "wavefront recipe stays unpaired without a request mode");
}

static void test_plan(Test *test)
{
    char bench[TEST_PATH];
    char observe[TEST_PATH];
    char full[TEST_PATH];
    char selection[TEST_PATH];
    char import[TEST_PATH];
    char baselines_sel[TEST_PATH];
    char baselines[TEST_PATH];
    char output[TEST_PATH];
    char path[TEST_PATH];
    snprintf(bench, sizeof(bench), "%s/bench-run", test->work);
    snprintf(observe, sizeof(observe), "%s/bench-run-observe", test->work);
    char *self_test[] = { bench, "--self-test", "--root", test->root, NULL };
    check(test, proc(NULL, self_test, false, NULL, NULL) == 0, "bench-run --self-test");
    check(test, compile_tool(test, getenv("CC") != NULL ? getenv("CC") : "clang", "src/buster/tools/ci/bench-run-observe.c", observe, true, false) == 0, "compile bench-run-observe");
    char *observe_test[] = { observe, "--self-test", NULL };
    check(test, proc(NULL, observe_test, false, NULL, NULL) == 0, "bench-run-observe --self-test");
    snprintf(selection, sizeof(selection), "%s/selection", test->work);
    check(test, write_file(selection, "measure=,import,\nbaselines=false\n", strlen("measure=,import,\nbaselines=false\n")), "write selection");
    snprintf(import, sizeof(import), "%s/import", test->work);
    char workflow[TEST_PATH];
    snprintf(workflow, sizeof(workflow), "%s/.github/workflows/9700x.yml", test->root);
    char matrix[TEST_PATH];
    snprintf(matrix, sizeof(matrix), "%s/import.json", test->work);
    char *plan_args[] = { bench, "plan", "--mode", "named", "--selection", selection, "--workflow", workflow, "--directory", import, NULL };
    char capture[TEST_PATH];
    snprintf(capture, sizeof(capture), "%s/import.json", test->work);
    char *plan_out = NULL;
    int status = proc(NULL, plan_args, true, &plan_out, NULL);
    check(test, status == 0 && plan_out != NULL && write_file(capture, plan_out, strlen(plan_out)), "import plan writes matrix");
    free(plan_out);
    check(test, jq_check(".include == [{group:\"block-0\"}]", capture), "import plan selection");
    snprintf(path, sizeof(path), "%s/blocks.tsv", import);
    check(test, same_text(path, "block-0\timport\n"), "import groups");
    check(test, dir_contains(import, "./build/compiler benchmark-import"), "import step runs");
    check(test, !dir_contains(import, "benchmark-link"), "import step excludes other benchmarks");

    char bench_tool[TEST_PATH];
    snprintf(bench_tool, sizeof(bench_tool), "%s/bench", test->work);
    check(test, compile_tool(test, getenv("CC") != NULL ? getenv("CC") : "clang", "src/buster/tools/ci/bench.c", bench_tool, true, false) == 0, "compile bench");
    snprintf(baselines_sel, sizeof(baselines_sel), "%s/baselines-selection", test->work);
    char *select_args[] = { bench_tool, "select", "--mode", "named", "--selector", "baselines", "--output", baselines_sel, NULL };
    check(test, proc(NULL, select_args, false, NULL, NULL) == 0, "select baselines");
    snprintf(baselines, sizeof(baselines), "%s/baselines", test->work);
    char *baseline_args[] = { bench, "plan", "--mode", "named", "--selection", baselines_sel, "--workflow", workflow, "--directory", baselines, NULL };
    check(test, proc(NULL, baseline_args, false, NULL, NULL) == 0, "plan baselines");
    snprintf(path, sizeof(path), "%s/blocks.tsv", baselines);
    check(test, same_text(path, "block-0\tbaselines\n"), "baseline group");
    snprintf(path, sizeof(path), "%s/plan.tsv", baselines);
    check(test, file_contains(path, "Benchmark-the-floors"), "baseline plan");

    char wavefront_sel[TEST_PATH];
    char wavefront[TEST_PATH];
    snprintf(wavefront_sel, sizeof(wavefront_sel), "%s/wavefront-selection", test->work);
    char *wf_select_args[] = { bench_tool, "select", "--mode", "named", "--selector", "wavefront", "--output", wavefront_sel, NULL };
    check(test, proc(NULL, select_args, false, NULL, NULL) == 0, "select baselines");
    check(test, proc(NULL, wf_select_args, false, NULL, NULL) == 0, "select wavefront");
    snprintf(wavefront, sizeof(wavefront), "%s/wavefront", test->work);
    char *wf_plan_args[] = { bench, "plan", "--mode", "named", "--selection", wavefront_sel, "--workflow", workflow, "--directory", wavefront, NULL };
    check(test, proc(NULL, wf_plan_args, false, NULL, NULL) == 0, "plan wavefront");
    snprintf(path, sizeof(path), "%s/blocks.tsv", wavefront);
    check(test, same_text(path, "block-0\twavefront\n"), "wavefront group");
    check(test, dir_contains(wavefront, "./build/wf_bench"), "wavefront plan runs wf_bench");
    check(test, dir_contains(wavefront, "./build/wf_bench --corpora"), "wavefront plan runs the pinned corpora");
    test_wavefront_recipe(test, wavefront);

    snprintf(full, sizeof(full), "%s/full", test->work);
    char *full_args[] = { bench, "plan", "--mode", "full", "--selection", selection, "--workflow", workflow, "--directory", full, NULL };
    char *full_out = NULL;
    int full_status = proc(NULL, full_args, true, &full_out, NULL);
    char jq_full[TEST_PATH];
    snprintf(jq_full, sizeof(jq_full), "%s/full.json", test->work);
    check(test, full_status == 0 && full_out != NULL && write_file(jq_full, full_out, strlen(full_out)), "plan full");
    free(full_out);
    check(test, jq_check(".include | length == 6", jq_full), "full include count");
    size_t lines = count_lines(full); (void)lines;
    char blocks_path[TEST_PATH], plan_path[TEST_PATH];
    snprintf(blocks_path, sizeof(blocks_path), "%s/blocks.tsv", full);
    snprintf(plan_path, sizeof(plan_path), "%s/plan.tsv", full);
    check(test, count_lines(blocks_path) >= 6 && unique_second_fields(blocks_path) == (unsigned)count_lines(blocks_path), "full groups are distinct");
    check(test, unique_second_fields(plan_path) == (unsigned)count_lines(plan_path), "full plan names are distinct");
    check(test, file_contains(plan_path, "Benchmark-the-whole-link-against-GNU-ld-lld-mold-and-wild") && file_contains(plan_path, "Benchmark-the-executable-writer") && file_contains(plan_path, "Benchmark-the-floors"), "full plan names");
    DIR *listing = opendir(full);
    for (struct dirent *entry = listing != NULL ? readdir(listing) : NULL; entry != NULL; entry = readdir(listing))
    {
        size_t n = strlen(entry->d_name);
        if (n > 3 && strcmp(entry->d_name + n - 3, ".sh") == 0)
        {
            char sp[TEST_PATH];
            path_join(sp, sizeof(sp), full, entry->d_name);
            char *syntax[] = { "bash", "-n", sp, NULL };
            check(test, proc(NULL, syntax, false, NULL, NULL) == 0, "recipe script syntax");
        }
    }
    if (listing != NULL)
    {
        closedir(listing);
    }
    check(test, !dir_contains(full, "${{"), "full scripts hold no Actions expression");
    make_lanes(test);
    char hash_before[65];
    char *plan_full[] = { "sha256sum", plan_path, NULL };
    char *hash_out = NULL;
    check(test, proc(NULL, plan_full, true, &hash_out, NULL) == 0 && hash_out != NULL, "hash plan");
    if (hash_out != NULL)
    {
        memcpy(hash_before, hash_out, 64 < strlen(hash_out) ? 64 : strlen(hash_out));
        hash_before[64] = 0;
    }
    free(hash_out);
    char *overwrite_args[] = { bench, "plan", "--mode", "full", "--selection", selection, "--workflow", workflow, "--directory", full, NULL };
    check(test, proc(NULL, overwrite_args, false, NULL, NULL) != 0, "prepared plan is not overwritten");
    hash_out = NULL;
    check(test, proc(NULL, plan_full, true, &hash_out, NULL) == 0 && hash_out != NULL && memcmp(hash_before, hash_out, 64) == 0, "prepared plan keeps its bytes");
    free(hash_out);
    snprintf(output, sizeof(output), "%s/incomplete.json", test->work);
    char missing[TEST_PATH];
    snprintf(missing, sizeof(missing), "%s/missing", test->work);
    char *report_args[] = { bench, "report", "--mode", "compare", "--timing", missing, NULL };
    char *report_out = NULL;
    int report_status = proc(NULL, report_args, true, &report_out, NULL);
    check(test, report_status != 0 && report_out != NULL && write_file(output, report_out, strlen(report_out)), "missing timing fails");
    check(test, report_out != NULL && jq_check(".status == \"invalid_incomplete\" and (has(\"values\") | not)", output), "missing timing status");
    free(report_out);
    char wavefront_timing[TEST_PATH];
    char wavefront_output[TEST_PATH];
    snprintf(wavefront_timing, sizeof(wavefront_timing), "%s/wavefront-timing.txt", test->work);
    snprintf(wavefront_output, sizeof(wavefront_output), "%s/wavefront-report.json", test->work);
    const char *wavefront_text =
        "== Benchmark-Wavefront-throughput\n"
        "wavefront-corpus sqlite3\n"
        "first label=main wall_ns=11000000 faults=1\n"
        "sample round=1 slot=0 label=main prev=main state=self wall_ns=11000000 faults=1 rss_kb=1\n"
        "sample round=1 slot=1 label=head prev=head state=self wall_ns=9000000 faults=1 rss_kb=1\n"
        "sample round=1 slot=2 label=main-again prev=main-again state=self wall_ns=10000000 faults=1 rss_kb=1\n"
        "sample round=2 slot=0 label=main prev=main state=self wall_ns=12000000 faults=1 rss_kb=1\n"
        "sample round=2 slot=1 label=head prev=head state=self wall_ns=10000000 faults=1 rss_kb=1\n"
        "sample round=2 slot=2 label=main-again prev=main-again state=self wall_ns=11000000 faults=1 rss_kb=1\n"
        "pair | rounds=2 after warm-up round 0 | 2 runs of each arm in a row | no SMT sibling online\n";
    check(test, write_file(wavefront_timing, wavefront_text, strlen(wavefront_text)), "write wavefront timing");
    char *wf_report_args[] = { bench, "report", "--mode", "compare", "--timing", wavefront_timing, NULL };
    char *wavefront_out = NULL;
    int wavefront_status = proc(NULL, wf_report_args, true, &wavefront_out, NULL);
    check(test, wavefront_status == 0 && wavefront_out != NULL && write_file(wavefront_output, wavefront_out, strlen(wavefront_out)), "wavefront report");
    free(wavefront_out);
    check(test, jq_check(".status == \"complete\" and .metric == \"wavefront paired compile time\" and .values.head.samples == 2 and .delta_percent < 0 and (.cases | length) == 1", wavefront_output), "wavefront report fields");
}

static void update_request(Test *test, const char *path, const char *source)
{
    size_t length = 0;
    char *data = read_file(source, &length);
    check(test, data != NULL && write_file(path, data, length), "copy request");
    free(data);
    (void)test;
}

static bool reject(Test *test, const char *worker, const char *repo, const char *planner, const char *request, const char *selection, const char *block, const char *output)
{
    (void)test;
    setenv("BENCH_CONTROL", repo, 1);
    setenv("BENCH_PLANNER", planner, 1);
    char *args[] = { (char *)worker, "run", "--validate", (char *)request, (char *)selection, (char *)block, (char *)output, NULL };
    return proc(NULL, args, false, NULL, NULL) != 0;
}

static void test_worker(Test *test)
{
    char bench[TEST_PATH];
    char worker[TEST_PATH];
    char repo[TEST_PATH];
    snprintf(bench, sizeof(bench), "%s/bench-run", test->work);
    snprintf(worker, sizeof(worker), "%s/bench-run-worker", test->work);
    snprintf(repo, sizeof(repo), "%s/controller", test->work);
    char dir[TEST_PATH];
    snprintf(dir, sizeof(dir), "%s/src/buster/tools/ci", repo);
    make_dirs(dir);
    char wf[TEST_PATH];
    snprintf(wf, sizeof(wf), "%s/.github/workflows", repo);
    make_dirs(wf);
    snprintf(dir, sizeof(dir), "%s/src/buster/tools/dev", repo);
    make_dirs(dir);
    char path[TEST_PATH];
    path_join(path, sizeof(path), repo, "src/buster/tools/ci/bench-run.c");
    check(test, copy_file("src/buster/tools/ci/bench-run.c", path), "copy bench-run.c");
    path_join(path, sizeof(path), repo, "src/buster/tools/ci/bench-run-worker.c");
    check(test, copy_file("src/buster/tools/ci/bench-run-worker.c", path), "copy bench-run-worker.c");
    path_join(path, sizeof(path), repo, "src/buster/tools/ci/changes.c");
    check(test, copy_file("src/buster/tools/ci/changes.c", path), "copy changes.c");
    path_join(path, sizeof(path), repo, "src/buster/tools/ci/moves.h");
    check(test, copy_file("src/buster/tools/ci/moves.h", path), "copy moves.h");
    path_join(path, sizeof(path), repo, ".github/workflows/9700x.yml");
    check(test, copy_file(".github/workflows/9700x.yml", path), "copy workflow");
    path_join(path, sizeof(path), repo, "src/buster/tools/dev/profile.c");
    check(test, copy_file("src/buster/tools/dev/profile.c", path), "copy profile.c");
    path_join(path, sizeof(path), repo, "src/buster/tools/dev/profile_order.h");
    check(test, copy_file("src/buster/tools/dev/profile_order.h", path), "copy profile_order.h");
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
    char *init_args[] = { "git", "-C", repo, "-c", "init.templateDir=", "init", "-q", NULL };
    check(test, proc(NULL, init_args, false, NULL, NULL) == 0, "git init");
    char *add_args[] = { "git", "-C", repo, "add", ".", NULL };
    check(test, proc(NULL, add_args, false, NULL, NULL) == 0, "git add");
    char *commit_args[] = { "git", "-C", repo, "-c", "core.hooksPath=/dev/null", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "fixture", NULL };
    check(test, proc(NULL, commit_args, false, NULL, NULL) == 0, "git commit");
    char *sha = NULL;
    char *tree = NULL;
    char *recipe_out = NULL;
    check(test, proc(NULL, (char *[]) { "git", "-C", repo, "rev-parse", "HEAD", NULL }, true, &sha, NULL) == 0 && sha != NULL, "rev-parse HEAD");
    check(test, proc(NULL, (char *[]) { "git", "-C", repo, "rev-parse", "HEAD^{tree}", NULL }, true, &tree, NULL) == 0 && tree != NULL, "rev-parse tree");
    char *ls_args[] = { "git", "-C", repo, "ls-tree", "-rz", NULL, "--", ".github/workflows/9700x.yml", "src/buster/tools/ci", "src/buster/tools/dev/performance", "src/buster/tools/dev/profile.c", "src/buster/tools/dev/profile_order.h", NULL };
    char *head_no_nl = strdup(sha);
    if (head_no_nl != NULL && strlen(head_no_nl) > 0)
    {
        head_no_nl[strcspn(head_no_nl, "\n")] = 0;
    }
    ls_args[5] = head_no_nl;
    char *raw = NULL;
    size_t raw_length = 0;
    check(test, proc(NULL, ls_args, true, &raw, &raw_length) == 0 && raw != NULL, "ls-tree recipe");
    char *recipe_src = NULL;
    if (raw != NULL)
    {
        char temp[TEST_PATH];
        snprintf(temp, sizeof(temp), "%s/recipe.raw", test->work);
        write_file(temp, raw, raw_length);
        char *hash_out = NULL;
        check(test, proc(NULL, (char *[]) { "sha256sum", temp, NULL }, true, &hash_out, NULL) == 0 && hash_out != NULL, "recipe hash");
        recipe_out = hash_out;
        recipe_src = recipe_out;
    }
    char recipe[65] = { 0 };
    if (recipe_src != NULL)
    {
        memcpy(recipe, recipe_src, 64);
    }
    char selection[TEST_PATH];
    snprintf(selection, sizeof(selection), "%s/selection", test->work);
    char selection_hash_out[65] = { 0 };
    char *sel_out = NULL;
    check(test, proc(NULL, (char *[]) { "sha256sum", selection, NULL }, true, &sel_out, NULL) == 0 && sel_out != NULL, "selection hash");
    if (sel_out != NULL)
    {
        memcpy(selection_hash_out, sel_out, 64);
    }
    char request[TEST_PATH];
    snprintf(request, sizeof(request), "%s/request", test->work);
    char tree_trim[65] = { 0 };
    char sha_trim[65] = { 0 };
    memcpy(sha_trim, sha, 40);
    memcpy(tree_trim, tree, 40);
    char request_text[4096];
    char key[65];
    memset(key, '0', 64);
    key[64] = 0;
    key[63] = '1';
    snprintf(request_text, sizeof(request_text), "pr\t1432\nhead\t%.40s\nhead_tree\t%.40s\nbase\t%.40s\nbase_tree\t%.40s\ncontroller\t%.40s\nkey\t%s\nrecipe\t%.64s\nselection\t%.64s\nmode\tnamed\n", sha_trim, tree_trim, sha_trim, tree_trim, sha_trim, key, recipe, selection_hash_out);
    check(test, write_file(request, request_text, strlen(request_text)), "write request");
    char output[TEST_PATH];
    snprintf(output, sizeof(output), "%s/validated", test->work);
    setenv("BENCH_CONTROL", repo, 1);
    setenv("BENCH_PLANNER", bench, 1);
    char runner[TEST_PATH];
    snprintf(runner, sizeof(runner), "%s/runner", test->work);
    make_dirs(runner);
    setenv("RUNNER_TEMP", runner, 1);
    char *args[] = { worker, "run", "--validate", request, selection, "block-0", output, NULL };
    check(test, proc(NULL, args, false, NULL, NULL) == 0, "validated worker request");
    char groups[TEST_PATH];
    path_join(groups, sizeof(groups), output, "groups.txt");
    check(test, same_text(groups, "import\n"), "worker groups import");
    char duplicate[TEST_PATH];
    snprintf(duplicate, sizeof(duplicate), "%s/duplicate", test->work);
    update_request(test, duplicate, request);
    FILE *dup = fopen(duplicate, "a");
    if (dup != NULL)
    {
        fprintf(dup, "head\t%s\n", sha_trim);
        fclose(dup);
    }
    char rejected[TEST_PATH];
    snprintf(rejected, sizeof(rejected), "%s/rejected", test->work);
    check(test, reject(test, worker, repo, bench, duplicate, selection, "block-0", rejected), "duplicate field is refused");
    char moved[TEST_PATH];
    snprintf(moved, sizeof(moved), "%s/moved", test->work);
    char moved_text[4096];
    snprintf(moved_text, sizeof(moved_text), "pr\t1432\nhead\t%.40s\nhead_tree\t%.40s\nbase\t%.40s\nbase_tree\t%.40s\ncontroller\t0000000000000000000000000000000000000001\nkey\t%s\nrecipe\t%.64s\nselection\t%.64s\nmode\tnamed\n", sha_trim, tree_trim, sha_trim, tree_trim, key, recipe, selection_hash_out);
    check(test, write_file(moved, moved_text, strlen(moved_text)) && reject(test, worker, repo, bench, moved, selection, "block-0", rejected), "moved controller is refused");
    char unknown[TEST_PATH];
    snprintf(unknown, sizeof(unknown), "%s/unknown", test->work);
    char unknown_text[4096];
    snprintf(unknown_text, sizeof(unknown_text), "pr\t1432\nhead\t%.40s\nhead_tree\t%.40s\nbase\t%.40s\nbase_tree\t%.40s\ncontroller\t%.40s\nkey\t%s\nrecipe\t%.64s\nselection\t%.64s\nmode\tunknown\n", sha_trim, tree_trim, sha_trim, tree_trim, sha_trim, key, recipe, selection_hash_out);
    check(test, write_file(unknown, unknown_text, strlen(unknown_text)) && reject(test, worker, repo, bench, unknown, selection, "block-0", rejected), "unknown mode is refused");
    char tampered[TEST_PATH];
    snprintf(tampered, sizeof(tampered), "%s/tampered", test->work);
    check(test, write_file(tampered, "measure=,lanes,\nbaselines=false\n", strlen("measure=,lanes,\nbaselines=false\n")) && reject(test, worker, repo, bench, request, tampered, "block-0", rejected), "tampered selection is refused");
    check(test, reject(test, worker, repo, bench, request, selection, "block-8", rejected), "block-8 is refused");
    char repo_worker[TEST_PATH];
    path_join(repo_worker, sizeof(repo_worker), repo, "src/buster/tools/ci/bench-run-worker.c");
    FILE *append = fopen(repo_worker, "a");
    if (append != NULL)
    {
        fputs("\n# changed without a controller revision\n", append);
        fclose(append);
    }
    check(test, reject(test, worker, repo, bench, request, selection, "block-0", rejected), "dirty controller is refused");
    free(head_no_nl);
    free(raw);
    free(sel_out);
    free(recipe_out);
    free(sha);
    free(tree);
}

int main(int argc, char **argv)
{
    Test test = { 0 };
    bool update = argc == 2 && strcmp(argv[1], "--update") == 0;
    (void)update;
    if (argc > 1 && !update)
    {
        fputs("usage: bench-run-test\n", stderr);
        return 2;
    }
    if (getcwd(test.root, sizeof(test.root)) == NULL || mkdtemp(strcpy(test.work, "/tmp/bench-run-test.XXXXXX")) == NULL)
    {
        fputs("src/tests/tools/ci/bench-run.c: could not create work directory\n", stderr);
        return 1;
    }
    const char *compiler = getenv("CC");
    if (compiler == NULL || compiler[0] == 0)
    {
        compiler = "clang";
    }
    char bench[TEST_PATH];
    char worker[TEST_PATH];
    snprintf(bench, sizeof(bench), "%s/bench-run", test.work);
    snprintf(worker, sizeof(worker), "%s/bench-run-worker", test.work);
    if (compile_tool(&test, compiler, "src/buster/tools/ci/bench-run.c", bench, true, false) != 0 ||
        compile_tool(&test, compiler, "src/buster/tools/ci/bench-run-worker.c", worker, false, false) != 0)
    {
        remove_tree(test.work);
        return 1;
    }
    test_plan(&test);
    test_worker(&test);
    if (test.failures != 0)
    {
        fprintf(stderr, "src/tests/tools/ci/bench-run.c: %u failures\n", test.failures);
    }
    else
    {
        printf("src/tests/tools/ci/bench-run.c: recipe extraction, reader and worker receipt fixtures passed\n");
    }
    remove_tree(test.work);
    return test.failures != 0 ? 1 : 0;
}
