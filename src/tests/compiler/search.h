// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The command lines and observations shared by the standalone search tools (#5715, G1). One tab per argument,
// including the subcommand of a joined driver. Neither a shell nor the name of the executable decides the mode.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../buster/base.h"

#define BUSTER_SEARCH_ARGS 16
#define BUSTER_SEARCH_LINE 4096

typedef struct WfCommand WfCommand;
struct WfCommand
{
    char line[BUSTER_SEARCH_LINE];
    char* words[BUSTER_SEARCH_ARGS];
    uint32_t count;
};

typedef struct WfSearch WfSearch;
struct WfSearch
{
    const char* modes;
    const char* profile;
    const char* events;
    WfCommand command[4];
    FILE* output;
    uint32_t seed;
};

// The two tape generators use the low 40 bits for the case number and mode. Seed zero stays reserved for
// the gate. A replay token always describes the choices directly, independent of the seed.
static inline bool wf_search_seed(WfSearch* search, const char* text)
{
    char* end = NULL;
    const unsigned long seed = strtoul(text, &end, 10);
    const bool ok = search->seed == 0 && *text >= '0' && *text <= '9' && *end == '\0' && seed > 0 && seed < ((uint32_t)1 << 24);
    if (ok)
    {
        search->seed = (uint32_t)seed;
    }
    return ok;
}

static inline bool wf_search_option(WfSearch* search, const char* name, const char* value)
{
    const char** const slot = strcmp(name, "--modes") == 0 ? &search->modes : strcmp(name, "--profile") == 0 ? &search->profile : strcmp(name, "--events") == 0 ? &search->events : NULL;
    const bool ok = slot != NULL && *slot == NULL && *value != '\0';
    if (ok)
    {
        *slot = value;
    }
    return ok;
}

// PROFILE TAB O0|O1|O2|O3 TAB PATH [TAB ARG ...]. Every selected command belongs to the revision being tested.
// A partial table must never silently pick up one of the gate's defaults.
static inline bool wf_search_open(WfSearch* search, uint32_t required)
{
    bool ok = (search->modes == NULL) == (search->profile == NULL);
    if (ok && search->modes != NULL)
    {
        FILE* const file = fopen(search->modes, "r");
        uint32_t found = 0;
        char line[BUSTER_SEARCH_LINE];
        ok = file != NULL;
        while (ok && fgets(line, sizeof(line), file) != NULL)
        {
            char* const end = strchr(line, '\n');
            ok = end != NULL && strchr(line, '\r') == NULL;
            if (ok && line[0] != '#' && line[0] != '\n')
            {
                *end = '\0';
                char* rest = line;
                const char* const profile = strsep(&rest, "\t");
                const char* const level = strsep(&rest, "\t");
                ok = *profile != '\0' && level != NULL && level[0] == 'O' && level[1] >= '0' && level[1] <= '3' && level[2] == '\0' && rest != NULL && *rest != '\0';
                if (ok && strcmp(search->profile, profile) == 0)
                {
                    const uint32_t index = (uint32_t)(level[1] - '0');
                    WfCommand* const command = &search->command[index];
                    ok = command->count == 0;
                    memcpy(command->line, rest, strlen(rest) + 1);
                    rest = command->line;
                    while (ok && rest != NULL)
                    {
                        char* const word = strsep(&rest, "\t");
                        ok = word[0] != '\0' && command->count < BUSTER_SEARCH_ARGS;
                        if (ok)
                        {
                            command->words[command->count++] = word;
                        }
                    }
                    found |= (uint32_t)1 << index;
                }
            }
        }
        ok = ok && (found & required) == required && !ferror(file);
        if (file != NULL)
        {
            ok = fclose(file) == 0 && ok;
        }
        for (uint32_t i = 0; ok && i < 4; i += 1)
        {
            if (((required >> i) & 1) != 0 && access(search->command[i].words[0], X_OK) != 0)
            {
                fprintf(stderr, "cannot execute %s\n", search->command[i].words[0]);
                ok = false;
            }
        }
        if (!ok)
        {
            fprintf(stderr, "%s: missing or invalid mode commands for %s\n", search->modes, search->profile);
        }
    }
    if (ok && search->events != NULL)
    {
        search->output = fopen(search->events, "wx");
        ok = search->output != NULL;
        if (!ok)
        {
            perror(search->events);
        }
    }
    return ok;
}

// One observation per row, even if a different one in the same case is known. The replay token and the text
// are evidence. The reporter compares the cause and diagnostic separately. Escape arbitrary lines from a compiler.
static inline void wf_search_event(const WfSearch* search, const char* token, const char* kind, const char* cause, const char* message, const char* program)
{
    FILE* const out = search->output;
    if (out != NULL)
    {
        const char* const fields[] = { token, kind, cause, message, program };
        for (uint32_t i = 0; i < 5; i += 1)
        {
            for (const char* p = fields[i]; *p != '\0'; p += 1)
            {
                if (*p == '\\' || *p == '\n' || *p == '\t' || *p == '\r')
                {
                    fputc('\\', out);
                    fputc(*p == '\n' ? 'n' : *p == '\t' ? 't' : *p == '\r' ? 'r' : '\\', out);
                }
                else
                {
                    fputc(*p, out);
                }
            }
            fputc(i == 4 ? '\n' : '\t', out);
        }
        (void)fflush(out);
    }
}

// Only the process that has accounted for every worker writes this trailer. A short file isn't a clean search.
static inline void wf_search_total(const WfSearch* search, uint64_t cases, uint64_t compared)
{
    if (search->output != NULL)
    {
        fprintf(search->output, "total\t%llu\t%llu\n", (unsigned long long)cases, (unsigned long long)compared);
        (void)fflush(search->output);
    }
}

static inline bool wf_search_close(const WfSearch* search)
{
    FILE* const out = search->output;
    const bool ok = out == NULL || !ferror(out);
    return (out == NULL || fclose(out) == 0) && ok;
}
