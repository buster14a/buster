// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The file that benchmark-floors samples (floors_input.c).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

#define BUSTER_FLOORS_INPUT_PATH_BYTES 4096

typedef struct FloorsInput FloorsInput;
struct FloorsInput
{
    char path[BUSTER_FLOORS_INPUT_PATH_BYTES];
    const char* source;
    struct stat status;
    int file;
};

int floors_input_select(FloorsInput* input, const char* requested, FILE* maps, const char* const* directories, size_t directory_count, uint64_t maximum_size);

int floors_input_find(FloorsInput* input, const char* requested, uint64_t maximum_size);
