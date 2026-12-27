// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bounded regression fixture for src/buster/tools/ci/style.c and src/buster/tools/ci/single_return.c: a terminal (PTY)
// stdin and empty input fail promptly with the piped command, a valid NUL-delimited path list still checks, and `style
// self-test` ignores stdin entirely.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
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

#define SOURCE_CHECKS_TIMEOUT_MS 5000

static unsigned source_checks_count;
static unsigned source_checks_failures;
static char source_checks_work[PATH_MAX];
static char source_checks_out[PATH_MAX];
static char source_checks_err[PATH_MAX];

typedef enum InputKind
{
    INPUT_NULL,
    INPUT_PIPE,
    INPUT_PTY,
} InputKind;

typedef struct Output Output;
struct Output
{
    char* bytes;
    size_t length;
};

typedef struct Run Run;
struct Run
{
    int status;
    bool timed_out;
    bool signaled;
    Output out;
    Output err;
};

static void check(bool condition, const char* what)
{
    source_checks_count += 1;
    if (!condition)
    {
        source_checks_failures += 1;
        fprintf(stderr, "source-checks fixture: FAIL: %s\n", what);
    }
}

static uint64_t now_ms(void)
{
    struct timespec now = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static bool write_file(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (ok)
    {
        ok = fputs(text, file) >= 0;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static char* read_text(const char* path)
{
    char* bytes = 0;
    FILE* file = fopen(path, "rb");
    if (file)
    {
        size_t capacity = 4096;
        size_t length = 0;
        bytes = malloc(capacity + 1);
        bool ok = bytes != 0;
        while (ok)
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(bytes, capacity + 1);
                ok = grown != 0;
                if (ok)
                {
                    bytes = grown;
                }
            }
            if (ok)
            {
                size_t got = fread(bytes + length, 1, capacity - length, file);
                length += got;
                if (got == 0)
                {
                    ok = !ferror(file);
                    break;
                }
            }
        }
        fclose(file);
        if (ok)
        {
            bytes[length] = 0;
        }
        else
        {
            free(bytes);
            bytes = 0;
        }
    }
    return bytes;
}

static int wait_bounded(pid_t child, int timeout_ms, bool* timed_out, bool* signaled)
{
    int status = 0;
    int code = -1;
    bool reaped = false;
    bool done = false;
    *timed_out = false;
    *signaled = false;
    uint64_t deadline = now_ms() + (uint64_t)timeout_ms;
    while (!done)
    {
        pid_t got = waitpid(child, &status, WNOHANG);
        if (got == child)
        {
            reaped = true;
            done = true;
        }
        else if (got < 0)
        {
            done = true;
        }
        else if (now_ms() >= deadline)
        {
            kill(child, SIGKILL);
            if (waitpid(child, &status, 0) == child)
            {
                reaped = true;
            }
            *timed_out = true;
            done = true;
        }
        else
        {
            struct timespec pause = { .tv_sec = 0, .tv_nsec = 5000000 };
            nanosleep(&pause, 0);
        }
    }
    if (reaped)
    {
        *signaled = WIFSIGNALED(status);
        code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    return code;
}

static Run run_process(char* const* arguments, const char* cwd, InputKind kind, const char* input, size_t input_length)
{
    Run result = { .status = -1 };
    int out_fd = open(source_checks_out, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    int err_fd = open(source_checks_err, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    int input_fd = -1;
    int master_fd = -1;
    int pipe_fds[2] = { -1, -1 };
    bool prepared = out_fd >= 0 && err_fd >= 0;
    if (prepared)
    {
        if (kind == INPUT_NULL)
        {
            input_fd = open("/dev/null", O_RDONLY);
            prepared = input_fd >= 0;
        }
        else if (kind == INPUT_PIPE)
        {
            prepared = pipe(pipe_fds) == 0;
        }
        else
        {
            master_fd = posix_openpt(O_RDWR | O_NOCTTY);
            prepared = master_fd >= 0 && grantpt(master_fd) == 0 && unlockpt(master_fd) == 0;
            const char* slave_name = prepared ? ptsname(master_fd) : 0;
            prepared = prepared && slave_name != 0;
            if (prepared)
            {
                input_fd = open(slave_name, O_RDWR | O_NOCTTY);
                prepared = input_fd >= 0;
            }
        }
    }
    if (prepared)
    {
        pid_t child = fork();
        if (child == 0)
        {
            int child_in = kind == INPUT_PIPE ? pipe_fds[0] : input_fd;
            if (cwd && chdir(cwd) != 0)
            {
                _exit(126);
            }
            if (dup2(child_in, STDIN_FILENO) < 0 || dup2(out_fd, STDOUT_FILENO) < 0 || dup2(err_fd, STDERR_FILENO) < 0)
            {
                _exit(126);
            }
            int opened[] = { child_in, pipe_fds[1], out_fd, err_fd, master_fd };
            for (size_t k = 0; k < sizeof(opened) / sizeof(opened[0]); k += 1)
            {
                if (opened[k] > 2)
                {
                    close(opened[k]);
                }
            }
            execv(arguments[0], arguments);
            _exit(127);
        }
        if (child > 0)
        {
            close(out_fd);
            close(err_fd);
            if (kind == INPUT_PIPE)
            {
                close(pipe_fds[0]);
                size_t written = 0;
                while (written < input_length)
                {
                    ssize_t got = write(pipe_fds[1], input + written, input_length - written);
                    if (got < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    if (got <= 0)
                    {
                        break;
                    }
                    written += (size_t)got;
                }
                close(pipe_fds[1]);
            }
            else
            {
                close(input_fd);
            }
            result.status = wait_bounded(child, SOURCE_CHECKS_TIMEOUT_MS, &result.timed_out, &result.signaled);
            if (master_fd >= 0)
            {
                close(master_fd);
            }
        }
        else
        {
            if (master_fd >= 0)
            {
                close(master_fd);
            }
            if (input_fd >= 0)
            {
                close(input_fd);
            }
            if (pipe_fds[0] >= 0)
            {
                close(pipe_fds[0]);
            }
            if (pipe_fds[1] >= 0)
            {
                close(pipe_fds[1]);
            }
        }
    }
    else
    {
        if (out_fd >= 0)
        {
            close(out_fd);
        }
        if (err_fd >= 0)
        {
            close(err_fd);
        }
        if (input_fd >= 0)
        {
            close(input_fd);
        }
        if (master_fd >= 0)
        {
            close(master_fd);
        }
        if (pipe_fds[0] >= 0)
        {
            close(pipe_fds[0]);
        }
        if (pipe_fds[1] >= 0)
        {
            close(pipe_fds[1]);
        }
    }
    result.out.bytes = read_text(source_checks_out);
    result.err.bytes = read_text(source_checks_err);
    if (!result.out.bytes)
    {
        result.out.bytes = calloc(1, 1);
    }
    if (!result.err.bytes)
    {
        result.err.bytes = calloc(1, 1);
    }
    result.out.length = result.out.bytes ? strlen(result.out.bytes) : 0;
    result.err.length = result.err.bytes ? strlen(result.err.bytes) : 0;
    return result;
}

static void free_run(Run* run)
{
    free(run->out.bytes);
    free(run->err.bytes);
    run->out.bytes = 0;
    run->err.bytes = 0;
}

static void check_output(const char* text, const char* needle, const char* what)
{
    bool found = text && strstr(text, needle) != 0;
    check(found, what);
    if (!found)
    {
        fprintf(stderr, "  expected `%s` in output, got: %s\n", needle, text ? text : "(null)");
    }
}

static void expect_terminal_refusal(char* const* arguments, const char* cwd, const char* command, const char* label)
{
    Run result = run_process(arguments, cwd, INPUT_PTY, 0, 0);
    char message[256];
    snprintf(message, sizeof(message), "%s: terminal stdin returns promptly", label);
    check(!result.timed_out, message);
    snprintf(message, sizeof(message), "%s: terminal stdin fails with status 2", label);
    check(result.status == 2, message);
    snprintf(message, sizeof(message), "%s: terminal stdin names the piped command", label);
    check_output(result.err.bytes, command, message);
    free_run(&result);
}

static void expect_empty_refusal(char* const* arguments, const char* cwd, InputKind kind, const char* command, const char* label)
{
    Run result = run_process(arguments, cwd, kind, 0, 0);
    char message[256];
    snprintf(message, sizeof(message), "%s: empty input fails with status 2", label);
    check(result.status == 2 && !result.timed_out, message);
    snprintf(message, sizeof(message), "%s: empty input is named clearly", label);
    check_output(result.err.bytes, "standard input is empty", message);
    snprintf(message, sizeof(message), "%s: empty input names the piped command", label);
    check_output(result.err.bytes, command, message);
    free_run(&result);
}

int main(int argc, char** argv)
{
    int result = 1;
    if (argc != 3)
    {
        fprintf(stderr, "usage: source-checks STYLE SINGLE_RETURN\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    char style_path[PATH_MAX];
    char single_path[PATH_MAX];
    char repo_cwd[PATH_MAX];
    bool paths_ok = realpath(argv[1], style_path) != 0 && realpath(argv[2], single_path) != 0;
    bool cwd_ok = getcwd(repo_cwd, sizeof(repo_cwd)) != 0;
    char work_template[] = "/tmp/source-checks.XXXXXX";
    char* created = paths_ok ? mkdtemp(work_template) : 0;
    if (!created || !cwd_ok)
    {
        fprintf(stderr, "source-checks fixture: can't prepare its temporary directory or working directory\n");
        return 1;
    }
    snprintf(source_checks_work, sizeof(source_checks_work), "%s", created);
    snprintf(source_checks_out, sizeof(source_checks_out), "%s/out.txt", source_checks_work);
    snprintf(source_checks_err, sizeof(source_checks_err), "%s/err.txt", source_checks_work);
    char src_dir[PATH_MAX];
    char bad_c[PATH_MAX];
    char good_c[PATH_MAX];
    char one_c[PATH_MAX];
    char allowed_path[PATH_MAX];
    snprintf(src_dir, sizeof(src_dir), "%s/src", source_checks_work);
    snprintf(bad_c, sizeof(bad_c), "%s/src/bad.c", source_checks_work);
    snprintf(good_c, sizeof(good_c), "%s/src/good.c", source_checks_work);
    snprintf(one_c, sizeof(one_c), "%s/src/one.c", source_checks_work);
    snprintf(allowed_path, sizeof(allowed_path), "%s/allowed.txt", source_checks_work);
    bool fixtures_ok = mkdir(src_dir, 0700) == 0 && write_file(bad_c, "static int a;\n\tstatic int b;\n") &&
        write_file(good_c, "static int ok(void)\n{\n    return 1;\n}\n") &&
        write_file(one_c, "int one(int a)\n{\n    return a;\n}\n") && write_file(allowed_path, "tabs src/bad.c 1\n");
    check(fixtures_ok, "fixture files are written");

    char* style_check[] = { style_path, "check", "src/buster/tools/ci/style-allowed.txt", 0 };
    char* style_list[] = { style_path, "list", 0 };
    char* style_show[] = { style_path, "show", 0 };
    char* style_lines[] = { style_path, "lines", "src/bad.c", 0 };
    char* style_self_test[] = { style_path, "self-test", 0 };
    char* single_check[] = { single_path, "check", 0 };
    char* single_list[] = { single_path, "list", 0 };
    const char* style_check_command = "git ls-files -z | style check src/buster/tools/ci/style-allowed.txt";
    const char* single_command = "git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | single_return check";

    expect_terminal_refusal(style_check, repo_cwd, style_check_command, "style check");
    expect_terminal_refusal(style_list, repo_cwd, "git ls-files -z | style list", "style list");
    expect_terminal_refusal(style_show, repo_cwd, "git ls-files -z | style show", "style show");
    expect_terminal_refusal(style_lines, repo_cwd, "git ls-files -z | style lines src/bad.c", "style lines");
    char* style_spaced[] = { style_path, "lines", "src/my file.c", 0 };
    expect_terminal_refusal(style_spaced, repo_cwd, "git ls-files -z | style lines 'src/my file.c'", "style lines with a spaced path");
    char* style_quoted[] = { style_path, "check", "a'b.txt", 0 };
    expect_terminal_refusal(style_quoted, repo_cwd, "git ls-files -z | style check 'a'\\''b.txt'", "style check with a quoted path");
    expect_terminal_refusal(single_check, repo_cwd, single_command, "single_return check");
    expect_terminal_refusal(single_list, repo_cwd, "git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | single_return list", "single_return list");

    expect_empty_refusal(style_check, repo_cwd, INPUT_NULL, style_check_command, "style check with /dev/null");
    expect_empty_refusal(style_check, repo_cwd, INPUT_PIPE, style_check_command, "style check with an empty pipe");
    expect_empty_refusal(style_list, repo_cwd, INPUT_PIPE, "git ls-files -z | style list", "style list with an empty pipe");
    expect_empty_refusal(single_check, repo_cwd, INPUT_NULL, single_command, "single_return check with /dev/null");
    expect_empty_refusal(single_list, repo_cwd, INPUT_PIPE, "git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | single_return list", "single_return list with an empty pipe");

    Run self_pty = run_process(style_self_test, repo_cwd, INPUT_PTY, 0, 0);
    check(!self_pty.timed_out && self_pty.status == 0, "style self-test passes with terminal stdin");
    check_output(self_pty.out.bytes, "style self-test:", "style self-test reports samples with terminal stdin");
    free_run(&self_pty);
    Run self_empty = run_process(style_self_test, repo_cwd, INPUT_NULL, 0, 0);
    check(!self_empty.timed_out && self_empty.status == 0, "style self-test passes with empty stdin");
    free_run(&self_empty);

    const char valid_paths[] = "src/bad.c\0src/good.c";
    char* fixture_check[] = { style_path, "check", "allowed.txt", 0 };
    Run valid_check = run_process(fixture_check, source_checks_work, INPUT_PIPE, valid_paths, sizeof(valid_paths));
    check(!valid_check.timed_out && valid_check.status == 0, "valid piped input still passes style check");
    check_output(valid_check.out.bytes, "style: 0 failures, 0 entries the allowlist could lower", "valid piped input keeps style check results");
    free_run(&valid_check);
    char* fixture_show[] = { style_path, "show", 0 };
    Run valid_show = run_process(fixture_show, source_checks_work, INPUT_PIPE, valid_paths, sizeof(valid_paths));
    check(!valid_show.timed_out && valid_show.status == 0, "valid piped input still runs style show");
    check_output(valid_show.out.bytes, "src/bad.c:2: tabs:", "style show reports the same break");
    free_run(&valid_show);
    char* fixture_list[] = { style_path, "list", 0 };
    Run valid_list = run_process(fixture_list, source_checks_work, INPUT_PIPE, valid_paths, sizeof(valid_paths));
    check(!valid_list.timed_out && valid_list.status == 0, "valid piped input still runs style list");
    check_output(valid_list.out.bytes, "tabs src/bad.c 1", "style list reports the same count");
    free_run(&valid_list);
    const char single_paths[] = "src/one.c";
    Run valid_single = run_process(single_check, source_checks_work, INPUT_PIPE, single_paths, sizeof(single_paths));
    check(!valid_single.timed_out && valid_single.status == 0, "valid piped input still passes single_return check");
    check_output(valid_single.out.bytes, "single_return: 0 functions break the rule", "single_return keeps its result");
    free_run(&valid_single);

    unlink(bad_c);
    unlink(good_c);
    unlink(one_c);
    unlink(allowed_path);
    unlink(source_checks_out);
    unlink(source_checks_err);
    rmdir(src_dir);
    rmdir(source_checks_work);
    if (source_checks_failures == 0)
    {
        printf("source-checks fixture: %u checks passed\n", source_checks_count);
        result = 0;
    }
    else
    {
        fprintf(stderr, "source-checks fixture: %u failures\n", source_checks_failures);
    }
    return result;
}
