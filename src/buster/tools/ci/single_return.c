// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The coding style's "one `return` per function, at the end" (docs/coding-style.md, "Explicit control flow"),
// checked mechanically (#5182). It needs no compiler build: `clang -O2 -o build/single_return
// src/buster/tools/ci/single_return.c`.
//
//   single_return list                     print `path function` for every function that breaks the rule
//   single_return check                    fail on any function that breaks the rule, printing each
//
// Both read the source paths from standard input, NUL-separated (`git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci'`); a
// terminal or empty input is refused with the command to pipe. Each file is lexed once:
// comments, string and character literals and preprocessor directives are skipped, braces are counted, and a brace
// at file scope that follows a `)` opens a function body, named by the identifier before the declaration's first
// top-level parenthesis that isn't an attribute. A body breaks the rule when it holds more than one `return`
// keyword, or one that isn't its last statement (an early `return;` in a `void` function). Exit status: 0 when no
// function breaks the rule, 1 when one does, 2 on unreadable input, unbalanced braces or a wrong command.
//
// Layout: the breaks (Breaks); the lexer (single_return_scan), over source_scan.h's buffers and skips; reading the
// inputs; the report (single_return_report); main.
// It is CI tooling outside the compile path and has no vector path: it reads the repository's sources once a run.

#define _GNU_SOURCE
#include "source_scan.h"

typedef struct Break
{
    size_t path;
    size_t name;
    uint32_t line;
    uint32_t returns;
    uint32_t first_return;
} Break;

typedef struct Breaks
{
    Break* items;
    size_t count;
    size_t capacity;
} Breaks;

// The lexer's state at one point of a file, saved at each conditional directive.
typedef struct ScanState
{
    const char* last_identifier;
    size_t last_identifier_length;
    const char* name;
    size_t name_length;
    uint32_t brace_depth;
    uint32_t paren_depth;
    uint32_t function_line;
    uint32_t returns;
    uint32_t first_return;
    uint32_t return_brace_depth;
    uint32_t return_paren_depth;
    bool after_paren;
    bool in_function;
    bool in_return;
    bool return_at_end;
} ScanState;

// One open #if: the state its arms start from, and the state its first arm ended in, which #endif resumes, so that
// arms that open a brace each (an initializer's two declarators) count it once.
typedef struct Conditional
{
    ScanState at_if;
    ScanState first_end;
    bool past_first;
} Conditional;

#define BUSTER_SINGLE_RETURN_MAX_CONDITIONALS 64

// Lexes one file and appends its breaking bodies; false when its braces, parentheses or conditionals don't balance.
static bool single_return_scan(const char* path, const char* bytes, size_t length, Text* text, Breaks* breaks)
{
    size_t path_offset = text_append(text, path, strlen(path));
    Conditional conditionals[BUSTER_SINGLE_RETURN_MAX_CONDITIONALS];
    uint32_t conditional_count = 0;
    ScanState s = { 0 };
    uint32_t line = 1;
    bool balanced = true;
    bool line_start = true;
    size_t i = 0;
    while (balanced && i < length)
    {
        char c = bytes[i];
        bool token = true;
        const char* identifier = 0;
        size_t identifier_length = 0;
        if (c == '\n')
        {
            line += 1;
            line_start = true;
            token = false;
            i += 1;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            token = false;
            i += 1;
        }
        else if (c == '\\' && i + 1 < length && bytes[i + 1] == '\n')
        {
            line += 1;
            token = false;
            i += 2;
        }
        else if (c == '/' && i + 1 < length && bytes[i + 1] == '/')
        {
            while (i < length && bytes[i] != '\n')
            {
                i += 1;
            }
            token = false;
        }
        else if (c == '/' && i + 1 < length && bytes[i + 1] == '*')
        {
            i = skip_block_comment(bytes, length, i + 2, &line);
            token = false;
        }
        else if (c == '#' && line_start)
        {
            DirectiveKind kind = directive_kind(bytes, length, i, 0);
            if (kind == DIRECTIVE_IF)
            {
                balanced = conditional_count < BUSTER_SINGLE_RETURN_MAX_CONDITIONALS;
                if (balanced)
                {
                    conditionals[conditional_count] = (Conditional) { .at_if = s, .first_end = s, .past_first = false };
                    conditional_count += 1;
                }
            }
            else if (kind == DIRECTIVE_ELSE)
            {
                balanced = conditional_count > 0;
                if (balanced)
                {
                    Conditional* open = &conditionals[conditional_count - 1];
                    open->first_end = open->past_first ? open->first_end : s;
                    open->past_first = true;
                    s = open->at_if;
                }
            }
            else if (kind == DIRECTIVE_ENDIF)
            {
                balanced = conditional_count > 0;
                if (balanced)
                {
                    conditional_count -= 1;
                    s = conditionals[conditional_count].past_first ? conditionals[conditional_count].first_end : s;
                }
            }
            i = skip_directive(bytes, length, i, &line);
            token = false;
        }
        else if (c == '"' || c == '\'')
        {
            i = skip_literal(bytes, length, i + 1, c, &line);
        }
        else if (is_identifier_start(c))
        {
            size_t start = i;
            while (i < length && is_identifier_part(bytes[i]))
            {
                i += 1;
            }
            identifier = bytes + start;
            identifier_length = i - start;
        }
        else if (c >= '0' && c <= '9')
        {
            // A preprocessing number, its exponent signs included.
            i += 1;
            while (i < length && (is_identifier_part(bytes[i]) || bytes[i] == '.' ||
                ((bytes[i] == '+' || bytes[i] == '-') && (bytes[i - 1] | 0x20) == 'e')))
            {
                i += 1;
            }
        }
        else
        {
            i += 1;
        }

        if (token)
        {
            line_start = false;
            bool closes_function = c == '}' && s.in_function && s.brace_depth == 1;
            if (s.in_function && !s.in_return && !closes_function)
            {
                s.return_at_end = false;
            }
            if (s.in_function && identifier && slice_is(identifier, identifier_length, "return"))
            {
                s.returns += 1;
                s.first_return = s.first_return ? s.first_return : line;
                s.in_return = true;
                s.return_brace_depth = s.brace_depth;
                s.return_paren_depth = s.paren_depth;
            }
            else if (c == ';' && s.in_return && s.brace_depth == s.return_brace_depth && s.paren_depth == s.return_paren_depth)
            {
                s.in_return = false;
                s.return_at_end = true;
            }

            if (c == '(')
            {
                if (s.brace_depth == 0 && s.paren_depth == 0 && s.last_identifier && !s.name &&
                    !is_attribute(s.last_identifier, s.last_identifier_length))
                {
                    s.name = s.last_identifier;
                    s.name_length = s.last_identifier_length;
                }
                s.paren_depth += 1;
            }
            else if (c == ')')
            {
                balanced = s.paren_depth > 0;
                s.paren_depth -= balanced;
            }
            else if (c == '{')
            {
                if (s.brace_depth == 0)
                {
                    s.in_function = s.after_paren && s.paren_depth == 0 && s.name;
                    s.function_line = line;
                    s.returns = 0;
                    s.first_return = 0;
                    s.in_return = false;
                    s.return_at_end = false;
                }
                s.brace_depth += 1;
            }
            else if (c == '}')
            {
                balanced = s.brace_depth > 0;
                s.brace_depth -= balanced;
                if (balanced && s.brace_depth == 0)
                {
                    if (s.in_function && (s.returns > 1 || (s.returns == 1 && !s.return_at_end)))
                    {
                        Break item = {
                            .path = path_offset,
                            .name = text_append(text, s.name, s.name_length),
                            .line = s.function_line,
                            .returns = s.returns,
                            .first_return = s.first_return,
                        };
                        breaks->items = source_grow(breaks->items, &breaks->capacity, breaks->count + 1, sizeof(Break));
                        breaks->items[breaks->count] = item;
                        breaks->count += 1;
                    }
                    s.in_function = false;
                    s.name = 0;
                }
            }
            else if (c == ';' && s.brace_depth == 0 && s.paren_depth == 0)
            {
                s.name = 0;
            }

            s.after_paren = c == ')' && !identifier;
            s.last_identifier = identifier;
            s.last_identifier_length = identifier_length;
        }
    }
    balanced = balanced && s.brace_depth == 0 && s.paren_depth == 0 && conditional_count == 0;
    if (!balanced)
    {
        fprintf(stderr, "%s:%u: unbalanced braces, parentheses or conditionals; the check can't read this file\n", path, line);
    }
    return balanced;
}

// Reads the NUL-separated paths on standard input and scans each file.
static bool single_return_scan_inputs(Text* text, Breaks* breaks, const char* command)
{
    bool ok = true;
    Text paths = { 0 };
    Text contents = { 0 };
    bool readable = read_path_list(&paths, "single_return", "git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' |", command, 0);
    ok = readable;
    size_t start = 0;
    while (readable && start < paths.length)
    {
        size_t end = start;
        while (end < paths.length && paths.bytes[end])
        {
            end += 1;
        }
        if (end > start)
        {
            char* path = strndup(paths.bytes + start, end - start);
            ok = read_file(path, &contents) && single_return_scan(path, contents.bytes, contents.length, text, breaks) && ok;
            free(path);
        }
        start = end + 1;
    }
    free(paths.bytes);
    free(contents.bytes);
    return ok;
}

// Prints every break with its line and the rule; returns 1 when there is one.
static int single_return_report(const Text* text, const Breaks* breaks)
{
    for (size_t k = 0; k < breaks->count; k += 1)
    {
        const Break* item = &breaks->items[k];
        const char* path = text->bytes + item->path;
        const char* name = text->bytes + item->name;
        if (item->returns > 1)
        {
            fprintf(stderr, "%s:%u: %s has %u returns; use one, at the end (docs/coding-style.md)\n", path, item->line, name,
                item->returns);
        }
        else
        {
            fprintf(stderr, "%s:%u: %s returns before its end (line %u); return once, at the end (docs/coding-style.md)\n",
                path, item->line, name, item->first_return);
        }
    }
    printf("single_return: %zu %s the rule\n", breaks->count, breaks->count == 1 ? "function breaks" : "functions break");
    return breaks->count == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    int status = 2;
    bool list = argc == 2 && strcmp(argv[1], "list") == 0;
    bool check = argc == 2 && strcmp(argv[1], "check") == 0;
    if (list || check)
    {
        Text text = { 0 };
        Breaks breaks = { 0 };
        bool scanned = single_return_scan_inputs(&text, &breaks, argv[1]);
        if (scanned && list)
        {
            for (size_t k = 0; k < breaks.count; k += 1)
            {
                printf("%s %s\n", text.bytes + breaks.items[k].path, text.bytes + breaks.items[k].name);
            }
            status = 0;
        }
        else if (scanned)
        {
            status = single_return_report(&text, &breaks);
        }
        free(breaks.items);
        free(text.bytes);
    }
    else
    {
        fprintf(stderr, "usage: git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | single_return list\n"
            "       git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | single_return check\n"
            "(paths on standard input are NUL-separated, as `git ls-files -z` prints them; a terminal or empty input is refused)\n");
    }
    return status;
}
