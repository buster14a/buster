// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The reader of tools/wavefront/drivers.flags, the wavefront drivers' flags (#5964), for wf_gates.c and
// tools/ci/build-benchmarks.c. drivers.flags has the format.
#ifndef BUSTER_WF_DRIVER_FLAGS_H
#define BUSTER_WF_DRIVER_FLAGS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BUSTER_WF_DRIVER_FLAGS_PATH "tools/wavefront/drivers.flags"
// The most flags one line may have; a caller's argument array holds a driver's two lines beside its own arguments.
#define BUSTER_WF_DRIVER_FLAGS_MAX 48u

typedef struct WfFlagList WfFlagList;
struct WfFlagList
{
    char* items[BUSTER_WF_DRIVER_FLAGS_MAX];
    uint32_t count;
};

typedef struct WfDriverFlags WfDriverFlags;
struct WfDriverFlags
{
    WfFlagList compile;
    WfFlagList link;
};

// Splits TEXT, drivers.flags' contents, in place, and points FLAGS at DRIVER's words in it. False when a line is
// neither a comment nor a driver's list, or DRIVER lacks a line, has one twice, or one with no flag or too many.
static bool wf_driver_flags_parse(char* text, const char* driver, WfDriverFlags* flags)
{
    memset(flags, 0, sizeof(*flags));
    bool result = true;
    char* lines = NULL;
    for (char* line = strtok_r(text, "\n", &lines); line != NULL && result; line = strtok_r(NULL, "\n", &lines))
    {
        if (line[0] != '#')
        {
            char* words = NULL;
            const char* const name = strtok_r(line, " ", &words);
            const char* const kind = name != NULL ? strtok_r(NULL, " ", &words) : NULL;
            const bool compile = kind != NULL && strcmp(kind, "compile") == 0;
            result = compile || (kind != NULL && strcmp(kind, "link") == 0);
            if (result && strcmp(name, driver) == 0)
            {
                WfFlagList* const list = compile ? &flags->compile : &flags->link;
                result = list->count == 0u;
                for (char* word = strtok_r(NULL, " ", &words); word != NULL && result; word = strtok_r(NULL, " ", &words))
                {
                    result = list->count < BUSTER_WF_DRIVER_FLAGS_MAX;
                    if (result)
                    {
                        list->items[list->count] = word;
                        list->count += 1u;
                    }
                }
            }
        }
    }
    return result && flags->compile.count != 0u && flags->link.count != 0u;
}

// Reads the file at PATH into TEXT, a string of fewer than CAPACITY bytes. False when it can't, or it doesn't fit.
static bool wf_driver_flags_read(const char* path, char* text, size_t capacity)
{
    bool result = false;
    FILE* const file = fopen(path, "rb");
    if (file != NULL)
    {
        const size_t length = fread(text, 1u, capacity, file);
        result = length < capacity && ferror(file) == 0;
        text[result ? length : 0u] = '\0';
        fclose(file);
    }
    return result;
}

#endif
