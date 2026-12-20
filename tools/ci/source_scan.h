// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the source checks share (single_return.c, #5182; style.c, #5338): a growing byte buffer, reading a file into
// it, reading their standard-input path list, and the lexer's skips over what the checks don't read: string and
// character literals, block comments and preprocessor directives. Each check is one file built with `clang` and
// includes this beside it; the functions are `static inline` so that a check which doesn't call one still builds with
// -Wall -Wextra -Werror.
//
// Layout: Text (source_grow, text_append, read_file, write_shell_argument, read_path_list); the character classes; the
// skips (skip_literal, skip_block_comment, skip_directive); directive_kind.
// It is CI tooling outside the compile path and has no vector path: it reads the repository's sources once a run.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct Text Text;
struct Text
{
    char* bytes;
    size_t length;
    size_t capacity;
};

static inline void* source_grow(void* pointer, size_t* capacity, size_t needed, size_t item_size)
{
    void* result = pointer;
    if (needed > *capacity)
    {
        size_t next = *capacity ? *capacity * 2 : 64;
        while (next < needed)
        {
            next *= 2;
        }
        result = realloc(pointer, next * item_size);
        if (!result)
        {
            fprintf(stderr, "out of memory\n");
            exit(2);
        }
        *capacity = next;
    }
    return result;
}

// Appends the bytes and a NUL; returns their offset, so that later growth doesn't move what an offset names.
static inline size_t text_append(Text* text, const char* bytes, size_t length)
{
    size_t offset = text->length;
    text->bytes = source_grow(text->bytes, &text->capacity, text->length + length + 1, 1);
    memcpy(text->bytes + offset, bytes, length);
    text->bytes[offset + length] = 0;
    text->length += length + 1;
    return offset;
}

// Replaces the buffer's contents with the file's; false, with a line on standard error, when it can't be read.
static inline bool read_file(const char* path, Text* contents)
{
    bool ok = false;
    FILE* file = fopen(path, "rb");
    if (file)
    {
        contents->length = 0;
        size_t got = 1;
        while (got)
        {
            contents->bytes = source_grow(contents->bytes, &contents->capacity, contents->length + 65536, 1);
            got = fread(contents->bytes + contents->length, 1, contents->capacity - contents->length, file);
            contents->length += got;
        }
        ok = !ferror(file);
        fclose(file);
    }
    if (!ok)
    {
        fprintf(stderr, "can't read %s\n", path);
    }
    return ok;
}

// Prints a command argument so that pasting the hint back keeps it one argument: bare when it is path-like, otherwise
// single-quoted with embedded quotes closed, escaped and reopened.
static inline void write_shell_argument(const char* argument)
{
    bool safe = argument[0] != 0;
    for (size_t i = 0; argument[i] != 0; i += 1)
    {
        char c = argument[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
            c == '-' || c == '.' || c == '/';
        safe = safe && plain;
    }
    if (safe)
    {
        fprintf(stderr, "%s", argument);
    }
    else
    {
        fputc('\'', stderr);
        for (size_t i = 0; argument[i] != 0; i += 1)
        {
            if (argument[i] == '\'')
            {
                fprintf(stderr, "'\\''");
            }
            else
            {
                fputc(argument[i], stderr);
            }
        }
        fputc('\'', stderr);
    }
}

// Reads the NUL-separated path list a source check scans from standard input. A terminal would wait forever for a list
// nobody types, and an empty or unterminated list must not look like a clean scan: all fail with the command to run.
static inline bool read_path_list(Text* paths, const char* tool, const char* pipe, const char* command, const char* argument)
{
    bool ok = false;
    const char* problem = 0;
    if (isatty(STDIN_FILENO))
    {
        problem = "standard input is a terminal";
    }
    else if (read_file("/dev/stdin", paths))
    {
        bool has_path = false;
        if (paths->length == 0)
        {
            problem = "standard input is empty";
        }
        else if (paths->bytes[paths->length - 1] != 0)
        {
            problem = "the path list on standard input is not NUL-terminated";
        }
        else
        {
            for (size_t start = 0; start < paths->length;)
            {
                size_t length = strnlen(paths->bytes + start, paths->length - start);
                has_path = has_path || length > 0;
                start += length + 1;
            }
            problem = has_path ? 0 : "standard input is empty";
            ok = has_path;
        }
    }
    if (problem)
    {
        fprintf(stderr, "%s: %s; pipe the tracked paths:\n  %s %s %s", tool, problem, pipe, tool, command);
        if (argument)
        {
            fputc(' ', stderr);
            write_shell_argument(argument);
        }
        fprintf(stderr, "\n");
    }
    return ok;
}

static inline bool is_identifier_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static inline bool is_identifier_part(char c)
{
    return is_identifier_start(c) || (c >= '0' && c <= '9');
}

static inline bool slice_is(const char* bytes, size_t length, const char* word)
{
    return strlen(word) == length && memcmp(bytes, word, length) == 0;
}

// Names a parenthesis that belongs to a declaration's decorations rather than its declarator.
static inline bool is_attribute(const char* bytes, size_t length)
{
    return slice_is(bytes, length, "__attribute__") || slice_is(bytes, length, "__attribute") ||
        slice_is(bytes, length, "__declspec") || slice_is(bytes, length, "_Alignas") ||
        slice_is(bytes, length, "alignas") || slice_is(bytes, length, "asm") || slice_is(bytes, length, "__asm") ||
        slice_is(bytes, length, "__asm__") || slice_is(bytes, length, "_Static_assert") ||
        slice_is(bytes, length, "static_assert");
}

// Skips from just past an opening quote to just past its closing one, counting the newlines escaped inside.
static inline size_t skip_literal(const char* bytes, size_t length, size_t at, char quote, uint32_t* line)
{
    size_t i = at;
    bool open = true;
    while (open && i < length)
    {
        char c = bytes[i];
        if (c == '\\' && i + 1 < length)
        {
            *line += bytes[i + 1] == '\n';
            i += 2;
        }
        else
        {
            *line += c == '\n';
            open = c != quote && c != '\n';
            i += 1;
        }
    }
    return i;
}

// Skips from just past `/*` to just past `*/`.
static inline size_t skip_block_comment(const char* bytes, size_t length, size_t at, uint32_t* line)
{
    size_t i = at;
    while (i < length && !(bytes[i] == '*' && i + 1 < length && bytes[i + 1] == '/'))
    {
        *line += bytes[i] == '\n';
        i += 1;
    }
    return i + 2 <= length ? i + 2 : length;
}

// Skips a preprocessor directive from its `#` to the newline that ends it, the newline left in place.
static inline size_t skip_directive(const char* bytes, size_t length, size_t at, uint32_t* line)
{
    size_t i = at;
    bool open = true;
    while (open && i < length)
    {
        char c = bytes[i];
        if (c == '\\' && i + 1 < length && bytes[i + 1] == '\n')
        {
            *line += 1;
            i += 2;
        }
        else if (c == '/' && i + 1 < length && bytes[i + 1] == '*')
        {
            i = skip_block_comment(bytes, length, i + 2, line);
        }
        else if ((c == '/' && i + 1 < length && bytes[i + 1] == '/') || c == '\n')
        {
            while (i < length && bytes[i] != '\n')
            {
                i += 1;
            }
            open = false;
        }
        else
        {
            i += 1;
        }
    }
    return i;
}

typedef enum DirectiveKind
{
    DIRECTIVE_OTHER,
    DIRECTIVE_IF,
    DIRECTIVE_ELSE,
    DIRECTIVE_ENDIF,
    DIRECTIVE_DEFINE,
} DirectiveKind;

// Classifies the directive whose `#` is at `at`; `after`, when given, receives the offset just past its name.
static inline DirectiveKind directive_kind(const char* bytes, size_t length, size_t at, size_t* after)
{
    DirectiveKind kind = DIRECTIVE_OTHER;
    size_t i = at + 1;
    while (i < length && (bytes[i] == ' ' || bytes[i] == '\t'))
    {
        i += 1;
    }
    size_t start = i;
    while (i < length && is_identifier_part(bytes[i]))
    {
        i += 1;
    }
    const char* word = bytes + start;
    size_t word_length = i - start;
    if (slice_is(word, word_length, "if") || slice_is(word, word_length, "ifdef") || slice_is(word, word_length, "ifndef"))
    {
        kind = DIRECTIVE_IF;
    }
    else if (slice_is(word, word_length, "else") || slice_is(word, word_length, "elif") ||
        slice_is(word, word_length, "elifdef") || slice_is(word, word_length, "elifndef"))
    {
        kind = DIRECTIVE_ELSE;
    }
    else if (slice_is(word, word_length, "endif"))
    {
        kind = DIRECTIVE_ENDIF;
    }
    else if (slice_is(word, word_length, "define"))
    {
        kind = DIRECTIVE_DEFINE;
    }
    if (after)
    {
        *after = i;
    }
    return kind;
}
