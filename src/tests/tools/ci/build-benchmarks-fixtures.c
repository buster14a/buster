// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Disposable repositories and stand-in toolchains; no compiler build, network or benchmark machine is needed.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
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

static char root[4096];
static char temporary[4096];
static char repo[4096];
static char probe_path[4096];
static char budget_path[4096];
static char helper_path[4096];

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_fixture(void)
{
    if (temporary[0] != 0)
    {
        (void)nftw(temporary, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("build-benchmarks fixtures: ", stderr);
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
        fail_fixture("formatted path or command too long");
    }
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int run_argv(char** arguments, const char* cwd)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(127);
        }
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = status_value(status);
        }
    }
    return result;
}

static char* cap_bash(const char* command)
{
    char* arguments[] = { "bash", "-c", (char*)command, NULL };
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        fail_fixture("pipe failed");
    }
    pid_t child = fork();
    if (child == 0)
    {
        close(descriptors[0]);
        dup2(descriptors[1], STDOUT_FILENO);
        close(descriptors[1]);
        execvp(arguments[0], arguments);
        _exit(127);
    }
    close(descriptors[1]);
    size_t capacity = 4096;
    size_t length = 0;
    char* data = malloc(capacity);
    bool ok = data != NULL;
    while (ok)
    {
        if (length + 1 >= capacity)
        {
            capacity *= 2;
            char* grown = realloc(data, capacity);
            ok = grown != NULL;
            data = grown != NULL ? grown : data;
        }
        if (ok)
        {
            ssize_t got = read(descriptors[0], data + length, capacity - length - 1);
            if (got > 0)
            {
                length += (size_t)got;
            }
            else if (got == 0)
            {
                break;
            }
            else if (errno != EINTR)
            {
                ok = false;
            }
        }
    }
    close(descriptors[0]);
    if (child > 0)
    {
        int status = 0;
        (void)waitpid(child, &status, 0);
    }
    if (!ok)
    {
        fail_fixture("cannot capture command");
    }
    while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
    {
        length -= 1;
    }
    data[length] = 0;
    return data;
}

static void must_bash(const char* command, const char* message)
{
    char* arguments[] = { "bash", "-c", (char*)command, NULL };
    int status = run_argv(arguments, NULL);
    if (status != 0)
    {
        fail_fixture("%s (status %d)\ncommand: %s", message, status, command);
    }
}

static void export_env(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail_fixture("cannot set %s", name);
    }
}

static void write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0)
    {
        fail_fixture("cannot write %s", path);
    }
}

static char* read_text(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        fseek(file, 0, SEEK_END);
        long size = ftell(file);
        rewind(file);
        if (size >= 0)
        {
            data = malloc((size_t)size + 1);
            if (data != NULL)
            {
                size_t got = fread(data, 1, (size_t)size, file);
                data[got] = 0;
            }
        }
        fclose(file);
    }
    return data;
}

static bool exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static bool nonempty(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static void check_record(const char* label, const char* path)
{
    FILE* file = fopen(path, "r");
    long pid = 0;
    if (file == NULL || fscanf(file, "%ld", &pid) != 1)
    {
        if (file != NULL)
        {
            fclose(file);
        }
        fail_fixture("unreadable probe record %s", path);
    }
    fclose(file);
    errno = 0;
    if (pid > 0 && kill((pid_t)pid, 0) == 0)
    {
        fail_fixture("%s %ld (%s)", label, pid, path);
    }
}

static void check_reaped(const char* label, const char* path)
{
    struct stat info;
    if (stat(path, &info) != 0)
    {
        fail_fixture("cannot stat probe path %s", path);
    }
    if (!S_ISDIR(info.st_mode))
    {
        check_record(label, path);
    }
    else
    {
        DIR* handle = opendir(path);
        if (handle == NULL)
        {
            fail_fixture("cannot open probe directory %s", path);
        }
        for (struct dirent* entry = readdir(handle); entry != NULL; entry = readdir(handle))
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char record[4096];
                format_text(record, sizeof(record), "%s/%s", path, entry->d_name);
                check_record(label, record);
            }
        }
        closedir(handle);
    }
}

static void one_worktree(const char* directory)
{
    char command[8192];
    format_text(command, sizeof(command), "git -C \"%s\" worktree list --porcelain | grep -c '^worktree '", directory);
    char* count = cap_bash(command);
    bool ok = strcmp(count, "1") == 0;
    free(count);
    if (!ok)
    {
        must_bash("git -C \"$repo\" worktree list >&2", "one worktree");
        fail_fixture("worktrees left registered in %s", directory);
    }
}

static pid_t start_background(char** arguments)
{
    pid_t child = fork();
    if (child == 0)
    {
        execvp(arguments[0], arguments);
        _exit(127);
    }
    return child;
}

static int wait_child(pid_t child)
{
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &status, 0);
    }
    while (waited < 0 && errno == EINTR);
    return waited == child ? status_value(status) : 1;
}

static void wait_nonempty(const char* path)
{
    for (int attempt = 0; attempt < 500; attempt += 1)
    {
        if (nonempty(path))
        {
            return;
        }
        usleep(10000);
    }
    fail_fixture("timed out waiting for %s", path);
}

static char* env_line(const char* path, const char* prefix)
{
    char command[8192];
    format_text(command, sizeof(command), "sed -n 's/^%s//p' \"%s\"", prefix, path);
    return cap_bash(command);
}

static void reset_case(const char* name)
{
    char log[4096];
    format_text(log, sizeof(log), "%s/%s", temporary, name);
    if (mkdir(log, 0777) != 0)
    {
        fail_fixture("cannot create case log %s", log);
    }
    export_env("FIXTURE_LOG", log);
    const char* environment = getenv("GITHUB_ENV");
    const char* outputs = getenv("GITHUB_OUTPUT");
    if (environment == NULL || outputs == NULL)
    {
        fail_fixture("missing environment files");
    }
    write_text(environment, "");
    write_text(outputs, "");
    unsetenv("FIXTURE_FAIL");
    unsetenv("FIXTURE_HOLD");
}

static void write_fake_build(void)
{
    char script[4096];
    format_text(script, sizeof(script), "%s/build.sh", repo);
    write_text(script,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "if [ \"${1:-}\" = print-output ]; then printf '%s/build/cmake/fixture/Release/compiler\\n' \"$PWD\"; exit 0; fi\n"
        "if [ \"${1:-}\" = print-host-flags ]; then printf '%s\\0' -march=x86-64-v4 -mtune=znver5; exit 0; fi\n"
        "side=head\n"
        "if [ -f .git ]; then side=base; fi\n"
        "printf '%s %s\\n' \"$side\" \"$*\" >> \"$FIXTURE_LOG/calls\"\n"
        "outcome=0\n"
        "if [ \"${FIXTURE_FAIL:-}\" = \"$side\" ]; then outcome=7; fi\n"
        "if [ \"${FIXTURE_HOLD:-}\" = true ]; then outcome=hold; fi\n"
        "\"$FIXTURE_PROBE\" --probe \"$FIXTURE_LOG\" \"$side\" - \"$outcome\"\n"
        "test \"$1\" = --config && test \"$2\" = Release && test \"$3\" = --jobs && test \"$4\" = \"$BUSTER_BUILD_JOBS\"\n"
        "test \"$#\" -eq 4\n"
        "mkdir -p build/cmake/fixture/Release\n"
        "printf '#!/bin/sh\\nexit 0\\n' > build/cmake/fixture/Release/compiler\n"
        "chmod +x build/cmake/fixture/Release/compiler\n"
        "printf '#!/bin/sh\\nexit 0\\n' > build/cmake/fixture/Release/buster-ld\n"
        "chmod +x build/cmake/fixture/Release/buster-ld\n"
        "ln -f build/cmake/fixture/Release/compiler build/compiler\n"
        "ln -f build/cmake/fixture/Release/buster-ld build/buster-ld\n");
    must_bash("chmod +x \"$repo/build.sh\"", "fake build executable");
}

static int copy_worker_into_repo(void)
{
    char source[4096];
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/build-benchmarks.c", root);
    char path[4096];
    format_text(path, sizeof(path), "%s/src/buster/tools/ci/build-benchmarks", repo);
    char command[16384];
    format_text(command, sizeof(command),
        "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"%s\" -o \"%s\"", source, path);
    return run_argv((char*[]) { "bash", "-c", command, NULL }, NULL);
}

// Builds HEAD and BASE, where it isn't empty, with a clang that only records its arguments in FIXTURE_LOG/clang: the
// side before them, the output's directory left out. Returns the preparation's status.
static int prepare_with_recorded_clang(const char* name, const char* base)
{
    reset_case(name);
    export_env("GITHUB_EVENT_NAME", "pull_request");
    export_env("AB_BASE_SHA", base);
    char* arguments[] = { "bash", "-c", "PATH=\"$temporary/bin:$PATH\" \"$helper\" > \"$FIXTURE_LOG/output\" 2>&1", NULL };
    return run_argv(arguments, NULL);
}

static void clean_recorded_builds(void)
{
    char* directory = env_line(getenv("GITHUB_ENV"), "BUSTER_BENCHMARK_BUILDS=");
    char* arguments[] = { helper_path, "cleanup", directory, NULL };
    if (run_argv(arguments, NULL) != 0)
    {
        fail_fixture("recorded builds' cleanup failed");
    }
    free(directory);
}

static char* commit_driver_flags(void)
{
    must_bash("git -C \"$repo\" add build.sh src && git -C \"$repo\" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm flags", "driver flags commit");
    return cap_bash("git -C \"$repo\" rev-parse HEAD");
}

static void expect_recorded(const char* line)
{
    char command[8192];
    format_text(command, sizeof(command), "test \"$(grep -cxF -- '%s' \"$FIXTURE_LOG/clang\")\" = 1 || { cat \"$FIXTURE_LOG/clang\" >&2; false; }", line);
    must_bash(command, "a tree's drivers are built with its own flags");
}

// Each tree's drivers are built with that tree's drivers.flags and its build.sh's host flags (#5964). BEFORE is from before
// #6269's move, so its files are elsewhere, and it has no drivers.flags: it gets the fixed copy, and the log and the summary
// say so.
static void driver_flags_cases(const char* before)
{
    must_bash("mkdir \"$temporary/bin\"", "recording clang's directory");
    char path[4096];
    format_text(path, sizeof(path), "%s/bin/clang", temporary);
    write_text(path,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "line=head\n"
        "if [ -f .git ]; then line=base; fi\n"
        "previous=\n"
        "for word in \"$@\"; do\n"
        "    if [ \"$previous\" = -o ]; then printf '#!/bin/sh\\n' > \"$word\"; chmod +x \"$word\"; word=${word##*/}; fi\n"
        "    line+=\" $word\"\n"
        "    previous=$word\n"
        "done\n"
        "printf '%s\\n' \"$line\" >> \"$FIXTURE_LOG/clang\"\n");
    must_bash("chmod +x \"$temporary/bin/clang\"", "recording clang");
    char summary[4096];
    format_text(summary, sizeof(summary), "%s/summary", temporary);
    export_env("GITHUB_STEP_SUMMARY", summary);
    write_text(summary, "");
    char list[4096];
    format_text(list, sizeof(list), "%s/src/buster/app/drivers.flags", repo);
    write_text(list,
        "# base\n"
        "buster-wf compile -O1 -DBASE_WF\n"
        "buster-wf link -no-pie -lm\n"
        "buster-cc compile -O1 -mllvm -base\n"
        "buster-cc link -static -Wl,-e,base\n");
    char* base = commit_driver_flags();
    write_text(list,
        "# head\n"
        "buster-wf compile -O3 -DHEAD_WF\n"
        "buster-wf link -no-pie -lm\n"
        "buster-cc compile -O3 -mllvm -head -mllvm -more\n"
        "buster-cc link -static -Wl,-e,head\n");
    must_bash("sed -i 's/-mtune=znver5/-mtune=znver6/' \"$repo/build.sh\"", "head's host flags");
    char* head = commit_driver_flags();
    if (prepare_with_recorded_clang("driver-flags", base) != 0)
    {
        fail_fixture("driver flags prepare failed");
    }
    expect_recorded("base -march=x86-64-v4 -mtune=znver5 -O1 -DBASE_WF -static -Wno-unused-command-line-argument -Isrc src/tests/compiler/driver.c -o buster-wf -no-pie -lm");
    expect_recorded("base -march=x86-64-v4 -mtune=znver5 -O1 -mllvm -base -Isrc src/buster/app/cc.c -o buster-cc -static -Wl,-e,base");
    expect_recorded("head -march=x86-64-v4 -mtune=znver6 -O3 -DHEAD_WF -static -Wno-unused-command-line-argument -Isrc src/tests/compiler/driver.c -o buster-wf -no-pie -lm");
    expect_recorded("head -march=x86-64-v4 -mtune=znver6 -O3 -mllvm -head -mllvm -more -Isrc src/buster/app/cc.c -o buster-cc -static -Wl,-e,head");
    must_bash("test ! -s \"$GITHUB_STEP_SUMMARY\" && ! grep -q 'fixed copy' \"$FIXTURE_LOG/output\"", "two trees with their own flags need no note");
    clean_recorded_builds();

    if (prepare_with_recorded_clang("driver-flags-before", before) != 0)
    {
        fail_fixture("prepare failed with a base from before drivers.flags");
    }
    // The fixed copy is the first drivers.flags' lists, whatever the file says now.
    expect_recorded("base -march=x86-64-v4 -mtune=znver5 -O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra "
        "-mllvm -phi-node-folding-threshold=8 -mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement "
        "-mllvm -inline-threshold=100 -fno-pie -Isrc tools/wavefront/wf_cc.c -o buster-cc -static -Wl,--wrap=__register_frame_info "
        "-Wl,--wrap=__deregister_frame_info -Wl,-e,wf_cc_start");
    expect_recorded("head -march=x86-64-v4 -mtune=znver6 -O3 -mllvm -head -mllvm -more -Isrc src/buster/app/cc.c -o buster-cc -static -Wl,-e,head");
    must_bash("test \"$(cat \"$GITHUB_STEP_SUMMARY\")\" = \"$(grep 'fixed copy' \"$FIXTURE_LOG/output\")\" && "
        "grep -q \"^The base's .* fixed copy .* can't qualify a change to the flags\" \"$GITHUB_STEP_SUMMARY\" && "
        "directory=$(sed -n 's/^BUSTER_BENCHMARK_BUILDS=//p' \"$GITHUB_ENV\") && "
        "test \"$(\"$helper\" driver-flags \"$directory/base\")\" = 'fixed copy' && "
        "test \"$(\"$helper\" driver-flags \"$repo\")\" = tree", "the report names the tree with the fixed copy");
    clean_recorded_builds();

    // A tree from before the move with flags of its own, whose list has buster-cc's old name.
    export_env("before", before);
    must_bash("git -C \"$repo\" worktree add -q --detach \"$temporary/old\" \"$before\" && cd \"$temporary/old\" && "
        "printf 'buster-wf compile -O2\\nbuster-wf link -lm\\nbuster-wf-cc compile -O2 -mllvm -old\\nbuster-wf-cc link -static -Wl,-e,old\\n' > tools/wavefront/drivers.flags && "
        "git add tools && git -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm old", "a tree from before the move");
    char* old = cap_bash("git -C \"$temporary/old\" rev-parse HEAD");
    must_bash("git -C \"$repo\" worktree remove --force \"$temporary/old\"", "the tree's checkout");
    write_text(summary, "");
    if (prepare_with_recorded_clang("driver-flags-old", old) != 0)
    {
        fail_fixture("prepare failed with a base from before the move");
    }
    expect_recorded("base -march=x86-64-v4 -mtune=znver5 -O2 -mllvm -old -Isrc tools/wavefront/wf_cc.c -o buster-cc -static -Wl,-e,old");
    expect_recorded("base -march=x86-64-v4 -mtune=znver5 -O2 -Wall -Wextra -Werror -static -Isrc tools/wavefront/wf_bench.c -o wf_bench -lm");
    must_bash("test ! -s \"$GITHUB_STEP_SUMMARY\"", "a tree from before the move with its own flags needs no note");
    clean_recorded_builds();
    free(old);

    // A list that is there and can't be used fails, and never falls back.
#define BUSTER_FIXTURE_FLAGS "buster-wf compile -O3\nbuster-wf link -lm\nbuster-cc link -static\n"
#define BUSTER_FIXTURE_TEN " -a -a -a -a -a -a -a -a -a -a"
    static const char* const broken[] = {
        "",
        BUSTER_FIXTURE_FLAGS,
        BUSTER_FIXTURE_FLAGS "buster-cc compile\n",
        BUSTER_FIXTURE_FLAGS "buster-cc compile -O3\nbuster-cc compile -O2\n",
        BUSTER_FIXTURE_FLAGS "buster-cc compile -O3\nbuster-cc flags -O2\n",
        BUSTER_FIXTURE_FLAGS "buster-cc compile" BUSTER_FIXTURE_TEN BUSTER_FIXTURE_TEN BUSTER_FIXTURE_TEN BUSTER_FIXTURE_TEN BUSTER_FIXTURE_TEN "\n",
    };
    for (size_t i = 0; i < sizeof(broken) / sizeof(broken[0]); i += 1)
    {
        write_text(list, broken[i]);
        char name[64];
        format_text(name, sizeof(name), "driver-flags-broken-%zu", i);
        if (prepare_with_recorded_clang(name, "") == 0 || nonempty(getenv("GITHUB_ENV")))
        {
            fail_fixture("unusable driver flags %zu were accepted", i);
        }
        must_bash("grep -q 'drivers.flags has no usable list' \"$FIXTURE_LOG/output\"", "unusable driver flags are named");
    }
    one_worktree(repo);
    unsetenv("GITHUB_STEP_SUMMARY");
    free(base);
    free(head);
}

int main(void)
{
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    char template[] = "/tmp/build-benchmarks-fixtures.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        return 1;
    }
    format_text(temporary, sizeof(temporary), "%s", template);
    atexit(cleanup_fixture);
    export_env("root", root);
    export_env("temporary", temporary);
    format_text(budget_path, sizeof(budget_path), "%s/budget", temporary);
    format_text(probe_path, sizeof(probe_path), "%s/probe", temporary);
    export_env("budget", budget_path);
    export_env("probe", probe_path);
    format_text(repo, sizeof(repo), "%s/repo", temporary);
    export_env("repo", repo);
    must_bash("cc -std=c17 -O2 -Wall -Wextra -Werror \"$root/src/buster/tools/ci/build-budget.c\" -o \"$budget\"", "compile budget");
    must_bash("cc -std=c17 -O2 -Wall -Wextra -Werror \"$root/src/tests/tools/ci/build-budget.c\" -o \"$probe\"", "compile probe");
    char* arguments[] = { probe_path, NULL };
    if (run_argv(arguments, NULL) != 0)
    {
        fail_fixture("probe self-test failed");
    }
    char* cores = cap_bash("\"$probe\" --cores");
    char* core_list[256];
    size_t core_count = 0;
    char* save = NULL;
    for (char* item = strtok_r(cores, "\n", &save); item != NULL && core_count < 256; item = strtok_r(NULL, "\n", &save))
    {
        if (item[0] != 0)
        {
            core_list[core_count++] = item;
        }
    }
    if (core_count == 0)
    {
        fail_fixture("probe reported no CPUs");
    }
    char cpu0[64];
    format_text(cpu0, sizeof(cpu0), "%s", core_list[0]);
    must_bash("mkdir \"$temporary/serial\"", "serial directory");
    char serial[4096];
    format_text(serial, sizeof(serial), "%s/serial", temporary);
    char* serial_arguments[] = {
        "taskset", "-c", cpu0, budget_path, "build", probe_path, "--probe", serial, "head", "-", "0",
        ":::", "build", probe_path, "--probe", serial, "base", "-", "0",
        ":::", "single", probe_path, "--probe", serial, "tool", "-", "0", NULL
    };
    if (run_argv(serial_arguments, NULL) != 0)
    {
        fail_fixture("serial budget failed");
    }
    char* serial_files = cap_bash("find \"$temporary/serial\" -type f | wc -l");
    bool serial_ok = strcmp(serial_files, "3") == 0;
    free(serial_files);
    if (!serial_ok)
    {
        fail_fixture("serial budget file count");
    }
    if (core_count >= 2)
    {
        must_bash("mkdir \"$temporary/paired\"", "paired directory");
        char cpu_pair[160];
        format_text(cpu_pair, sizeof(cpu_pair), "%s,%s", cpu0, core_list[1]);
        char paired[4096];
        format_text(paired, sizeof(paired), "%s/paired", temporary);
        char* paired_arguments[] = {
            "taskset", "-c", cpu_pair, budget_path, "build", probe_path, "--probe", paired, "head", "base", "0",
            ":::", "build", probe_path, "--probe", paired, "base", "head", "0", NULL
        };
        if (run_argv(paired_arguments, NULL) != 0)
        {
            fail_fixture("paired budget failed");
        }
        char command[8192];
        format_text(command, sizeof(command),
            "test \"$(awk '{print $3}' \"$temporary/paired/head\")\" != \"$(awk '{print $3}' \"$temporary/paired/base\")\"");
        must_bash(command, "paired masks differ");
    }
    char* empty_arguments[] = { budget_path, "build", "true", ":::", NULL };
    if (run_argv(empty_arguments, NULL) == 0)
    {
        fail_fixture("accepted empty command");
    }
    must_bash("mkdir \"$temporary/failure\"", "failure directory");
    char failure[4096];
    format_text(failure, sizeof(failure), "%s/failure", temporary);
    char* failure_arguments[] = {
        budget_path, "build", probe_path, "--probe", failure, "fail", "-", "7",
        ":::", "build", probe_path, "--probe", failure, "sibling", "-", "hold", NULL
    };
    int status = run_argv(failure_arguments, NULL);
    if (status != 7)
    {
        fail_fixture("failure budget status %d", status);
    }
    check_reaped("surviving failed-build process", failure);
    must_bash("mkdir \"$temporary/cancel\"", "cancel directory");
    char cancel[4096];
    format_text(cancel, sizeof(cancel), "%s/cancel", temporary);
    char* cancel_arguments[] = { budget_path, "build", probe_path, "--probe", cancel, "parent", "-", "hold", NULL };
    pid_t supervisor = start_background(cancel_arguments);
    char cancel_child[4096];
    format_text(cancel_child, sizeof(cancel_child), "%s/parent-child", cancel);
    wait_nonempty(cancel_child);
    (void)kill(supervisor, SIGTERM);
    status = wait_child(supervisor);
    if (status != 143)
    {
        fail_fixture("cancel budget status %d", status);
    }
    check_reaped("surviving cancelled process", cancel);
    must_bash("mkdir \"$temporary/orphan\"", "orphan directory");
    char orphan[4096];
    format_text(orphan, sizeof(orphan), "%s/orphan", temporary);
    char* orphan_arguments[] = { budget_path, "build", probe_path, "--probe", orphan, "leader", "-", "orphan", NULL };
    status = run_argv(orphan_arguments, NULL);
    if (status != 125)
    {
        fail_fixture("orphan budget status %d", status);
    }
    check_reaped("surviving orphan", orphan);
    char* missing_arguments[] = { budget_path, "build", "/no-such-buster-build-command", NULL };
    if (run_argv(missing_arguments, NULL) != 127)
    {
        fail_fixture("missing command status");
    }
    const char* modes[] = { "escape", "escape-orphan" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char mode_path[4096];
        format_text(mode_path, sizeof(mode_path), "%s/%s", temporary, modes[i]);
        char make_directory[8192];
        format_text(make_directory, sizeof(make_directory), "mkdir \"%s\"", mode_path);
        must_bash(make_directory, "escape directory");
        char* escape_arguments[] = {
            budget_path, "build", probe_path, "--probe", mode_path, "leader", "-", (char*)modes[i], NULL
        };
        pid_t escape_pid = start_background(escape_arguments);
        char child_path[4096];
        format_text(child_path, sizeof(child_path), "%s/leader-child", mode_path);
        wait_nonempty(child_path);
        int expected = 125;
        if (strcmp(modes[i], "escape") == 0)
        {
            (void)kill(escape_pid, SIGTERM);
            expected = 143;
        }
        status = wait_child(escape_pid);
        if (status != expected)
        {
            fail_fixture("nested %s status %d expected %d", modes[i], status, expected);
        }
        check_reaped("surviving nested-group process", mode_path);
    }
    // The first commit is from before #6269's move, and the next one moves its files.
    must_bash("mkdir -p \"$repo/cmake\" \"$repo/src/buster/tools/ci\" \"$repo/tools/wavefront\" \"$temporary/runner\" && cp \"$root/src/buster/tools/ci/build-budget.c\" \"$repo/src/buster/tools/ci/\"", "fixture repo dirs");
    must_bash("cd \"$repo/tools/wavefront\" && printf 'int main(void) { return 0; }\\n' | tee wf_driver.c wf_gates.c > wf_bench.c && "
        "printf 'void wf_cc_start(void) {}\\nint main(void) { return 0; }\\n' > wf_cc.c", "fixture wavefront sources");
    write_fake_build();
    must_bash("git -C \"$repo\" -c init.templateDir= init -q && printf 'include(cmake/BusterCodegen.cmake)\\n' > \"$repo/CMakeLists.txt\" && printf 'set(flag -O2)\\n' > \"$repo/cmake/BusterCodegen.cmake\" && git -C \"$repo\" add . && git -C \"$repo\" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm initial", "fixture repo commit");
    format_text(helper_path, sizeof(helper_path), "%s/src/buster/tools/ci/build-benchmarks", repo);
    if (copy_worker_into_repo() != 0)
    {
        fail_fixture("compile fixture helper");
    }
    export_env("helper", helper_path);
    char* base_sha = cap_bash("git -C \"$repo\" rev-parse HEAD");
    export_env("base_sha", base_sha);
    export_env("RUNNER_TEMP", "$temporary/runner");
    char runner[4096];
    format_text(runner, sizeof(runner), "%s/runner", temporary);
    export_env("RUNNER_TEMP", runner);
    export_env("BUSTER_HOST_ARCH", "znver5");
    export_env("FIXTURE_PROBE", probe_path);
    export_env("GITHUB_EVENT_NAME", "pull_request");
    char environment_path[4096];
    char output_path[4096];
    format_text(environment_path, sizeof(environment_path), "%s/environment", temporary);
    format_text(output_path, sizeof(output_path), "%s/outputs", temporary);
    export_env("GITHUB_ENV", environment_path);
    export_env("GITHUB_OUTPUT", output_path);
    unsetenv("BUSTER_BUILD_BENCHMARKS_CONTROL");
    char* base_config = cap_bash("\"$helper\" config-id \"$base_sha\"");
    must_bash("printf 'set(flag -O3)\\n' > \"$repo/cmake/BusterCodegen.cmake\" && git -C \"$repo\" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qam codegen", "changed codegen");
    char* changed_config = cap_bash("\"$helper\" config-id HEAD");
    if (strcmp(changed_config, base_config) == 0)
    {
        fail_fixture("config-id ignored changed codegen");
    }
    must_bash("cd \"$repo\" && mkdir -p src/buster/app src/buster/tools/dev src/tests/compiler && git mv tools/wavefront/wf_cc.c src/buster/app/cc.c && "
        "git mv tools/wavefront/wf_driver.c src/tests/compiler/driver.c && git mv tools/wavefront/wf_gates.c src/tests/compiler/gates.c && "
        "git mv tools/wavefront/wf_bench.c src/buster/tools/dev/bench.c && "
        "printf 'buster-wf compile -O1\nbuster-wf link -lm\nbuster-cc compile -O1\nbuster-cc link -static -Wl,-e,wf_cc_start\n' > src/buster/app/drivers.flags && git add src", "the move");
    must_bash("printf 'int candidate;\\n' > \"$repo/candidate.c\" && git -C \"$repo\" add candidate.c && git -C \"$repo\" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm candidate", "candidate commit");
    char* same_config = cap_bash("\"$helper\" config-id HEAD");
    if (strcmp(same_config, changed_config) != 0)
    {
        fail_fixture("config-id changed on unrelated source");
    }
    free(same_config);
    char* new_sha = cap_bash("git -C \"$repo\" rev-parse HEAD");
    export_env("new_sha", new_sha);
    const char* selections[] = { "head", "base" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char name[64];
        format_text(name, sizeof(name), "select-%s", selections[i]);
        reset_case(name);
        if (strcmp(selections[i], "base") == 0)
        {
            export_env("AB_BASE_SHA", base_sha);
        }
        else
        {
            export_env("AB_BASE_SHA", "");
        }
        char* helper_arguments[] = { helper_path, NULL };
        if (run_argv(helper_arguments, NULL) != 0)
        {
            fail_fixture("prepare %s failed", selections[i]);
        }
        char* directory = env_line(environment_path, "BUSTER_BENCHMARK_BUILDS=");
        if (directory[0] == 0)
        {
            fail_fixture("prepare %s did not publish directory", selections[i]);
        }
        export_env("directory", directory);
        char expected_compiler[4096];
        format_text(expected_compiler, sizeof(expected_compiler),
            "BUSTER_COMPILER=%s/build/cmake/fixture/Release/compiler", repo);
        char command[8192];
        format_text(command, sizeof(command), "grep -qx \"%s\" \"$GITHUB_ENV\"", expected_compiler);
        must_bash(command, "prepared compiler");
        const char* built_binaries[] = {
            "build/buster-ld", "build/cmake/fixture/Release/buster-wf", "build/cmake/fixture/Release/buster-cc",
            "build/cmake/fixture/Release/wf_gates", "build/cmake/fixture/Release/wf_bench", "build/buster-wf",
            "build/buster-cc", "build/wf_gates", "build/wf_bench"
        };
        for (size_t b = 0; b < sizeof(built_binaries) / sizeof(built_binaries[0]); b += 1)
        {
            format_text(command, sizeof(command), "test -x \"%s/%s\"", repo, built_binaries[b]);
            must_bash(command, "prepared wavefront binaries");
        }
        char* head_count = cap_bash("grep -c '^head ' \"$FIXTURE_LOG/calls\"");
        if (strcmp(head_count, "1") != 0)
        {
            fail_fixture("head build count %s", head_count);
        }
        free(head_count);
        if (strcmp(selections[i], "head") == 0)
        {
            char* call_count = cap_bash("wc -l < \"$FIXTURE_LOG/calls\"");
            char* trimmed = call_count;
            while (*trimmed == ' ')
            {
                trimmed += 1;
            }
            bool ok = strcmp(trimmed, "1") == 0;
            free(call_count);
            format_text(command, sizeof(command), "test ! -d \"%s/base\"", directory);
            if (!ok || run_argv((char*[]) { "bash", "-c", command, NULL }, NULL) != 0)
            {
                fail_fixture("head selection built base");
            }
        }
        else
        {
            char* base_count = cap_bash("grep -c '^base ' \"$FIXTURE_LOG/calls\"");
            if (strcmp(base_count, "1") != 0)
            {
                fail_fixture("base build count %s", base_count);
            }
            free(base_count);
            format_text(command, sizeof(command), "test \"$(git -C \"%s/base\" rev-parse HEAD)\" = \"$base_sha\" && test -x \"%s/base/build/compiler\"", directory, directory);
            must_bash(command, "base worktree revision");
        }
        const char* sides[] = { "head", "base" };
        for (size_t s = 0; s < 2; s += 1)
        {
            char record[4096];
            format_text(record, sizeof(record), "%s/%s", getenv("FIXTURE_LOG"), sides[s]);
            if (exists(record))
            {
                check_reaped("publication before build completion: live process", record);
            }
        }
        char* cleanup_arguments[] = { helper_path, "cleanup", directory, NULL };
        if (run_argv(cleanup_arguments, NULL) != 0 || run_argv(cleanup_arguments, NULL) != 0)
        {
            fail_fixture("cleanup failed");
        }
        one_worktree(repo);
        free(directory);
    }
    const char* events[] = { "push", "workflow_dispatch" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char name[64];
        format_text(name, sizeof(name), "event-%s", events[i]);
        reset_case(name);
        export_env("GITHUB_EVENT_NAME", events[i]);
        export_env("AB_BASE_SHA", "");
        char* helper_arguments[] = { helper_path, NULL };
        if (run_argv(helper_arguments, NULL) != 0)
        {
            fail_fixture("event %s failed", events[i]);
        }
        char* directory = env_line(environment_path, "BUSTER_BENCHMARK_BUILDS=");
        char* calls = cap_bash("wc -l < \"$FIXTURE_LOG/calls\"");
        char* trimmed = calls;
        while (*trimmed == ' ')
        {
            trimmed += 1;
        }
        char command[8192];
        format_text(command, sizeof(command), "test ! -d \"%s/base\"", directory);
        bool ok = strcmp(trimmed, "1") == 0 && run_argv((char*[]) { "bash", "-c", command, NULL }, NULL) == 0;
        free(calls);
        if (!ok)
        {
            fail_fixture("event %s built base", events[i]);
        }
        char* cleanup_arguments[] = { helper_path, "cleanup", directory, NULL };
        if (run_argv(cleanup_arguments, NULL) != 0)
        {
            fail_fixture("event cleanup failed");
        }
        free(directory);
    }
    reset_case("paired-dispatch");
    export_env("GITHUB_EVENT_NAME", "workflow_dispatch");
    export_env("PAIRED_BASE", base_sha);
    export_env("AB_BASE_SHA", base_sha);
    char* helper_arguments[] = { helper_path, NULL };
    if (run_argv(helper_arguments, NULL) != 0)
    {
        fail_fixture("paired dispatch failed");
    }
    char* paired_directory = env_line(environment_path, "BUSTER_BENCHMARK_BUILDS=");
    char command[8192];
    format_text(command, sizeof(command), "test \"$(git -C \"%s/base\" rev-parse HEAD)\" = \"$PAIRED_BASE\"", paired_directory);
    must_bash(command, "paired base revision");
    char* cleanup_arguments[] = { helper_path, "cleanup", paired_directory, NULL };
    run_argv(cleanup_arguments, NULL);
    free(paired_directory);
    reset_case("paired-wrong-base");
    export_env("PAIRED_BASE", new_sha);
    if (run_argv(helper_arguments, NULL) == 0)
    {
        fail_fixture("mismatched paired base accepted");
    }
    if (nonempty(environment_path))
    {
        fail_fixture("mismatched paired base published environment");
    }
    unsetenv("PAIRED_BASE");
    export_env("GITHUB_EVENT_NAME", "pull_request");
    const char* fail_sides[] = { "head", "base" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char name[64];
        format_text(name, sizeof(name), "fail-%s", fail_sides[i]);
        reset_case(name);
        export_env("AB_BASE_SHA", base_sha);
        export_env("FIXTURE_FAIL", fail_sides[i]);
        if (run_argv(helper_arguments, NULL) == 0)
        {
            fail_fixture("failing %s build accepted", fail_sides[i]);
        }
        if (nonempty(environment_path))
        {
            fail_fixture("failing build published environment");
        }
        char* directory = env_line(output_path, "directory=");
        if (exists(directory))
        {
            fail_fixture("failed build left directory");
        }
        free(directory);
        one_worktree(repo);
    }
    reset_case("wrong-event");
    export_env("GITHUB_EVENT_NAME", "push");
    export_env("AB_BASE_SHA", base_sha);
    if (run_argv(helper_arguments, NULL) == 0 || nonempty(environment_path))
    {
        fail_fixture("non-PR base was built");
    }
    reset_case("bad-sha");
    export_env("GITHUB_EVENT_NAME", "pull_request");
    export_env("AB_BASE_SHA", "bad");
    if (run_argv(helper_arguments, NULL) == 0 || nonempty(environment_path))
    {
        fail_fixture("bad base SHA was accepted");
    }
    reset_case("cancel-helper");
    export_env("AB_BASE_SHA", base_sha);
    export_env("FIXTURE_HOLD", "true");
    pid_t outer = start_background(helper_arguments);
    char held[4096];
    format_text(held, sizeof(held), "%s/head-child", getenv("FIXTURE_LOG"));
    wait_nonempty(held);
    (void)kill(outer, SIGTERM);
    int outer_status = wait_child(outer);
    if (outer_status != 143)
    {
        fail_fixture("cancelled helper exited %d, not 143", outer_status);
    }
    if (nonempty(environment_path))
    {
        fail_fixture("cancelled helper published environment");
    }
    one_worktree(repo);
    const char* replay_users[] = { "head", "head-child", "base", "base-child" };
    for (size_t i = 0; i < 4; i += 1)
    {
        char record[4096];
        format_text(record, sizeof(record), "%s/%s", getenv("FIXTURE_LOG"), replay_users[i]);
        if (exists(record))
        {
            check_reaped("surviving helper process", record);
        }
    }
    reset_case("source-root");
    char source_repo[4096];
    format_text(source_repo, sizeof(source_repo), "%s/source", temporary);
    export_env("source_repo", source_repo);
    must_bash("git -c init.templateDir= clone -q --no-hardlinks \"$repo\" \"$source_repo\" && rm \"$source_repo/src/buster/tools/ci/build-budget.c\"", "source root clone");
    export_env("GITHUB_EVENT_NAME", "workflow_dispatch");
    export_env("PAIRED_BASE", base_sha);
    export_env("AB_BASE_SHA", base_sha);
    unsetenv("FIXTURE_HOLD");
    char* source_arguments[] = { helper_path, "--source-root", source_repo, NULL };
    if (run_argv(source_arguments, NULL) != 0)
    {
        fail_fixture("source-root prepare failed");
    }
    char* source_directory = env_line(environment_path, "BUSTER_BENCHMARK_BUILDS=");
    char owner_path[4096];
    format_text(owner_path, sizeof(owner_path), "%s/owner", source_directory);
    char* owner = read_text(owner_path);
    if (owner == NULL || strncmp(owner, source_repo, strlen(source_repo)) != 0)
    {
        free(owner);
        fail_fixture("source-root owner mismatch");
    }
    free(owner);
    format_text(command, sizeof(command), "test \"$(git -C \"%s/base\" rev-parse HEAD)\" = \"$base_sha\"", source_directory);
    must_bash(command, "source-root base revision");
    char expected_compiler[4096];
    format_text(expected_compiler, sizeof(expected_compiler),
        "BUSTER_COMPILER=%s/build/cmake/fixture/Release/compiler", source_repo);
    format_text(command, sizeof(command), "grep -qx \"%s\" \"$GITHUB_ENV\"", expected_compiler);
    must_bash(command, "source-root compiler");
    char* source_cleanup[] = { helper_path, "--source-root", source_repo, "cleanup", source_directory, NULL };
    if (run_argv(source_cleanup, NULL) != 0)
    {
        fail_fixture("source-root cleanup failed");
    }
    one_worktree(source_repo);
    free(source_directory);
    driver_flags_cases(base_sha);
    free(base_sha);
    free(new_sha);
    free(base_config);
    free(changed_config);
    free(cores);
    printf("build budget and benchmark preparation fixtures: passed\n");
    return 0;
}
