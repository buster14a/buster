// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The table of modules (modules.txt, whose first lines say what each of its lines means), as `modules` and `module-tests` read it. A table that
// can't be read, or that has nothing to check, ends the program with status 2.
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define BUSTER_MODULES_PROGRAMS 31u
#define BUSTER_MODULES_FLAGS 64u
#define BUSTER_MODULES_NONE UINT32_MAX

static const char* modules_tool = "modules"; // what the messages begin with

__attribute__((noreturn, format(printf, 1, 2))) static void modules_die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "%s: ", modules_tool);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

static void* modules_grow(void* items, uint32_t* capacity, uint32_t count, size_t size)
{
    if (count > *capacity)
    {
        *capacity = count > 2u * *capacity ? count + 64u : 2u * *capacity;
        items = realloc(items, (size_t)*capacity * size);
        if (items == NULL)
        {
            modules_die("out of memory");
        }
    }
    return items;
}

__attribute__((format(printf, 1, 2))) static char* modules_text(const char* format, ...)
{
    va_list arguments;
    char* text = NULL;
    va_start(arguments, format);
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0)
    {
        modules_die("out of memory");
    }
    return text;
}

// A file's bytes with a zero behind them, or null.
static char* modules_read(const char* path)
{
    FILE* const file = fopen(path, "rb");
    struct stat st = { 0 };
    char* bytes = NULL;
    if (file != NULL && fstat(fileno(file), &st) == 0 && S_ISREG(st.st_mode))
    {
        bytes = malloc((size_t)st.st_size + 1u);
        if (bytes != NULL)
        {
            bytes[fread(bytes, 1u, (size_t)st.st_size, file)] = '\0';
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return bytes;
}

typedef enum ModulesKind
{
    MODULES_FUNCTION,
    MODULES_INLINE,
    MODULES_TYPE,
    MODULES_FIELD,
    MODULES_ENUMERATOR,
    MODULES_MACRO,
    MODULES_TABLE, // and any other object
    MODULES_KINDS,
} ModulesKind;

static const char* const modules_kinds[MODULES_KINDS] = { "function", "inline", "type", "field", "enumerator", "macro", "table" };

typedef struct ModulesProgram ModulesProgram;
struct ModulesProgram
{
    const char* name;
    const char* main; // its translation unit
    char* flags[BUSTER_MODULES_FLAGS];
    uint32_t flag_count;
    char** like; // programs of the table before this one, up to a null: what this one was called there, or is a variant of
    bool wanted;
};

typedef struct ModulesModule ModulesModule;
struct ModulesModule
{
    const char* name;
    uint32_t area;
};

typedef struct ModulesArea ModulesArea;
struct ModulesArea
{
    const char* name;
    uint32_t apart; // a mask of earlier areas that it may not use
    uint32_t hooks; // a mask of the areas that hooks may lead to from here, and
    uint32_t line;  // the line that says so
};

typedef struct ModulesFile ModulesFile;
struct ModulesFile
{
    const char* path;
    uint32_t module; // BUSTER_MODULES_NONE for one that the rules leave out
    bool included;   // some program that was read has it
};

// What belongs to another module than its file: a field, as `struct.field`, or a definition that shall move from FILE to one
// of the module's. A * stands for any characters.
typedef struct ModulesOwner ModulesOwner;
struct ModulesOwner
{
    const char* pattern;
    uint32_t module;
    uint32_t file; // BUSTER_MODULES_NONE for a field
    uint32_t line;
    bool used;
};

typedef struct ModulesCircle ModulesCircle;
struct ModulesCircle
{
    uint32_t user;
    uint32_t owner;
    ModulesKind kind;
    const char* name;
    uint32_t programs; // a mask
    uint32_t reason;
    uint32_t line;
    bool hook;
};

// Why some uses against the order are there.
typedef struct ModulesReason ModulesReason;
struct ModulesReason
{
    const char* text;
    uint32_t line;
    uint32_t uses; // how many lines have it
};

// A module's test, a program of its own that is linked with nothing but what the module may use. With flags it is the same test of the module as these
// flags make it.
typedef struct ModulesTest ModulesTest;
struct ModulesTest
{
    uint32_t module;
    uint32_t line;
    const char* file;
    char** flags; // up to a null
};

// A function that may reach the system by itself, in an area where only one module may.
typedef struct ModulesPast ModulesPast;
struct ModulesPast
{
    const char* pattern; // a * stands for any characters
    uint32_t file;
    uint32_t line;
    bool used;
};

// A program's one file, which includes the program's modules and last its entry.
typedef struct ModulesWhole ModulesWhole;
struct ModulesWhole
{
    const char* path;
    const char* entry;
    char** front; // headers that stand in front of the attribute, up to a null
    uint32_t line;
};

typedef struct ModulesTable ModulesTable;
struct ModulesTable
{
    const char* path;
    ModulesProgram programs[BUSTER_MODULES_PROGRAMS];
    uint32_t program_count;
    ModulesArea areas[32];
    uint32_t area_count;
    char** sets[32]; // of flags: a name and its words, up to a null
    uint32_t set_count;
    char** alone[8]; // the same for the flags with which a module is compiled alone
    uint32_t alone_count;
    ModulesTest* tests;
    uint32_t test_count;
    uint32_t test_capacity;
    ModulesModule* modules;
    uint32_t module_count;
    uint32_t module_capacity;
    ModulesFile* files;
    uint32_t file_count;
    uint32_t file_capacity;
    char** switches; // macros that the build defines for a program
    uint32_t switch_count;
    uint32_t switch_capacity;
    ModulesOwner* owners;
    uint32_t owner_count;
    uint32_t owner_capacity;
    bool as_is; // no definition moves
    uint32_t only; // the one area whose modules are looked at, or BUSTER_MODULES_NONE for all
    ModulesCircle* circles; // and hooks
    uint32_t circle_count;
    uint32_t circle_capacity;
    ModulesReason* reasons;
    uint32_t reason_count;
    uint32_t reason_capacity;
    uint32_t reason; // the one for the lines that come now, or BUSTER_MODULES_NONE
    uint32_t way;       // the module that alone reaches the system, or BUSTER_MODULES_NONE
    uint32_t way_areas; // a mask of the areas where that counts
    char** calls;       // the C library's functions that reach it
    uint32_t call_count;
    uint32_t call_capacity;
    ModulesPast* pasts;
    uint32_t past_count;
    uint32_t past_capacity;
    ModulesWhole* wholes;
    uint32_t whole_count;
    uint32_t whole_capacity;
};

static uint32_t modules_find(const ModulesTable* table, const char* name)
{
    uint32_t found = BUSTER_MODULES_NONE;
    for (uint32_t i = 0u; found == BUSTER_MODULES_NONE && i < table->module_count; i += 1u)
    {
        found = strcmp(table->modules[i].name, name) == 0 ? i : found;
    }
    return found;
}

static uint32_t modules_find_file(const ModulesTable* table, const char* path)
{
    uint32_t found = BUSTER_MODULES_NONE;
    for (uint32_t i = 0u; found == BUSTER_MODULES_NONE && i < table->file_count; i += 1u)
    {
        found = strcmp(table->files[i].path, path) == 0 ? i : found;
    }
    return found;
}

static uint32_t modules_area(const ModulesTable* table, const char* name)
{
    uint32_t found = BUSTER_MODULES_NONE;
    for (uint32_t a = 0u; found == BUSTER_MODULES_NONE && a < table->area_count; a += 1u)
    {
        found = strcmp(table->areas[a].name, name) == 0 ? a : found;
    }
    return found;
}

static uint32_t modules_program(const ModulesTable* table, const char* name)
{
    uint32_t found = BUSTER_MODULES_NONE;
    for (uint32_t p = 0u; found == BUSTER_MODULES_NONE && p < table->program_count; p += 1u)
    {
        found = strcmp(table->programs[p].name, name) == 0 ? p : found;
    }
    return found;
}

// A mask of the programs that a line names.
static uint32_t modules_programs(const ModulesTable* table, char** words, uint32_t count, uint32_t line)
{
    uint32_t mask = 0u;
    for (uint32_t w = 0u; w < count; w += 1u)
    {
        const uint32_t program = modules_program(table, words[w]);
        if (program == BUSTER_MODULES_NONE)
        {
            modules_die("%s:%u: there is no program %s", table->path, line, words[w]);
        }
        mask |= 1u << program;
    }
    return mask;
}

static void modules_table_line(ModulesTable* table, char** words, uint32_t count, uint32_t line)
{
    const char* const what = words[0];
    // A reason stands for the uses right behind it.
    table->reason = strcmp(what, "circle") == 0 || strcmp(what, "hook") == 0 || strcmp(what, "past") == 0 ? table->reason : BUSTER_MODULES_NONE;
    const bool alone = strcmp(what, "alone") == 0;
    if ((strcmp(what, "flags") == 0 && count >= 3u && table->set_count < 32u) || (alone && count >= 3u && table->alone_count < 8u))
    {
        char** const set = calloc(count, sizeof(char*));
        memcpy(set, words + 1, (count - 1u) * sizeof(char*));
        *(alone ? &table->alone[table->alone_count] : &table->sets[table->set_count]) = set;
        table->alone_count += alone ? 1u : 0u;
        table->set_count += alone ? 0u : 1u;
    }
    else if (strcmp(what, "test") == 0 && count >= 3u)
    {
        const uint32_t module = modules_find(table, words[1]);
        if (module == BUSTER_MODULES_NONE)
        {
            modules_die("%s:%u: there is no module %s", table->path, line, words[1]);
        }
        ModulesTest test = { .module = module, .line = line, .file = words[2], .flags = calloc(count, sizeof(char*)) };
        memcpy(test.flags, words + 3, (count - 3u) * sizeof(char*));
        table->tests = modules_grow(table->tests, &table->test_capacity, table->test_count + 1u, sizeof(ModulesTest));
        table->tests[table->test_count] = test;
        table->test_count += 1u;
    }
    else if (strcmp(what, "program") == 0 && count >= 3u && table->program_count < BUSTER_MODULES_PROGRAMS)
    {
        ModulesProgram* const program = &table->programs[table->program_count];
        if (modules_program(table, words[1]) != BUSTER_MODULES_NONE)
        {
            modules_die("%s:%u: the program %s is there twice", table->path, line, words[1]);
        }
        *program = (ModulesProgram){ .name = words[1], .main = words[2], .wanted = true };
        for (uint32_t w = 3u; w < count; w += 1u)
        {
            // @NAME stands for a set of flags.
            char* one[2] = { words[w], NULL };
            char** set = one;
            for (uint32_t s = 0u; words[w][0] == '@' && s < table->set_count; s += 1u)
            {
                set = strcmp(table->sets[s][0], words[w] + 1) == 0 ? table->sets[s] + 1 : set;
            }
            for (uint32_t i = 0u; set[i] != NULL; i += 1u)
            {
                if (program->flag_count == BUSTER_MODULES_FLAGS || set[i][0] == '@')
                {
                    modules_die("%s:%u: too many flags, or no set of flags %s", table->path, line, set[i]);
                }
                program->flags[program->flag_count] = set[i];
                program->flag_count += 1u;
            }
        }
        table->program_count += 1u;
    }
    else if (strcmp(what, "like") == 0 && count >= 3u)
    {
        const uint32_t program = modules_program(table, words[1]);
        if (program == BUSTER_MODULES_NONE || table->programs[program].like != NULL)
        {
            modules_die("%s:%u: %s %s", table->path, line, program == BUSTER_MODULES_NONE ? "there is no program" : "there is such a line already for", words[1]);
        }
        table->programs[program].like = calloc(count, sizeof(char*));
        memcpy(table->programs[program].like, words + 2, (count - 2u) * sizeof(char*));
    }
    else if (strcmp(what, "area") == 0 && (count == 2u || (count >= 4u && strcmp(words[2], "apart") == 0)) && table->area_count < 32u)
    {
        ModulesArea area = { .name = words[1] };
        if (modules_area(table, words[1]) != BUSTER_MODULES_NONE)
        {
            modules_die("%s:%u: the area %s is there twice", table->path, line, words[1]);
        }
        for (uint32_t w = 3u; w < count; w += 1u)
        {
            const uint32_t earlier = modules_area(table, words[w]);
            if (earlier == BUSTER_MODULES_NONE)
            {
                modules_die("%s:%u: there is no earlier area %s", table->path, line, words[w]);
            }
            area.apart |= 1u << earlier;
        }
        table->areas[table->area_count] = area;
        table->area_count += 1u;
    }
    else if ((strcmp(what, "module") == 0 && count >= 2u && table->area_count != 0u) || (strcmp(what, "outside") == 0 && count >= 2u))
    {
        const bool outside = what[0] == 'o';
        if (!outside)
        {
            if (modules_find(table, words[1]) != BUSTER_MODULES_NONE)
            {
                modules_die("%s:%u: the module %s is there twice", table->path, line, words[1]);
            }
            table->modules = modules_grow(table->modules, &table->module_capacity, table->module_count + 1u, sizeof(ModulesModule));
            table->modules[table->module_count] = (ModulesModule){ .name = words[1], .area = table->area_count - 1u };
            table->module_count += 1u;
        }
        for (uint32_t w = outside ? 1u : 2u; w < count; w += 1u)
        {
            if (modules_find_file(table, words[w]) != BUSTER_MODULES_NONE)
            {
                modules_die("%s:%u: %s is there twice", table->path, line, words[w]);
            }
            table->files = modules_grow(table->files, &table->file_capacity, table->file_count + 1u, sizeof(ModulesFile));
            table->files[table->file_count] = (ModulesFile){ .path = words[w], .module = outside ? BUSTER_MODULES_NONE : table->module_count - 1u };
            table->file_count += 1u;
        }
    }
    else if (strcmp(what, "whole") == 0 && count >= 3u)
    {
        for (uint32_t w = 1u; w < count; w += 1u)
        {
            if ((w == 1u) == (modules_find_file(table, words[w]) != BUSTER_MODULES_NONE))
            {
                modules_die("%s:%u: %s %s", table->path, line, words[w], w == 1u ? "is there already" : "is no file of this table yet");
            }
        }
        table->files = modules_grow(table->files, &table->file_capacity, table->file_count + 1u, sizeof(ModulesFile));
        // The rules for such files look at both, whether a program that is read has them or not.
        table->files[table->file_count] = (ModulesFile){ .path = words[1], .module = BUSTER_MODULES_NONE, .included = true };
        table->file_count += 1u;
        table->files[modules_find_file(table, words[2])].included = true;
        char** const front = calloc(count, sizeof(char*));
        memcpy(front, words + 3, (count - 3u) * sizeof(char*));
        table->wholes = modules_grow(table->wholes, &table->whole_capacity, table->whole_count + 1u, sizeof(ModulesWhole));
        table->wholes[table->whole_count] = (ModulesWhole){ .path = words[1], .entry = words[2], .front = front, .line = line };
        table->whole_count += 1u;
    }
    else if (strcmp(what, "switch") == 0 && count >= 2u)
    {
        for (uint32_t w = 1u; w < count; w += 1u)
        {
            table->switches = modules_grow(table->switches, &table->switch_capacity, table->switch_count + 1u, sizeof(char*));
            table->switches[table->switch_count] = words[w];
            table->switch_count += 1u;
        }
    }
    else if (strcmp(what, "way") == 0 && count >= 3u && table->way == BUSTER_MODULES_NONE)
    {
        table->way = modules_find(table, words[1]);
        for (uint32_t w = 2u; w < count; w += 1u)
        {
            const uint32_t area = modules_area(table, words[w]);
            if (table->way == BUSTER_MODULES_NONE || area == BUSTER_MODULES_NONE)
            {
                modules_die("%s:%u: there is no %s %s", table->path, line, area == BUSTER_MODULES_NONE ? "area" : "module", area == BUSTER_MODULES_NONE ? words[w] : words[1]);
            }
            table->way_areas |= 1u << area;
        }
    }
    else if (strcmp(what, "calls") == 0 && count >= 2u)
    {
        for (uint32_t w = 1u; w < count; w += 1u)
        {
            table->calls = modules_grow(table->calls, &table->call_capacity, table->call_count + 1u, sizeof(char*));
            table->calls[table->call_count] = words[w];
            table->call_count += 1u;
        }
    }
    else if (strcmp(what, "past") == 0 && count >= 3u)
    {
        const uint32_t file = modules_find_file(table, words[1]);
        if (file == BUSTER_MODULES_NONE || table->reason == BUSTER_MODULES_NONE)
        {
            modules_die(file == BUSTER_MODULES_NONE ? "%s:%u: no module has the file %s" : "%s:%u: no line `because` in front of this one says why %s may do that", table->path, line, words[1]);
        }
        table->reasons[table->reason].uses += 1u;
        for (uint32_t w = 2u; w < count; w += 1u)
        {
            table->pasts = modules_grow(table->pasts, &table->past_capacity, table->past_count + 1u, sizeof(ModulesPast));
            table->pasts[table->past_count] = (ModulesPast){ .pattern = words[w], .file = file, .line = line };
            table->past_count += 1u;
        }
    }
    else if ((strcmp(what, "owner") == 0 && count >= 3u) || (strcmp(what, "moves") == 0 && count >= 4u))
    {
        const bool moves = what[0] == 'm';
        const uint32_t module = modules_find(table, words[1]);
        const uint32_t file = moves ? modules_find_file(table, words[2]) : BUSTER_MODULES_NONE;
        if (module == BUSTER_MODULES_NONE || (moves && file == BUSTER_MODULES_NONE))
        {
            modules_die("%s:%u: there is no module %s%s%s", table->path, line, words[1], moves ? ", or no module has the file " : "", moves ? words[2] : "");
        }
        for (uint32_t w = moves ? 3u : 2u; w < count; w += 1u)
        {
            if (!moves && strchr(words[w], '.') == NULL)
            {
                modules_die("%s:%u: %s is no field of a structure", table->path, line, words[w]);
            }
            table->owners = modules_grow(table->owners, &table->owner_capacity, table->owner_count + 1u, sizeof(ModulesOwner));
            table->owners[table->owner_count] = (ModulesOwner){ .pattern = words[w], .module = module, .file = file, .line = line };
            table->owner_count += 1u;
        }
    }
    else if (strcmp(what, "hooks") == 0 && count >= 3u)
    {
        const uint32_t from = modules_area(table, words[1]);
        if (from == BUSTER_MODULES_NONE || from == 0u || table->areas[from].hooks != 0u)
        {
            modules_die("%s:%u: %s %s", table->path, line, from == BUSTER_MODULES_NONE ? "there is no area" : from == 0u ? "nothing may lead out of the first area," : "there is such a line already for", words[1]);
        }
        for (uint32_t w = 2u; w < count; w += 1u)
        {
            const uint32_t to = modules_area(table, words[w]);
            const bool free_to_use = to == from || (to < from && ((table->areas[from].apart >> to) & 1u) == 0u);
            if (to == BUSTER_MODULES_NONE || free_to_use)
            {
                modules_die("%s:%u: %s %s", table->path, line, to == BUSTER_MODULES_NONE ? "there is no area" : "this area needs no hook to use", words[w]);
            }
            table->areas[from].hooks |= 1u << to;
        }
        table->areas[from].line = line;
    }
    else if (strcmp(what, "because") == 0 && count >= 2u)
    {
        char* text = words[1];
        for (uint32_t w = 2u; w < count; w += 1u)
        {
            text = modules_text("%s %s", text, words[w]);
        }
        for (uint32_t r = 0u; r < table->reason_count; r += 1u)
        {
            if (strcmp(table->reasons[r].text, text) == 0)
            {
                modules_die("%s:%u: this reason is there already, in line %u", table->path, line, table->reasons[r].line);
            }
        }
        table->reasons = modules_grow(table->reasons, &table->reason_capacity, table->reason_count + 1u, sizeof(ModulesReason));
        table->reasons[table->reason_count] = (ModulesReason){ .text = text, .line = line };
        table->reason = table->reason_count;
        table->reason_count += 1u;
    }
    else if ((strcmp(what, "circle") == 0 || strcmp(what, "hook") == 0) && count >= 6u && modules_find(table, words[1]) != BUSTER_MODULES_NONE && modules_find(table, words[2]) != BUSTER_MODULES_NONE)
    {
        ModulesCircle circle = { .user = modules_find(table, words[1]), .owner = modules_find(table, words[2]), .name = words[4], .reason = table->reason, .line = line, .hook = what[0] == 'h' };
        const uint32_t from = table->modules[circle.user].area;
        const uint32_t to = table->modules[circle.owner].area;
        if ((from == to) == circle.hook)
        {
            modules_die("%s:%u: %s and %s stand in %s, so this is a %s", table->path, line, words[1], words[2], from == to ? "one area" : "two areas", from == to ? "circle" : "hook");
        }
        if (circle.hook && ((table->areas[from].hooks >> to) & 1u) == 0u)
        {
            modules_die("%s:%u: no hook may lead from %s to %s", table->path, line, table->areas[from].name, table->areas[to].name);
        }
        if (circle.reason == BUSTER_MODULES_NONE)
        {
            modules_die("%s:%u: no line `because` in front of this one says why it is there", table->path, line);
        }
        table->reasons[circle.reason].uses += 1u;
        while (circle.kind < MODULES_KINDS && strcmp(modules_kinds[circle.kind], words[3]) != 0)
        {
            circle.kind += 1;
        }
        if (circle.kind == MODULES_KINDS)
        {
            modules_die("%s:%u: there is no kind %s", table->path, line, words[3]);
        }
        circle.programs = modules_programs(table, words + 5, count - 5u, line);
        for (uint32_t c = 0u; c < table->circle_count; c += 1u)
        {
            const ModulesCircle* const other = &table->circles[c];
            if (other->user == circle.user && other->owner == circle.owner && other->kind == circle.kind && strcmp(other->name, circle.name) == 0)
            {
                modules_die("%s:%u: this use has a line already, %u", table->path, line, other->line);
            }
        }
        table->circles = modules_grow(table->circles, &table->circle_capacity, table->circle_count + 1u, sizeof(ModulesCircle));
        table->circles[table->circle_count] = circle;
        table->circle_count += 1u;
    }
    else
    {
        modules_die("%s:%u: can't read this line", table->path, line);
    }
}

// Reads the table: a line's words, up to a #. A line that ends in a backslash goes on in the next one.
static ModulesTable modules_table_text(const char* path, char* text)
{
    if (text == NULL)
    {
        modules_die("can't read the table %s", path);
    }
    ModulesTable table = { .path = path, .reason = BUSTER_MODULES_NONE, .only = BUSTER_MODULES_NONE, .way = BUSTER_MODULES_NONE };
    uint32_t line = 1u;
    for (char* at = text; *at != '\0';)
    {
        char* words[2048];
        uint32_t count = 0u;
        const uint32_t first = line;
        bool comment = false;
        bool ended = false;
        while (!ended && *at != '\0')
        {
            if (*at == '\\' && at[1] == '\n')
            {
                *at = ' ';
                at[1] = ' ';
                line += 1u;
            }
            else if (*at == '\n')
            {
                *at = '\0';
                line += 1u;
                ended = true;
                at += 1;
            }
            else if (comment || *at == '#')
            {
                comment = true;
                *at = '\0';
                at += 1;
            }
            else if (*at == ' ' || *at == '\t')
            {
                *at = '\0';
                at += 1;
            }
            else
            {
                if (count == sizeof(words) / sizeof(words[0]))
                {
                    modules_die("%s:%u: too many words", path, first);
                }
                words[count] = at;
                count += 1u;
                while (*at != '\0' && strchr(" \t\n#", *at) == NULL && !(*at == '\\' && at[1] == '\n'))
                {
                    at += 1;
                }
            }
        }
        if (count != 0u)
        {
            modules_table_line(&table, words, count, first);
        }
    }
    if (table.program_count == 0u || table.module_count == 0u)
    {
        modules_die("%s has no %s, so there is nothing to check", path, table.program_count == 0u ? "program" : "module");
    }
    for (uint32_t r = 0u; r < table.reason_count; r += 1u)
    {
        if (table.reasons[r].uses == 0u)
        {
            modules_die("%s:%u: this reason stands in front of no circle, no hook and no line `past`", path, table.reasons[r].line);
        }
    }
    if ((table.way == BUSTER_MODULES_NONE) != (table.call_count == 0u) || (table.way == BUSTER_MODULES_NONE && table.past_count != 0u))
    {
        modules_die("%s: `way`, `calls` and `past` belong together, and one of them is missing", path);
    }
    return table;
}

static ModulesTable modules_table(const char* path)
{
    return modules_table_text(path, modules_read(path));
}

// Whether USER may use OWNER's names without a line of its own: an earlier module of its area, or an earlier area that it
// isn't kept apart from.
static bool modules_ordered(const ModulesTable* table, uint32_t user, uint32_t owner)
{
    const uint32_t apart = table->areas[table->modules[user].area].apart;
    return owner <= user && ((apart >> table->modules[owner].area) & 1u) == 0u;
}
