// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Git/toolchain glue for the budgeted build barrier. Measurements stay in 9700x.yml; see docs/ci-builds.md.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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
#include "../dev/dbg_obj.h"
#include "../dev/driver_flags.h"

static char control[4096];
static char root[4096];
static char directory_path[4096];
static volatile sig_atomic_t stop_signal;
static volatile sig_atomic_t active_child;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("build-benchmarks: path or command too long\n", stderr);
        exit(1);
    }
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

static char* shell_quote(const char* value)
{
    size_t length = strlen(value);
    char* quoted = malloc(length * 4 + 3);
    if (quoted == NULL)
    {
        exit(1);
    }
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
    return quoted;
}

static bool is_directory(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool is_regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static char* read_trimmed(const char* path)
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
                while (got > 0 && (data[got - 1] == '\n' || data[got - 1] == '\r'))
                {
                    data[--got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static int run_argv(char** argv, const char* cwd, char** out, size_t* out_len, bool async_wait)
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
    int pipe_descriptors[2] = { -1, -1 };
    bool piped = out != NULL;
    if (!piped || pipe(pipe_descriptors) == 0)
    {
        pid_t child = fork();
        if (child == 0)
        {
            (void)setpgid(0, 0);
            if (cwd != NULL && chdir(cwd) != 0)
            {
                _exit(127);
            }
            if (piped)
            {
                close(pipe_descriptors[0]);
                if (dup2(pipe_descriptors[1], STDOUT_FILENO) < 0)
                {
                    _exit(127);
                }
                close(pipe_descriptors[1]);
            }
            execvp(argv[0], argv);
            _exit(127);
        }
        if (child > 0)
        {
            if (piped)
            {
                close(pipe_descriptors[1]);
            }
            active_child = (sig_atomic_t)child;
            char* buffer = NULL;
            size_t length = 0;
            size_t capacity = 0;
            bool reading = piped;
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
                    ssize_t got = read(pipe_descriptors[0], buffer + length, capacity - length - 1);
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
            if (piped)
            {
                close(pipe_descriptors[0]);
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
            while (waited < 0 && errno == EINTR && !(async_wait && stop_signal != 0));
            if (waited < 0 && async_wait && stop_signal != 0)
            {
                (void)kill(child, SIGTERM);
                do
                {
                    waited = waitpid(child, &status, 0);
                }
                while (waited < 0 && errno == EINTR);
            }
            active_child = 0;
            if (waited == child)
            {
                result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
            }
            if (piped)
            {
                *out = buffer;
                if (out_len != NULL)
                {
                    *out_len = length;
                }
            }
        }
        else if (piped)
        {
            close(pipe_descriptors[0]);
            close(pipe_descriptors[1]);
        }
    }
    return result;
}

static char* argv_text(int* status, char** argv, const char* cwd)
{
    char* out = NULL;
    size_t length = 0;
    int code = run_argv(argv, cwd, &out, &length, false);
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
        while (length > 0 && (out[length - 1] == '\n' || out[length - 1] == '\r'))
        {
            out[--length] = 0;
        }
    }
    return out;
}

static char* bash_capture(int* status, const char* command)
{
    char* arguments[] = { "bash", "-c", (char*)command, NULL };
    return argv_text(status, arguments, NULL);
}

static bool cleanup_directory(const char* path)
{
    const char* runner = require_env("RUNNER_TEMP");
    char prefix[4096];
    format_text(prefix, sizeof(prefix), "%s/benchmark-builds.", runner);
    size_t prefix_length = strlen(prefix);
    bool valid = strncmp(path, prefix, prefix_length) == 0 && strlen(path) > prefix_length;
    char owner_path[4096];
    format_text(owner_path, sizeof(owner_path), "%s/owner", path);
    valid = valid && is_regular_file(owner_path);
    if (valid)
    {
        char* owner = read_trimmed(owner_path);
        valid = owner != NULL && strcmp(owner, root) == 0;
        free(owner);
    }
    bool success = false;
    if (valid)
    {
        char base_path[4096];
        char base_git[4096];
        format_text(base_path, sizeof(base_path), "%s/base", path);
        format_text(base_git, sizeof(base_git), "%s/.git", base_path);
        bool git_ok = true;
        if (is_regular_file(base_git))
        {
            char* arguments[] = { "git", "-C", root, "worktree", "remove", "--force", base_path, NULL };
            git_ok = run_argv(arguments, NULL, NULL, NULL, false) == 0;
        }
        if (git_ok)
        {
            char* arguments[] = { "rm", "-rf", "--", (char*)path, NULL };
            success = run_argv(arguments, NULL, NULL, NULL, false) == 0;
        }
    }
    return success;
}

static void prepare_failure(int status)
{
    if (directory_path[0] != 0)
    {
        (void)cleanup_directory(directory_path);
    }
    exit(status == 0 ? 1 : status);
}

static void interrupted(int number)
{
    stop_signal = number;
    if (active_child > 0)
    {
        (void)kill((pid_t)active_child, SIGTERM);
    }
}

static void resolve_control(void)
{
    bool resolved = false;
    const char* configured = getenv("BUSTER_BUILD_BENCHMARKS_CONTROL");
    if (configured != NULL && configured[0] != 0 && realpath(configured, control) != NULL)
    {
        resolved = true;
    }
    if (!resolved)
    {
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
                    if (is_directory(tools) && realpath(candidate, control) != NULL)
                    {
                        resolved = true;
                    }
                }
            }
        }
    }
    if (!resolved && getcwd(control, sizeof(control)) == NULL)
    {
        exit(1);
    }
    if (setenv("BUSTER_BUILD_BENCHMARKS_CONTROL", control, 1) != 0)
    {
        exit(1);
    }
}

static void config_id(const char* commit)
{
    char* control_quoted = shell_quote(root);
    char* commit_quoted = shell_quote(commit);
    char command[16384];
    format_text(command, sizeof(command),
        // A commit from before #6269's move has these files where the second paths are.
        "set -euo pipefail; git -C %s ls-tree -rz %s -- build.sh CMakeLists.txt CMakePresets.json cmake {src/buster/,}tools/codegen "
        "{src/buster/,}tools/ci/{session-toolchain,hosted-release,setup-build-tools,install-hosted-tools}.c {src/buster/,}tools/ci/hosted-tools.lock | "
        "sha256sum | cut -d' ' -f1",
        control_quoted, commit_quoted);
    free(control_quoted);
    free(commit_quoted);
    int status = 1;
    char* value = bash_capture(&status, command);
    if (status != 0 || value == NULL)
    {
        free(value);
        exit(status == 0 ? 1 : status);
    }
    printf("%s\n", value);
    free(value);
}

static bool wavefront_target(const char* path)
{
    bool ok = true;
    const char* names[] = { "buster-ld", "buster-wf", "buster-cc", "wf_gates", "wf_bench" };
    for (size_t i = 0; ok && i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        char output[4096];
        format_text(output, sizeof(output), "%s/build/%s", path, names[i]);
        ok = is_regular_file(output) && access(output, X_OK) == 0;
    }
    return ok;
}

static bool wavefront_output_directory(char* directory, size_t capacity)
{
    char* print_arguments[] = { "./build.sh", "print-output", "--config", "Release", NULL };
    int status = 1;
    char* binary = argv_text(&status, print_arguments, NULL);
    bool ok = status == 0 && binary != NULL && binary[0] != 0;
    if (ok)
    {
        char* slash = strrchr(binary, '/');
        ok = slash != NULL && slash != binary && (size_t)(slash - binary) < capacity;
        if (ok)
        {
            size_t length = (size_t)(slash - binary);
            memcpy(directory, binary, length);
            directory[length] = 0;
        }
    }
    free(binary);
    return ok;
}

static bool publish_wavefront_binary(const char* source, const char* name)
{
    char destination[4096];
    format_text(destination, sizeof(destination), "build/%s", name);
    struct stat source_info;
    struct stat destination_info;
    bool published = stat(source, &source_info) == 0 && stat(destination, &destination_info) == 0 &&
                     source_info.st_dev == destination_info.st_dev && source_info.st_ino == destination_info.st_ino;
    if (!published)
    {
        char* link_arguments[] = { "ln", "-f", "--", (char*)source, destination, NULL };
        published = run_argv(link_arguments, NULL, NULL, NULL, false) == 0;
        if (!published)
        {
            char* copy_arguments[] = { "cp", "-f", "--", (char*)source, destination, NULL };
            published = run_argv(copy_arguments, NULL, NULL, NULL, false) == 0;
        }
        published = published && chmod(destination, 0755) == 0;
    }
    return published;
}

// Where a tree has the drivers, the tools that measure them and the drivers' flags: since the move of Mod 2 of #6269, or before
// it. The nightly's pairs and /bench build trees of both.
typedef struct WavefrontLayout WavefrontLayout;
struct WavefrontLayout
{
    const char* flags;
    const char* compact_name; // buster-cc's in the flags
    const char* driver;
    const char* compact;
    const char* gates;
    const char* bench;
};

static const WavefrontLayout wavefront_layouts[2] = {
    {
        .flags = BUSTER_WF_DRIVER_FLAGS_PATH,
        .compact_name = "buster-cc",
        .driver = "src/tests/compiler/driver.c",
        .compact = "src/buster/app/cc.c",
        .gates = "src/tests/compiler/gates.c",
        .bench = "src/buster/tools/dev/bench.c",
    },
    {
        .flags = "tools/wavefront/drivers.flags",
        .compact_name = "buster-wf-cc",
        .driver = "tools/wavefront/wf_driver.c",
        .compact = "tools/wavefront/wf_cc.c",
        .gates = "tools/wavefront/wf_gates.c",
        .bench = "tools/wavefront/wf_bench.c",
    },
};

static const WavefrontLayout* tree_layout(const char* path)
{
    char compact[4096];
    format_text(compact, sizeof(compact), "%s/%s", path, wavefront_layouts[0].compact);
    return &wavefront_layouts[access(compact, F_OK) == 0 ? 0 : 1];
}

// The flags of the drivers of a tree from before drivers.flags (#5964): those the guide's recipe had when the file was
// added. Frozen: a change to a driver's flags is made in src/buster/app/drivers.flags alone. An older tree's own recipe
// may have had fewer (before #5821 and #5823, for example), so a comparison with one can't qualify a change to them.
static const char fixed_driver_flags[] =
    "buster-wf compile -O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -mllvm -phi-node-folding-threshold=8 "
    "-mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement -mllvm -inline-threshold=100 -fno-pie\n"
    "buster-wf link -no-pie -lm\n"
    "buster-wf-cc compile -O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -mllvm -phi-node-folding-threshold=8 "
    "-mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement -mllvm -inline-threshold=100 -fno-pie\n"
    "buster-wf-cc link -static -Wl,--wrap=__register_frame_info -Wl,--wrap=__deregister_frame_info -Wl,-e,wf_cc_start\n";

// Whether the tree at PATH has its drivers' flags, or is built with the fixed copy above. Only a missing file is one from
// before it: a file that is there and can't be used fails the build.
static bool tree_has_driver_flags(const char* path)
{
    char list[4096];
    format_text(list, sizeof(list), "%s/%s", path, tree_layout(path)->flags);
    struct stat info;
    return lstat(list, &info) == 0 || errno != ENOENT;
}

static const char* driver_flags_source(const char* path)
{
    return tree_has_driver_flags(path) ? "tree" : "fixed copy";
}

typedef struct WavefrontArguments WavefrontArguments;
struct WavefrontArguments
{
    // Room for the target's flags, a driver's two lists and what a build adds; add_argument checks it.
    char* items[192];
    size_t count;
    bool fits;
};

static void add_argument(WavefrontArguments* arguments, char* value)
{
    // The last place is the NULL's.
    arguments->fits = arguments->fits && arguments->count + 1 < sizeof(arguments->items) / sizeof(arguments->items[0]);
    if (arguments->fits)
    {
        arguments->items[arguments->count++] = value;
        arguments->items[arguments->count] = NULL;
    }
}

static void add_flags(WavefrontArguments* arguments, const WfFlagList* list)
{
    for (uint32_t i = 0; i < list->count; i += 1)
    {
        add_argument(arguments, list->items[i]);
    }
}

// The target of a tree's builds: clang, the sysroot's arguments and the host target's flags as the tree's own build.sh
// prints them, NUL-terminated, in HOST_TEXT.
static bool wavefront_target_arguments(WavefrontArguments* arguments, char** host_text)
{
    static char sysroot_argument[4096];
    static char gcc_argument[4096];
    const char* sysroot = getenv("BUSTER_SYSROOT");
    const char* gcc_toolchain = getenv("BUSTER_GCC_TOOLCHAIN");
    const bool have_sysroot = sysroot != NULL && sysroot[0] != 0;
    const bool have_gcc = gcc_toolchain != NULL && gcc_toolchain[0] != 0;
    bool ok = have_sysroot == have_gcc;
    memset(arguments, 0, sizeof(*arguments));
    arguments->fits = true;
    add_argument(arguments, "clang");
    if (ok && have_sysroot)
    {
        format_text(sysroot_argument, sizeof(sysroot_argument), "--sysroot=%s", sysroot);
        format_text(gcc_argument, sizeof(gcc_argument), "--gcc-toolchain=%s", gcc_toolchain);
        add_argument(arguments, sysroot_argument);
        add_argument(arguments, gcc_argument);
    }
    char* print_arguments[] = { "./build.sh", "print-host-flags", NULL };
    size_t length = 0;
    ok = ok && run_argv(print_arguments, NULL, host_text, &length, false) == 0 && length != 0 && (*host_text)[length - 1] == 0;
    for (size_t at = 0; ok && at < length; at += strlen(*host_text + at) + 1)
    {
        add_argument(arguments, *host_text + at);
    }
    return ok;
}

// Builds SOURCE as DIRECTORY/NAME with TARGET's arguments, FLAGS' two lists where it isn't NULL, and ADDED's words, which
// follow the compile's list so that its -Wall doesn't undo them.
static bool build_wavefront_binary(const WavefrontArguments* target, const char* directory, const char* name, const char* source,
    const char* const* added, const WfDriverFlags* flags)
{
    char output[4096];
    format_text(output, sizeof(output), "%s/%s", directory, name);
    WavefrontArguments command = *target;
    if (flags != NULL)
    {
        add_flags(&command, &flags->compile);
    }
    for (size_t i = 0; added[i] != NULL; i += 1)
    {
        add_argument(&command, (char*)added[i]);
    }
    add_argument(&command, "-Isrc");
    add_argument(&command, (char*)source);
    add_argument(&command, "-o");
    add_argument(&command, output);
    if (flags != NULL)
    {
        add_flags(&command, &flags->link);
    }
    else
    {
        add_argument(&command, "-lm");
    }
    if (!command.fits)
    {
        fprintf(stderr, "build-benchmarks: %s has too many arguments\n", name);
    }
    return command.fits && run_argv(command.items, NULL, NULL, NULL, false) == 0;
}

// The flags of the current directory's tree for DRIVER: its own list, or the fixed copy. TEXT holds them.
static bool read_driver_flags(const char* driver, char* text, size_t capacity, WfDriverFlags* flags)
{
    bool ok = true;
    if (tree_has_driver_flags("."))
    {
        ok = wf_driver_flags_read(tree_layout(".")->flags, text, capacity);
    }
    else
    {
        format_text(text, capacity, "%s", fixed_driver_flags);
    }
    ok = ok && wf_driver_flags_parse(text, driver, flags);
    if (!ok)
    {
        fprintf(stderr, "build-benchmarks: %s has no usable list for %s\n", tree_layout(".")->flags, driver);
    }
    return ok;
}

// Builds buster-cc as two copies (plain + renamed debug copy) when the tree has compiler/debug.c (#6180, #6604).
static bool build_wavefront_cc(const WavefrontArguments* target, const char* directory, const char* source, const WfDriverFlags* flags)
{
    bool ok = false;
    if (access("src/buster/compiler/debug.c", F_OK) != 0)
    {
        static const char* const none[] = { NULL };
        ok = build_wavefront_binary(target, directory, "buster-cc", source, none, flags);
    }
    else
    {
        char plain_obj[4096];
        char dbg_raw[4096];
        char dbg_obj[4096];
        char output[4096];
        format_text(plain_obj, sizeof(plain_obj), "%s/wf_cc.o", directory);
        format_text(dbg_raw, sizeof(dbg_raw), "%s/wf_cc_dbg_raw.o", directory);
        format_text(dbg_obj, sizeof(dbg_obj), "%s/wf_cc_dbg.o", directory);
        format_text(output, sizeof(output), "%s/buster-cc", directory);
        WavefrontArguments c_plain = *target;
        add_flags(&c_plain, &flags->compile);
        add_argument(&c_plain, "-Isrc");
        add_argument(&c_plain, "-c");
        add_argument(&c_plain, (char*)source);
        add_argument(&c_plain, "-o");
        add_argument(&c_plain, plain_obj);
        WavefrontArguments c_dbg = *target;
        add_flags(&c_dbg, &flags->compile);
        add_argument(&c_dbg, "-DBUSTER_WF_DBG=1");
        add_argument(&c_dbg, "-Isrc");
        add_argument(&c_dbg, "-c");
        add_argument(&c_dbg, (char*)source);
        add_argument(&c_dbg, "-o");
        add_argument(&c_dbg, dbg_raw);
        WavefrontArguments link = { 0 };
        link.fits = true;
        add_argument(&link, target->items[0]);
        add_argument(&link, plain_obj);
        add_argument(&link, dbg_obj);
        add_argument(&link, "-o");
        add_argument(&link, output);
        add_flags(&link, &flags->link);
        char err[256] = "";
        ok = c_plain.fits && c_dbg.fits && link.fits &&
             run_argv(c_plain.items, NULL, NULL, NULL, false) == 0 &&
             run_argv(c_dbg.items, NULL, NULL, NULL, false) == 0;
        if (ok && !wf_dbg_rename_obj(dbg_raw, dbg_obj, err, sizeof(err)))
        {
            fprintf(stderr, "build-benchmarks: %s\n", err);
            ok = false;
        }
        ok = ok && run_argv(link.items, NULL, NULL, NULL, false) == 0;
        (void)unlink(plain_obj);
        (void)unlink(dbg_raw);
        (void)unlink(dbg_obj);
    }
    return ok;
}

// The current directory's drivers with its own flags (#5964), so that a comparison's two builds differ where their
// trees' flags do. buster-wf is linked statically: the hosted bundle's runs on the 9700X, without the sysroot's glibc.
static bool build_wavefront_binaries(const char* directory)
{
    static char driver_text[8192];
    static char compact_text[8192];
    WfDriverFlags driver;
    WfDriverFlags compact;
    WavefrontArguments target;
    char* host_text = NULL;
    static const char* const tool[] = { "-O2", "-Wall", "-Wextra", "-Werror", "-static", NULL };
    // clang warns of the list's -no-pie beside -static, which overrides it.
    static const char* const static_link[] = { "-static", "-Wno-unused-command-line-argument", NULL };
    const WavefrontLayout* layout = tree_layout(".");
    bool ok = read_driver_flags("buster-wf", driver_text, sizeof(driver_text), &driver) &&
              read_driver_flags(layout->compact_name, compact_text, sizeof(compact_text), &compact) &&
              wavefront_target_arguments(&target, &host_text);
    ok = ok && build_wavefront_binary(&target, directory, "buster-wf", layout->driver, static_link, &driver);
    ok = ok && build_wavefront_cc(&target, directory, layout->compact, &compact);
    ok = ok && build_wavefront_binary(&target, directory, "wf_gates", layout->gates, tool, NULL);
    ok = ok && build_wavefront_binary(&target, directory, "wf_bench", layout->bench, tool, NULL);
    free(host_text);
    const char* names[] = { "buster-wf", "buster-cc", "wf_gates", "wf_bench" };
    for (size_t i = 0; ok && i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        char source[4096];
        format_text(source, sizeof(source), "%s/%s", directory, names[i]);
        ok = publish_wavefront_binary(source, names[i]);
    }
    return ok && wavefront_target(".");
}

static void compiler_action(const char* path)
{
    if (chdir(path) != 0)
    {
        exit(1);
    }
    const char* jobs = require_env("BUSTER_BUILD_JOBS");
    char* arguments[] = { "./build.sh", "--config", "Release", "--jobs", (char*)jobs, NULL };
    int status = run_argv(arguments, NULL, NULL, NULL, false);
    if (status != 0)
    {
        exit(status);
    }
    char directory[4096];
    if (!wavefront_output_directory(directory, sizeof(directory)) || !build_wavefront_binaries(directory))
    {
        exit(1);
    }
}

// Says, in the log and the job's summary, that a tree's drivers were built with the fixed copy of their flags.
static void report_driver_flags(const char* side, const char* path)
{
    if (!tree_has_driver_flags(path))
    {
        const char* summary = getenv("GITHUB_STEP_SUMMARY");
        FILE* files[] = { stdout, summary != NULL && summary[0] != 0 ? fopen(summary, "ab") : NULL };
        for (size_t i = 0; i < 2; i += 1)
        {
            if (files[i] != NULL)
            {
                fprintf(files[i], "The %s's buster-wf and buster-cc have the fixed copy of the drivers' flags in src/buster/tools/ci/build-benchmarks.c: "
                    "the tree has no %s. Its own recipe may have differed, so this comparison can't qualify a change to the flags.\n", side, tree_layout(path)->flags);
            }
        }
        if (files[1] != NULL)
        {
            fclose(files[1]);
        }
    }
}

static void prepare_action(void)
{
    if (chdir(root) != 0)
    {
        exit(1);
    }
    time_t preparation_started = time(NULL);
    const char* runner = require_env("RUNNER_TEMP");
    require_env("GITHUB_ENV");
    require_env("GITHUB_OUTPUT");
    const char* base_sha = getenv("AB_BASE_SHA");
    bool base = base_sha != NULL && base_sha[0] != 0;
    if (base)
    {
        const char* event = require_env("GITHUB_EVENT_NAME");
        const char* paired = getenv("PAIRED_BASE");
        bool event_ok = strcmp(event, "pull_request") == 0 ||
                        (strcmp(event, "workflow_dispatch") == 0 && paired != NULL && paired[0] != 0 && strcmp(paired, base_sha) == 0);
        bool sha_ok = strlen(base_sha) == 40;
        for (size_t i = 0; sha_ok && i < 40; i += 1)
        {
            sha_ok = (base_sha[i] >= '0' && base_sha[i] <= '9') || (base_sha[i] >= 'a' && base_sha[i] <= 'f');
        }
        if (!event_ok || !sha_ok)
        {
            exit(1);
        }
    }
    char template[4096];
    format_text(template, sizeof(template), "%s/benchmark-builds.XXXXXX", runner);
    if (mkdtemp(template) == NULL)
    {
        exit(1);
    }
    format_text(directory_path, sizeof(directory_path), "%s", template);
    if (strpbrk(directory_path, "\n\r") != NULL)
    {
        prepare_failure(1);
    }
    char owner_path[4096];
    format_text(owner_path, sizeof(owner_path), "%s/owner", directory_path);
    FILE* owner = fopen(owner_path, "wb");
    if (owner == NULL || fprintf(owner, "%s\n", root) < 0 || fclose(owner) != 0)
    {
        prepare_failure(1);
    }
    const char* output_path = require_env("GITHUB_OUTPUT");
    FILE* output = fopen(output_path, "ab");
    if (output == NULL || fprintf(output, "directory=%s\n", directory_path) < 0 || fclose(output) != 0)
    {
        prepare_failure(1);
    }
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = interrupted;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);
    char budget_source[4096];
    char budget_path[4096];
    format_text(budget_source, sizeof(budget_source), "%s/src/buster/tools/ci/build-budget.c", control);
    format_text(budget_path, sizeof(budget_path), "%s/build-budget", directory_path);
    char* compile_arguments[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", budget_source, "-o", budget_path, NULL
    };
    int status = run_argv(compile_arguments, NULL, NULL, NULL, false);
    if (status != 0)
    {
        prepare_failure(status);
    }
    char base_path[4096];
    format_text(base_path, sizeof(base_path), "%s/base", directory_path);
    if (base)
    {
        char lookup[128];
        format_text(lookup, sizeof(lookup), "%s^{commit}", base_sha);
        int exists_descriptor = open("/dev/null", O_WRONLY);
        int exists_status = 1;
        if (exists_descriptor >= 0)
        {
            pid_t check = fork();
            if (check == 0)
            {
                dup2(exists_descriptor, STDERR_FILENO);
                dup2(exists_descriptor, STDOUT_FILENO);
                char* arguments[] = { "git", "cat-file", "-e", lookup, NULL };
                execvp(arguments[0], arguments);
                _exit(127);
            }
            close(exists_descriptor);
            if (check > 0)
            {
                int raw = 0;
                (void)waitpid(check, &raw, 0);
                exists_status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 1;
            }
        }
        if (exists_status != 0)
        {
            if (setenv("GIT_TERMINAL_PROMPT", "0", 1) != 0)
            {
                prepare_failure(1);
            }
            char* fetch_arguments[] = {
                "timeout", "60s", "git", "-c", "credential.helper=", "-c", "http.extraHeader=", "fetch",
                "--no-tags", "--no-recurse-submodules", "--depth=1",
                "https://github.com/buster14a/buster.git", (char*)base_sha, NULL
            };
            status = run_argv(fetch_arguments, NULL, NULL, NULL, false);
            if (status != 0)
            {
                prepare_failure(status);
            }
        }
        char* worktree_arguments[] = { "git", "worktree", "add", "--detach", base_path, (char*)base_sha, NULL };
        status = run_argv(worktree_arguments, NULL, NULL, NULL, false);
        if (status != 0)
        {
            prepare_failure(status);
        }
        char* head_arguments[] = { "git", "-C", base_path, "rev-parse", "HEAD", NULL };
        int head_status = 1;
        char* head = argv_text(&head_status, head_arguments, NULL);
        bool head_ok = head_status == 0 && head != NULL && strcmp(head, base_sha) == 0;
        free(head);
        if (!head_ok)
        {
            prepare_failure(1);
        }
    }
    char self[4096];
    ssize_t self_length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (self_length <= 0 || (size_t)self_length >= sizeof(self))
    {
        prepare_failure(1);
    }
    self[self_length] = 0;
    char* budget_arguments[16];
    size_t count = 0;
    budget_arguments[count++] = budget_path;
    budget_arguments[count++] = "build";
    budget_arguments[count++] = self;
    budget_arguments[count++] = "compiler";
    budget_arguments[count++] = root;
    if (base)
    {
        budget_arguments[count++] = ":::";
        budget_arguments[count++] = "build";
        budget_arguments[count++] = self;
        budget_arguments[count++] = "compiler";
        budget_arguments[count++] = base_path;
    }
    budget_arguments[count] = NULL;
    status = run_argv(budget_arguments, NULL, NULL, NULL, true);
    if (stop_signal != 0)
    {
        prepare_failure(128 + (int)stop_signal);
    }
    if (status != 0)
    {
        prepare_failure(status);
    }
    char* print_arguments[] = { "./build.sh", "print-output", "--config", "Release", NULL };
    int print_status = 1;
    char* compiler = argv_text(&print_status, print_arguments, NULL);
    if (print_status != 0 || compiler == NULL || access(compiler, X_OK) != 0)
    {
        free(compiler);
        prepare_failure(print_status == 0 ? 1 : print_status);
    }
    struct stat compiler_info;
    struct stat linked_info;
    bool same = stat("build/compiler", &linked_info) == 0 && stat(compiler, &compiler_info) == 0 &&
                linked_info.st_dev == compiler_info.st_dev && linked_info.st_ino == compiler_info.st_ino;
    if (!same)
    {
        free(compiler);
        prepare_failure(1);
    }
    if (base)
    {
        char base_compiler[4096];
        format_text(base_compiler, sizeof(base_compiler), "%s/build/compiler", base_path);
        if (access(base_compiler, X_OK) != 0)
        {
            free(compiler);
            prepare_failure(1);
        }
    }
    if (!wavefront_target(root) || (base && !wavefront_target(base_path)))
    {
        free(compiler);
        prepare_failure(1);
    }
    report_driver_flags("head", root);
    if (base)
    {
        report_driver_flags("base", base_path);
    }
    const char* environment_path = require_env("GITHUB_ENV");
    FILE* environment = fopen(environment_path, "ab");
    if (environment == NULL || fprintf(environment, "BUSTER_COMPILER=%s\nBUSTER_BENCHMARK_BUILDS=%s\n", compiler, directory_path) < 0 ||
        fclose(environment) != 0)
    {
        free(compiler);
        prepare_failure(1);
    }
    FILE* outputs = fopen(output_path, "ab");
    long long elapsed = (long long)(time(NULL) - preparation_started);
    if (outputs == NULL || fprintf(outputs, "preparation_seconds=%lld\n", elapsed) < 0 || fclose(outputs) != 0)
    {
        free(compiler);
        prepare_failure(1);
    }
    free(compiler);
}

int main(int argc, char** argv)
{
    resolve_control();
    int index = 1;
    if (index < argc && strcmp(argv[index], "--source-root") == 0)
    {
        if (index + 1 >= argc)
        {
            exit(1);
        }
        if (realpath(argv[index + 1], root) == NULL)
        {
            exit(1);
        }
        index += 2;
    }
    else
    {
        format_text(root, sizeof(root), "%s", control);
    }
    const char* action = "prepare";
    size_t extra = 0;
    char** arguments = argv + index;
    if (index < argc)
    {
        action = argv[index];
        arguments = argv + index + 1;
        extra = (size_t)(argc - index - 1);
    }
    int result = 0;
    if (strcmp(action, "config-id") == 0)
    {
        if (extra != 1)
        {
            exit(1);
        }
        config_id(arguments[0]);
    }
    else if (strcmp(action, "cleanup") == 0)
    {
        if (extra != 1)
        {
            exit(1);
        }
        struct stat info;
        if (stat(arguments[0], &info) == 0)
        {
            result = cleanup_directory(arguments[0]) ? 0 : 1;
        }
    }
    else if (strcmp(action, "compiler") == 0)
    {
        if (extra != 1)
        {
            exit(1);
        }
        compiler_action(arguments[0]);
    }
    else if (strcmp(action, "driver-flags") == 0)
    {
        if (extra != 1 || !is_directory(arguments[0]))
        {
            exit(1);
        }
        printf("%s\n", driver_flags_source(arguments[0]));
    }
    else if (strcmp(action, "prepare") == 0)
    {
        if (extra != 0)
        {
            exit(1);
        }
        prepare_action();
    }
    else
    {
        fputs("usage: build-benchmarks [--source-root DIR] [prepare|cleanup DIRECTORY|config-id COMMIT|compiler DIR|driver-flags DIR]\n", stderr);
        exit(2);
    }
    return result;
}
