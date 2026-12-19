// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The drawn item's runtime evidence (#2033): host_isa.h takes the build's target, and the item's compiler runs its
// AVX-512 kernels on this CPU: test-link's checks of the link representation, whose programs' objects the vector import
// reads and whose names vector code hashes, which must pass. Appended to DRAW/record only after both pass; the test's output
// stays in DRAW/kernels.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int wait_status(pid_t child)
{
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &status, 0);
    }
    while (waited < 0 && errno == EINTR);
    int result = 1;
    if (waited == child)
    {
        result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    }
    return result;
}

static int run(char** argv, const char* output_path)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        if (output_path != NULL)
        {
            FILE* file = fopen(output_path, "wb");
            if (file == NULL || dup2(fileno(file), STDOUT_FILENO) < 0 || dup2(fileno(file), STDERR_FILENO) < 0)
            {
                _exit(125);
            }
            fclose(file);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (child > 0)
    {
        result = wait_status(child);
    }
    return result;
}

static char* host_flags(size_t* count)
{
    FILE* pipe = popen("./build.sh print-host-flags", "r");
    char* data = NULL;
    size_t length = 0;
    size_t capacity = 0;
    bool ok = pipe != NULL;
    if (pipe != NULL)
    {
        unsigned char chunk[4096];
        size_t got = 0;
        while (ok && (got = fread(chunk, 1, sizeof(chunk), pipe)) != 0)
        {
            if (length + got + 1 > capacity)
            {
                capacity = capacity == 0 ? 4096 : capacity * 2;
                while (capacity < length + got + 1)
                {
                    capacity *= 2;
                }
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
            }
            if (ok)
            {
                memcpy(data + length, chunk, got);
                length += got;
            }
        }
        ok = pclose(pipe) == 0 && ok;
    }
    if (ok && data != NULL)
    {
        data[length] = 0;
    }
    size_t total = 0;
    if (ok && data != NULL)
    {
        size_t position = 0;
        while (position < length)
        {
            position += strlen(data + position) + 1;
            total += 1;
        }
    }
    else
    {
        free(data);
        data = NULL;
        total = 0;
    }
    *count = total;
    return data;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2)
    {
    const char* draw = argv[1];
    const char* compiler = getenv("BUSTER_COMPILER");
    size_t flag_count = 0;
    char* flags = host_flags(&flag_count);
    bool ok = flags != NULL && flag_count != 0 && compiler != NULL && compiler[0] != 0;
    char* clang_args[512];
    size_t clang_count = 0;
    if (ok)
    {
        clang_args[clang_count++] = "clang";
        size_t position = 0;
        for (size_t i = 0; i < flag_count; i += 1)
        {
            clang_args[clang_count++] = flags + position;
            position += strlen(flags + position) + 1;
        }
        clang_args[clang_count++] = "-Isrc";
        clang_args[clang_count++] = "-E";
        clang_args[clang_count++] = "-include";
        clang_args[clang_count++] = "src/buster/compiler/host_isa.h";
        clang_args[clang_count++] = "-x";
        clang_args[clang_count++] = "c";
        clang_args[clang_count++] = "/dev/null";
        clang_args[clang_count++] = "-o";
        clang_args[clang_count++] = "/dev/null";
        clang_args[clang_count] = NULL;
        ok = clang_count < 512 && run(clang_args, NULL) == 0;
    }
    char kernels[4096];
    snprintf(kernels, sizeof(kernels), "%s/kernels", draw);
    int status = 1;
    if (ok)
    {
        char* test_args[] = { (char*)compiler, "test-link", NULL };
        status = run(test_args, kernels);
        FILE* file = fopen(kernels, "rb");
        if (file != NULL)
        {
            char buffer[65536];
            size_t got = 0;
            while ((got = fread(buffer, 1, sizeof(buffer), file)) != 0)
            {
                fwrite(buffer, 1, got, stdout);
            }
            fclose(file);
        }
        if (status != 0)
        {
            fprintf(stderr, "::error title=Vector kernels::test-link failed on this CPU (status %d)\n", status);
            ok = false;
        }
    }
    if (ok)
    {
        char record[4096];
        snprintf(record, sizeof(record), "%s/record", draw);
        FILE* file = fopen(record, "ab");
        ok = file != NULL;
        if (file != NULL)
        {
            fprintf(file, "target\t");
            size_t position = 0;
            for (size_t i = 0; i < flag_count; i += 1)
            {
                const char* flag = flags + position;
                position += strlen(flag) + 1;
                fprintf(file, "%s%s", i == 0 ? "" : " ", flag);
            }
            fputs("\nhost-vector\t1\nkernels\ttest-link: passed\n", file);
            ok = fclose(file) == 0 && ok;
        }
    }
    free(flags);
    result = ok ? 0 : 1;
    }
    else
    {
        fputs("usage: vector-kernels DRAW\n", stderr);
    }
    return result;
}
