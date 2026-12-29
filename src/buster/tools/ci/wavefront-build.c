// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// CI's build of the wavefront engine's standalone programs (9700x.yml's Clang Static Analyzer job; docs/commands/
// wavefront.md), from the repository root:
//
//   ./build.sh print-host-flags | wavefront-build OUT
//
// compiles, at once and with the drivers' flags of src/buster/app/drivers.flags, buster-wf, buster-cc and wf_gates,
// and wf_memtrace and wf_bench, whose self-tests it runs. Standard input has the host's flags, each ended by a zero
// byte. Nothing it runs needs AVX-512. buster-cc is compiled and linked apart, as wf_gates builds it, so that its
// object's undefined symbols are checked in between against the glibc functions it may call before glibc has
// initialised (src/buster/app/cc_glibc.allow, #5465). Prints each program's log, and fails if any failed. CI
// tooling, with no vector path.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../dev/dbg_obj.h"
#include "../dev/driver_flags.h"

#define BUSTER_BUILD_ARGUMENTS 256

static const char* build_out;
static WfFlagList build_host;

typedef struct Command Command;
struct Command
{
    char* items[BUSTER_BUILD_ARGUMENTS];
    uint32_t count;
};

static void add(Command* command, const char* argument)
{
    if (command->count + 1 >= BUSTER_BUILD_ARGUMENTS)
    {
        fputs("wavefront-build: too many arguments\n", stderr);
        exit(1);
    }
    command->items[command->count] = (char*)argument;
    command->count += 1;
}

static void add_flags(Command* command, const WfFlagList* flags)
{
    for (uint32_t i = 0; i < flags->count; i += 1)
    {
        add(command, flags->items[i]);
    }
}

// A command of the arguments up to a null one.
static Command command_of(const char* first, ...)
{
    Command command = { 0 };
    va_list arguments;
    va_start(arguments, first);
    for (const char* argument = first; argument != NULL; argument = va_arg(arguments, const char*))
    {
        add(&command, argument);
    }
    va_end(arguments);
    return command;
}

static char* out_path(const char* name)
{
    char* path = NULL;
    if (asprintf(&path, "%s/%s", build_out, name) < 0)
    {
        fputs("wavefront-build: out of memory\n", stderr);
        exit(1);
    }
    return path;
}

// Runs the command, with its standard output into `output` where that isn't null: whether it succeeded.
static bool run(const Command* command, const char* output)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const int descriptor = output != NULL ? open(output, O_WRONLY | O_CREAT | O_TRUNC, 0666) : STDOUT_FILENO;
        if (descriptor >= 0 && (descriptor == STDOUT_FILENO || dup2(descriptor, STDOUT_FILENO) >= 0))
        {
            execvp(command->items[0], command->items);
        }
        fprintf(stderr, "wavefront-build: can't run %s: %s\n", command->items[0], strerror(errno));
        _exit(127);
    }
    int status = -1;
    pid_t waited = -1;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    }
    while (waited < 0 && child > 0 && errno == EINTR);
    return waited == child && child > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static WfDriverFlags driver_flags(const char* driver)
{
    // The words of the driver's lists stay in it.
    static char text[65536];
    WfDriverFlags flags;
    if (!wf_driver_flags_read(BUSTER_WF_DRIVER_FLAGS_PATH, text, sizeof(text)) || !wf_driver_flags_parse(text, driver, &flags))
    {
        fprintf(stderr, "wavefront-build: can't read %s's flags in %s\n", driver, BUSTER_WF_DRIVER_FLAGS_PATH);
        exit(1);
    }
    return flags;
}

static bool build_wf(void)
{
    const WfDriverFlags flags = driver_flags("buster-wf");
    Command compile = command_of("clang", NULL);
    add_flags(&compile, &build_host);
    add_flags(&compile, &flags.compile);
    add(&compile, "-Isrc");
    add(&compile, "src/tests/compiler/driver.c");
    add(&compile, "-o");
    add(&compile, out_path("buster-wf"));
    add_flags(&compile, &flags.link);
    return run(&compile, NULL);
}

// Whether `symbols`, what `nm -u` printed, names only functions of the allowlist (and optional `defined`, what `nm
// --defined-only` printed for the companion plain object); prints the others.
static bool allowed_symbols(const char* symbols, const char* allowlist, const char* defined)
{
    static char allowed[8192][256];
    uint32_t count = 0;
    char line[1024];
    FILE* file = fopen(allowlist, "r");
    bool read = file != NULL;
    while (read && fgets(line, sizeof(line), file) != NULL)
    {
        line[strcspn(line, "\n")] = 0;
        if (line[0] != 0 && line[0] != '#')
        {
            read = count < 8192;
            if (read)
            {
                snprintf(allowed[count], sizeof(allowed[count]), "%.255s", line);
                count += 1;
            }
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    if (read && defined != NULL)
    {
        file = fopen(defined, "r");
        read = file != NULL;
        while (read && fgets(line, sizeof(line), file) != NULL)
        {
            char name[512] = "";
            if (sscanf(line, "%*s %*s %511s", name) == 1)
            {
                read = count < 8192;
                if (read)
                {
                    snprintf(allowed[count], sizeof(allowed[count]), "%.255s", name);
                    count += 1;
                }
            }
        }
        if (file != NULL)
        {
            fclose(file);
        }
    }
    file = read ? fopen(symbols, "r") : NULL;
    read = file != NULL;
    uint32_t others = 0;
    while (read && fgets(line, sizeof(line), file) != NULL)
    {
        char name[512] = "";
        const bool symbol = sscanf(line, "%*s %511s", name) == 1;
        bool found = !symbol;
        for (uint32_t i = 0; !found && i < count; i += 1)
        {
            found = strcmp(allowed[i], name) == 0;
        }
        if (!found)
        {
            printf("%s%s\n", others == 0 ? "::error title=buster-cc start-up::wf_cc.o asks glibc for functions os.h does not gate:\n" : "", name);
            others += 1;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return read && others == 0;
}

static bool build_wf_cc(void)
{
    const WfDriverFlags flags = driver_flags("buster-cc");
    char* object = out_path("wf_cc.o");
    char* dbg_raw = out_path("wf_cc_dbg_raw.o");
    char* dbg_object = out_path("wf_cc_dbg.o");
    char* symbols = out_path("wf_cc.symbols");
    char* defined = out_path("wf_cc.defined");
    char* dbg_symbols = out_path("wf_cc_dbg.symbols");
    Command compile = command_of("clang", NULL);
    add_flags(&compile, &build_host);
    add_flags(&compile, &flags.compile);
    add(&compile, "-Isrc");
    add(&compile, "-c");
    add(&compile, "src/buster/app/cc.c");
    add(&compile, "-o");
    add(&compile, object);
    Command compile_dbg = command_of("clang", NULL);
    add_flags(&compile_dbg, &build_host);
    add_flags(&compile_dbg, &flags.compile);
    add(&compile_dbg, "-DBUSTER_WF_DBG=1");
    add(&compile_dbg, "-Isrc");
    add(&compile_dbg, "-c");
    add(&compile_dbg, "src/buster/app/cc.c");
    add(&compile_dbg, "-o");
    add(&compile_dbg, dbg_raw);
    const Command undefined = command_of("nm", "-u", object, NULL);
    const Command plain_defined = command_of("nm", "--defined-only", object, NULL);
    const Command dbg_undefined = command_of("nm", "-u", dbg_object, NULL);
    Command link = command_of("clang", object, dbg_object, "-o", out_path("buster-cc"), NULL);
    add_flags(&link, &flags.link);
    char err[256] = "";
    bool ok = run(&compile, NULL) && run(&compile_dbg, NULL);
    if (ok && !wf_dbg_rename_obj(dbg_raw, dbg_object, err, sizeof(err)))
    {
        fprintf(stderr, "wavefront-build: %s\n", err);
        ok = false;
    }
    return ok && run(&undefined, symbols) && allowed_symbols(symbols, "src/buster/app/cc_glibc.allow", NULL) &&
           run(&plain_defined, defined) && run(&dbg_undefined, dbg_symbols) &&
           allowed_symbols(dbg_symbols, "src/buster/app/cc_glibc.allow", defined) && run(&link, NULL);
}

static bool build_wf_gates(void)
{
    const Command compile = command_of("clang", "-O2", "-Wall", "-Wextra", "-Werror", "src/tests/compiler/gates.c", "-o", out_path("wf_gates"), NULL);
    return run(&compile, NULL);
}

// The data-movement tracer (#5687), which nothing else builds: its harness's self-test is plain C on a made-up trace, and
// its stage-marked driver, app/cc.c with the engine's trace hooks, is checked with -fsyntax-only, so that an engine
// rename it depends on fails here.
static bool build_wf_memtrace(void)
{
    char* tool = out_path("wf_memtrace");
    const Command compile = command_of("clang", "-O2", "-Wall", "-Wextra", "-Werror", "src/buster/tools/dev/memtrace.c", "-o", tool, NULL);
    const Command test = command_of(tool, "--self-test", NULL);
    const WfDriverFlags flags = driver_flags("buster-cc");
    Command check = command_of("clang", NULL);
    add_flags(&check, &build_host);
    add_flags(&check, &flags.compile);
    add(&check, "-Isrc");
    add(&check, "-Wno-unused-function");
    add(&check, "-fsyntax-only");
    add(&check, "src/buster/tools/dev/memtrace_cc.c");
    return run(&compile, NULL) && run(&test, NULL) && run(&check, NULL);
}

// The benchmark tool (#5936): the other jobs that build it only time with it.
static bool build_wf_bench(void)
{
    char* tool = out_path("wf_bench");
    const Command compile = command_of("clang", "-O2", "-Wall", "-Wextra", "-Werror", "src/buster/tools/dev/bench.c", "-o", tool, "-lm", NULL);
    const Command test = command_of(tool, "--self-test", NULL);
    return run(&compile, NULL) && run(&test, NULL);
}

static bool read_host_flags(void)
{
    static char text[65536];
    const size_t length = fread(text, 1, sizeof(text), stdin);
    bool valid = length != 0 && length < sizeof(text) && text[length - 1] == 0;
    for (size_t at = 0; valid && at < length; at += strlen(text + at) + 1)
    {
        valid = build_host.count < BUSTER_WF_DRIVER_FLAGS_MAX;
        if (valid)
        {
            build_host.items[build_host.count] = text + at;
            build_host.count += 1;
        }
    }
    return valid;
}

static void print_file(const char* path)
{
    FILE* file = fopen(path, "r");
    char block[4096];
    size_t got = 1;
    while (file != NULL && got != 0)
    {
        got = fread(block, 1, sizeof(block), file);
        fwrite(block, 1, got, stdout);
    }
    if (file != NULL)
    {
        fclose(file);
    }
}

int main(int argc, char** argv)
{
    static const struct
    {
        const char* name;
        bool (*build)(void);
    } programs[] = {
        { "buster-wf", build_wf },
        { "buster-cc", build_wf_cc },
        { "wf_gates", build_wf_gates },
        { "wf_memtrace", build_wf_memtrace },
        { "wf_bench", build_wf_bench },
    };
    enum
    {
        PROGRAMS = sizeof(programs) / sizeof(programs[0])
    };
    int result = 2;
    if (argc != 2)
    {
        fputs("usage: ./build.sh print-host-flags | wavefront-build OUT\n", stderr);
    }
    else if (!read_host_flags())
    {
        fputs("wavefront-build: no host flags on standard input\n", stderr);
    }
    else
    {
        build_out = argv[1];
        mkdir(build_out, 0777);
        result = 0;
        pid_t children[PROGRAMS];
        for (uint32_t i = 0; i < PROGRAMS; i += 1)
        {
            char* log = out_path(programs[i].name);
            char* path = NULL;
            if (asprintf(&path, "%s.log", log) < 0)
            {
                path = NULL;
            }
            fflush(NULL);
            children[i] = path != NULL ? fork() : -1;
            if (children[i] == 0)
            {
                const int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                const bool ready = descriptor >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
                const bool built = ready && programs[i].build();
                fflush(NULL);
                _exit(built ? 0 : 1);
            }
            free(log);
            free(path);
        }
        for (uint32_t i = 0; i < PROGRAMS; i += 1)
        {
            int status = -1;
            const bool waited = children[i] > 0 && waitpid(children[i], &status, 0) == children[i];
            const bool built = waited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
            char log[PATH_MAX];
            snprintf(log, sizeof(log), "%s/%s.log", build_out, programs[i].name);
            printf(built ? "%s: built\n" : "::error title=Wavefront build failed::%s did not build or failed its checks\n", programs[i].name);
            print_file(log);
            result = built ? result : 1;
        }
    }
    return result;
}
