// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `file`: files of lengths around the block that it reads at once, behind what the buffer has already, and everything that it refuses.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <buster/file.h>
#include <tests/paths.h>
#include <tests/test.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// A directory of the test's own, which file_test_done removes with the files that the tests make.
typedef struct FileTest FileTest;
struct FileTest
{
    char directory[PATH_MAX];
    char path[PATH_MAX + 16];
};

static bool file_test_begin(FileTest* test)
{
    snprintf(test->directory, sizeof(test->directory), "%s/buster-test-file-XXXXXX", oracle_temporary_directory());
    const bool made = BUSTER_CHECK(mkdtemp(test->directory) != NULL);
    snprintf(test->path, sizeof(test->path), "%s/file", test->directory);
    return made;
}

static void file_test_done(const FileTest* test)
{
    unlink(test->path);
    BUSTER_CHECK(rmdir(test->directory) == 0);
}

BUSTER_TEST(file_lengths)
{
    static const uint32_t lengths[] = { 0, 1, 65535, 65536, 65537, 131072, 1000003 };
    FileTest test;
    unsigned char* const bytes = malloc(1000003);
    if (file_test_begin(&test) && BUSTER_CHECK(bytes != NULL))
    {
        uint64_t state = test_seed;
        for (uint32_t i = 0; i < 1000003; i += 1)
        {
            bytes[i] = (unsigned char)test_random(&state);
        }
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(lengths); i += 1)
        {
            FILE* const file = fopen(test.path, "wb");
            BUSTER_CHECK(file != NULL && fwrite(bytes, 1, lengths[i], file) == lengths[i] && fclose(file) == 0);
            PerfBuffer buffer = { 0 };
            BUSTER_CHECK(perf_buffer_append(&buffer, perf_literal("before")) && perf_read_file(test.path, &buffer));
            BUSTER_CHECK(buffer.size == 6u + lengths[i] && memcmp(buffer.data, "before", 6) == 0);
            BUSTER_CHECK(buffer.size == 6u + lengths[i] && memcmp(buffer.data + 6, bytes, lengths[i]) == 0);
            free(buffer.data);
        }
        file_test_done(&test);
    }
    free(bytes);
}

// A file whose size the kernel doesn't know has 0 for it, and all its bytes are read.
BUSTER_TEST(file_of_the_kernel)
{
    PerfBuffer buffer = { 0 };
    BUSTER_CHECK(perf_read_file("/proc/self/status", &buffer) && buffer.size > 5 && memcmp(buffer.data, "Name:", 5) == 0);
    free(buffer.data);
}

BUSTER_TEST(file_refused)
{
    FileTest test;
    PerfBuffer buffer = { 0 };
    if (file_test_begin(&test))
    {
        BUSTER_CHECK(!perf_read_file(test.path, &buffer));
        BUSTER_CHECK(!perf_read_file(test.directory, &buffer));
        BUSTER_CHECK(!perf_read_file("/dev/zero", &buffer));
        // A pipe that nobody writes to, which mustn't keep the test waiting.
        BUSTER_CHECK(mkfifo(test.path, 0600) == 0 && !perf_read_file(test.path, &buffer));
        unlink(test.path);
        // One byte past the limit, all of it a hole, and then the limit itself behind a byte that is there already.
        const int file = open(test.path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        BUSTER_CHECK(file >= 0 && ftruncate(file, (off_t)BUSTER_PERF_BYTE_LIMIT + 1) == 0 && !perf_read_file(test.path, &buffer));
        BUSTER_CHECK(buffer.size == 0);
        BUSTER_CHECK(ftruncate(file, BUSTER_PERF_BYTE_LIMIT) == 0 && perf_buffer_byte(&buffer, 'x') && !perf_read_file(test.path, &buffer));
        close(file);
        file_test_done(&test);
    }
    free(buffer.data);
}
