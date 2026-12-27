// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A one-item draw on an already qualified CPU, through the real kernel evidence producer
// (src/buster/tools/ci/vector-kernels.c)
// and the real verdict (src/buster/tools/ci/vector-draw.c): a stand-in compiler whose test-link passes, then reports a
// difference and fails, then crashes. Only the passing run may record the item's kernels, and only it passes the verdict.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static int run(const char *command)
{
    int raw = system(command);
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
}

static bool write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static bool file_contains(const char *path, const char *needle)
{
    FILE *file = fopen(path, "rb");
    bool found = false;
    if (file != NULL)
    {
        char buffer[65536];
        size_t got = fread(buffer, 1, sizeof(buffer) - 1, file);
        buffer[got] = 0;
        found = strstr(buffer, needle) != NULL;
        fclose(file);
    }
    return found;
}

static bool file_has_line(const char *path, const char *line)
{
    FILE *file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char buffer[4096];
        while (!found && fgets(buffer, sizeof(buffer), file) != NULL)
        {
            buffer[strcspn(buffer, "\n")] = 0;
            found = strcmp(buffer, line) == 0;
        }
        fclose(file);
    }
    return found;
}

static const char fake_compiler[] =
    "#!/usr/bin/env bash\n"
    "[ \"$#\" -eq 1 ] && [ \"$1\" = test-link ] || { echo \"stand-in compiler: unexpected arguments: $*\" >&2; exit 2; }\n"
    "echo 'templates against the builder: 32768 entries and their marked copies, 0 differ'\n"
    "case \"${BUSTER_TEST_VECTOR_SEED:?}\" in\n"
    "    control) exit 0 ;;\n"
    "    mismatch) echo 'random digest in 64-bit mode: 0x0123456789abcdef (not the recorded one)'; exit 1 ;;\n"
    "    crash) kill -SEGV \"$$\" ;;\n"
    "esac\n"
    "exit 2\n";

int main(void)
{
    char work[] = "/tmp/vector-seeds.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    setenv("BUSTER_HOST_ARCH", "vector", 1);
    setenv("BUSTER_VECTOR_CONFIGURATIONS", "none", 1);
    setenv("BUSTER_VECTOR_ITEMS", "n1", 1);
    setenv("BUSTER_SANITIZER_OPTIMIZATION", "3", 1);
    setenv("GITHUB_RUN_ATTEMPT", "1", 1);
    setenv("GITHUB_RUN_ID", "1", 1);
    setenv("GITHUB_REPOSITORY", "buster14a/buster", 1);
    setenv("RUNNER_TEMP", work, 1);
    unsetenv("GITHUB_STEP_SUMMARY");
    unsetenv("BUSTER_DRAW_ROW");
    char compiler[512];
    char records[512];
    char prefix[512];
    char draw[512];
    char bin[512];
    char gh[512];
    char log[512];
    char verdict[512];
    char kernel_tool[512];
    char draw_tool[512];
    char record[512];
    char assign[512];
    snprintf(compiler, sizeof(compiler), "%s/compiler", work);
    snprintf(records, sizeof(records), "%s/records", work);
    snprintf(prefix, sizeof(prefix), "%s/vector-O3-1", records);
    snprintf(draw, sizeof(draw), "%s-evidence-n1", prefix);
    snprintf(assign, sizeof(assign), "%s-assign-1-n1x1", prefix);
    snprintf(bin, sizeof(bin), "%s/bin", work);
    snprintf(gh, sizeof(gh), "%s/gh", bin);
    snprintf(log, sizeof(log), "%s/kernels.log", work);
    snprintf(verdict, sizeof(verdict), "%s/verdict.log", work);
    snprintf(kernel_tool, sizeof(kernel_tool), "%s/vector-kernels", work);
    snprintf(draw_tool, sizeof(draw_tool), "%s/vector-draw", work);
    snprintf(record, sizeof(record), "%s/record", draw);
    setenv("BUSTER_COMPILER", compiler, 1);
    bool ok = write_file(compiler, fake_compiler) && chmod(compiler, 0755) == 0 &&
              mkdir(records, 0755) == 0 && mkdir(draw, 0755) == 0 && mkdir(assign, 0755) == 0 && mkdir(bin, 0755) == 0;
    char rest[512];
    char rest_file[512];
    snprintf(rest, sizeof(rest), "%s-rest-collect-1", prefix);
    snprintf(rest_file, sizeof(rest_file), "%s/assign.tsv", rest);
    ok = ok && mkdir(rest, 0755) == 0 && write_file(rest_file, "request\tstatus\tremaining\treset\tendpoint\n") &&
         write_file(gh, "#!/bin/sh\nexit 1\n") && chmod(gh, 0755) == 0 &&
         ({ char build_command[4096]; snprintf(build_command, sizeof(build_command), "clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/vector-kernels.c -o '%s'", kernel_tool); run(build_command) == 0; }) &&
         ({ char build_command[4096]; snprintf(build_command, sizeof(build_command), "clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/vector-draw.c -o '%s'", draw_tool); run(build_command) == 0; });
    char* digest_line = NULL;
    if (ok)
    {
        FILE *pipe = popen("sha256sum \"$BUSTER_COMPILER\" | cut -d ' ' -f 1", "r");
        if (pipe != NULL)
        {
            char buffer[128];
            if (fgets(buffer, sizeof(buffer), pipe) != NULL)
            {
                buffer[strcspn(buffer, "\n")] = 0;
                digest_line = strdup(buffer);
            }
            (void)pclose(pipe);
        }
    }
    char path[4096];
    const char *old_path = getenv("PATH");
    snprintf(path, sizeof(path), "%s:%s", bin, old_path != NULL ? old_path : "/usr/bin:/bin");
    setenv("PATH", path, 1);
    const char *seeds[] = { "control", "mismatch", "crash" };
    for (size_t i = 0; ok && i < 3; i += 1)
    {
        char record_text[1024];
        snprintf(record_text, sizeof(record_text), "level\t1\ncandidate\t1\ndecision\ttook n1\nprobe\tqualified\ncpu\tfixture\nsuite\tpassed\nitem\tn1\nconfiguration\tnone\nshard\t1\nproduct\tbuilt %s\n", digest_line != NULL ? digest_line : "");
        ok = write_file(record, record_text);
        setenv("BUSTER_TEST_VECTOR_SEED", seeds[i], 1);
        char command[4096];
        snprintf(command, sizeof(command), "'%s' '%s' > '%s' 2>&1", kernel_tool, draw, log);
        int status = run(command);
        snprintf(command, sizeof(command), "'%s' verdict '%s' > '%s' 2>&1", draw_tool, records, verdict);
        int result = run(command);
        if (strcmp(seeds[i], "control") == 0)
        {
            ok = status == 0 && result == 0 && file_has_line(record, "kernels\ttest-link: passed");
        }
        else
        {
            ok = status == 1 && result == 1 && file_contains(log, "test-link failed on this CPU") && !file_contains(record, "\nkernels\t") &&
                 file_contains(verdict, "Item(s) n1 have no single passing");
        }
    }
    free(digest_line);
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    return ok ? 0 : 1;
}
