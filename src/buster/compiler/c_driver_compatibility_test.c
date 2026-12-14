// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Real CC invocations for #1113, shared by test-checker-driver and a standalone developer harness. No production
// helpers are reused as the oracle: Clang supplies dependency rules, GNU make consumes escaping, and ELF headers
// plus execution check the requested link modes. Each process has a private fixture directory and bounded captures.
// #891's separately compiled target-feature fixtures compare complete Clang diagnostics for nested emission entry points.
#ifdef BUSTER_DRIVER_COMPAT_STANDALONE
#define _GNU_SOURCE
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <elf.h>

#include "c_driver_compatibility_test.h"

static void cc_compat_expect(CCCompatibilityTest* test, bool good, const char* name)
{
    test->checks += 1;
    test->failures += !good;
    if (!good)
    {
        fprintf(stderr, "CC compatibility: FAIL: %s\n", name);
    }
}

static bool cc_compat_write(CCCompatibilityTest* test, const char* name, const char* text)
{
    char path[PATH_MAX];
    const int named = snprintf(path, sizeof(path), "%s/%s", test->directory, name);
    FILE* stream = named > 0 && (size_t)named < sizeof(path) ? fopen(path, "wb") : NULL;
    bool result = stream != NULL;
    if (stream != NULL)
    {
        const size_t length = strlen(text);
        const bool written = fwrite(text, 1, length, stream) == length;
        result = fclose(stream) == 0 && written;
    }
    return result;
}

static char* cc_compat_read(CCCompatibilityTest* test, const char* name)
{
    char path[PATH_MAX];
    const int named = snprintf(path, sizeof(path), "%s/%s", test->directory, name);
    FILE* stream = named > 0 && (size_t)named < sizeof(path) ? fopen(path, "rb") : NULL;
    struct stat status;
    char* result = NULL;
    if (stream != NULL && fstat(fileno(stream), &status) == 0 && status.st_size >= 0 && status.st_size < (16 << 20))
    {
        result = calloc((size_t)status.st_size + 1, 1);
        if (result != NULL && fread(result, 1, (size_t)status.st_size, stream) != (size_t)status.st_size)
        {
            free(result);
            result = NULL;
        }
    }
    if (stream != NULL)
    {
        fclose(stream);
    }
    return result;
}

static CCCompatibilityRun cc_compat_run(CCCompatibilityTest* test, const char* program, const char* input, const char* const* arguments)
{
    CCCompatibilityRun result = { .status = -1 };
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        bool ready = chdir(test->directory) == 0;
        const int in = ready ? open(input != NULL ? input : "/dev/null", O_RDONLY) : -1;
        const int out = ready ? open("capture.out", O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
        const int err = ready ? open("capture.err", O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
        ready = ready && in >= 0 && out >= 0 && err >= 0 && dup2(in, 0) >= 0 && dup2(out, 1) >= 0 && dup2(err, 2) >= 0;
        if (ready)
        {
            close(in);
            close(out);
            close(err);
            char* argv[64] = { (char*)program };
            uint32_t count = 1;
            for (uint32_t i = 0; arguments[i] != NULL && count < 63; i += 1)
            {
                argv[count++] = (char*)arguments[i];
            }
            execvp(program, argv);
        }
        _exit(126);
    }
    int status = 0;
    pid_t waited;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    }
    while (waited < 0 && child > 0 && errno == EINTR);
    if (waited == child && child > 0 && WIFEXITED(status))
    {
        result.status = WEXITSTATUS(status);
        result.output = cc_compat_read(test, "capture.out");
        result.errors = cc_compat_read(test, "capture.err");
    }
    return result;
}

static void cc_compat_release(CCCompatibilityRun* run)
{
    free(run->output);
    free(run->errors);
    *run = (CCCompatibilityRun){ .status = -1 };
}

#ifdef BUSTER_DRIVER_COMPAT_STANDALONE
#include "c_check_target_feature_emission_test.c"
#endif

#include "c_driver_warning_options_test.c"

// GCC inserts empty lines before -MP rules while Clang does not. Ignore only empty physical lines at line starts;
// preserve every other byte, notably escaped filename spaces/tabs and raw -MT expressions. These bounded oracle
// cases fit a single Clang rule line, so line wrapping needs no normalization.
static bool cc_compat_rule_equal(const char* a, const char* b)
{
    bool result = a != NULL && b != NULL;
    bool line_start = true;
    while (result)
    {
        if (line_start)
        {
            while (*a == '\n')
            {
                a += 1;
            }
            while (*b == '\n')
            {
                b += 1;
            }
        }
        result = *a == *b;
        if (!result || *a == 0)
        {
            break;
        }
        line_start = *a == '\n';
        a += 1;
        b += 1;
    }
    return result;
}

static void cc_compat_oracle(CCCompatibilityTest* test, const char* name, const char* input, const char* const* arguments, const char* depfile)
{
    char destination[PATH_MAX];
    if (depfile != NULL)
    {
        snprintf(destination, sizeof(destination), "%s/%s", test->directory, depfile);
        unlink(destination);
    }
    CCCompatibilityRun ours = cc_compat_run(test, test->compiler, input, arguments);
    char* our_rule = depfile != NULL ? cc_compat_read(test, depfile) : NULL;
    if (depfile != NULL)
    {
        unlink(destination);
    }
    CCCompatibilityRun oracle = cc_compat_run(test, test->clang, input, arguments);
    char* their_rule = depfile != NULL ? cc_compat_read(test, depfile) : NULL;
    const char* a = depfile != NULL ? our_rule : ours.output;
    const char* b = depfile != NULL ? their_rule : oracle.output;
    const bool equal = ours.status == 0 && oracle.status == 0 && cc_compat_rule_equal(a, b);
    cc_compat_expect(test, equal, name);
    if (!equal)
    {
        fprintf(stderr, "  buster status %d, clang status %d\n  buster: %s\n  clang: %s\n  diagnostics: %s\n", ours.status, oracle.status,
                a != NULL ? a : "(missing)", b != NULL ? b : "(missing)", ours.errors != NULL ? ours.errors : "(missing)");
    }
    free(our_rule);
    free(their_rule);
    cc_compat_release(&ours);
    cc_compat_release(&oracle);
}

static void cc_compat_failure(CCCompatibilityTest* test, const char* name, const char* input, const char* const* arguments)
{
    const bool prepared = cc_compat_write(test, "keep.d", "previous dependency output\n");
    CCCompatibilityRun run = cc_compat_run(test, test->compiler, input, arguments);
    char* kept = cc_compat_read(test, "keep.d");
    cc_compat_expect(test, prepared && run.status != 0 && kept != NULL && strcmp(kept, "previous dependency output\n") == 0, name);
    free(kept);
    cc_compat_release(&run);
}

// Dependency-only -o belongs to publication, including when -MF selects another path (#4222). Neither output may
// be removed by primary-output cleanup, before or after a successful preprocessing run.
static void cc_compat_dependency_only_failures(CCCompatibilityTest* test)
{
    static const char* const modes[] = { "-M", "-MM" };
    static const char* const names[] = { "-o", "-MF", "-o then -MF", "-MF then -o" };
    static const char* const destinations[][5] = {
        { "-o", "keep.d", NULL },
        { "-MF", "keep.d", NULL },
        { "-o", "keep.d", "-MF", "named.d", NULL },
        { "-MF", "named.d", "-o", "keep.d", NULL },
    };
    for (uint32_t mode = 0; mode < sizeof(modes) / sizeof(modes[0]); mode += 1)
    {
        for (uint32_t destination = 0; destination < sizeof(destinations) / sizeof(destinations[0]); destination += 1)
        {
            for (uint32_t failure = 0; failure < 2; failure += 1)
            {
                const bool prepared = cc_compat_write(test, "keep.d", "previous dependency output\n") &&
                                      cc_compat_write(test, "named.d", "previous named output\n");
                const char* arguments[10] = {
                    modes[mode],
                    failure == 0 ? "missing.c" : "a.c",
                    "-MT",
                    failure == 0 ? "output" : "bad\ntarget",
                };
                uint32_t count = 4;
                for (uint32_t i = 0; destinations[destination][i] != NULL; i += 1)
                {
                    arguments[count++] = destinations[destination][i];
                }
                arguments[count] = NULL;
                CCCompatibilityRun run = cc_compat_run(test, test->compiler, NULL, arguments);
                char* kept = cc_compat_read(test, "keep.d");
                char* named = cc_compat_read(test, "named.d");
                const bool preserved = prepared && run.status == 1 && kept != NULL && named != NULL &&
                                       strcmp(kept, "previous dependency output\n") == 0 && strcmp(named, "previous named output\n") == 0;
                char name[192];
                snprintf(name, sizeof(name), "%s with %s preserves both files after %s failure", modes[mode], names[destination],
                         failure == 0 ? "preprocessing" : "rule construction");
                cc_compat_expect(test, preserved, name);
                if (!preserved)
                {
                    fprintf(stderr, "  status %d, keep.d: %s, named.d: %s, diagnostics: %s\n", run.status,
                            kept != NULL ? kept : "(missing)", named != NULL ? named : "(missing)", run.errors != NULL ? run.errors : "(missing)");
                }
                free(kept);
                free(named);
                cc_compat_release(&run);
            }
        }
    }
}

// A temporary sibling must not add characters to a destination basename. Exercise both sides of the old 11-byte
// suffix boundary and the directory's actual limit, then a default .d derived from a maximum-length object name.
static void cc_compat_long_depfiles(CCCompatibilityTest* test)
{
    const long limit = pathconf(test->directory, _PC_NAME_MAX);
    const bool supported = limit >= 12 && limit < PATH_MAX - 16;
    cc_compat_expect(test, supported, "query a usable directory component limit");
    if (supported)
    {
        const size_t lengths[] = { (size_t)limit - 11, (size_t)limit - 10, (size_t)limit };
        char name[PATH_MAX];
        for (uint32_t i = 0; i < 3; i += 1)
        {
            const size_t prefix = i == 0 ? 0 : 4;
            memcpy(name, "out/", prefix);
            memset(name + prefix, 'a' + (int)i, lengths[i]);
            name[prefix + lengths[i]] = 0;
            const char* const args[] = { "-M", "-MF", name, "a.c", NULL };
            cc_compat_oracle(test, "long explicit -MF matches Clang", NULL, args, name);
            const bool prepared = cc_compat_write(test, name, "old dependency\n");
            const char* const failure[] = { "-M", "-MF", name, "missing.c", NULL };
            CCCompatibilityRun run = cc_compat_run(test, test->compiler, NULL, failure);
            char* old = cc_compat_read(test, name);
            cc_compat_expect(test, prepared && run.status != 0 && old != NULL && strcmp(old, "old dependency\n") == 0,
                             "failure preserves a long existing depfile");
            free(old);
            cc_compat_release(&run);
        }
        char object[PATH_MAX];
        char depfile[PATH_MAX];
        memcpy(object, "out/", 4);
        memset(object + 4, 'z', (size_t)limit - 2);
        memcpy(object + 4 + (size_t)limit - 2, ".o", 3);
        memcpy(depfile, object, 4 + (size_t)limit + 1);
        depfile[4 + (size_t)limit - 1] = 'd';
        // Keep the rule target short so Clang's long-line wrapping is not part of this filename test.
        const char* const args[] = { "-c", "-MMD", "-MT", "unit.o", "a.c", "-o", object, NULL };
        cc_compat_oracle(test, "maximum-length default .d matches Clang", NULL, args, depfile);
    }
}

// #4744: each spelling a header is reached by is its own prerequisite, as clang lists them (inc/b.h and
// sub/../inc/b.h are two; the same spelling again, leading "./" dropped, is one), by -M/-MM and in -MMD's depfile.
static void cc_compat_dependency_spellings(CCCompatibilityTest* test)
{
    char path[PATH_MAX];
    bool prepared = snprintf(path, sizeof(path), "%s/inc", test->directory) > 0 && (mkdir(path, 0755) == 0 || errno == EEXIST);
    prepared = prepared && snprintf(path, sizeof(path), "%s/sub", test->directory) > 0 && (mkdir(path, 0755) == 0 || errno == EEXIST);
    prepared = prepared && cc_compat_write(test, "inc/b.h", "#define BSPELL 1\n");
    prepared = prepared && cc_compat_write(test, "spell.c",
                                           "#include \"inc/b.h\"\n#include \"sub/../inc/b.h\"\n#include \"./inc/b.h\"\nint spell_value = BSPELL;\n");
    prepared = prepared && cc_compat_write(test, "spell2.c", "#include \"inc/b.h\"\n#include \"inc/b.h\"\nint spell2_value = BSPELL;\n");
    cc_compat_expect(test, prepared, "dependency spelling fixtures written");
    if (prepared)
    {
        static const char* const modes[] = { "-M", "-MM" };
        for (uint32_t m = 0; m < 2; m += 1)
        {
            const char* const spell[] = { modes[m], "spell.c", NULL };
            cc_compat_oracle(test, "dependency spellings match Clang", NULL, spell, NULL);
            const char* const again[] = { modes[m], "spell2.c", NULL };
            cc_compat_oracle(test, "repeated dependency spelling matches Clang", NULL, again, NULL);
        }
        const char* const depfile[] = { "-c", "-MMD", "spell.c", "-o", "spell.o", NULL };
        cc_compat_oracle(test, "dependency spellings in a depfile match Clang", NULL, depfile, "spell.d");
    }
}

#if !defined(BUSTER_DRIVER_COMPAT_STANDALONE) && !defined(BUSTER_DRIVER_MIXED_STANDALONE)
// Force the exact random suffix ABCDEF in the name comparison: neither destination may equal its chosen temporary,
// regardless of what mkstemp draws. Then force a real close/write failure after creation with RLIMIT_FSIZE.
static void cc_compat_publication_failure(CCCompatibilityTest* test)
{
    const char* const names[] = { ".tmp.ABCDEF", ".tmq.ABCDEF" };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        char candidate[12];
        memcpy(candidate, dependency_temporary_template(names[i]), sizeof(candidate));
        memcpy(candidate + 5, "ABCDEF", 6);
        cc_compat_expect(test, strcmp(candidate, names[i]) != 0, "temporary and destination cannot collide for a chosen suffix");
    }
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/out/rollback.d", test->directory);
    const bool prepared = cc_compat_write(test, "out/rollback.d", "previous dependency output\n");
    const pid_t child = fork();
    if (child == 0)
    {
        struct rlimit limit = { .rlim_cur = 0, .rlim_max = 0 };
        const bool ready = signal(SIGXFSZ, SIG_IGN) != SIG_ERR && setrlimit(RLIMIT_FSIZE, &limit) == 0;
        char data[8192] = { 0 };
        const DependencyOutput output = { .path = path, .bytes = { .pointer = data, .length = sizeof(data) } };
        FILE* errors = fopen("/dev/null", "w");
        const bool failed = ready && errors != NULL && !dependency_publish(&output, errors);
        if (errors != NULL)
        {
            fclose(errors);
        }
        _exit(failed ? 0 : 1);
    }
    int status = 0;
    pid_t waited;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    }
    while (waited < 0 && child > 0 && errno == EINTR);
    char* old = cc_compat_read(test, "out/rollback.d");
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/out", test->directory);
    DIR* dir = opendir(directory);
    bool clean = dir != NULL;
    struct dirent* entry;
    while (dir != NULL && (entry = readdir(dir)) != NULL)
    {
        clean &= strncmp(entry->d_name, ".tmp.", 5) != 0 && strncmp(entry->d_name, ".tmq.", 5) != 0;
    }
    if (dir != NULL)
    {
        closedir(dir);
    }
    cc_compat_expect(test, prepared && waited == child && child > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
                           old != NULL && strcmp(old, "previous dependency output\n") == 0 && clean,
                     "write or close failure preserves the old depfile and removes its temporary");
    free(old);
}
#endif

static bool cc_compat_elf(CCCompatibilityTest* test, const char* name, uint16_t type, bool interpreter)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", test->directory, name);
    FILE* file = fopen(path, "rb");
    Elf64_Ehdr header = { 0 };
    bool result = file != NULL && fread(&header, 1, sizeof(header), file) == sizeof(header) && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 &&
                  header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_type == type && header.e_phentsize == sizeof(Elf64_Phdr) && header.e_phoff < LONG_MAX;
    bool found = false;
    if (result)
    {
        result = fseek(file, (long)header.e_phoff, SEEK_SET) == 0;
        for (uint16_t i = 0; result && i < header.e_phnum; i += 1)
        {
            Elf64_Phdr program;
            result = fread(&program, 1, sizeof(program), file) == sizeof(program);
            found |= result && program.p_type == PT_INTERP;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return result && found == interpreter;
}

#include "c_driver_response_test.c"
#include "c_driver_no_pie_test.c"

static void cc_compat_cleanup(CCCompatibilityTest* test)
{
    // The fixture owns only these flat subdirectories. No shell, recursive traversal or caller-provided path.
    const char* names[] = { "sys", "inc", "out", "" };
    for (uint32_t d = 0; d < sizeof(names) / sizeof(names[0]); d += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", test->directory, names[d]);
        DIR* directory = opendir(path);
        struct dirent* entry;
        while (directory != NULL && (entry = readdir(directory)) != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char file[PATH_MAX];
                const int length = snprintf(file, sizeof(file), "%s/%s", path, entry->d_name);
                if (length > 0 && (size_t)length < sizeof(file))
                {
                    unlink(file);
                }
            }
        }
        if (directory != NULL)
        {
            closedir(directory);
        }
        rmdir(path);
    }
}

// These preprocessing-only fixtures have no string literals or whitespace-sensitive token boundaries. Compare their
// independent expected spellings with Clang and both Buster kernels, ignoring only printer whitespace.
static bool cc_compat_language_output(const char* text, const char* expected)
{
    bool result = text != NULL;
    for (size_t i = 0; result && text[i] != 0; i += 1)
    {
        const char byte = text[i];
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r' && byte != '\f' && byte != '\v')
        {
            result = *expected != 0 && byte == *expected;
            expected += result;
        }
    }
    return result && *expected == 0;
}

static void cc_compat_language_expect(CCCompatibilityTest* test, const char* name, const char* variant, const CCCompatibilityRun* run, const char* expected)
{
    char label[256];
    snprintf(label, sizeof(label), "%s (%s)", name, variant);
    const bool good = run->status == 0 && cc_compat_language_output(run->output, expected);
    cc_compat_expect(test, good, label);
    if (!good)
    {
        fprintf(stderr, "  %s status %d\n  stdout: %s\n  stderr: %s\n", variant, run->status,
                run->output != NULL ? run->output : "(missing)", run->errors != NULL ? run->errors : "(missing)");
    }
}

// A raw forced header may be skipped without pushing a context. Later ordinary forced headers still start at level 1.
static void cc_compat_forced_include_depth(CCCompatibilityTest* test)
{
    static const struct { const char* raw; const char* oracle; } headers[] = {
        { "once\"1616.h", "oracle-once1616.h" },
        { "guard\"1616.h", "oracle-guard1616.h" },
        { "plain\"1616.h", "oracle-plain1616.h" },
    };
    const bool written = cc_compat_write(test, "once\"1616.h", "#pragma once\n#if __INCLUDE_LEVEL__ != 1\n#error raw_depth\n#endif\n#define RAW_VISITED_1616 1\n") &&
                         cc_compat_write(test, "guard\"1616.h", "#ifndef RAW_GUARD_1616\n#define RAW_GUARD_1616\n#if __INCLUDE_LEVEL__ != 1\n#error raw_depth\n#endif\n#define RAW_VISITED_1616 1\n#endif\n") &&
                         cc_compat_write(test, "plain\"1616.h", "#if __INCLUDE_LEVEL__ != 1\n#error raw_depth\n#endif\n#define RAW_VISITED_1616 1\n") &&
                         cc_compat_write(test, "depth1616.h", "#if __INCLUDE_LEVEL__ != 1\n#error safe_depth\n#endif\n#include \"depth-child1616.h\"\n") &&
                         cc_compat_write(test, "depth-child1616.h", "#if __INCLUDE_LEVEL__ != 2\n#error child_depth\n#endif\n") &&
                         cc_compat_write(test, "forced1616.c", "#if __INCLUDE_LEVEL__ != 0\n#error main_depth\n#endif\n#ifndef RAW_VISITED_1616\n#error missing_raw_header\n#endif\nint forced_depth1616=RAW_VISITED_1616;\n");
    // Clang pastes -include operands into quoted directives and cannot spell these raw names. Give only its
    // oracle route a safe hard link to the same inode; Buster must still open the original quote-named file.
    bool ready = written;
    for (uint32_t h = 0; ready && h < sizeof(headers) / sizeof(headers[0]); h += 1)
    {
        char raw[PATH_MAX];
        char oracle[PATH_MAX];
        const int raw_length = snprintf(raw, sizeof(raw), "%s/%s", test->directory, headers[h].raw);
        const int oracle_length = snprintf(oracle, sizeof(oracle), "%s/%s", test->directory, headers[h].oracle);
        struct stat raw_status;
        struct stat oracle_status;
        ready = raw_length > 0 && (size_t)raw_length < sizeof(raw) &&
                oracle_length > 0 && (size_t)oracle_length < sizeof(oracle) &&
                link(raw, oracle) == 0 && stat(raw, &raw_status) == 0 && stat(oracle, &oracle_status) == 0 &&
                raw_status.st_dev == oracle_status.st_dev && raw_status.st_ino == oracle_status.st_ino;
    }
    cc_compat_expect(test, ready, "raw forced-include depth fixtures and same-inode oracle aliases are written");
    for (uint32_t h = 0; ready && h < sizeof(headers) / sizeof(headers[0]); h += 1)
    {
        for (uint32_t action = 0; action < 2; action += 1)
        {
            for (uint32_t route = 0; route < (action == 0 ? 3u : 2u); route += 1)
            {
                const char* header = route == 0 ? headers[h].oracle : headers[h].raw;
                const char* arguments[16] = { "-std=gnu17", action != 0 ? "-E" : "-fsyntax-only" };
                uint32_t used = 2;
                if (action != 0)
                {
                    arguments[used++] = "-P";
                }
                arguments[used++] = "-include";
                arguments[used++] = header;
                arguments[used++] = "-include";
                arguments[used++] = header;
                arguments[used++] = "-include";
                arguments[used++] = "depth1616.h";
                arguments[used++] = "forced1616.c";
                if (route == 2)
                {
                    arguments[used++] = "--scalar";
                }
                arguments[used] = NULL;
                CCCompatibilityRun run = cc_compat_run(test, route == 0 ? test->clang : test->compiler, NULL, arguments);
                const char* expected = action != 0 ? "intforced_depth1616=1;" : "";
                const bool good = run.status == 0 && run.errors != NULL && run.errors[0] == 0 &&
                                  cc_compat_language_output(run.output, expected);
                char description[256];
                snprintf(description, sizeof(description), "repeated %s preserves later include levels, action %u route %u", headers[h].raw, action, route);
                cc_compat_expect(test, good, description);
                if (!good)
                {
                    fprintf(stderr, "  status %d\n  stdout: %s\n  stderr: %s\n", run.status,
                            run.output != NULL ? run.output : "(missing)", run.errors != NULL ? run.errors : "(missing)");
                }
                cc_compat_release(&run);
            }
        }
    }
}

// -E on a file with an error (#4852): clang prints the recovered token stream to standard output and fails; ours
// prints the same stream (compared ignoring printer whitespace) and fails.
static void cc_compat_preprocess_on_error(CCCompatibilityTest* test)
{
    const bool written = cc_compat_write(test, "error4852.c", "#define V4852 3\nint a4852 = V4852;\n#error oops4852\nint b4852 = V4852;\n");
    cc_compat_expect(test, written, "-E on error fixture is written");
    const char* const arguments[] = { "-E", "-P", "error4852.c", NULL };
    CCCompatibilityRun ours = cc_compat_run(test, test->compiler, NULL, arguments);
    CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, arguments);
    const bool good = written && ours.status != 0 && oracle.status != 0 && cc_compat_language_output(ours.output, "inta4852=3;intb4852=3;") &&
                      cc_compat_language_output(oracle.output, "inta4852=3;intb4852=3;");
    cc_compat_expect(test, good, "-E prints the recovered stream on an error, as clang does");
    if (!good)
    {
        fprintf(stderr, "  buster status %d, clang status %d\n  buster stdout: %s\n  clang stdout: %s\n", ours.status, oracle.status,
                ours.output != NULL ? ours.output : "(missing)", oracle.output != NULL ? oracle.output : "(missing)");
    }
    cc_compat_release(&ours);
    cc_compat_release(&oracle);
}

// -H (#1380) against clang's standard error, byte for byte: nested headers (one through a directory of its own), a
// guarded one and a #pragma once one included twice (shown once each), an unguarded one twice (shown twice), and an
// -include file whose own include clang doesn't show either; by -E, and by -fsyntax-only and -c on both paths. A #warning in
// a nested header must come between the header lines as clang's does by -E; the checker's driver collects the
// preprocessor's diagnostics, so there the lines come first (pp_show_include), and only the lines are compared.
static void cc_compat_show_includes(CCCompatibilityTest* test)
{
    const bool written = cc_compat_write(test, "inc/show1380-a.h", "#include \"show1380-b.h\"\n#include \"show1380-b.h\"\nint show_a;\n") &&
                         cc_compat_write(test, "inc/show1380-b.h", "int show_b;\n") &&
                         cc_compat_write(test, "show1380-guard.h", "#ifndef SHOW1380_GUARD\n#define SHOW1380_GUARD\n#include \"show1380-once.h\"\nint show_guard;\n#endif\n") &&
                         cc_compat_write(test, "show1380-once.h", "#pragma once\nint show_once;\n") &&
                         cc_compat_write(test, "show1380-forced.h", "#include \"show1380-once.h\"\n#define SHOW1380_FORCED 1\n") &&
                         cc_compat_write(test, "show1380-warn.h", "#include \"inc/show1380-b.h\"\n#warning show1380\n#include \"inc/show1380-b.h\"\n") &&
                         cc_compat_write(test, "show1380.c", "#include \"inc/show1380-a.h\"\n#include \"show1380-guard.h\"\n#include \"show1380-guard.h\"\n#include \"show1380-once.h\"\nint show_main;\n") &&
                         cc_compat_write(test, "show1380-warn.c", "#include \"show1380-guard.h\"\n#include \"show1380-warn.h\"\nint show_warn;\n");
    cc_compat_expect(test, written, "-H fixtures are written");
    static const char* const actions[][2] = {
        { "-E", "-P" },
        { "-fsyntax-only", NULL },
        { "-c", NULL },
    };
    for (uint32_t source = 0; written && source < 3; source += 1)
    {
        for (uint32_t action = 0; action < 3; action += 1)
        {
            for (uint32_t route = 0; route < (action == 0 ? 2u : 3u); route += 1)
            {
                const char* arguments[16] = { "-std=gnu17", "-H", actions[action][0] };
                uint32_t used = 3;
                if (actions[action][1] != NULL)
                {
                    arguments[used++] = actions[action][1];
                }
                if (action == 2)
                {
                    arguments[used++] = "-o";
                    arguments[used++] = "output1380.o";
                }
                if (source == 1)
                {
                    arguments[used++] = "-include";
                    arguments[used++] = "show1380-forced.h";
                }
                arguments[used++] = source == 2 ? "show1380-warn.c" : "show1380.c";
                arguments[used] = NULL;
                CCCompatibilityRun clang = cc_compat_run(test, test->clang, NULL, arguments);
                if (route == 2)
                {
                    arguments[used++] = "--scalar";
                    arguments[used] = NULL;
                }
                CCCompatibilityRun ours = cc_compat_run(test, route == 0 ? test->clang : test->compiler, NULL, arguments);
                // The header lines, and by -E the #warning's place among them as a line "warning"; the warning's
                // own text (its option, its caret, the summary) is the diagnostics' tests'. Away from -E, our
                // diagnostics follow the header lines: compare the lines alone.
                bool good = clang.status == 0 && ours.status == 0 && clang.errors != NULL && ours.errors != NULL;
                char* lines[2] = { clang.errors, ours.errors };
                for (uint32_t side = 0; good && side < 2; side += 1)
                {
                    char* write = lines[side];
                    for (const char* read = lines[side]; *read != 0;)
                    {
                        const char* end = strchr(read, '\n');
                        const size_t length = end != NULL ? (size_t)(end - read) + 1 : strlen(read);
                        const char* warning = strstr(read, "warning: show1380");
                        const size_t dots = strspn(read, ".");
                        if (dots != 0 && read[dots] == ' ')
                        {
                            memmove(write, read, length);
                            write += length;
                        }
                        else if (action == 0 && warning != NULL && (end == NULL || warning < end))
                        {
                            memcpy(write, "warning\n", 8);
                            write += 8;
                        }
                        read += length;
                    }
                    *write = 0;
                }
                const bool interleaved = source != 2 || action != 0 || strstr(ours.errors, "warning\n") != NULL;
                good = good && interleaved && strcmp(clang.errors, ours.errors) == 0 && strstr(ours.errors, "show1380") != NULL;
                char description[256];
                snprintf(description, sizeof(description), "-H shows clang's headers: source %u action %s route %u", source, actions[action][0], route);
                cc_compat_expect(test, good, description);
                if (!good)
                {
                    fprintf(stderr, "  status %d and %d\n  clang's stderr:\n%s\n  ours:\n%s\n", clang.status, ours.status,
                            clang.errors != NULL ? clang.errors : "(missing)", ours.errors != NULL ? ours.errors : "(missing)");
                }
                cc_compat_release(&clang);
                cc_compat_release(&ours);
            }
        }
    }
}

static void cc_compat_preprocessor_languages(CCCompatibilityTest* test)
{
    const char* source = "#define N 3\n#ifdef __ASSEMBLER__\nasm_mode\n#else\nc_mode\n#endif\n$N\n";
    bool files = cc_compat_write(test, "language.c", source) && cc_compat_write(test, "language.S", source) &&
                 cc_compat_write(test, "language.s", "#error raw assembly must not be preprocessed\n") &&
                 cc_compat_write(test, "-xassembler-with-cpp.S", source) &&
                 cc_compat_write(test, "-xassembler-with-cpp", "#define FORCED_LANGUAGE 1\n");
    cc_compat_expect(test, files, "write positional preprocessing language fixtures");
    static const struct
    {
        const char* name;
        const char* arguments[16];
        const char* expected;
        const char* oracle_path;
    } cases[] =
    {
        { "suffixes select C and preprocessed assembly independently", { "-E", "-P", "language.c", "language.S", NULL }, "c_mode$Nasm_mode$3", NULL },
        { "suffixes select assembly then C independently", { "-E", "-P", "language.S", "language.c", NULL }, "asm_mode$3c_mode$N", NULL },
        { "separate -x is positional", { "-E", "-P", "-x", "c", "language.S", "-x", "assembler-with-cpp", "language.c", NULL }, "c_mode$Nasm_mode$3", NULL },
        { "joined -x and separate none restore suffixes", { "-E", "-P", "-xc", "language.S", "-x", "none", "language.S", "language.c", NULL }, "c_mode$Nasm_mode$3c_mode$N", NULL },
        { "joined none restores raw and cpp suffixes", { "-E", "-P", "-xassembler-with-cpp", "language.c", "-xnone", "language.s", "language.S", NULL }, "asm_mode$3asm_mode$3", NULL },
        { "a later -x does not change an earlier input", { "-E", "-P", "language.c", "-xassembler-with-cpp", NULL }, "c_mode$N", NULL },
        { "raw assembly suffix has no preprocessing action", { "-E", "-P", "language.s", NULL }, "", NULL },
        { "separate assembler language has no preprocessing action", { "-E", "-P", "-x", "assembler", "language.c", NULL }, "", NULL },
        { "joined assembler language has no preprocessing action", { "-E", "-P", "-xassembler", "language.S", NULL }, "", NULL },
        { "an include operand is not a language option", { "-E", "-P", "-include", "-xassembler-with-cpp", "language.c", NULL }, "c_mode$N", NULL },
        { "a dependency target is not a language option", { "-E", "-P", "-MT", "-xassembler-with-cpp", "language.c", NULL }, "c_mode$N", NULL },
        { "a filename after -- is not a language option", { "-E", "-P", "--", "-xassembler-with-cpp.S", NULL }, "asm_mode$3", "./-xassembler-with-cpp.S" },
    };
    for (uint32_t i = 0; files && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const char* oracle_arguments[16] = { 0 };
        uint32_t oracle_count = 0;
        for (uint32_t a = 0; cases[i].arguments[a] != NULL; a += 1)
        {
            oracle_arguments[oracle_count++] = cases[i].arguments[a];
        }
        if (cases[i].oracle_path != NULL)
        {
            // The oracle reads the same file through ./; Buster still receives the bare option-looking name after --.
            // This keeps Clang's driver-to-cc1 argument rendering out of Buster's -- boundary regression.
            oracle_arguments[oracle_count - 1] = cases[i].oracle_path;
        }
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, oracle_arguments);
        cc_compat_language_expect(test, cases[i].name, "Clang oracle", &oracle, cases[i].expected);
        cc_compat_release(&oracle);
        CCCompatibilityRun run = cc_compat_run(test, test->compiler, NULL, cases[i].arguments);
        cc_compat_language_expect(test, cases[i].name, "Buster", &run, cases[i].expected);
        cc_compat_release(&run);
    }
    const bool kept = cc_compat_write(test, "raw-output.s", "previous output\n");
    const char* const raw_output[] = { "-E", "language.s", "-o", "raw-output.s", NULL };
    CCCompatibilityRun raw = cc_compat_run(test, test->compiler, NULL, raw_output);
    char* previous = cc_compat_read(test, "raw-output.s");
    cc_compat_expect(test, kept && raw.status == 0 && previous != NULL && strcmp(previous, "previous output\n") == 0,
                     "raw assembly leaves -o untouched");
    free(previous);
    cc_compat_release(&raw);
    const char* const raw_stdin[] = { "-E", "-xassembler", "-", NULL };
    raw = cc_compat_run(test, test->compiler, "language.s", raw_stdin);
    cc_compat_expect(test, raw.status == 0 && raw.output != NULL && raw.output[0] == 0, "raw assembly stdin is not preprocessed");
    cc_compat_release(&raw);
    const char* const invalid_language[] = { "-E", "language.c", "-x", "unknown-language", NULL };
    raw = cc_compat_run(test, test->compiler, NULL, invalid_language);
    cc_compat_expect(test, raw.status != 0 && raw.output != NULL && raw.output[0] == 0, "invalid later language fails before output");
    cc_compat_release(&raw);
    const char* const mixed_zvector[] = { "-E", "-fzvector", "language.S", "language.c", NULL };
    raw = cc_compat_run(test, test->compiler, NULL, mixed_zvector);
    cc_compat_expect(test, raw.status != 0 && raw.output != NULL && raw.output[0] == 0,
                     "assembly-only option exceptions do not bypass a C input's refusal");
    cc_compat_release(&raw);

    // Reassemble the actual -E text as raw .s, then execute a C consumer. An unexpanded $VALUE becomes a symbol
    // relocation rather than the intended immediate, so linking and execution catch the original silent change.
    files = cc_compat_write(test, "roundtrip.S", "#define VALUE 42\n.text\n.globl language_value\n.type language_value,@function\nlanguage_value:\n mov $VALUE, %eax\n ret\n.section .note.GNU-stack,\"\",@progbits\n") &&
            cc_compat_write(test, "roundtrip.c", "int language_value(void); int main(void) { return language_value() != 42; }\n");
    const char* const preprocess[] = { "-E", "roundtrip.S", "-o", "roundtrip.s", NULL };
    CCCompatibilityRun expanded = cc_compat_run(test, test->compiler, NULL, preprocess);
    cc_compat_expect(test, files && expanded.status == 0, "preprocess .S round-trip source");
    cc_compat_release(&expanded);
    const char* sources[] = { "roundtrip.S", "roundtrip.s" };
    for (uint32_t i = 0; files && i < 2; i += 1)
    {
        const char* const assemble[] = { "-c", sources[i], "-o", "roundtrip.o", NULL };
        CCCompatibilityRun object = cc_compat_run(test, test->compiler, NULL, assemble);
        cc_compat_expect(test, object.status == 0, "assemble original or preprocessed assembly");
        if (object.status == 0)
        {
            const char* const link[] = { "roundtrip.c", "roundtrip.o", "-o", "roundtrip", NULL };
            CCCompatibilityRun program = cc_compat_run(test, test->compiler, NULL, link);
            cc_compat_expect(test, program.status == 0, "link original or preprocessed assembly");
            if (program.status == 0)
            {
                const char* const arguments[] = { NULL };
                CCCompatibilityRun executed = cc_compat_run(test, "./roundtrip", NULL, arguments);
                cc_compat_expect(test, executed.status == 0, "original and -E assembly return the same immediate");
                cc_compat_release(&executed);
            }
            cc_compat_release(&program);
        }
        cc_compat_release(&object);
    }
}

// Whether the fixture files `a` and `b` hold the same bytes.
static bool cc_compat_same_files(CCCompatibilityTest* test, const char* a, const char* b)
{
    char path[2][PATH_MAX];
    snprintf(path[0], sizeof(path[0]), "%s/%s", test->directory, a);
    snprintf(path[1], sizeof(path[1]), "%s/%s", test->directory, b);
    FILE* first = fopen(path[0], "rb");
    FILE* second = fopen(path[1], "rb");
    bool result = first != NULL && second != NULL;
    int left = 0;
    int right = 0;
    while (result && left != EOF)
    {
        left = fgetc(first);
        right = fgetc(second);
        result = left == right;
    }
    if (first != NULL)
    {
        fclose(first);
    }
    if (second != NULL)
    {
        fclose(second);
    }
    return result;
}

// What each input asks of a command, and the options' spellings, as clang's driver reads them: a linker input that -E,
// -M, -c or -fsyntax-only leaves unused is said to be, and is never preprocessed (#4220); one that doesn't exist is an
// error (#4226); a source language buster doesn't compile is refused rather than read as C, unless -x says C (#4220);
// -l and -L, joined or with their operand, are unused by -E and -M (#4224); -oFILE is -o FILE (#4225); and `-o -` puts
// -c's object on standard output, a C unit's or an assembly one's (#4221).
static void cc_compat_input_actions(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "unused.o", "never read\n") && cc_compat_write(test, "unit.c", "int unit(void) { return 7; }\n") &&
                       cc_compat_write(test, "language.cpp", "#ifdef __cplusplus\ncxx_mode\n#else\nc_mode\n#endif\n") &&
                       cc_compat_write(test, "stub.S", "#define VALUE 7\n.text\n.globl stub\nstub:\n mov $VALUE, %eax\n ret\n.section .note.GNU-stack,\"\",@progbits\n");
    cc_compat_expect(test, files, "write input action fixtures");
    const char* const plain[] = { "-E", "-P", "unit.c", NULL };
    CCCompatibilityRun expected = cc_compat_run(test, test->compiler, NULL, plain);
    const bool preprocessed = files && expected.status == 0 && expected.output != NULL && strstr(expected.output, "return 7") != NULL;
    cc_compat_expect(test, preprocessed, "preprocess the input action fixture");
    static const struct
    {
        const char* name;
        const char* arguments[12];
        // 0: succeeds, printing `expected`'s text (or nothing, where `empty`); 1: fails with `diagnostic` and no output.
        int failure;
        bool empty;
        const char* diagnostic;
        const char* output;
    } cases[] = {
        { "-E leaves an object unread beside a source and its one -o", { "-E", "-P", "unit.c", "unused.o", "-o", "unit.i", NULL }, 0, false, "linker input unused", "unit.i" },
        { "-E of an object alone prints nothing", { "-E", "-P", "unused.o", NULL }, 0, true, "linker input unused", NULL },
        { "-M of an object alone prints no rule", { "-M", "unused.o", NULL }, 0, true, "linker input unused", NULL },
        { "-E refuses a C++ source", { "-E", "-P", "language.cpp", NULL }, 1, true, "unsupported input language for 'language.cpp'", NULL },
        { "-E of a missing object fails", { "-E", "-P", "missing.o", NULL }, 1, true, "no such file or directory: 'missing.o'", NULL },
        { "-E takes joined -l and -L", { "-E", "-P", "-L.", "-lm", "unit.c", NULL }, 0, false, NULL, NULL },
        { "-E takes separate -l and -L and their operands", { "-E", "-P", "-L", ".", "-l", "m", "unit.c", NULL }, 0, false, NULL, NULL },
        { "-E takes -oFILE", { "-E", "-P", "unit.c", "-ojoined.i", NULL }, 0, false, NULL, "joined.i" },
        { "-c of a missing object fails", { "-c", "missing.o", NULL }, 1, true, "no such file or directory: 'missing.o'", NULL },
        { "-fsyntax-only of a missing object fails", { "-fsyntax-only", "missing.o", NULL }, 1, true, "no such file or directory: 'missing.o'", NULL },
        { "-c of an existing object leaves it unused", { "-c", "unused.o", NULL }, 0, true, "linker input unused", NULL },
    };
    for (uint32_t i = 0; preprocessed && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        if (cases[i].output != NULL)
        {
            char stale[PATH_MAX];
            snprintf(stale, sizeof(stale), "%s/%s", test->directory, cases[i].output);
            unlink(stale);
        }
        CCCompatibilityRun run = cc_compat_run(test, test->compiler, NULL, cases[i].arguments);
        char* written = cases[i].output != NULL ? cc_compat_read(test, cases[i].output) : NULL;
        const char* text = cases[i].output != NULL ? written : run.output;
        const bool status = cases[i].failure != 0 ? run.status == 1 : run.status == 0;
        const bool printed = text != NULL && (cases[i].empty ? text[0] == 0 : strcmp(text, expected.output) == 0) &&
                             (cases[i].output == NULL || (run.output != NULL && run.output[0] == 0));
        const bool said = run.errors != NULL && (cases[i].diagnostic != NULL ? strstr(run.errors, cases[i].diagnostic) != NULL : run.errors[0] == 0) &&
                          strstr(run.errors, "usage:") == NULL;
        cc_compat_expect(test, status && printed && said, cases[i].name);
        if (!(status && printed && said))
        {
            fprintf(stderr, "  %s: status %d, output: %s\n  diagnostics: %s\n", cases[i].name, run.status, text != NULL ? text : "(missing)",
                    run.errors != NULL ? run.errors : "(missing)");
        }
        free(written);
        cc_compat_release(&run);
    }
    // -l's and -L's operands are theirs, not inputs: -M's rule names unit.c alone, as clang's does.
    const char* const separate_rule[] = { "-M", "-l", "m", "-L", ".", "unit.c", NULL };
    CCCompatibilityRun rule = cc_compat_run(test, test->compiler, NULL, separate_rule);
    CCCompatibilityRun clang_rule = cc_compat_run(test, test->clang, NULL, separate_rule);
    cc_compat_expect(test, rule.status == 0 && clang_rule.status == 0 && rule.output != NULL && clang_rule.output != NULL &&
                               cc_compat_rule_equal(rule.output, clang_rule.output),
                     "-M with separate -l and -L writes clang's rule");
    cc_compat_release(&rule);
    cc_compat_release(&clang_rule);
    // -x c still makes a C source of any name.
    const char* const forced[] = { "-E", "-P", "-x", "c", "language.cpp", NULL };
    CCCompatibilityRun forced_run = cc_compat_run(test, test->compiler, NULL, forced);
    cc_compat_expect(test, forced_run.status == 0 && forced_run.output != NULL && strstr(forced_run.output, "c_mode") != NULL && strstr(forced_run.output, "cxx_mode") == NULL,
                     "-x c preprocesses a .cpp name as C");
    cc_compat_release(&forced_run);
    cc_compat_release(&expected);
    // -c's object by -oFILE and by -o FILE, and on standard output by -o -, for a C unit and an assembly one.
    static const char* const units[][2] = { { "unit.c", "unit-separate.o" }, { "stub.S", "stub-separate.o" } };
    for (uint32_t u = 0; files && u < 2; u += 1)
    {
        char dash[PATH_MAX];
        snprintf(dash, sizeof(dash), "%s/-", test->directory);
        unlink(dash);
        const char* const separate[] = { "-c", units[u][0], "-o", units[u][1], NULL };
        CCCompatibilityRun separate_run = cc_compat_run(test, test->compiler, NULL, separate);
        const char* const joined[] = { "-c", units[u][0], "-ojoined.o", NULL };
        CCCompatibilityRun joined_run = cc_compat_run(test, test->compiler, NULL, joined);
        cc_compat_expect(test, separate_run.status == 0 && joined_run.status == 0 && cc_compat_same_files(test, units[u][1], "joined.o"),
                         u == 0 ? "-c takes -oFILE for a C unit" : "-c takes -oFILE for an assembly unit");
        // Standard output's object is the full pipeline's, which a plain -c's tape path leaves to it (--no-tape's).
        const char* const reference[] = { "-c", "--no-tape", units[u][0], "-o", "reference.o", NULL };
        CCCompatibilityRun reference_run = cc_compat_run(test, test->compiler, NULL, reference);
        const char* const dashed[] = { "-c", units[u][0], "-o", "-", NULL };
        CCCompatibilityRun dashed_run = cc_compat_run(test, test->compiler, NULL, dashed);
        // capture.out holds the run's standard output until the next run.
        cc_compat_expect(test, reference_run.status == 0 && dashed_run.status == 0 && access(dash, F_OK) != 0 && cc_compat_same_files(test, "reference.o", "capture.out"),
                         u == 0 ? "-c -o - writes a C unit's object to standard output" : "-c -o - writes an assembly unit's object to standard output");
        cc_compat_release(&separate_run);
        cc_compat_release(&joined_run);
        cc_compat_release(&reference_run);
        cc_compat_release(&dashed_run);
    }
    // -fzvector, which buster refuses for C, is clang's to ignore for assembly, by its suffix or -x, whatever compiles
    // it (#4227); beside a C source it is still refused.
    const char* const zvector[] = { "-c", "-mzvector", "stub.S", "-o", "zvector.o", NULL };
    CCCompatibilityRun zvector_run = cc_compat_run(test, test->compiler, NULL, zvector);
    const char* const explicit_zvector[] = { "-c", "-mzvector", "-x", "assembler-with-cpp", "stub.S", "-o", "explicit.o", NULL };
    CCCompatibilityRun explicit_run = cc_compat_run(test, test->compiler, NULL, explicit_zvector);
    cc_compat_expect(test, zvector_run.status == 0 && explicit_run.status == 0 && cc_compat_same_files(test, "zvector.o", "stub-separate.o") &&
                               cc_compat_same_files(test, "explicit.o", "stub-separate.o"),
                     "-c takes -mzvector for an assembler-with-cpp source");
    cc_compat_release(&zvector_run);
    cc_compat_release(&explicit_run);
    const char* const mixed_zvector[] = { "-fsyntax-only", "-mzvector", "stub.S", "unit.c", NULL };
    CCCompatibilityRun mixed_run = cc_compat_run(test, test->compiler, NULL, mixed_zvector);
    cc_compat_expect(test, mixed_run.status != 0 && mixed_run.errors != NULL && strstr(mixed_run.errors, "-fzvector") != NULL,
                     "-mzvector beside a C source is still refused when compiling");
    cc_compat_release(&mixed_run);
}

// A refusal known before the sources are read is said without reading standard input (#4223): its writer keeps the
// pipe open and writes nothing, so a compiler that read it to its end would wait until the writer's alarm. The writer
// must still run when the compiler has answered.
static void cc_compat_refusal_before_input(CCCompatibilityTest* test)
{
    char fifo[PATH_MAX];
    snprintf(fifo, sizeof(fifo), "%s/held.fifo", test->directory);
    const bool made = mkfifo(fifo, 0600) == 0;
    static const struct
    {
        const char* arguments[8];
        const char* diagnostic;
    } cases[] = {
        { { "-c", "--tier1-strict", "-x", "c", "-", "-o", "held.o", NULL }, "--tier1-strict needs --tier1" },
        { { "-c", "-fsanitize=address", "-x", "c", "-", "-o", "held.o", NULL }, "-fsanitize=address" },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        // Each case's own writer, which holds the FIFO open and never writes. The alarm ends it, and with it a compiler
        // that waits for its input, which then fails the case rather than the harness hanging (#4223).
        fflush(NULL);
        const pid_t writer = made ? fork() : -1;
        if (writer == 0)
        {
            alarm(10);
            const int fd = open(fifo, O_WRONLY);
            while (fd >= 0)
            {
                pause();
            }
            _exit(1);
        }
        CCCompatibilityRun run = writer > 0 ? cc_compat_run(test, test->compiler, "held.fifo", cases[i].arguments) : (CCCompatibilityRun){ .status = -1 };
        int status = 0;
        const bool waiting = writer > 0 && waitpid(writer, &status, WNOHANG) == 0;
        const bool said = run.status == 1 && run.errors != NULL && strstr(run.errors, cases[i].diagnostic) != NULL;
        cc_compat_expect(test, made && waiting && said, i == 0 ? "Tier 1's refusal doesn't wait for standard input" : "an instrumentation refusal doesn't wait for standard input");
        if (!(made && waiting && said))
        {
            fprintf(stderr, "  held input: status %d, writer %s, diagnostics: %s\n", run.status, waiting ? "waiting" : "gone", run.errors != NULL ? run.errors : "(missing)");
        }
        cc_compat_release(&run);
        if (writer > 0)
        {
            kill(writer, SIGKILL);
            while (waitpid(writer, &status, 0) < 0 && errno == EINTR)
            {
            }
        }
    }
    unlink(fifo);
}

// A FIFO has no size. The writer blocks in open until the compiler opens it, then the compiler reads until the
// writer closes. The alarm keeps a compiler that never opens the FIFO from leaving the writer waiting.
static void cc_compat_fifo_source(CCCompatibilityTest* test)
{
    char fifo[PATH_MAX];
    snprintf(fifo, sizeof(fifo), "%s/stream.c", test->directory);
    const bool made = mkfifo(fifo, 0600) == 0;
    fflush(NULL);
    const pid_t writer = made ? fork() : -1;
    if (writer == 0)
    {
        alarm(15);
        const int fd = open(fifo, O_WRONLY);
        const char text[] = "int stream_value;\n";
        const bool wrote = fd >= 0 && write(fd, text, sizeof(text) - 1) == (ssize_t)(sizeof(text) - 1);
        if (fd >= 0)
        {
            close(fd);
        }
        _exit(wrote ? 0 : 1);
    }
    const char* const args[] = { "-fsyntax-only", "stream.c", NULL };
    CCCompatibilityRun run = writer > 0 ? cc_compat_run(test, test->compiler, NULL, args) : (CCCompatibilityRun){ .status = -1 };
    int waited_status = 0;
    pid_t waited = -1;
    do
    {
        waited = writer > 0 ? waitpid(writer, &waited_status, 0) : -1;
    }
    while (waited < 0 && writer > 0 && errno == EINTR);
    const bool writer_ok = waited == writer && WIFEXITED(waited_status) && WEXITSTATUS(waited_status) == 0;
    cc_compat_expect(test, made && writer > 0 && writer_ok && run.status == 0, "FIFO source is read until EOF");
    if (!(made && writer_ok && run.status == 0))
    {
        fprintf(stderr, "  fifo diagnostics: %s\n", run.errors != NULL ? run.errors : "(missing)");
    }
    cc_compat_release(&run);
    unlink(fifo);
}

// A failed -E run removes its -o output as clang does (#1622): a regular file, and a symbolic link but not the file it
// names; never a FIFO (or a device: /dev/null, which run as root it would delete). A FIFO the fixture owns shows it
// unprivileged, and the run never opens it.
static void cc_compat_failed_output_kinds(CCCompatibilityTest* test)
{
    static const char* const outputs[] = { "kept.fifo", "old.i", "link.i" };
    char path[PATH_MAX];
    char target[PATH_MAX];
    snprintf(target, sizeof(target), "%s/target.i", test->directory);
    const bool written = cc_compat_write(test, "boom.c", "#error boom\n") && cc_compat_write(test, "old.i", "previous output\n") &&
                         cc_compat_write(test, "target.i", "link target\n");
    snprintf(path, sizeof(path), "%s/kept.fifo", test->directory);
    const bool fifo = written && mkfifo(path, 0600) == 0;
    snprintf(path, sizeof(path), "%s/link.i", test->directory);
    const bool linked = fifo && symlink(target, path) == 0;
    for (uint32_t k = 0; k < sizeof(outputs) / sizeof(outputs[0]); k += 1)
    {
        const char* const args[] = { "-E", "boom.c", "-o", outputs[k], NULL };
        CCCompatibilityRun run = linked ? cc_compat_run(test, test->compiler, NULL, args) : (CCCompatibilityRun){ .status = -1 };
        snprintf(path, sizeof(path), "%s/%s", test->directory, outputs[k]);
        struct stat status;
        const bool present = lstat(path, &status) == 0;
        const bool kept = k == 0 ? present && S_ISFIFO(status.st_mode) : !present;
        cc_compat_expect(test, linked && run.status == 1 && kept,
                         k == 0 ? "failed -E keeps a FIFO output" : k == 1 ? "failed -E removes a regular output" : "failed -E removes a symlinked output's link");
        cc_compat_release(&run);
        unlink(path);
    }
    struct stat status;
    cc_compat_expect(test, linked && stat(target, &status) == 0 && S_ISREG(status.st_mode), "failed -E keeps a symlinked output's target");
    unlink(target);
}

// /dev/fd/N is the process's own pipe. The write end is closed before the compiler runs, so read() reaches EOF.
static void cc_compat_pipe_source(CCCompatibilityTest* test)
{
    int ends[2] = { -1, -1 };
    const bool opened = pipe(ends) == 0;
    fflush(NULL);
    const pid_t writer = opened ? fork() : -1;
    if (writer == 0)
    {
        if (ends[0] >= 0)
        {
            close(ends[0]);
        }
        const char text[] = "int pipe_value;\n";
        const bool wrote = ends[1] >= 0 && write(ends[1], text, sizeof(text) - 1) == (ssize_t)(sizeof(text) - 1);
        if (ends[1] >= 0)
        {
            close(ends[1]);
        }
        _exit(wrote ? 0 : 1);
    }
    if (ends[1] >= 0)
    {
        close(ends[1]);
        ends[1] = -1;
    }
    char spec[64];
    snprintf(spec, sizeof(spec), "/dev/fd/%d", ends[0]);
    const char* const args[] = { "-fsyntax-only", "-x", "c", spec, NULL };
    CCCompatibilityRun run = opened && writer > 0 ? cc_compat_run(test, test->compiler, NULL, args) : (CCCompatibilityRun){ .status = -1 };
    int waited_status = 0;
    pid_t waited = -1;
    do
    {
        waited = writer > 0 ? waitpid(writer, &waited_status, 0) : -1;
    }
    while (waited < 0 && writer > 0 && errno == EINTR);
    const bool writer_ok = waited == writer && WIFEXITED(waited_status) && WEXITSTATUS(waited_status) == 0;
    cc_compat_expect(test, opened && writer_ok && run.status == 0, "/dev/fd pipe source is read until EOF");
    if (!(opened && writer_ok && run.status == 0))
    {
        fprintf(stderr, "  pipe diagnostics: %s\n", run.errors != NULL ? run.errors : "(missing)");
    }
    cc_compat_release(&run);
    if (ends[0] >= 0)
    {
        close(ends[0]);
    }
}

static int driver_compatibility_tests(const char* compiler, const char* clang)
{
    CCCompatibilityTest test = { .clang = clang != NULL ? clang : "clang" };
    snprintf(test.directory, sizeof(test.directory), "/tmp/buster-cc-compat-XXXXXX");
    const bool ready = realpath(compiler != NULL ? compiler : "/proc/self/exe", test.compiler) != NULL && mkdtemp(test.directory) != NULL;
    cc_compat_expect(&test, ready, "prepare private CC fixtures");
    if (ready)
    {
        const CCCompatibilityHelpers helpers = {
            .expect = cc_compat_expect,
            .write = cc_compat_write,
            .run = cc_compat_run,
            .release = cc_compat_release,
        };
        cc_compat_target_feature_emission(&test, &helpers);
        const char* directories[] = { "sys", "inc", "out" };
        bool files = true;
        for (uint32_t d = 0; d < 3; d += 1)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", test.directory, directories[d]);
            files &= mkdir(path, 0700) == 0;
        }
        files &= cc_compat_write(&test, "a.c", "#include \"h.h\"\nint a(void) {return VALUE;}\n");
        files &= cc_compat_write(&test, "b.c", "#include \"h.h\"\nint b(void) {return VALUE+1;}\n");
        files &= cc_compat_write(&test, "h.h", "#ifndef HEADER_H\n#define HEADER_H\n#define VALUE 7\n#endif\n");
        files &= cc_compat_write(&test, "forced.h", "#define FORCED 1\n");
        files &= cc_compat_write(&test, "sys/system.h", "#include \"../inc/nested.h\"\n");
        files &= cc_compat_write(&test, "inc/nested.h", "#pragma once\n#define NESTED 1\n");
        files &= cc_compat_write(&test, "system.c", "#include <system.h>\nint system_value;\n");
        files &= cc_compat_write(&test, "probe.c", "#if __has_include(\"h.h\")\nint probe;\n#endif\n#if 0\n#include \"unused.h\"\n#endif\n");
        files &= cc_compat_write(&test, "missing.c", "#include \"absent.h\"\n");
        files &= cc_compat_write(&test, "bad.c", "int broken = ;\n");
        files &= cc_compat_write(&test, "stdin.txt", "#include \"h.h\"\nint stdin_value = VALUE;\n");
        files &= cc_compat_write(&test, "space #$.h", "#define SPACED 1\n");
        files &= cc_compat_write(&test, "space.c", "#include \"space #$.h\"\nint space;\n");
        files &= cc_compat_write(&test, "main.c", "extern int puts(const char*);\n_Thread_local int local = 7;\nint main(void) { puts(\"CC smoke\"); return local != 7; }\n");
        cc_compat_expect(&test, files, "write CC fixtures");
        cc_compat_warning_options(&test);
        cc_compat_preprocessor_languages(&test);
        cc_compat_input_actions(&test);
        cc_compat_refusal_before_input(&test);
        cc_compat_show_includes(&test);
        cc_compat_preprocess_on_error(&test);
        const char* const basic[] = { "-M", "./a.c", NULL };
        cc_compat_oracle(&test, "-M defaults and leading ./ normalization", NULL, basic, NULL);
        const char* const system_all[] = { "-M", "-isystem", "sys", "system.c", NULL };
        cc_compat_oracle(&test, "-M includes system descendants", NULL, system_all, NULL);
        const char* const system_user[] = { "-MM", "-isystem", "sys", "system.c", NULL };
        cc_compat_oracle(&test, "-MM excludes system descendants", NULL, system_user, NULL);
        const char* const probe[] = { "-M", "probe.c", NULL };
        cc_compat_oracle(&test, "positive __has_include is observed, inactive include is not", NULL, probe, NULL);
        const char* const forced[] = { "-MM", "-include", "forced.h", "a.c", NULL };
        cc_compat_oracle(&test, "forced header and root ordering", NULL, forced, NULL);
        const char* const guards[] = { "-M", "-DHEADER_H", "a.c", NULL };
        cc_compat_oracle(&test, "guard-skipped header remains a prerequisite", NULL, guards, NULL);
        const char* const targets[] = { "-MM", "-MT", "raw $(V)", "-MQ", "out $x", "-MTlast", "-MP", "a.c", NULL };
        cc_compat_oracle(&test, "ordered raw/quoted targets, joined argument, phony rules", NULL, targets, NULL);
        const char* const spaces[] = { "-M", "-MQ", "out #$.o", "-MP", "space.c", NULL };
        cc_compat_oracle(&test, "Make space/hash/dollar escaping", NULL, spaces, NULL);
        const char* const md[] = { "-MD", "-c", "a.c", "-o", "out/a.o", NULL };
        cc_compat_oracle(&test, "-MD with explicit object directory", NULL, md, "out/a.d");
        const char* const static_pp[] = { "-E", "-P", "-static", "a.c", NULL };
        cc_compat_oracle(&test, "-E and -M ignore the static link mode", NULL, static_pp, NULL);
        // Clang's depfile is fopen's: a new file has 0666 less the umask, and replacing one keeps its mode. mkstemp's
        // private 0600 must not leak out of the atomic temporary.
        char mode_depfile[PATH_MAX];
        snprintf(mode_depfile, sizeof(mode_depfile), "%s/out/mode.d", test.directory);
        const mode_t previous_umask = umask(022);
        const char* const mode_arguments[] = { "-MD", "-c", "a.c", "-o", "out/mode.o", NULL };
        CCCompatibilityRun mode_run = cc_compat_run(&test, test.compiler, NULL, mode_arguments);
        struct stat mode_status;
        const bool mode_new = mode_run.status == 0 && stat(mode_depfile, &mode_status) == 0 && (mode_status.st_mode & 0777) == 0644;
        cc_compat_expect(&test, mode_new, "a new depfile has fopen's permissions");
        cc_compat_release(&mode_run);
        unlink(mode_depfile);
        const int mode_file = open(mode_depfile, O_WRONLY | O_CREAT | O_TRUNC, 0640);
        const bool mode_written = mode_file >= 0 && fchmod(mode_file, 0640) == 0;
        if (mode_file >= 0)
        {
            close(mode_file);
        }
        mode_run = cc_compat_run(&test, test.compiler, NULL, mode_arguments);
        const bool mode_kept = mode_written && mode_run.status == 0 && stat(mode_depfile, &mode_status) == 0 && (mode_status.st_mode & 0777) == 0640;
        cc_compat_expect(&test, mode_kept, "a replaced depfile keeps its permissions");
        cc_compat_release(&mode_run);
        umask(previous_umask);
        unlink(mode_depfile);
        const char* const mmd[] = { "-MMD", "-MFjoined.d", "-c", "a.c", "-o", "out/a.o", NULL };
        cc_compat_oracle(&test, "-MMD with joined -MF", NULL, mmd, "joined.d");
        const char* const phony_arguments[] = { "-MMD", "-MP", "-MF", "out/phony.d", "-c", "a.c", "-o", "out/phony.o", NULL };
        CCCompatibilityRun phony_depfile = cc_compat_run(&test, test.compiler, NULL, phony_arguments);
        char* phony_rule = cc_compat_read(&test, "out/phony.d");
        cc_compat_expect(&test, phony_depfile.status == 0 && phony_rule != NULL && strcmp(phony_rule, "out/phony.o: a.c h.h\nh.h:\n") == 0,
                         "-MP phony rules have Clang's exact spacing");
        free(phony_rule);
        cc_compat_release(&phony_depfile);
        cc_compat_long_depfiles(&test);
        cc_compat_dependency_spellings(&test);
#if !defined(BUSTER_DRIVER_COMPAT_STANDALONE) && !defined(BUSTER_DRIVER_MIXED_STANDALONE)
        cc_compat_publication_failure(&test);
#endif
        const char* const ep[] = { "-E", "-MD", "-P", "a.c", "-o", "out/a.i", NULL };
        cc_compat_oracle(&test, "-E -MD -o produces primary and side dependency", NULL, ep, "out/a.d");
        const char* const preprocess_before_assembly[] = { "-E", "-S", "-P", "a.c", NULL };
        cc_compat_oracle(&test, "-E -S preprocesses C and writes to stdout", NULL, preprocess_before_assembly, NULL);
        const char* const assembly_before_preprocess[] = { "-S", "-P", "bad.c", "-E", NULL };
        cc_compat_oracle(&test, "-S -E skips compilation even with a C syntax error", NULL, assembly_before_preprocess, NULL);
        const char* const mixed[] = { "-MD", "-M", "a.c", NULL };
        cc_compat_oracle(&test, "dependency side-effect precedence is independent of order", NULL, mixed, "a.d");
        const char* const mixed_system[] = { "-MM", "-M", "-MD", "-isystem", "sys", "system.c", NULL };
        cc_compat_oracle(&test, "-MM takes precedence for system filtering", NULL, mixed_system, "system.d");
        const char* const mo[] = { "-M", "-o", "only.d", "a.c", NULL };
        cc_compat_oracle(&test, "-M -o is a depfile, not an object target", NULL, mo, "only.d");
        const char* const syntax[] = { "-fsyntax-only", "-MMD", "a.c", NULL };
        cc_compat_oracle(&test, "syntax-only side dependency", NULL, syntax, "a.d");
        const char* const standard_input[] = { "-x", "c", "-M", "-", NULL };
        cc_compat_oracle(&test, "stdin has no filesystem prerequisite", "stdin.txt", standard_input, NULL);
        const char* const stdin_object[] = { "-x", "c", "-MMD", "-c", "-", "-o", "out/stdin.o", NULL };
        cc_compat_oracle(&test, "stdin object and side dependency", "stdin.txt", stdin_object, "out/stdin.d");
        const char* const stdin_pp[] = { "-E", "-P", "-", NULL };
        cc_compat_oracle(&test, "stdin preprocessing", "stdin.txt", stdin_pp, NULL);
        const char* const multi[] = { "-M", "a.c", "b.c", NULL };
        cc_compat_oracle(&test, "multiple dependency-only units in argv order", NULL, multi, NULL);
        const char* const shared[] = { "-c", "-MD", "-MF", "shared.d", "a.c", "b.c", NULL };
        cc_compat_oracle(&test, "parallel units, shared -MF deterministic last rule", NULL, shared, "shared.d");
        const char* const action_value[] = { "-c", "-MD", "-MF", "-E", "-MT", "--version", "a.c", NULL };
        cc_compat_oracle(&test, "option values cannot become driver actions", NULL, action_value, "-E");
        const char* const absent[] = { "-M", "-MF", "keep.d", "missing.c", NULL };
        cc_compat_failure(&test, "preprocessing failure preserves old depfile", NULL, absent);
        cc_compat_dependency_only_failures(&test);
        const char* const malformed[] = { "-c", "-MD", "-MF", "keep.d", "bad.c", NULL };
        cc_compat_failure(&test, "semantic failure preserves old depfile", NULL, malformed);
        const char* const bad_target[] = { "-M", "-MF", "keep.d", "-MT", "bad\ntarget", "a.c", NULL };
        cc_compat_failure(&test, "malformed target fails before publication", NULL, bad_target);
        const char* const missing_value[] = { "-M", "a.c", "-MF", NULL };
        cc_compat_failure(&test, "missing option operand rejected", NULL, missing_value);
        const char* const bad_stdin[] = { "-x", "c", "-MD", "-MF", "keep.d", "-fsyntax-only", "-", NULL };
        cc_compat_failure(&test, "stdin diagnostic replay preserves failure", "bad.c", bad_stdin);
        const char* const alias[] = { "-M", "-MF", "a.c", "a.c", NULL };
        CCCompatibilityRun collision = cc_compat_run(&test, test.compiler, NULL, alias);
        char* source = cc_compat_read(&test, "a.c");
        cc_compat_expect(&test, collision.status != 0 && source != NULL && strncmp(source, "#include", 8) == 0, "depfile cannot overwrite its source");
        free(source);
        cc_compat_release(&collision);
        const bool protected_object = cc_compat_write(&test, "a.o", "old object\n");
        const char* const object_alias[] = { "-c", "-MD", "-MF", "a.o", "a.c", NULL };
        CCCompatibilityRun object_collision = cc_compat_run(&test, test.compiler, NULL, object_alias);
        char* old_object = cc_compat_read(&test, "a.o");
        cc_compat_expect(&test, protected_object && object_collision.status != 0 && old_object != NULL && strcmp(old_object, "old object\n") == 0,
                         "depfile cannot overwrite default object; rejection preserves existing object");
        free(old_object);
        cc_compat_release(&object_collision);
        const bool protected_program = cc_compat_write(&test, "a.out", "old program\n");
        const char* const executable_alias[] = { "-MD", "-MF", "a.out", "main.c", NULL };
        CCCompatibilityRun program_collision = cc_compat_run(&test, test.compiler, NULL, executable_alias);
        char* old_program = cc_compat_read(&test, "a.out");
        cc_compat_expect(&test, protected_program && program_collision.status != 0 && old_program != NULL && strcmp(old_program, "old program\n") == 0,
                         "depfile cannot overwrite default executable; rejection preserves existing executable");
        free(old_program);
        cc_compat_release(&program_collision);
        char new_object[PATH_MAX];
        snprintf(new_object, sizeof(new_object), "%s/new.o", test.directory);
        unlink(new_object);
        const char* const lexical_alias[] = { "-c", "-MD", "-MF", "./new.o", "a.c", "-o", "new.o", NULL };
        CCCompatibilityRun lexical_collision = cc_compat_run(&test, test.compiler, NULL, lexical_alias);
        cc_compat_expect(&test, lexical_collision.status != 0 && access(new_object, F_OK) != 0, "nonexistent aliases rejected before creating primary output");
        cc_compat_release(&lexical_collision);
        struct stat before_null;
        struct stat after_null;
        const bool null_before = stat("/dev/null", &before_null) == 0;
        const char* const null_destination[] = { "-M", "-MF", "/dev/null", "a.c", NULL };
        CCCompatibilityRun null_output = cc_compat_run(&test, test.compiler, NULL, null_destination);
        cc_compat_expect(&test, null_before && null_output.status == 0 && stat("/dev/null", &after_null) == 0 && S_ISCHR(after_null.st_mode) &&
                               before_null.st_ino == after_null.st_ino && before_null.st_dev == after_null.st_dev, "/dev/null remains a character device");
        cc_compat_release(&null_output);
        const char* const directory_destination[] = { "-M", "-MF", "out", "a.c", NULL };
        CCCompatibilityRun directory_output = cc_compat_run(&test, test.compiler, NULL, directory_destination);
        char directory_path[PATH_MAX];
        struct stat directory_status;
        snprintf(directory_path, sizeof(directory_path), "%s/out", test.directory);
        cc_compat_expect(&test, directory_output.status != 0 && stat(directory_path, &directory_status) == 0 && S_ISDIR(directory_status.st_mode), "directory cannot be replaced by dependency output");
        cc_compat_release(&directory_output);
        const char* const macros[] = { "-E", "-dM", "-", NULL };
        CCCompatibilityRun macro = cc_compat_run(&test, test.compiler, "stdin.txt", macros);
        cc_compat_expect(&test, macro.status == 0 && macro.output != NULL && strstr(macro.output, "#define VALUE 7") != NULL, "echo-style macro query from stdin");
        cc_compat_release(&macro);
        const char* const verbose[] = { "-v", "-E", "-P", "a.c", NULL };
        CCCompatibilityRun verbose_run = cc_compat_run(&test, test.compiler, NULL, verbose);
        cc_compat_expect(&test, verbose_run.status == 0 && verbose_run.errors != NULL && strstr(verbose_run.errors, "buster") != NULL &&
                               verbose_run.output != NULL && strstr(verbose_run.output, "buster") == NULL, "-v stays off machine-readable stdout");
        cc_compat_release(&verbose_run);
        const char* const bare_verbose[] = { "-v", NULL };
        CCCompatibilityRun bare = cc_compat_run(&test, test.compiler, NULL, bare_verbose);
        cc_compat_expect(&test, bare.status == 0 && bare.output != NULL && bare.output[0] == 0 && bare.errors != NULL && strstr(bare.errors, "Target:") != NULL, "bare -v");
        cc_compat_release(&bare);
        const char* const version[] = { "-dumpversion", NULL };
        CCCompatibilityRun number = cc_compat_run(&test, test.compiler, NULL, version);
        cc_compat_expect(&test, number.status == 0 && number.output != NULL && strcmp(number.output, "0.0.0\n") == 0, "numeric development version, not a spoofed Clang version");
        cc_compat_release(&number);
        const char* const search[] = { "-print-search-dirs", NULL };
        CCCompatibilityRun paths = cc_compat_run(&test, test.compiler, NULL, search);
        cc_compat_expect(&test, paths.status == 0 && paths.output != NULL && strstr(paths.output, "libraries: =") != NULL && strstr(paths.output, "programs: =") != NULL, "search-directory probe");
        cc_compat_release(&paths);
        const char* const unknown[] = { "-print-file-name=does-not-exist-1113.a", NULL };
        CCCompatibilityRun absent_file = cc_compat_run(&test, test.compiler, NULL, unknown);
        cc_compat_expect(&test, absent_file.status == 0 && absent_file.output != NULL && strcmp(absent_file.output, "does-not-exist-1113.a\n") == 0, "unknown library probe returns its spelling");
        cc_compat_release(&absent_file);
        const char* const archive[] = { "-print-file-name=libgcc.a", NULL };
        CCCompatibilityRun gcc = cc_compat_run(&test, test.compiler, NULL, archive);
        bool archive_found = gcc.status == 0 && gcc.output != NULL && gcc.output[0] == '/';
        if (archive_found)
        {
            gcc.output[strcspn(gcc.output, "\n")] = 0;
            archive_found = access(gcc.output, R_OK) == 0;
        }
        cc_compat_expect(&test, archive_found, "runtime library probe resolves an existing archive");
        cc_compat_release(&gcc);
        const char* const combined[] = { "-print-search-dirs", "-print-file-name=libgcc.a", NULL };
        CCCompatibilityRun both = cc_compat_run(&test, test.compiler, NULL, combined);
        CCCompatibilityRun file_only = cc_compat_run(&test, test.compiler, NULL, archive);
        const bool file_line = file_only.status == 0 && file_only.output != NULL && file_only.output[0] == '/';
        cc_compat_expect(&test, both.status == 0 && both.output != NULL && strstr(both.output, "libraries: =") != NULL && file_line &&
                               strstr(both.output, file_only.output) != NULL, "search dirs keep an accompanying file lookup");
        cc_compat_release(&both);
        cc_compat_release(&file_only);
        const char* const file_first[] = { "-print-file-name=libgcc.a", "-print-search-dirs", NULL };
        CCCompatibilityRun first = cc_compat_run(&test, test.compiler, NULL, file_first);
        CCCompatibilityRun file_again = cc_compat_run(&test, test.compiler, NULL, archive);
        cc_compat_expect(&test, first.status == 0 && first.output != NULL && file_again.output != NULL && strstr(first.output, "programs: =") != NULL &&
                               strstr(first.output, file_again.output) != NULL, "file lookup before search dirs is still printed");
        cc_compat_release(&first);
        cc_compat_release(&file_again);
        const char* const empty_name[] = { "-print-file-name=", NULL };
        CCCompatibilityRun empty_file = cc_compat_run(&test, test.compiler, NULL, empty_name);
        cc_compat_expect(&test, empty_file.status == 0 && empty_file.output != NULL && strcmp(empty_file.output, "\n") == 0, "empty file lookup is not a directory");
        cc_compat_release(&empty_file);
        const bool stale = cc_compat_write(&test, "real.d", "stale\n");
        char link_path[PATH_MAX];
        snprintf(link_path, sizeof(link_path), "%s/dep.d", test.directory);
        unlink(link_path);
        const bool linked = symlink("real.d", link_path) == 0;
        const char* const through[] = { "-MD", "-c", "a.c", "-MF", "dep.d", "-o", "out/same.o", NULL };
        CCCompatibilityRun through_run = cc_compat_run(&test, test.compiler, NULL, through);
        struct stat link_status;
        char target[PATH_MAX];
        const ssize_t target_length = readlink(link_path, target, sizeof(target) - 1);
        if (target_length >= 0)
        {
            target[target_length] = 0;
        }
        char* updated = cc_compat_read(&test, "real.d");
        const char* const plain[] = { "-MD", "-c", "a.c", "-MF", "plain.d", "-o", "out/same.o", NULL };
        CCCompatibilityRun plain_run = cc_compat_run(&test, test.compiler, NULL, plain);
        char* plain_rule = cc_compat_read(&test, "plain.d");
        cc_compat_expect(&test, stale && linked && through_run.status == 0 && plain_run.status == 0 && lstat(link_path, &link_status) == 0 &&
                               S_ISLNK(link_status.st_mode) && target_length > 0 && strcmp(target, "real.d") == 0 && updated != NULL &&
                               plain_rule != NULL && strcmp(updated, "stale\n") != 0 && strcmp(updated, plain_rule) == 0,
                         "a symlinked depfile is written through and left a symlink");
        if (!(through_run.status == 0 && updated != NULL && plain_rule != NULL && strcmp(updated, plain_rule) == 0))
        {
            fprintf(stderr, "  symlink depfile status %d, target: %s\n  updated: %s\n  plain: %s\n  diagnostics: %s\n", through_run.status,
                    target_length > 0 ? target : "(none)", updated != NULL ? updated : "(missing)", plain_rule != NULL ? plain_rule : "(missing)",
                    through_run.errors != NULL ? through_run.errors : "(missing)");
        }
        free(updated);
        free(plain_rule);
        cc_compat_release(&through_run);
        cc_compat_release(&plain_run);
        const char* const null_source[] = { "-dM", "-E", "-x", "c", "/dev/null", NULL };
        CCCompatibilityRun null_predefines = cc_compat_run(&test, test.compiler, NULL, null_source);
        cc_compat_expect(&test, null_predefines.status == 0 && null_predefines.output != NULL && strstr(null_predefines.output, "#define") != NULL,
                         "/dev/null is an empty translation unit");
        if (null_predefines.status != 0)
        {
            fprintf(stderr, "  /dev/null diagnostics: %s\n", null_predefines.errors != NULL ? null_predefines.errors : "(missing)");
        }
        cc_compat_release(&null_predefines);
        const char* const null_object[] = { "-c", "-x", "c", "/dev/null", "-o", "null.o", NULL };
        CCCompatibilityRun null_compile = cc_compat_run(&test, test.compiler, NULL, null_object);
        char null_object_path[PATH_MAX];
        struct stat null_object_status;
        snprintf(null_object_path, sizeof(null_object_path), "%s/null.o", test.directory);
        cc_compat_expect(&test, null_compile.status == 0 && stat(null_object_path, &null_object_status) == 0 && S_ISREG(null_object_status.st_mode) &&
                               null_object_status.st_size > 0, "/dev/null compiles to an object");
        if (null_compile.status != 0)
        {
            fprintf(stderr, "  /dev/null -c diagnostics: %s\n", null_compile.errors != NULL ? null_compile.errors : "(missing)");
        }
        cc_compat_release(&null_compile);
        const char* const dev_stdin[] = { "-dM", "-E", "-x", "c", "/dev/stdin", NULL };
        CCCompatibilityRun stdin_device = cc_compat_run(&test, test.compiler, NULL, dev_stdin);
        cc_compat_expect(&test, stdin_device.status == 0 && stdin_device.output != NULL && strstr(stdin_device.output, "#define") != NULL,
                         "/dev/stdin is read to EOF");
        if (stdin_device.status != 0)
        {
            fprintf(stderr, "  /dev/stdin diagnostics: %s\n", stdin_device.errors != NULL ? stdin_device.errors : "(missing)");
        }
        cc_compat_release(&stdin_device);
        cc_compat_fifo_source(&test);
        cc_compat_pipe_source(&test);
        cc_compat_failed_output_kinds(&test);
        const char* modes[] = { "-pie", "-static", "-static-pie", "-no-pie" };
        for (uint32_t m = 0; m < 4; m += 1)
        {
            const char* args[] = { modes[m], "main.c", "-o", "program", NULL };
            CCCompatibilityRun linked = cc_compat_run(&test, test.compiler, NULL, args);
            const bool position_dependent = m == 1 || m == 3;
            const bool elf = linked.status == 0 && cc_compat_elf(&test, "program", position_dependent ? ET_EXEC : ET_DYN, m == 0 || m == 3);
            cc_compat_expect(&test, elf, modes[m]);
            if (!elf)
            {
                fprintf(stderr, "  link diagnostics: %s\n", linked.errors != NULL ? linked.errors : "(missing)");
            }
            if (elf)
            {
                const char* no_arguments[] = { NULL };
                CCCompatibilityRun executed = cc_compat_run(&test, "./program", NULL, no_arguments);
                cc_compat_expect(&test, executed.status == 0 && executed.output != NULL && strcmp(executed.output, "CC smoke\n") == 0, "requested runtime executes with TLS and libc");
                cc_compat_release(&executed);
            }
            cc_compat_release(&linked);
        }
        const char* const static_order[] = { "-static", "-pie", "main.c", "-o", "program", NULL };
        CCCompatibilityRun priority = cc_compat_run(&test, test.compiler, NULL, static_order);
        cc_compat_expect(&test, priority.status == 0 && cc_compat_elf(&test, "program", ET_EXEC, false), "-pie cannot downgrade a static request");
        cc_compat_release(&priority);
        const char* const static_pie_order[] = { "-static-pie", "-static", "main.c", "-o", "program", NULL };
        priority = cc_compat_run(&test, test.compiler, NULL, static_pie_order);
        cc_compat_expect(&test, priority.status == 0 && cc_compat_elf(&test, "program", ET_DYN, false), "-static cannot downgrade a static PIE request");
        cc_compat_release(&priority);
        cc_compat_no_pie(&test);
        // Feed an actually escaped target/prerequisite rule to GNU make, not just a string oracle.
        files = cc_compat_write(&test, "Makefile", "include space.d\nall: out\\ \\#$$.o\n\t@echo dependency-ready\n");
        const char* const make_rule[] = { "-M", "-MF", "space.d", "-MQ", "out #$.o", "-MP", "space.c", NULL };
        CCCompatibilityRun emitted = cc_compat_run(&test, test.compiler, NULL, make_rule);
        const char* const make_args[] = { "-f", "Makefile", "all", NULL };
        CCCompatibilityRun make = cc_compat_run(&test, "make", NULL, make_args);
        cc_compat_expect(&test, files && emitted.status == 0 && make.status == 0 && make.output != NULL && strstr(make.output, "dependency-ready") != NULL, "GNU make consumes escaped rule");
        cc_compat_release(&emitted);
        cc_compat_release(&make);
        const char* const phony[] = { "-M", "-MP", "a.c", NULL };
        CCCompatibilityRun phony_run = cc_compat_run(&test, test.compiler, NULL, phony);
        const bool phony_text = phony_run.status == 0 && phony_run.output != NULL && strstr(phony_run.output, "\n\n") == NULL && strstr(phony_run.output, "h.h:") != NULL;
        cc_compat_expect(&test, phony_text, "-MP phony rules have no blank line");
        if (!phony_text)
        {
            fprintf(stderr, "  phony output: %s\n", phony_run.output != NULL ? phony_run.output : "(missing)");
            fprintf(stderr, "  phony diagnostics: %s\n", phony_run.errors != NULL ? phony_run.errors : "(missing)");
        }
        cc_compat_release(&phony_run);
        const char* const split_joined[] = { "-I-", "-fsyntax-only", "a.c", NULL };
        CCCompatibilityRun split_joined_run = cc_compat_run(&test, test.compiler, NULL, split_joined);
        cc_compat_expect(&test, split_joined_run.status != 0 && split_joined_run.errors != NULL &&
                               strstr(split_joined_run.errors, "'-I-' not supported, please use -iquote instead") != NULL, "joined -I- is rejected");
        if (split_joined_run.status == 0 || split_joined_run.errors == NULL || strstr(split_joined_run.errors, "'-I-' not supported") == NULL)
        {
            fprintf(stderr, "  -I- diagnostics: %s\n", split_joined_run.errors != NULL ? split_joined_run.errors : "(missing)");
        }
        cc_compat_release(&split_joined_run);
        const char* const split_separate[] = { "-I", "-", "-fsyntax-only", "a.c", NULL };
        CCCompatibilityRun split_separate_run = cc_compat_run(&test, test.compiler, NULL, split_separate);
        cc_compat_expect(&test, split_separate_run.status != 0 && split_separate_run.errors != NULL &&
                               strstr(split_separate_run.errors, "'-I-' not supported, please use -iquote instead") != NULL, "separate -I - is rejected");
        cc_compat_release(&split_separate_run);
        const char* const dash_directory[] = { "-I./-", "-fsyntax-only", "a.c", NULL };
        CCCompatibilityRun dash_directory_run = cc_compat_run(&test, test.compiler, NULL, dash_directory);
        cc_compat_expect(&test, dash_directory_run.status == 0, "a directory spelled ./- is still an include path");
        if (dash_directory_run.status != 0)
        {
            fprintf(stderr, "  ./- diagnostics: %s\n", dash_directory_run.errors != NULL ? dash_directory_run.errors : "(missing)");
        }
        cc_compat_release(&dash_directory_run);
        const bool preprocessed_source = cc_compat_write(&test, "linux.i", "int linux;\n");
        const char* const linux_i[] = { "-fsyntax-only", "linux.i", NULL };
        CCCompatibilityRun linux_i_run = cc_compat_run(&test, test.compiler, NULL, linux_i);
        cc_compat_expect(&test, preprocessed_source && linux_i_run.status == 0, ".i keeps linux as an identifier");
        if (linux_i_run.status != 0)
        {
            fprintf(stderr, "  .i diagnostics: %s\n", linux_i_run.errors != NULL ? linux_i_run.errors : "(missing)");
        }
        cc_compat_release(&linux_i_run);
        const bool macro_source = cc_compat_write(&test, "macro.i", "#define FOO 1\nint FOO;\n");
        const char* const macro_i[] = { "-fsyntax-only", "macro.i", NULL };
        CCCompatibilityRun macro_i_run = cc_compat_run(&test, test.compiler, NULL, macro_i);
        cc_compat_expect(&test, macro_source && macro_i_run.status == 0, ".i does not expand a macro in the output");
        if (macro_i_run.status != 0)
        {
            fprintf(stderr, "  macro.i diagnostics: %s\n", macro_i_run.errors != NULL ? macro_i_run.errors : "(missing)");
        }
        cc_compat_release(&macro_i_run);
        const bool kept = cc_compat_write(&test, "kept.h", "int FOO;\n");
        const bool included = cc_compat_write(&test, "included.i", "#define FOO 1\n#include \"kept.h\"\nint FOO;\n");
        const char* const included_args[] = { "-fsyntax-only", "included.i", NULL };
        CCCompatibilityRun included_run = cc_compat_run(&test, test.compiler, NULL, included_args);
        cc_compat_expect(&test, kept && included && included_run.status == 0, ".i include is not macro-expanded");
        if (included_run.status != 0)
        {
            fprintf(stderr, "  included.i diagnostics: %s\n", included_run.errors != NULL ? included_run.errors : "(missing)");
        }
        cc_compat_release(&included_run);
        const bool linux_source = cc_compat_write(&test, "linux.c", "int linux;\n");
        const char* const linux_c[] = { "-fsyntax-only", "linux.c", NULL };
        CCCompatibilityRun linux_c_run = cc_compat_run(&test, test.compiler, NULL, linux_c);
        cc_compat_expect(&test, linux_source && linux_c_run.status != 0, "a .c file still expands linux");
        cc_compat_release(&linux_c_run);
        const bool plain_source = cc_compat_write(&test, "plain.c", "#define M(x) ((x)+1)\nint v = M(2);\n");
        const char* const fpre[] = { "-E", "-fpreprocessed", "plain.c", NULL };
        CCCompatibilityRun fpre_run = cc_compat_run(&test, test.compiler, NULL, fpre);
        cc_compat_expect(&test, plain_source && fpre_run.status != 0 && fpre_run.errors != NULL && strstr(fpre_run.errors, "-fpreprocessed") != NULL, "-E rejects -fpreprocessed");
        cc_compat_release(&fpre_run);
        const bool injected = cc_compat_write(&test, "inject.c", "int injected(void) { return 0; }\n");
        const char define_newline[] = "FOO=1\n#error injected";
        const char* const define_args[] = { "-fsyntax-only", "-D", define_newline, "inject.c", NULL };
        CCCompatibilityRun define_run = cc_compat_run(&test, test.compiler, NULL, define_args);
        cc_compat_expect(&test, injected && define_run.status == 0 && define_run.errors != NULL && strstr(define_run.errors, "embedded newline") != NULL, "-D keeps only the first line");
        if (!(define_run.status == 0 && define_run.errors != NULL && strstr(define_run.errors, "embedded newline") != NULL))
        {
            fprintf(stderr, "  -D status %d diagnostics: %s\n", define_run.status, define_run.errors != NULL ? define_run.errors : "(missing)");
        }
        cc_compat_release(&define_run);
        char quote_dir[PATH_MAX];
        snprintf(quote_dir, sizeof(quote_dir), "%s/quote", test.directory);
        const bool quote_made = mkdir(quote_dir, 0700) == 0 && cc_compat_write(&test, "quote/a\".h", "int quoted_header;\n") && cc_compat_write(&test, "quoted.c", "int quoted_value;\n");
        const char* const include_quote[] = { "-fsyntax-only", "-include", "quote/a\".h", "quoted.c", NULL };
        CCCompatibilityRun include_quote_run = cc_compat_run(&test, test.compiler, NULL, include_quote);
        cc_compat_expect(&test, quote_made && include_quote_run.status == 0, "-include opens a path that contains a quote");
        if (include_quote_run.status != 0)
        {
            fprintf(stderr, "  quote include diagnostics: %s\n", include_quote_run.errors != NULL ? include_quote_run.errors : "(missing)");
        }
        cc_compat_release(&include_quote_run);
        // A backslash before the newline a synthesized directive appends must not splice the next one: the warning
        // fires, the macro keeps its first line, the spliced #error never runs, and the following -D still applies
        // (#1552's review).
        const bool splice_source = cc_compat_write(&test, "splice.c", "#if BAR != 7\n#error \"BAR-MISSING\"\n#endif\nint splice_value;\n");
        const char define_splice[] = "FOO=1\\\n#error injected";
        const char* const splice_args[] = { "-fsyntax-only", "-D", define_splice, "-D", "BAR=7", "splice.c", NULL };
        CCCompatibilityRun splice_run = cc_compat_run(&test, test.compiler, NULL, splice_args);
        cc_compat_expect(&test, splice_source && splice_run.status == 0 && splice_run.errors != NULL && strstr(splice_run.errors, "embedded newline") != NULL &&
                               strstr(splice_run.errors, "injected") == NULL && strstr(splice_run.errors, "BAR-MISSING") == NULL,
                         "a -D backslash-newline warns and does not splice the next directive");
        if (!(splice_run.status == 0 && splice_run.errors != NULL && strstr(splice_run.errors, "embedded newline") != NULL))
        {
            fprintf(stderr, "  splice status %d diagnostics: %s\n", splice_run.status, splice_run.errors != NULL ? splice_run.errors : "(missing)");
        }
        cc_compat_release(&splice_run);
        // The embedded-newline warning is a real diagnostic: -w silences it and -Werror promotes it (#1552's review).
        const char* const quiet_args[] = { "-E", "-w", "-D", define_newline, "inject.c", NULL };
        CCCompatibilityRun quiet_run = cc_compat_run(&test, test.compiler, NULL, quiet_args);
        cc_compat_expect(&test, injected && quiet_run.status == 0 && (quiet_run.errors == NULL || strstr(quiet_run.errors, "embedded newline") == NULL),
                         "-w silences the embedded-newline warning");
        cc_compat_release(&quiet_run);
        const char* const error_args[] = { "-E", "-Werror", "-D", define_newline, "inject.c", NULL };
        CCCompatibilityRun error_run = cc_compat_run(&test, test.compiler, NULL, error_args);
        cc_compat_expect(&test, injected && error_run.status != 0 && error_run.errors != NULL && strstr(error_run.errors, "embedded newline") != NULL,
                         "-Werror promotes the embedded-newline warning");
        cc_compat_release(&error_run);
        // -fpreprocessed is refused as an option, not as an operand of a value option or an input after -- (#1552's review).
        const char* const operand_args[] = { "-E", "-MT", "-fpreprocessed", "plain.c", NULL };
        CCCompatibilityRun operand_run = cc_compat_run(&test, test.compiler, NULL, operand_args);
        cc_compat_expect(&test, plain_source && operand_run.status == 0, "-MT's operand -fpreprocessed is not an option");
        if (operand_run.status != 0)
        {
            fprintf(stderr, "  -MT operand diagnostics: %s\n", operand_run.errors != NULL ? operand_run.errors : "(missing)");
        }
        cc_compat_release(&operand_run);
        const bool dashdash_source = cc_compat_write(&test, "-fpreprocessed", "int dashdash_input;\n");
        const char* const dashdash_args[] = { "-fsyntax-only", "--", "-fpreprocessed", NULL };
        CCCompatibilityRun dashdash_run = cc_compat_run(&test, test.compiler, NULL, dashdash_args);
        cc_compat_expect(&test, dashdash_source && dashdash_run.status == 0, "an input named -fpreprocessed after -- is not an option");
        if (dashdash_run.status != 0)
        {
            fprintf(stderr, "  -- operand diagnostics: %s\n", dashdash_run.errors != NULL ? dashdash_run.errors : "(missing)");
        }
        cc_compat_release(&dashdash_run);
        // A raw -include keeps its parentage: __INCLUDE_LEVEL__ is 1 and __BASE_FILE__ is <built-in> (#1552's review).
        // The quote in each name is what routes the path through the raw lookup rather than a synthesized directive.
        const bool level_source = cc_compat_write(&test, "quote/l\"evel.h", "#if __INCLUDE_LEVEL__ != 1\n#error \"level\"\n#endif\n");
        const char* const level_args[] = { "-fsyntax-only", "-include", "quote/l\"evel.h", "quoted.c", NULL };
        CCCompatibilityRun level_run = cc_compat_run(&test, test.compiler, NULL, level_args);
        cc_compat_expect(&test, quote_made && level_source && level_run.status == 0, "a quoted-name -include has __INCLUDE_LEVEL__ 1");
        if (level_run.status != 0)
        {
            fprintf(stderr, "  raw include level diagnostics: %s\n", level_run.errors != NULL ? level_run.errors : "(missing)");
        }
        cc_compat_release(&level_run);
        const bool base_source = cc_compat_write(&test, "quote/b\"ase.h", "const char* forced_base = __BASE_FILE__;\n");
        const char* const base_args[] = { "-E", "-include", "quote/b\"ase.h", "quoted.c", NULL };
        CCCompatibilityRun base_run = cc_compat_run(&test, test.compiler, NULL, base_args);
        cc_compat_expect(&test, quote_made && base_source && base_run.status == 0 && base_run.output != NULL && strstr(base_run.output, "\"<built-in>\"") != NULL,
                         "a quoted-name -include has __BASE_FILE__ <built-in>");
        if (!(base_run.status == 0 && base_run.output != NULL && strstr(base_run.output, "\"<built-in>\"") != NULL))
        {
            fprintf(stderr, "  raw include base output: %s\n", base_run.output != NULL ? base_run.output : "(missing)");
        }
        cc_compat_release(&base_run);
        cc_compat_forced_include_depth(&test);
        // A -include path ending in a backslash can't splice the generated directive's line; it is looked up literally
        // and reported missing (#1552's review).
        const char* const trailing_args[] = { "-fsyntax-only", "-include", "quote/a\".h\\", "quoted.c", NULL };
        CCCompatibilityRun trailing_run = cc_compat_run(&test, test.compiler, NULL, trailing_args);
        cc_compat_expect(&test, quote_made && trailing_run.status != 0 && trailing_run.errors != NULL && strstr(trailing_run.errors, "file not found") != NULL,
                         "a trailing-backslash -include path is not found, not spliced");
        cc_compat_release(&trailing_run);
        // _Pragma still runs in an already-preprocessed .i file (#1552's review).
        const bool pragma_source = cc_compat_write(&test, "pragma.i", "_Pragma(\"clang diagnostic push\")\nint pragma_value;\n");
        const char* const pragma_args[] = { "-fsyntax-only", "pragma.i", NULL };
        CCCompatibilityRun pragma_run = cc_compat_run(&test, test.compiler, NULL, pragma_args);
        cc_compat_expect(&test, pragma_source && pragma_run.status == 0, "_Pragma runs in a .i file");
        if (pragma_run.status != 0)
        {
            fprintf(stderr, "  .i _Pragma diagnostics: %s\n", pragma_run.errors != NULL ? pragma_run.errors : "(missing)");
        }
        cc_compat_release(&pragma_run);
        cc_compat_response_files(&test);
        cc_compat_cleanup(&test);
    }
    printf("CC compatibility: %u checks, %u failures\n", test.checks, test.failures);
    return test.failures != 0;
}

#ifdef BUSTER_DRIVER_COMPAT_STANDALONE
int main(int argc, char** argv)
{
    return argc >= 2 && argc <= 3 ? driver_compatibility_tests(argv[1], argc == 3 ? argv[2] : "clang") : 2;
}
#endif
