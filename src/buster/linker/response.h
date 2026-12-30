// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Arguments from @file.
#pragma once

#include <buster/base.h>
#include <dirent.h>
#include <sys/types.h>

typedef struct MainResponseText MainResponseText;
struct MainResponseText
{
    MainResponseText* next;
    dev_t device;
    ino_t inode;
    size_t length;
    char bytes[];
};

typedef struct MainResponseArguments MainResponseArguments;
struct MainResponseArguments
{
    char** arguments;
    MainResponseText* texts;
    uint32_t count;
    uint32_t files;
    size_t bytes;
};

extern MainResponseArguments main_response_arguments;

void main_response_release(MainResponseArguments* storage);

bool main_response_expand(int* count, char*** arguments);
