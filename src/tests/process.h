// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of process.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>

#define BUSTER_TEST_RUN_SECONDS 60
#define BUSTER_TEST_PATH_BYTES 4096

// Running programs
// How a program run by test_run_status ended, so that a check can say which way it failed: the spawn's error
// (its file actions' or posix_spawnp's, after its retries; 0 once the program started), and, for a started program,
// waitpid's error (0 once it was reaped), whether it ran out of time (and was killed), and its wait status.
typedef struct TestRun TestRun;
struct TestRun
{
    int spawn_error;
    int wait_error;
    bool timed_out;
    int status;
};

int test_run_status(char* const* arguments, const char* output_path, const char* error_path, char* const* environment, TestRun* run);

int test_run_environment(char* const* arguments, const char* output_path, const char* error_path, char* const* environment);
int test_run(char* const* arguments, const char* output_path, const char* error_path);

String8 test_read_file(Arena* arena, const char* path);

bool test_write_file(const char* path, const void* bytes, uint64_t size);

bool test_harness(const char* directory, char* path, uint64_t capacity, bool keep);
