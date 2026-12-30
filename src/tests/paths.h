// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The temporary directory the tests build their trees in (#1104): $TMPDIR (or /tmp) with runs of slashes collapsed and
// trailing slashes removed, so that a path a test spells and a path a tool resolves from its working directory name the
// same bytes. A value too long for the buffer is returned raw rather than truncated. This thread's buffer, valid until
// the next call here.
#pragma once

#include <buster/base.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUSTER_TEST_TEMPORARY_BYTES 4096

// The compiler driver the tests run as their reference: clang, which also builds this compiler, rather than the system's
// cc, which GNU/Linux usually makes GCC. A test that would spell "cc" names this instead.
#define BUSTER_TEST_CC "clang"

// Runtime test data is relative to the selected fixture root, never to the build's source directory. A failed join
// leaves no usable partial path: callers must reject it rather than accidentally opening a different fixture.
static inline BUSTER_MAYBE_UNUSED bool test_fixture_path(char* path, size_t capacity, const char* root, const char* relative)
{
    bool valid = capacity != 0 && root != NULL && root[0] != 0 && relative != NULL && relative[0] != 0;
    if (valid)
    {
        const size_t length = strlen(root);
        const int written = snprintf(path, capacity, "%s%s%s", root, root[length - 1] == '/' ? "" : "/", relative);
        valid = written >= 0 && (size_t)written < capacity;
    }
    if (!valid && capacity != 0)
    {
        path[0] = 0;
    }
    return valid;
}

// The buffer, one for the whole executable: main.c's unit defines it, and every other object, a unit of main.c or a
// benchmark's object of its own, declares it. Every object that includes this file is linked with main.c's. A buffer of
// each object's own was 19 of the executable's 22 pages of zero thread-local data, which the C library clears at every
// thread's start, the process's first among them: 18 of an empty file's faults on the 9700X (#1444).
#if defined(BUSTER_UNIT) && BUSTER_UNIT == BUSTER_UNIT_DRIVER
_Thread_local char oracle_temporary_buffer[BUSTER_TEST_TEMPORARY_BYTES];
#else
extern _Thread_local char oracle_temporary_buffer[BUSTER_TEST_TEMPORARY_BYTES];
#endif

#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DYNAMIC || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// Older capture configurations used the checker-specific name for the same directory.
static inline BUSTER_MAYBE_UNUSED const char* test_profile_directory(const char** variable)
{
    *variable = "BUSTER_TEST_PROFILE_DIR";
    const char* path = getenv(*variable);
    if (path == 0 || *path == 0)
    {
        *variable = "BUSTER_CHECKER_PROFILE_DIR";
        path = getenv(*variable);
    }
    return path != 0 && *path != 0 ? path : 0;
}
#endif

static inline BUSTER_MAYBE_UNUSED const char* oracle_temporary_directory(void)
{
    char* directory = oracle_temporary_buffer;
    const char* base = getenv("TMPDIR");
    base = base != 0 && base[0] != 0 ? base : "/tmp";
    size_t length = 0;
    bool slash = false;
    bool fits = true;
    for (size_t at = 0; fits && base[at] != 0; at += 1)
    {
        if (base[at] == '/')
        {
            if (slash && length != 0)
            {
                continue;
            }
            slash = true;
        }
        else
        {
            slash = false;
        }
        if (length + 1 >= BUSTER_TEST_TEMPORARY_BYTES)
        {
            fits = false;
        }
        else
        {
            directory[length] = base[at];
            length += 1;
        }
    }
    while (length > 1 && directory[length - 1] == '/')
    {
        length -= 1;
    }
    directory[length] = 0;
    return fits ? directory : base;
}
