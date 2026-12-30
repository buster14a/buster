// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of copy.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;
typedef struct ForeignTestSystem ForeignTestSystem;

typedef struct ForeignCopyTestSource ForeignCopyTestSource;
struct ForeignCopyTestSource
{
    const char* file;
    const char* text;
    // Compiled with -fPIC (the library, and a program that must reach its data through the GOT) or as clang compiles a
    // PIE's code by default.
    bool pic;
    const char* library;
    const char* version;
};

// The cases: the fixture objects each links (after the C runtime's for those with main), and what it must do.
typedef enum ForeignCopyTestCase
{
    FOREIGN_COPY_TEST_DATA,
    FOREIGN_COPY_TEST_LIBC,
    FOREIGN_COPY_TEST_LOADER,
    FOREIGN_COPY_TEST_FUNCTION,
    FOREIGN_COPY_TEST_EMPTY,
    FOREIGN_COPY_TEST_MANY,
    FOREIGN_COPY_TEST_PROTECTED,
    FOREIGN_COPY_TEST_CASES,
} ForeignCopyTestCase;

uint32_t foreign_copy_test_copies(const DynamicTestImage* image, char* text, uint64_t capacity);

bool foreign_copy_test_run(const char* directory, char* executable, ForeignCopyTestCase test, Arena* arena);

bool foreign_copy_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system);
