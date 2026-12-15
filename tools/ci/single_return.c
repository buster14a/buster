// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The coding style's "one `return` per function, at the end" (docs/coding-style.md, "Explicit control flow"),
// checked mechanically (#5182). It needs no compiler build: `cc -O2 -o build/single_return tools/ci/single_return.c`.
//
//   single_return list                     print `path function` for every function that breaks the rule
//   single_return check --allow FILE       fail on a break FILE doesn't list, and on an entry no break matches
//
// Both read the source paths from standard input, NUL-separated (`git ls-files -z`). Each file is lexed once:
// comments, string and character literals and preprocessor directives are skipped, braces are counted, and a brace
// at file scope that follows a `)` opens a function body, named by the identifier before the declaration's first
// top-level parenthesis that isn't an attribute. A body breaks the rule when it holds more than one `return`
// keyword, or one that isn't its last statement (an early `return;` in a `void` function). The allowlist holds one
// `path function` entry per breaking body, `#` comments and blank lines aside; an entry matches one body, so a file
// with two breaking bodies of one name (its #if arms) lists the name twice. Exit status: 0 when every break is listed
// and every entry matches, 1 when not, 2 on unreadable input, unbalanced braces or a wrong command.
//
// Layout: the growing buffers (Text, Breaks); the lexer (single_return_scan); reading the inputs; the allowlist
// comparison (single_return_compare); main.
// It is CI tooling outside the compile path and has no vector path: it reads the repository's sources once a run.

#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Text
{
    char* bytes;
    size_t length;
    size_t capacity;
} Text;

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

typedef struct Entry
{
    const char* path;
    const char* name;
    uint32_t line;
    bool matched;
} Entry;

static void* single_return_grow(void* pointer, size_t* capacity, size_t needed, size_t item_size)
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
            fprintf(stderr, "single_return: out of memory\n");
            exit(2);
        }
        *capacity = next;
    }
    return result;
}

// Appends the bytes and a NUL; returns their offset, so that later growth doesn't move what an entry names.
static size_t text_append(Text* text, const char* bytes, size_t length)
{
    size_t offset = text->length;
    text->bytes = single_return_grow(text->bytes, &text->capacity, text->length + length + 1, 1);
    memcpy(text->bytes + offset, bytes, length);
    text->bytes[offset + length] = 0;
    text->length += length + 1;
    return offset;
}

static bool is_identifier_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool is_identifier_part(char c)
{
    return is_identifier_start(c) || (c >= '0' && c <= '9');
}

static bool slice_is(const char* bytes, size_t length, const char* word)
{
    return strlen(word) == length && memcmp(bytes, word, length) == 0;
}

// Names a parenthesis that belongs to the declaration's decorations rather than its declarator.
static bool is_attribute(const char* bytes, size_t length)
{
    return slice_is(bytes, length, "__attribute__") || slice_is(bytes, length, "__attribute") ||
        slice_is(bytes, length, "__declspec") || slice_is(bytes, length, "_Alignas") ||
        slice_is(bytes, length, "alignas") || slice_is(bytes, length, "asm") || slice_is(bytes, length, "__asm") ||
        slice_is(bytes, length, "__asm__") || slice_is(bytes, length, "_Static_assert") ||
        slice_is(bytes, length, "static_assert");
}

// Skips from just past an opening quote to just past its closing one, counting the newlines escaped inside.
static size_t skip_literal(const char* bytes, size_t length, size_t at, char quote, uint32_t* line)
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
static size_t skip_block_comment(const char* bytes, size_t length, size_t at, uint32_t* line)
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
static size_t skip_directive(const char* bytes, size_t length, size_t at, uint32_t* line)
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

#define SINGLE_RETURN_MAX_CONDITIONALS 64

typedef enum DirectiveKind
{
    DIRECTIVE_OTHER,
    DIRECTIVE_IF,
    DIRECTIVE_ELSE,
    DIRECTIVE_ENDIF,
} DirectiveKind;

// Classifies the directive whose `#` is at `at`.
static DirectiveKind directive_kind(const char* bytes, size_t length, size_t at)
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
    return kind;
}

// Lexes one file and appends its breaking bodies; false when its braces, parentheses or conditionals don't balance.
static bool single_return_scan(const char* path, const char* bytes, size_t length, Text* text, Breaks* breaks)
{
    size_t path_offset = text_append(text, path, strlen(path));
    Conditional conditionals[SINGLE_RETURN_MAX_CONDITIONALS];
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
            DirectiveKind kind = directive_kind(bytes, length, i);
            if (kind == DIRECTIVE_IF)
            {
                balanced = conditional_count < SINGLE_RETURN_MAX_CONDITIONALS;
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
                        breaks->items = single_return_grow(breaks->items, &breaks->capacity, breaks->count + 1, sizeof(Break));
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

static bool read_file(const char* path, Text* contents)
{
    bool ok = false;
    FILE* file = fopen(path, "rb");
    if (file)
    {
        contents->length = 0;
        size_t got = 1;
        while (got)
        {
            contents->bytes = single_return_grow(contents->bytes, &contents->capacity, contents->length + 65536, 1);
            got = fread(contents->bytes + contents->length, 1, contents->capacity - contents->length, file);
            contents->length += got;
        }
        ok = !ferror(file);
        fclose(file);
    }
    if (!ok)
    {
        fprintf(stderr, "single_return: can't read %s\n", path);
    }
    return ok;
}

// Reads the NUL-separated paths on standard input and scans each file.
static bool single_return_scan_inputs(Text* text, Breaks* breaks)
{
    bool ok = true;
    Text paths = { 0 };
    Text contents = { 0 };
    bool readable = read_file("/dev/stdin", &paths);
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

static int entry_compare(const void* left, const void* right)
{
    const Entry* a = left;
    const Entry* b = right;
    int order = strcmp(a->path, b->path);
    return order ? order : strcmp(a->name, b->name);
}

// Matches the breaks against the allowlist's entries, both sorted; prints every unmatched one of each.
static int single_return_compare(const char* allow_path, const Text* text, const Breaks* breaks)
{
    int status = 0;
    Text allow = { 0 };
    if (!read_file(allow_path, &allow))
    {
        status = 2;
    }
    else
    {
        allow.bytes = single_return_grow(allow.bytes, &allow.capacity, allow.length + 1, 1);
        allow.bytes[allow.length] = 0;
        Entry* entries = 0;
        size_t entry_count = 0;
        size_t entry_capacity = 0;
        uint32_t line = 0;
        char* cursor = allow.bytes;
        while (status == 0 && *cursor)
        {
            char* end = strchr(cursor, '\n');
            char* next = end ? end + 1 : cursor + strlen(cursor);
            if (end)
            {
                *end = 0;
            }
            line += 1;
            char* space = strchr(cursor, ' ');
            if (*cursor && *cursor != '#')
            {
                if (!space || space == cursor || !space[1] || strchr(space + 1, ' '))
                {
                    fprintf(stderr, "%s:%u: an entry is `path function`\n", allow_path, line);
                    status = 2;
                }
                else
                {
                    *space = 0;
                    entries = single_return_grow(entries, &entry_capacity, entry_count + 1, sizeof(Entry));
                    entries[entry_count] = (Entry) { .path = cursor, .name = space + 1, .line = line, .matched = false };
                    entry_count += 1;
                }
            }
            cursor = next;
        }

        Entry* found = calloc(breaks->count + 1, sizeof(Entry));
        for (size_t k = 0; k < breaks->count; k += 1)
        {
            found[k] = (Entry) {
                .path = text->bytes + breaks->items[k].path,
                .name = text->bytes + breaks->items[k].name,
                .line = (uint32_t)k,
                .matched = false,
            };
        }
        qsort(entries, entry_count, sizeof(Entry), entry_compare);
        qsort(found, breaks->count, sizeof(Entry), entry_compare);
        size_t a = 0;
        size_t b = 0;
        while (status != 2 && (a < entry_count || b < breaks->count))
        {
            int order = a == entry_count ? 1 : b == breaks->count ? -1 : entry_compare(&entries[a], &found[b]);
            if (order < 0)
            {
                fprintf(stderr, "%s:%u: %s %s no longer breaks the rule; remove its entry\n", allow_path, entries[a].line,
                    entries[a].path, entries[a].name);
                status = 1;
                a += 1;
            }
            else if (order > 0)
            {
                const Break* item = &breaks->items[found[b].line];
                if (item->returns > 1)
                {
                    fprintf(stderr, "%s:%u: %s has %u returns; use one, at the end (docs/coding-style.md)\n", found[b].path,
                        item->line, found[b].name, item->returns);
                }
                else
                {
                    fprintf(stderr, "%s:%u: %s returns before its end (line %u); return once, at the end (docs/coding-style.md)\n",
                        found[b].path, item->line, found[b].name, item->first_return);
                }
                status = 1;
                b += 1;
            }
            else
            {
                a += 1;
                b += 1;
            }
        }
        printf("single_return: %zu functions break the rule, %zu allowlisted\n", breaks->count, entry_count);
        free(found);
        free(entries);
    }
    free(allow.bytes);
    return status;
}

int main(int argc, char** argv)
{
    int status = 2;
    bool list = argc == 2 && strcmp(argv[1], "list") == 0;
    bool check = argc == 4 && strcmp(argv[1], "check") == 0 && strcmp(argv[2], "--allow") == 0;
    if (list || check)
    {
        Text text = { 0 };
        Breaks breaks = { 0 };
        bool scanned = single_return_scan_inputs(&text, &breaks);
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
            status = single_return_compare(argv[3], &text, &breaks);
        }
        free(breaks.items);
        free(text.bytes);
    }
    else
    {
        fprintf(stderr, "usage: single_return list < paths\n       single_return check --allow FILE < paths\n"
            "(paths NUL-separated, as `git ls-files -z` prints them)\n");
    }
    return status;
}
