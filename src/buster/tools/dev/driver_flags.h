// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The reader of src/buster/app/drivers.flags, the wavefront drivers' flags (#5964), for tests/compiler/gates.c and
// src/buster/tools/ci/build-benchmarks.c. drivers.flags has the format.
#ifndef BUSTER_WF_DRIVER_FLAGS_H
#define BUSTER_WF_DRIVER_FLAGS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BUSTER_WF_DRIVER_FLAGS_PATH "src/buster/app/drivers.flags"
// Where a revision from before #6269's move has it, and what the drivers' names begin with there.
#define BUSTER_WF_DRIVER_FLAGS_PATH_BEFORE "tools/wavefront/drivers.flags"
#define BUSTER_WF_DRIVER_PREFIX_BEFORE "buster-wf-"
#define BUSTER_WF_DRIVER_PREFIX "buster-"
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
static inline bool wf_driver_flags_parse(char* text, const char* driver, WfDriverFlags* flags)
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
static inline bool wf_driver_flags_read(const char* path, char* text, size_t capacity)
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

// buster-opt's compile flags during the #5964..#5965 era (after #5800 added -enable-ipra and before #5965 moved
// buster-opt into drivers.flags without it).
#define BUSTER_WF_OPT_LEGACY_COMPILE "-O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -fno-pie"

static inline bool wf_driver_flags_join(const WfFlagList* list, char* out, size_t capacity)
{
    size_t used = 0u;
    bool ok = list->count != 0u && capacity > 0u;
    for (uint32_t i = 0u; ok && i < list->count; i += 1u)
    {
        const char* const word = list->items[i];
        const size_t len = strlen(word);
        const bool safe = len > 0u && strspn(word, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/+=-,:") == len;
        const size_t need = (i != 0u ? 1u : 0u) + len + 1u;
        ok = safe && used + need <= capacity;
        if (ok)
        {
            if (i != 0u)
            {
                out[used] = ' ';
                used += 1u;
            }
            memcpy(out + used, word, len);
            used += len;
        }
    }
    if (capacity > 0u)
    {
        out[ok ? used : 0u] = '\0';
    }
    return ok;
}

// The path of drivers.flags below TREE, a checkout of any revision.
static inline const char* wf_driver_flags_place(const char* tree)
{
    char path[4096];
    const int length = snprintf(path, sizeof(path), "%s/" BUSTER_WF_DRIVER_FLAGS_PATH, tree);
    return length > 0 && (size_t)length < sizeof(path) && access(path, R_OK) == 0 ? BUSTER_WF_DRIVER_FLAGS_PATH : BUSTER_WF_DRIVER_FLAGS_PATH_BEFORE;
}

// Whether NAME, in some revision's list, is what DRIVER is called today.
static inline bool wf_driver_flags_names(const char* name, const char* driver)
{
    const size_t before = strlen(BUSTER_WF_DRIVER_PREFIX_BEFORE);
    const size_t now = strlen(BUSTER_WF_DRIVER_PREFIX);
    return strcmp(name, driver) == 0 || (strncmp(name, BUSTER_WF_DRIVER_PREFIX_BEFORE, before) == 0 && strncmp(driver, BUSTER_WF_DRIVER_PREFIX, now) == 0 && strcmp(name + before, driver + now) == 0);
}

// Reads PATH (a tree's drivers.flags, at wf_driver_flags_place) and formats DRIVER's compile and link lists as single-space
// strings. Fails on read error, any malformed/empty/duplicate line, or a partial DRIVER entry. When ALLOW_OPT_LEGACY
// is true and DRIVER is "buster-opt", a valid post-#5964 drivers.flags (containing valid buster-cc compile and
// link lines) that omits buster-opt resolves to BUSTER_WF_OPT_LEGACY_COMPILE and buster-cc's link flags.
static inline bool wf_driver_flags_resolve(const char* path, const char* driver, bool allow_opt_legacy, char* compile_out, size_t compile_cap, char* link_out, size_t link_cap, bool* used_legacy)
{
    char text[8192];
    bool ok = wf_driver_flags_read(path, text, sizeof(text));
    WfDriverFlags target = { 0 };
    WfDriverFlags cc = { 0 };
    bool saw_target = false;
    bool legacy = false;
    char* lines = NULL;
    for (char* line = ok ? strtok_r(text, "\n", &lines) : NULL; line != NULL && ok; line = strtok_r(NULL, "\n", &lines))
    {
        if (line[0] != '#')
        {
            char* words = NULL;
            const char* const name = strtok_r(line, " ", &words);
            const char* const kind = name != NULL ? strtok_r(NULL, " ", &words) : NULL;
            const bool is_compile = kind != NULL && strcmp(kind, "compile") == 0;
            const bool is_link = kind != NULL && strcmp(kind, "link") == 0;
            ok = name != NULL && (is_compile || is_link);
            const bool is_target = ok && wf_driver_flags_names(name, driver);
            const bool is_cc = ok && wf_driver_flags_names(name, "buster-cc");
            saw_target = saw_target || is_target;
            WfFlagList* const target_list = is_target ? (is_compile ? &target.compile : &target.link) : NULL;
            WfFlagList* const cc_list = is_cc && !is_target ? (is_compile ? &cc.compile : &cc.link) : NULL;
            ok = ok && (target_list == NULL || target_list->count == 0u) && (cc_list == NULL || cc_list->count == 0u);
            uint32_t count = 0u;
            for (char* word = ok ? strtok_r(NULL, " ", &words) : NULL; word != NULL && ok; word = strtok_r(NULL, " ", &words))
            {
                ok = count < BUSTER_WF_DRIVER_FLAGS_MAX;
                if (ok && target_list != NULL)
                {
                    target_list->items[target_list->count] = word;
                    target_list->count += 1u;
                }
                if (ok && cc_list != NULL)
                {
                    cc_list->items[cc_list->count] = word;
                    cc_list->count += 1u;
                }
                count += 1u;
            }
            ok = ok && count != 0u;
        }
    }
    if (ok && saw_target)
    {
        ok = target.compile.count != 0u && target.link.count != 0u &&
             wf_driver_flags_join(&target.compile, compile_out, compile_cap) &&
             wf_driver_flags_join(&target.link, link_out, link_cap);
    }
    else if (ok && !saw_target && allow_opt_legacy && strcmp(driver, "buster-opt") == 0 && cc.compile.count != 0u && cc.link.count != 0u)
    {
        const size_t legacy_len = strlen(BUSTER_WF_OPT_LEGACY_COMPILE);
        ok = legacy_len + 1u <= compile_cap && wf_driver_flags_join(&cc.link, link_out, link_cap);
        if (ok)
        {
            memcpy(compile_out, BUSTER_WF_OPT_LEGACY_COMPILE, legacy_len + 1u);
            legacy = true;
        }
    }
    else
    {
        ok = false;
    }
    if (!ok)
    {
        if (compile_cap > 0u)
        {
            compile_out[0] = '\0';
        }
        if (link_cap > 0u)
        {
            link_out[0] = '\0';
        }
    }
    if (used_legacy != NULL)
    {
        *used_legacy = ok && legacy;
    }
    return ok;
}

#endif
