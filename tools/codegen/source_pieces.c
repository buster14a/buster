// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Distribute the definitions in a preprocessed unity unit by their source files.
// A piece sees the same types, declarations and inline bodies as the whole unit.
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BUSTER_SOURCE_PIECES
#define BUSTER_SOURCE_PIECES 8
#endif

typedef struct Token Token;
struct Token
{
    const char* text;
    size_t size;
    int piece;
};

typedef struct Lexer Lexer;
struct Lexer
{
    const char* next;
    const char* root;
    size_t root_size;
    int piece;
};

typedef struct Declaration Declaration;
struct Declaration
{
    Token name;
    Token storage;
    const char* body;
    const char* end;
    int piece;
    bool inline_body;
    bool assembly;
};

typedef struct Declarations Declarations;
struct Declarations
{
    Declaration* items;
    size_t count;
    size_t capacity;
};

static void fail(const char* message, const char* detail)
{
    fprintf(stderr, "source-pieces: %s: %s\n", message, detail);
    exit(EXIT_FAILURE);
}

static bool identifier(unsigned char c)
{
    return c == '_' || c == '$' || isalpha(c) || c >= 128;
}

static bool equal(Token token, const char* word)
{
    return strlen(word) == token.size && memcmp(token.text, word, token.size) == 0;
}

static int file_piece(const char* path, const char* end)
{
    uint32_t hash = UINT32_C(2166136261);
    for (const char* c = path; c != end; c += 1)
    {
        hash = (hash ^ (unsigned char)*c) * UINT32_C(16777619);
    }
    return (int)((hash >> 24) % BUSTER_SOURCE_PIECES);
}

static bool line_marker(const char* line)
{
    const char* next = line + 1;
    while (*next == ' ' || *next == '\t')
    {
        next += 1;
    }
    return isdigit((unsigned char)*next);
}

static void directive(Lexer* lexer)
{
    const char* line = lexer->next;
    const char* end = strchr(line, '\n');
    if (end == NULL)
    {
        end = line + strlen(line);
    }
    if (line_marker(line))
    {
        const char* file = memchr(line, '"', (size_t)(end - line));
        const char* close = file == NULL ? NULL : memchr(file + 1, '"', (size_t)(end - file - 1));
        lexer->piece = -1;
        if (close != NULL && (size_t)(close - file) > lexer->root_size + 1 &&
            memcmp(file + 1, lexer->root, lexer->root_size) == 0 && file[lexer->root_size + 1] == '/')
        {
            lexer->piece = file_piece(file + lexer->root_size + 2, close);
        }
    }
    lexer->next = end;
}

static Token next_token(Lexer* lexer)
{
    while (isspace((unsigned char)*lexer->next) || *lexer->next == '#')
    {
        if (*lexer->next == '#')
        {
            directive(lexer);
        }
        else
        {
            lexer->next += 1;
        }
    }
    const char* start = lexer->next;
    unsigned char first = (unsigned char)*start;
    if (identifier(first) || isdigit(first))
    {
        bool number = isdigit(first);
        do
        {
            lexer->next += 1;
        } while (identifier((unsigned char)*lexer->next) || isdigit((unsigned char)*lexer->next) ||
            (number && (*lexer->next == '\'' || *lexer->next == '.')));
    }
    else if (first == '"' || first == '\'')
    {
        lexer->next += 1;
        while (*lexer->next != '\0' && *lexer->next != first)
        {
            lexer->next += *lexer->next == '\\' && lexer->next[1] != '\0' ? 2 : 1;
        }
        lexer->next += *lexer->next != '\0';
    }
    else
    {
        lexer->next += first != 0;
    }
    return (Token){start, (size_t)(lexer->next - start), lexer->piece};
}

static bool specifier(Token token)
{
    return equal(token, "__attribute__") || equal(token, "__attribute") || equal(token, "__declspec") ||
        equal(token, "typeof") || equal(token, "typeof_unqual") || equal(token, "__typeof__") ||
        equal(token, "__typeof") || equal(token, "_Alignas") || equal(token, "alignas") || equal(token, "_Atomic") ||
        equal(token, "_Static_assert") || equal(token, "static_assert") || equal(token, "__builtin_va_arg");
}

static bool assembly(Token token)
{
    return equal(token, "asm") || equal(token, "__asm") || equal(token, "__asm__");
}

static void append(Declarations* declarations, Declaration declaration)
{
    if (declarations->count == declarations->capacity)
    {
        declarations->capacity = declarations->capacity != 0 ? 2 * declarations->capacity : 1024;
        void* items = realloc(declarations->items, declarations->capacity * sizeof(Declaration));
        if (items == NULL)
        {
            fail("out of memory", "declarations");
        }
        declarations->items = items;
    }
    declarations->items[declarations->count++] = declaration;
}

static void read_declarations(Lexer lexer, Declarations* declarations)
{
    Token first = next_token(&lexer);
    while (first.size != 0)
    {
        Declaration declaration = {.piece = first.piece};
        Token previous = {0};
        bool initializer = false;
        bool is_typedef = false;
        unsigned parentheses = 0;
        unsigned brackets = 0;
        unsigned braces = 0;
        Token token = first;
        bool done = false;
        while (token.size != 0 && !done)
        {
            const char c = *token.text;
            const bool top = parentheses == 0 && brackets == 0 && braces == 0;
            if (top && equal(token, "static"))
            {
                declaration.storage = token;
            }
            else if (top && (equal(token, "inline") || equal(token, "__inline") || equal(token, "__inline__")))
            {
                declaration.inline_body = true;
            }
            else if (parentheses != 0 && (equal(token, "no_builtin") || equal(token, "__no_builtin__") ||
                equal(token, "always_inline") || equal(token, "__always_inline__")))
            {
                declaration.inline_body = true;
            }
            else if (top && equal(token, "typedef"))
            {
                is_typedef = true;
            }
            else if (top && c == '=')
            {
                initializer = true;
            }
            else if (c == '(')
            {
                if (top && !initializer && previous.size != 0 && identifier((unsigned char)*previous.text) &&
                    !specifier(previous) && !assembly(previous) && declaration.name.size == 0)
                {
                    declaration.name = previous;
                    declaration.piece = previous.piece;
                }
                parentheses += 1;
            }
            else if (c == ')')
            {
                parentheses -= 1;
            }
            else if (c == '[')
            {
                brackets += 1;
            }
            else if (c == ']')
            {
                brackets -= 1;
            }
            else if (c == '{')
            {
                if (top && !initializer && !is_typedef && declaration.name.size != 0)
                {
                    declaration.body = token.text;
                    unsigned depth = 1;
                    while (depth != 0 && (token = next_token(&lexer)).size != 0)
                    {
                        depth += *token.text == '{';
                        depth -= *token.text == '}';
                    }
                    if (depth != 0)
                    {
                        fail("unclosed function body", "preprocessed input");
                    }
                    declaration.end = token.text + token.size;
                    done = true;
                }
                else
                {
                    braces += 1;
                }
            }
            else if (c == '}')
            {
                braces -= 1;
            }
            else if (top && c == ';')
            {
                if (assembly(first))
                {
                    declaration.body = first.text;
                    declaration.end = token.text + token.size;
                    declaration.assembly = true;
                    declaration.piece = first.piece >= 0 ? 0 : -1;
                }
                else if (initializer || is_typedef)
                {
                    declaration.name.size = 0;
                }
                done = true;
            }
            previous = token;
            if (!done)
            {
                token = next_token(&lexer);
            }
        }
        if (declaration.piece >= 0 && (declaration.name.size != 0 || declaration.assembly))
        {
            append(declarations, declaration);
        }
        first = next_token(&lexer);
    }
}

static int compare_names(Token left, Token right)
{
    size_t size = left.size < right.size ? left.size : right.size;
    int order = memcmp(left.text, right.text, size);
    return order != 0 ? order : (left.size > right.size) - (left.size < right.size);
}

static int compare_declarations(const void* left, const void* right)
{
    const Declaration* a = *(Declaration* const*)left;
    const Declaration* b = *(Declaration* const*)right;
    return compare_names(a->name, b->name);
}

// A forward declaration takes the linkage and inline policy of its definition.
static Declaration** group_declarations(Declarations* declarations)
{
    Declaration** named = malloc((declarations->count + 1) * sizeof(*named));
    if (named == NULL)
    {
        fail("out of memory", "names");
    }
    size_t count = 0;
    for (size_t i = 0; i < declarations->count; i += 1)
    {
        if (declarations->items[i].name.size != 0)
        {
            named[count++] = &declarations->items[i];
        }
    }
    qsort(named, count, sizeof(*named), compare_declarations);
    for (size_t i = 0; i < count;)
    {
        size_t end = i + 1;
        bool inline_body = named[i]->inline_body;
        bool definition = named[i]->body != NULL;
        while (end < count && compare_names(named[i]->name, named[end]->name) == 0)
        {
            inline_body |= named[end]->inline_body;
            definition |= named[end]->body != NULL;
            end += 1;
        }
        for (; i < end; i += 1)
        {
            named[i]->inline_body = inline_body || !definition;
        }
    }
    named[count] = NULL;
    return named;
}

static void write_span(FILE* output, const char* start, const char* end)
{
    const size_t size = (size_t)(end - start);
    if (size != 0 && fwrite(start, 1, size, output) != size)
    {
        fail("could not write", "piece");
    }
}

// Preserve logical source locations across omitted bodies, including line markers
// that the preprocessor inserts for an included fragment inside a function.
static void blank_body(FILE* output, const char* start, const char* end, bool assembly_body)
{
    if (!assembly_body)
    {
        fputc(';', output);
    }
    for (const char* line = memchr(start, '\n', (size_t)(end - start)); line != NULL;)
    {
        fputc('\n', output);
        line += 1;
        const char* next = memchr(line, '\n', (size_t)(end - line));
        if (*line == '#' && line_marker(line))
        {
            write_span(output, line, next == NULL ? end : next);
        }
        line = next;
    }
}

static void write_piece(FILE* output, const char* input, const Declarations* declarations, int piece)
{
    const char* start = input;
    for (size_t i = 0; i < declarations->count; i += 1)
    {
        const Declaration* declaration = &declarations->items[i];
        if (!declaration->inline_body)
        {
            if (declaration->storage.size != 0)
            {
                write_span(output, start, declaration->storage.text);
                fputs("__attribute__((visibility(\"hidden\")))", output);
                start = declaration->storage.text + declaration->storage.size;
            }
            if (declaration->body != NULL && declaration->piece != piece)
            {
                write_span(output, start, declaration->body);
                blank_body(output, declaration->body, declaration->end, declaration->assembly);
                start = declaration->end;
            }
        }
    }
    write_span(output, start, input + strlen(input));
}

int main(int argc, char** argv)
{
    if (argc != 4)
    {
        fail("usage", "source-pieces SOURCE_ROOT PREPROCESSED OUTPUT_DIRECTORY");
    }
    FILE* input = fopen(argv[2], "rb");
    if (input == NULL || fseek(input, 0, SEEK_END) != 0)
    {
        fail(argv[2], strerror(errno));
    }
    long size = ftell(input);
    if (size < 0 || fseek(input, 0, SEEK_SET) != 0)
    {
        fail(argv[2], strerror(errno));
    }
    char* text = malloc((size_t)size + 1);
    if (text == NULL || fread(text, 1, (size_t)size, input) != (size_t)size || fclose(input) != 0)
    {
        fail("could not read", argv[2]);
    }
    text[size] = '\0';
    Declarations declarations = {0};
    read_declarations((Lexer){text, argv[1], strlen(argv[1]), -1}, &declarations);
    if (declarations.count == 0)
    {
        fail("no project declarations in", argv[2]);
    }
    Declaration** named = group_declarations(&declarations);
    char path[4096];
    for (int piece = 0; piece < BUSTER_SOURCE_PIECES; piece += 1)
    {
        if (snprintf(path, sizeof(path), "%s/piece%d.i", argv[3], piece) >= (int)sizeof(path))
        {
            fail("path too long", argv[3]);
        }
        FILE* output = fopen(path, "wb");
        if (output == NULL)
        {
            fail(path, strerror(errno));
        }
        write_piece(output, text, &declarations, piece);
        if (ferror(output) || fclose(output) != 0)
        {
            fail(path, strerror(errno));
        }
    }
    if (snprintf(path, sizeof(path), "%s/statics.txt", argv[3]) >= (int)sizeof(path))
    {
        fail("path too long", argv[3]);
    }
    FILE* statics = fopen(path, "w");
    if (statics == NULL)
    {
        fail(path, strerror(errno));
    }
    for (size_t i = 0; named[i] != NULL; i += 1)
    {
        if (!named[i]->inline_body && named[i]->storage.size != 0)
        {
            fprintf(statics, "%.*s\n", (int)named[i]->name.size, named[i]->name.text);
        }
    }
    if (ferror(statics) || fclose(statics) != 0)
    {
        fail(path, strerror(errno));
    }
    free(named);
    free(declarations.items);
    free(text);
    return EXIT_SUCCESS;
}
