// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A linker script's parse tree (#4963): the subset the x86_64 kernel's generated vmlinux.lds uses. Included by
// linker/write.c before the writer, so the writer's scripted layout and the foreign link's conversion share the
// types; the parser only reads the file's bytes (borrowed slices into the caller's arena copy) and allocates the
// tree in that arena. Grammar, over GNU ld's: OUTPUT_FORMAT/OUTPUT_ARCH (the one emulation this compiler writes),
// ENTRY, PHDRS, and SECTIONS of assignments, ASSERTs and section commands (address, (TYPE), AT, leading ALIGN,
// contents, :phdr tags, = fill), whose contents are assignments, input descriptions `FILE(patterns)` with optional
// KEEP and per-pattern SORT/SORT_BY_NAME/SORT_BY_ALIGNMENT, BYTE/SHORT/LONG/QUAD, FILL, ASSERT and CONSTRUCTORS.
// Expressions: numbers (0x, K/M/G suffixes), symbols, '.', unary - ~ ! +, binary arithmetic/bitwise/comparison/
// logical operators at GNU ld's precedences, the ternary operator, and the calls ABSOLUTE, ADDR, SIZEOF,
// LOADADDR, ALIGN, MAX, MIN and ASSERT. Anything else is a parse failure at its offset, named by the caller;
// MEMORY regions and sections placed into them are not in the subset.
#pragma once

typedef struct LinkerScriptExpr LinkerScriptExpr;
struct LinkerScriptExpr
{
    uint8_t kind;
    // A binary operator's token (TOK_* below) for BINARY, its operand's for UNARY.
    uint32_t op;
    uint64_t number;
    // A symbol's name, a call's function name or (ADDR/SIZEOF/LOADADDR) the section named.
    String8 name;
    // An ASSERT call's message.
    String8 text;
    LinkerScriptExpr* a;
    LinkerScriptExpr* b;
    LinkerScriptExpr* c;
};

#define BUSTER_LINKER_SCRIPT_EXPR_NUMBER 1
#define BUSTER_LINKER_SCRIPT_EXPR_SYMBOL 2
#define BUSTER_LINKER_SCRIPT_EXPR_DOT 3
#define BUSTER_LINKER_SCRIPT_EXPR_UNARY 4
#define BUSTER_LINKER_SCRIPT_EXPR_BINARY 5
#define BUSTER_LINKER_SCRIPT_EXPR_TERNARY 6
#define BUSTER_LINKER_SCRIPT_EXPR_CALL 7
// SIZEOF_HEADERS (#5053): the size of the ELF header and program headers.
#define BUSTER_LINKER_SCRIPT_EXPR_HEADERS 8

typedef struct LinkerScriptPattern LinkerScriptPattern;
struct LinkerScriptPattern
{
    String8 text;
    // 0 none, 1 SORT, 2 SORT_BY_NAME, 3 SORT_BY_ALIGNMENT.
    uint32_t sort;
};

typedef struct LinkerScriptContent LinkerScriptContent;
struct LinkerScriptContent
{
    uint8_t kind;
    // An assignment's target ('.' for the location counter).
    String8 name;
    bool plus;
    bool hidden;
    bool conditional;
    LinkerScriptExpr* expr;
    // An ASSERT statement's message.
    String8 text;
    // A BYTE/SHORT/LONG/QUAD statement's width in bytes.
    uint32_t data_size;
    LinkerScriptPattern* patterns;
    uint32_t pattern_count;
    uint32_t pattern_capacity;
    bool keep;
    // An input description's file pattern (#5848), or empty for `*`, every file: INSERT scripts' alone, which the
    // scripted layout refuses (linker_script_names_files).
    String8 file;
};

#define BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN 1
#define BUSTER_LINKER_SCRIPT_CONTENT_INPUT 2
#define BUSTER_LINKER_SCRIPT_CONTENT_DATA 3
#define BUSTER_LINKER_SCRIPT_CONTENT_FILL 4
#define BUSTER_LINKER_SCRIPT_CONTENT_ASSERT 5
#define BUSTER_LINKER_SCRIPT_CONTENT_CONSTRUCTORS 6
#define BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE 7

typedef struct LinkerScriptSection LinkerScriptSection;
struct LinkerScriptSection
{
    String8 name;
    // The address expression before ':' (0 included), or null for the location counter's.
    LinkerScriptExpr* address;
    bool info;
    bool noload;
    LinkerScriptExpr* at;
    // A leading ALIGN(n) command's expression (the section's alignment), or null.
    LinkerScriptExpr* align;
    LinkerScriptContent* contents;
    uint32_t content_count;
    uint32_t content_capacity;
    String8* phdrs;
    uint32_t phdr_count;
    uint32_t phdr_capacity;
    // The = fill expression after the phdr tags, or null.
    LinkerScriptExpr* fill;
};

typedef struct LinkerScriptStmt LinkerScriptStmt;
struct LinkerScriptStmt
{
    uint8_t kind;
    // A section command's section (SECTION only).
    LinkerScriptSection section;
    // An assignment's target ('.' for the location counter).
    String8 name;
    bool plus;
    bool hidden;
    bool conditional;
    LinkerScriptExpr* expr;
    // An ASSERT statement's message.
    String8 text;
};

#define BUSTER_LINKER_SCRIPT_STMT_SECTION 1
#define BUSTER_LINKER_SCRIPT_STMT_ASSIGN 2
#define BUSTER_LINKER_SCRIPT_STMT_ASSERT 3
#define BUSTER_LINKER_SCRIPT_STMT_PROVIDE 4

typedef struct LinkerScriptItem LinkerScriptItem;
struct LinkerScriptItem
{
    uint8_t kind;
    // An INSERTED item's target section (name), with `after` for INSERT AFTER (else BEFORE).
    String8 name;
    bool plus;
    bool hidden;
    bool conditional;
    bool after;
    LinkerScriptExpr* expr;
    String8 text;
    // A SECTIONS block's statements in order.
    LinkerScriptStmt* stmts;
    uint32_t stmt_count;
    uint32_t stmt_capacity;
};

#define BUSTER_LINKER_SCRIPT_ITEM_ASSIGN 1
#define BUSTER_LINKER_SCRIPT_ITEM_PROVIDE 2
#define BUSTER_LINKER_SCRIPT_ITEM_ASSERT 3
#define BUSTER_LINKER_SCRIPT_ITEM_SECTIONS 4
// A SECTIONS block with an INSERT AFTER/BEFORE suffix (#5033, a -dT default script's form): its statements
// are the inserted sections, `name` the target section and `after` the direction.
#define BUSTER_LINKER_SCRIPT_ITEM_INSERTED 5

typedef struct LinkerScriptPhdr LinkerScriptPhdr;
struct LinkerScriptPhdr
{
    String8 name;
    uint32_t type;
    uint32_t flags;
    bool has_flags;
    bool filehdr;
    bool phdrs;
};

typedef struct LinkerScriptVersionNode LinkerScriptVersionNode;
struct LinkerScriptVersionNode
{
    String8 name;
    String8 parent;
    String8* globals;
    uint32_t global_count;
    uint32_t global_capacity;
    String8* locals;
    uint32_t local_count;
    uint32_t local_capacity;
};

typedef struct LinkerScript LinkerScript;
struct LinkerScript
{
    String8 entry;
    // OUTPUT_FORMAT's class: "elf32-i386" (the kernel's setup and realmode scripts) against the default 64-bit.
    bool elf32;
    LinkerScriptPhdr* phdrs;
    uint32_t phdr_count;
    uint32_t phdr_capacity;
    // A VERSION command's nodes, as a --version-script file's definitions are.
    LinkerScriptVersionNode* version_nodes;
    uint32_t version_count;
    uint32_t version_capacity;
    LinkerScriptItem* items;
    uint32_t item_count;
    uint32_t item_capacity;
    // Every name a plain assignment defines, in parse order (duplicates included): what a conversion must not
    // leave to its object definition.
    String8* defined;
    uint32_t defined_count;
    uint32_t defined_capacity;
    // Every name a PROVIDE offers, in parse order: defined by the script only where nothing else defines it.
    String8* provided;
    uint32_t provided_count;
    uint32_t provided_capacity;
    // Every name a HIDDEN or PROVIDE_HIDDEN assignment hides, in parse order (#5053).
    String8* hidden;
    uint32_t hidden_count;
    uint32_t hidden_capacity;
};

#define BUSTER_LINKER_SCRIPT_TOKEN_EOF 0
#define BUSTER_LINKER_SCRIPT_TOKEN_IDENT 256
#define BUSTER_LINKER_SCRIPT_TOKEN_NUMBER 257
#define BUSTER_LINKER_SCRIPT_TOKEN_STRING 258
#define BUSTER_LINKER_SCRIPT_TOKEN_SHL 512
#define BUSTER_LINKER_SCRIPT_TOKEN_SHR 513
#define BUSTER_LINKER_SCRIPT_TOKEN_LE 514
#define BUSTER_LINKER_SCRIPT_TOKEN_GE 515
#define BUSTER_LINKER_SCRIPT_TOKEN_EQ 516
#define BUSTER_LINKER_SCRIPT_TOKEN_NE 517
#define BUSTER_LINKER_SCRIPT_TOKEN_LAND 518
#define BUSTER_LINKER_SCRIPT_TOKEN_LOR 519
#define BUSTER_LINKER_SCRIPT_TOKEN_PLUS_ASSIGN 520
#define BUSTER_LINKER_SCRIPT_TOKEN_MINUS_ASSIGN 521

typedef struct LinkerScriptLexer LinkerScriptLexer;
struct LinkerScriptLexer
{
    String8 content;
    uint64_t at;
    // The scanned token at `at`'s start's end: kind 0 with `cached` false rescans. `token_at` is its start.
    uint32_t token;
    uint64_t token_at;
    String8 text;
    uint64_t number;
    bool cached;
};

// Skips blanks, /* */ comments and #-to-end-of-line (cpp line markers in a generated script) at `at`.
static bool linker_script_skip(String8 content, uint64_t* at)
{
    bool result = true;
    bool more = true;
    while (result && more)
    {
        more = false;
        while (*at < content.length && (content.pointer[*at] == ' ' || content.pointer[*at] == '\t' || content.pointer[*at] == '\n' ||
                                        content.pointer[*at] == '\r' || content.pointer[*at] == '\f' || content.pointer[*at] == '\v'))
        {
            *at += 1;
        }
        if (*at < content.length && content.pointer[*at] == '#')
        {
            while (*at < content.length && content.pointer[*at] != '\n')
            {
                *at += 1;
            }
            more = true;
        }
        else if (*at + 1 < content.length && content.pointer[*at] == '/' && content.pointer[*at + 1] == '*')
        {
            uint64_t end = *at + 2;
            while (end + 1 < content.length && !(content.pointer[end] == '*' && content.pointer[end + 1] == '/'))
            {
                end += 1;
            }
            result = end + 1 < content.length;
            *at = result ? end + 2 : content.length;
            more = result;
        }
    }
    return result;
}

static bool linker_script_ident_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c == '.';
}

static bool linker_script_ident_part(char c)
{
    return linker_script_ident_start(c) || (c >= '0' && c <= '9');
}

// One token at or after `at` (blanks and comments skipped): its kind, its start in `start`, its end in `end`,
// and for an ident or string its raw text (a string's escapes kept), for a number its scaled value.
static uint32_t linker_script_scan(String8 content, uint64_t at, uint64_t* start, uint64_t* end, String8* text, uint64_t* number)
{
    uint32_t result = BUSTER_LINKER_SCRIPT_TOKEN_EOF;
    *start = at;
    *end = at;
    *text = (String8){ 0 };
    *number = 0;
    if (linker_script_skip(content, &at))
    {
        *start = at;
        *end = at;
        const char* const pointer = content.pointer;
        if (at < content.length)
        {
            const char c = pointer[at];
            if (linker_script_ident_start(c))
            {
                uint64_t stop = at + 1;
                while (stop < content.length && linker_script_ident_part(pointer[stop]))
                {
                    stop += 1;
                }
                result = BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
                *text = (String8){ .pointer = (char*)pointer + at, .length = stop - at };
                *end = stop;
            }
            else if (c >= '0' && c <= '9')
            {
                uint64_t value = 0;
                uint64_t stop = at;
                const uint64_t base = stop + 1 < content.length && pointer[stop] == '0' && (pointer[stop + 1] == 'x' || pointer[stop + 1] == 'X') ? 16 : 10;
                stop += base == 16 ? 2 : 0;
                const uint64_t digits_begin = stop;
                while (stop < content.length &&
                       ((base == 16 && ((pointer[stop] >= '0' && pointer[stop] <= '9') || (pointer[stop] >= 'a' && pointer[stop] <= 'f') ||
                                        (pointer[stop] >= 'A' && pointer[stop] <= 'F'))) ||
                        (base == 10 && pointer[stop] >= '0' && pointer[stop] <= '9')))
                {
                    const uint64_t digit = pointer[stop] >= 'a' ? pointer[stop] - 'a' + 10 : pointer[stop] >= 'A' ? pointer[stop] - 'A' + 10 : pointer[stop] - '0';
                    value = value * base + digit;
                    stop += 1;
                }
                uint64_t scale = 1;
                if (stop > digits_begin && stop < content.length && (pointer[stop] == 'K' || pointer[stop] == 'M' || pointer[stop] == 'G') &&
                    (stop + 1 >= content.length || !linker_script_ident_part(pointer[stop + 1])))
                {
                    scale = pointer[stop] == 'K' ? 1024ull : pointer[stop] == 'M' ? 1024ull * 1024 : 1024ull * 1024 * 1024;
                    stop += 1;
                }
                result = stop > digits_begin ? BUSTER_LINKER_SCRIPT_TOKEN_NUMBER : (uint32_t)(uint8_t)c;
                *number = value * scale;
                *end = stop;
            }
            else if (c == '"')
            {
                uint64_t stop = at + 1;
                while (stop < content.length && pointer[stop] != '"')
                {
                    stop += pointer[stop] == '\\' && stop + 1 < content.length ? 2 : 1;
                }
                result = BUSTER_LINKER_SCRIPT_TOKEN_STRING;
                *text = (String8){ .pointer = (char*)pointer + at + 1, .length = stop > at + 1 ? stop - at - 1 : 0 };
                *end = stop < content.length ? stop + 1 : stop;
            }
            else
            {
                const char next = at + 1 < content.length ? pointer[at + 1] : 0;
                const uint32_t two = c == '<' && next == '<' ? BUSTER_LINKER_SCRIPT_TOKEN_SHL
                                       : c == '>' && next == '>' ? BUSTER_LINKER_SCRIPT_TOKEN_SHR
                                       : c == '<' && next == '=' ? BUSTER_LINKER_SCRIPT_TOKEN_LE
                                       : c == '>' && next == '=' ? BUSTER_LINKER_SCRIPT_TOKEN_GE
                                       : c == '=' && next == '=' ? BUSTER_LINKER_SCRIPT_TOKEN_EQ
                                       : c == '!' && next == '=' ? BUSTER_LINKER_SCRIPT_TOKEN_NE
                                       : c == '&' && next == '&' ? BUSTER_LINKER_SCRIPT_TOKEN_LAND
                                       : c == '|' && next == '|' ? BUSTER_LINKER_SCRIPT_TOKEN_LOR
                                       : c == '+' && next == '=' ? BUSTER_LINKER_SCRIPT_TOKEN_PLUS_ASSIGN
                                       : c == '-' && next == '=' ? BUSTER_LINKER_SCRIPT_TOKEN_MINUS_ASSIGN
                                                                  : 0;
                result = two != 0 ? two : (uint32_t)(uint8_t)c;
                *end = at + (two != 0 ? 2 : 1);
            }
        }
    }
    return result;
}

// The next token, scanned once and cached (the lexer's `at` stands past it); TOK_EOF at the end.
static uint32_t linker_script_peek(LinkerScriptLexer* lexer)
{
    uint32_t result = BUSTER_LINKER_SCRIPT_TOKEN_EOF;
    if (!lexer->cached)
    {
        uint64_t end = lexer->at;
        lexer->token = linker_script_scan(lexer->content, lexer->at, &lexer->token_at, &end, &lexer->text, &lexer->number);
        lexer->at = end;
        lexer->cached = true;
    }
    result = lexer->token;
    return result;
}

static uint32_t linker_script_take(LinkerScriptLexer* lexer)
{
    const uint32_t result = linker_script_peek(lexer);
    lexer->cached = false;
    return result;
}

// The kind of the token after the cached one, without consuming anything.
static uint32_t linker_script_peek_next(LinkerScriptLexer* lexer)
{
    uint64_t start = lexer->at;
    uint64_t end = lexer->at;
    String8 text = { 0 };
    uint64_t number = 0;
    (void)linker_script_scan(lexer->content, lexer->at, &start, &end, &text, &number);
    return lexer->cached ? linker_script_scan(lexer->content, lexer->at, &start, &end, &text, &number) : linker_script_peek(lexer);
}

// Steps back over the cached token so a raw scan (a section name, a pattern) starts at its first byte.
static void linker_script_unread(LinkerScriptLexer* lexer)
{
    lexer->at = lexer->token_at;
    lexer->cached = false;
}

// A raw name at the lexer's place (already unread), up to whitespace or a character in `stops`: a section name
// or a pattern, whose '*'/'['/']'/'+' the token scanner would split. Empty when nothing is there.
static String8 linker_script_raw_name(LinkerScriptLexer* lexer, const char* stops)
{
    String8 result = { 0 };
    uint64_t at = lexer->at;
    if (linker_script_skip(lexer->content, &at))
    {
        const uint64_t begin = at;
        while (at < lexer->content.length)
        {
            const char c = lexer->content.pointer[at];
            bool stop = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
            for (const char* s = stops; !stop && *s != 0; s += 1)
            {
                stop = c == *s;
            }
            if (stop)
            {
                break;
            }
            at += 1;
        }
        result = (String8){ .pointer = (char*)lexer->content.pointer + begin, .length = at - begin };
        lexer->at = at;
        lexer->cached = false;
    }
    return result;
}

// One expression nested this deep at most (parentheses, calls, ternaries and unary operators each count at the
// parse entries that recurse for them): the parser's and the evaluator's recursion over one expression stay within
// a thousand-odd frames however deep the input script nests.
#define BUSTER_LINKER_SCRIPT_MAX_EXPR_DEPTH 256

typedef struct LinkerScriptParser LinkerScriptParser;
struct LinkerScriptParser
{
    LinkerScriptLexer lexer;
    Arena* arena;
    LinkerScript* script;
    bool failed;
    uint64_t error_offset;
    uint32_t expr_depth;
};

static bool linker_script_name_is(String8 name, const char* text)
{
    const uint64_t length = strlen(text);
    return name.length == length && (length == 0 || memcmp(name.pointer, text, length) == 0);
}

static void linker_script_fail(LinkerScriptParser* parser)
{
    if (!parser->failed)
    {
        parser->failed = true;
        parser->error_offset = parser->lexer.cached ? parser->lexer.token_at : parser->lexer.at;
    }
}

static bool linker_script_accept(LinkerScriptParser* parser, uint32_t kind)
{
    const bool result = linker_script_peek(&parser->lexer) == kind;
    if (result)
    {
        (void)linker_script_take(&parser->lexer);
    }
    return result;
}

static bool linker_script_expect(LinkerScriptParser* parser, uint32_t kind)
{
    bool result = linker_script_accept(parser, kind);
    if (!result)
    {
        linker_script_fail(parser);
    }
    return result;
}

// Grows an arena array of `item` bytes to double room when full.
static bool linker_script_reserve(LinkerScriptParser* parser, void** array, uint32_t* count, uint32_t* capacity, uint32_t item)
{
    bool result = true;
    if (*count == *capacity)
    {
        const uint32_t next = *capacity != 0 ? *capacity * 2 : 8;
        void* grown = next > *capacity ? arena_push(parser->arena, (uint64_t)next * item, 8) : NULL;
        result = grown != NULL;
        if (result)
        {
            if (*array != NULL)
            {
                memcpy(grown, *array, (uint64_t)*count * item);
            }
            *array = grown;
            *capacity = next;
        }
        else
        {
            linker_script_fail(parser);
        }
    }
    return result;
}

static LinkerScriptExpr* linker_script_new_expr(LinkerScriptParser* parser, uint32_t kind)
{
    LinkerScriptExpr* result = arena_push(parser->arena, sizeof(LinkerScriptExpr), 8);
    if (result != NULL)
    {
        memset(result, 0, sizeof(LinkerScriptExpr));
        result->kind = (uint8_t)kind;
    }
    else
    {
        linker_script_fail(parser);
    }
    return result;
}

static uint32_t linker_script_precedence(uint32_t token)
{
    uint32_t result = 0;
    if (token == BUSTER_LINKER_SCRIPT_TOKEN_LOR)
    {
        result = 1;
    }
    else if (token == BUSTER_LINKER_SCRIPT_TOKEN_LAND)
    {
        result = 2;
    }
    else if (token == '|')
    {
        result = 3;
    }
    else if (token == '^')
    {
        result = 4;
    }
    else if (token == '&')
    {
        result = 5;
    }
    else if (token == BUSTER_LINKER_SCRIPT_TOKEN_EQ || token == BUSTER_LINKER_SCRIPT_TOKEN_NE)
    {
        result = 6;
    }
    else if (token == '<' || token == '>' || token == BUSTER_LINKER_SCRIPT_TOKEN_LE || token == BUSTER_LINKER_SCRIPT_TOKEN_GE)
    {
        result = 7;
    }
    else if (token == BUSTER_LINKER_SCRIPT_TOKEN_SHL || token == BUSTER_LINKER_SCRIPT_TOKEN_SHR)
    {
        result = 8;
    }
    else if (token == '+' || token == '-')
    {
        result = 9;
    }
    else if (token == '*' || token == '/' || token == '%')
    {
        result = 10;
    }
    return result;
}

static LinkerScriptExpr* linker_script_parse_expr(LinkerScriptParser* parser);

// A call with expression arguments: ABSOLUTE(x), ALIGN(x [, fill]), MAX/MIN(x, y), ASSERT(x, "message"),
// CONSTANT(NAME), DEFINED(symbol), SEGMENT_START("name", default) (#5053).
static LinkerScriptExpr* linker_script_parse_call(LinkerScriptParser* parser, String8 name)
{
    LinkerScriptExpr* result = linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_CALL);
    if (result != NULL)
    {
        result->name = name;
        const bool section_arg = linker_script_name_is(name, "ADDR") || linker_script_name_is(name, "SIZEOF") || linker_script_name_is(name, "LOADADDR");
        const bool ident_arg = linker_script_name_is(name, "CONSTANT") || linker_script_name_is(name, "DEFINED");
        bool ok = linker_script_expect(parser, '(');
        if (ok && ident_arg)
        {
            ok = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
            if (ok)
            {
                result->text = parser->lexer.text;
                (void)linker_script_take(&parser->lexer);
            }
            if (ok && linker_script_name_is(name, "CONSTANT"))
            {
                ok = linker_script_name_is(result->text, "MAXPAGESIZE") || linker_script_name_is(result->text, "COMMONPAGESIZE");
            }
            ok = ok && linker_script_expect(parser, ')');
        }
        else if (ok && linker_script_name_is(name, "SEGMENT_START"))
        {
            ok = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_STRING;
            if (ok)
            {
                result->text = parser->lexer.text;
                (void)linker_script_take(&parser->lexer);
                ok = linker_script_expect(parser, ',');
            }
            if (ok)
            {
                result->a = linker_script_parse_expr(parser);
                ok = result->a != NULL && linker_script_expect(parser, ')');
            }
        }
        else if (ok && section_arg)
        {
            result->text = linker_script_raw_name(&parser->lexer, ")");
            ok = result->text.length != 0 && linker_script_expect(parser, ')');
        }
        else if (ok)
        {
            result->a = linker_script_parse_expr(parser);
            ok = result->a != NULL;
            if (ok && linker_script_name_is(name, "ASSERT"))
            {
                ok = linker_script_expect(parser, ',') && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_STRING;
                if (ok)
                {
                    result->text = parser->lexer.text;
                    (void)linker_script_take(&parser->lexer);
                    ok = linker_script_expect(parser, ')');
                }
            }
            else if (ok && (linker_script_name_is(name, "MAX") || linker_script_name_is(name, "MIN") || linker_script_name_is(name, "ALIGN")))
            {
                if (linker_script_accept(parser, ','))
                {
                    result->b = linker_script_parse_expr(parser);
                    ok = result->b != NULL;
                }
                ok = ok && linker_script_expect(parser, ')');
            }
            else
            {
                ok = ok && linker_script_expect(parser, ')');
            }
        }
        if (!ok)
        {
            result = NULL;
        }
    }
    return result;
}

static LinkerScriptExpr* linker_script_parse_primary(LinkerScriptParser* parser)
{
    LinkerScriptExpr* result = NULL;
    const uint32_t token = linker_script_peek(&parser->lexer);
    if (token == BUSTER_LINKER_SCRIPT_TOKEN_NUMBER)
    {
        result = linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_NUMBER);
        if (result != NULL)
        {
            result->number = parser->lexer.number;
            (void)linker_script_take(&parser->lexer);
        }
    }
    else if (token == '(')
    {
        (void)linker_script_take(&parser->lexer);
        result = linker_script_parse_expr(parser);
        if (result == NULL || !linker_script_expect(parser, ')'))
        {
            result = NULL;
        }
    }
    else if (token == BUSTER_LINKER_SCRIPT_TOKEN_IDENT)
    {
        const String8 name = parser->lexer.text;
        const bool call = linker_script_peek_next(&parser->lexer) == '(';
        (void)linker_script_take(&parser->lexer);
        if (linker_script_name_is(name, "."))
        {
            result = linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_DOT);
        }
        else if (!call && linker_script_name_is(name, "SIZEOF_HEADERS"))
        {
            result = linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_HEADERS);
        }
        else if (call)
        {
            const bool known = linker_script_name_is(name, "ABSOLUTE") || linker_script_name_is(name, "ADDR") || linker_script_name_is(name, "SIZEOF") ||
                               linker_script_name_is(name, "LOADADDR") || linker_script_name_is(name, "ALIGN") || linker_script_name_is(name, "MAX") ||
                               linker_script_name_is(name, "MIN") || linker_script_name_is(name, "ASSERT") || linker_script_name_is(name, "CONSTANT") ||
                               linker_script_name_is(name, "DEFINED") || linker_script_name_is(name, "SEGMENT_START");
            if (known)
            {
                result = linker_script_parse_call(parser, name);
            }
            else
            {
                linker_script_fail(parser);
            }
        }
        else
        {
            result = linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_SYMBOL);
            if (result != NULL)
            {
                result->name = name;
            }
        }
    }
    else
    {
        linker_script_fail(parser);
    }
    return result;
}

static LinkerScriptExpr* linker_script_parse_unary(LinkerScriptParser* parser)
{
    LinkerScriptExpr* result = NULL;
    const uint32_t token = linker_script_peek(&parser->lexer);
    parser->expr_depth += 1;
    if (parser->expr_depth > BUSTER_LINKER_SCRIPT_MAX_EXPR_DEPTH)
    {
        linker_script_fail(parser);
    }
    else if (token == '-' || token == '~' || token == '!')
    {
        (void)linker_script_take(&parser->lexer);
        LinkerScriptExpr* operand = linker_script_parse_unary(parser);
        if (operand != NULL)
        {
            result = linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_UNARY);
            if (result != NULL)
            {
                result->op = token;
                result->a = operand;
            }
        }
    }
    else if (token == '+')
    {
        (void)linker_script_take(&parser->lexer);
        result = linker_script_parse_unary(parser);
    }
    else
    {
        result = linker_script_parse_primary(parser);
    }
    parser->expr_depth -= 1;
    return result;
}

static LinkerScriptExpr* linker_script_parse_binary(LinkerScriptParser* parser, uint32_t minimum)
{
    LinkerScriptExpr* result = linker_script_parse_unary(parser);
    bool more = result != NULL;
    while (more)
    {
        const uint32_t token = linker_script_peek(&parser->lexer);
        const uint32_t precedence = linker_script_precedence(token);
        if (precedence == 0 || precedence < minimum)
        {
            more = false;
        }
        else
        {
            (void)linker_script_take(&parser->lexer);
            LinkerScriptExpr* right = linker_script_parse_binary(parser, precedence + 1);
            LinkerScriptExpr* node = right != NULL ? linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_BINARY) : NULL;
            if (node != NULL)
            {
                node->op = token;
                node->a = result;
                node->b = right;
                result = node;
            }
            else
            {
                result = NULL;
                more = false;
            }
        }
    }
    return result;
}

static LinkerScriptExpr* linker_script_parse_expr(LinkerScriptParser* parser)
{
    LinkerScriptExpr* result = NULL;
    parser->expr_depth += 1;
    if (parser->expr_depth > BUSTER_LINKER_SCRIPT_MAX_EXPR_DEPTH)
    {
        linker_script_fail(parser);
    }
    else
    {
        result = linker_script_parse_binary(parser, 1);
        if (result != NULL && linker_script_accept(parser, '?'))
        {
            LinkerScriptExpr* then_expr = linker_script_parse_expr(parser);
            LinkerScriptExpr* else_expr = then_expr != NULL && linker_script_expect(parser, ':') ? linker_script_parse_expr(parser) : NULL;
            LinkerScriptExpr* node = else_expr != NULL ? linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_TERNARY) : NULL;
            if (node != NULL)
            {
                node->a = result;
                node->b = then_expr;
                node->c = else_expr;
                result = node;
            }
            else
            {
                result = NULL;
            }
        }
    }
    parser->expr_depth -= 1;
    return result;
}

// Records an assignment's or PROVIDE's name (the location counter's excluded) among the defined names.
static void linker_script_record_defined(LinkerScriptParser* parser, String8 name)
{
    if (!linker_script_name_is(name, ".") && !parser->failed &&
        linker_script_reserve(parser, (void**)&parser->script->defined, &parser->script->defined_count, &parser->script->defined_capacity, sizeof(String8)))
    {
        parser->script->defined[parser->script->defined_count++] = name;
    }
}

// Records a PROVIDE's name among the provided names, and a hidden one's among the hidden names (#5053).
static bool linker_script_record_provide(LinkerScriptParser* parser, String8 name, bool hidden)
{
    bool result = linker_script_reserve(parser, (void**)&parser->script->provided, &parser->script->provided_count,
                                        &parser->script->provided_capacity, sizeof(String8));
    if (result)
    {
        parser->script->provided[parser->script->provided_count++] = name;
    }
    if (result && hidden)
    {
        result = linker_script_reserve(parser, (void**)&parser->script->hidden, &parser->script->hidden_count, &parser->script->hidden_capacity,
                                       sizeof(String8));
        if (result)
        {
            parser->script->hidden[parser->script->hidden_count++] = name;
        }
    }
    return result;
}

// PROVIDE(name = expr); / PROVIDE_HIDDEN(...) / HIDDEN(...) at the lexer's place (#5053): the keyword is peeked.
static bool linker_script_parse_provide(LinkerScriptParser* parser, String8* name, bool* hidden, bool* conditional, LinkerScriptExpr** expr)
{
    bool result = false;
    *hidden = !linker_script_name_is(parser->lexer.text, "PROVIDE");
    *conditional = !linker_script_name_is(parser->lexer.text, "HIDDEN");
    (void)linker_script_take(&parser->lexer);
    result = linker_script_expect(parser, '(') && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
    if (result)
    {
        *name = parser->lexer.text;
        (void)linker_script_take(&parser->lexer);
        result = linker_script_expect(parser, '=');
        if (result)
        {
            *expr = linker_script_parse_expr(parser);
            result = *expr != NULL && linker_script_expect(parser, ')') && linker_script_expect(parser, ';');
        }
    }
    if (result)
    {
        result = linker_script_record_provide(parser, *name, *hidden);
        if (!result)
        {
            linker_script_fail(parser);
        }
        else if (!*conditional)
        {
            linker_script_record_defined(parser, *name);
        }
    }
    return result;
}

// Whether the lexer's place starts a PROVIDE/PROVIDE_HIDDEN/HIDDEN assignment.
static bool linker_script_at_provide(LinkerScriptParser* parser)
{
    return (linker_script_name_is(parser->lexer.text, "PROVIDE") || linker_script_name_is(parser->lexer.text, "PROVIDE_HIDDEN") ||
            linker_script_name_is(parser->lexer.text, "HIDDEN")) &&
           linker_script_peek_next(&parser->lexer) == '(';
}

// An assignment at the lexer's place: name (or '.'), '=' or '+='/'-=', an expression and ';'. A '-=' becomes
// the target's current value minus the expression, built here as one binary expression.
static bool linker_script_parse_assign(LinkerScriptParser* parser, String8* name, bool* plus, LinkerScriptExpr** expr)
{
    bool result = false;
    *name = parser->lexer.text;
    *plus = false;
    *expr = NULL;
    (void)linker_script_take(&parser->lexer);
    const uint32_t op = linker_script_peek(&parser->lexer);
    if (op == '=' || op == BUSTER_LINKER_SCRIPT_TOKEN_PLUS_ASSIGN || op == BUSTER_LINKER_SCRIPT_TOKEN_MINUS_ASSIGN)
    {
        (void)linker_script_take(&parser->lexer);
        *plus = op == BUSTER_LINKER_SCRIPT_TOKEN_PLUS_ASSIGN;
        LinkerScriptExpr* value = linker_script_parse_expr(parser);
        if (value != NULL && op == BUSTER_LINKER_SCRIPT_TOKEN_MINUS_ASSIGN)
        {
            LinkerScriptExpr* left = linker_script_new_expr(parser, linker_script_name_is(*name, ".") ? BUSTER_LINKER_SCRIPT_EXPR_DOT : BUSTER_LINKER_SCRIPT_EXPR_SYMBOL);
            LinkerScriptExpr* node = left != NULL ? linker_script_new_expr(parser, BUSTER_LINKER_SCRIPT_EXPR_BINARY) : NULL;
            if (node != NULL)
            {
                node->op = '-';
                node->a = left;
                node->b = value;
                if (linker_script_name_is(*name, "."))
                {
                    left->kind = BUSTER_LINKER_SCRIPT_EXPR_DOT;
                }
                else
                {
                    left->name = *name;
                }
                value = node;
            }
            else
            {
                value = NULL;
            }
        }
        result = value != NULL && linker_script_expect(parser, ';');
        if (result)
        {
            *expr = value;
            linker_script_record_defined(parser, *name);
        }
    }
    else
    {
        linker_script_fail(parser);
    }
    return result;
}

// An ASSERT statement: ASSERT ( expression , "message" ) ;
static bool linker_script_parse_assert(LinkerScriptParser* parser, LinkerScriptExpr** expr, String8* text)
{
    bool result = false;
    *expr = NULL;
    *text = (String8){ 0 };
    (void)linker_script_take(&parser->lexer);
    if (linker_script_expect(parser, '('))
    {
        *expr = linker_script_parse_expr(parser);
        result = *expr != NULL && linker_script_expect(parser, ',') && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_STRING;
        if (result)
        {
            *text = parser->lexer.text;
            (void)linker_script_take(&parser->lexer);
            // The semicolon after a statement ASSERT is optional, as the kernel scripts write it without one.
            result = linker_script_expect(parser, ')');
            (void)linker_script_accept(parser, ';');
        }
    }
    if (!result)
    {
        *expr = NULL;
    }
    return result;
}

static bool linker_script_append_item(LinkerScriptParser* parser, const LinkerScriptItem* item)
{
    bool result = linker_script_reserve(parser, (void**)&parser->script->items, &parser->script->item_count, &parser->script->item_capacity,
                                        sizeof(LinkerScriptItem));
    if (result)
    {
        parser->script->items[parser->script->item_count++] = *item;
    }
    return result;
}

static bool linker_script_append_stmt(LinkerScriptParser* parser, LinkerScriptItem* sections, const LinkerScriptStmt* stmt)
{
    bool result = linker_script_reserve(parser, (void**)&sections->stmts, &sections->stmt_count, &sections->stmt_capacity, sizeof(LinkerScriptStmt));
    if (result)
    {
        sections->stmts[sections->stmt_count++] = *stmt;
    }
    return result;
}

static bool linker_script_append_content(LinkerScriptParser* parser, LinkerScriptSection* section, const LinkerScriptContent* content)
{
    bool result = linker_script_reserve(parser, (void**)&section->contents, &section->content_count, &section->content_capacity,
                                        sizeof(LinkerScriptContent));
    if (result)
    {
        section->contents[section->content_count++] = *content;
    }
    return result;
}

static bool linker_script_append_pattern(LinkerScriptParser* parser, LinkerScriptContent* content, const LinkerScriptPattern* pattern)
{
    bool result = linker_script_reserve(parser, (void**)&content->patterns, &content->pattern_count, &content->pattern_capacity,
                                        sizeof(LinkerScriptPattern));
    if (result)
    {
        content->patterns[content->pattern_count++] = *pattern;
    }
    return result;
}

// The patterns of an input description whose '(' is consumed, up to and including ')': each a raw scan (a
// pattern's '*', '[' and '+' are not expression tokens), optionally SORT-wrapped.
static bool linker_script_parse_patterns(LinkerScriptParser* parser, LinkerScriptContent* content)
{
    bool result = !parser->failed;
    while (result && linker_script_peek(&parser->lexer) != ')')
    {
        LinkerScriptPattern pattern = { 0 };
        if (linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT)
        {
            const String8 word = parser->lexer.text;
            const bool sorted = linker_script_name_is(word, "SORT") || linker_script_name_is(word, "SORT_BY_NAME") ||
                                linker_script_name_is(word, "SORT_BY_ALIGNMENT") || linker_script_name_is(word, "SORT_BY_INIT_PRIORITY");
            if (sorted && linker_script_peek_next(&parser->lexer) == '(')
            {
                pattern.sort = linker_script_name_is(word, "SORT") || linker_script_name_is(word, "SORT_BY_NAME") ? 1
                               : linker_script_name_is(word, "SORT_BY_ALIGNMENT")                        ? 3
                                                                                                          : 4;
                (void)linker_script_take(&parser->lexer);
                result = linker_script_expect(parser, '(');
                if (result)
                {
                    pattern.text = linker_script_raw_name(&parser->lexer, ")");
                    result = pattern.text.length != 0 && linker_script_expect(parser, ')');
                }
            }
        }
        if (result && pattern.text.length == 0)
        {
            linker_script_unread(&parser->lexer);
            pattern.text = linker_script_raw_name(&parser->lexer, ")");
            result = pattern.text.length != 0;
            if (!result)
            {
                linker_script_fail(parser);
            }
        }
        if (pattern.sort == 4)
        {
            // SORT_BY_INIT_PRIORITY orders .init_array priorities, which a scripted layout does not reorder.
            linker_script_fail(parser);
            result = false;
        }
        result = result && linker_script_append_pattern(parser, content, &pattern);
    }
    return result && linker_script_expect(parser, ')');
}

// The characters that end an input description's file pattern, beside blanks.
#define BUSTER_LINKER_SCRIPT_FILE_STOPS "(){};="

// The file pattern at the lexer's place, whose quotes, which may have blanks between them, are left out. Empty for none,
// and for quotes without an end.
static String8 linker_script_file_name(LinkerScriptLexer* lexer)
{
    (void)linker_script_peek(lexer);
    linker_script_unread(lexer);
    const uint64_t begin = lexer->at + 1;
    String8 result = { 0 };
    if (lexer->at < lexer->content.length && lexer->content.pointer[lexer->at] == '"')
    {
        const char* const text = (const char*)lexer->content.pointer;
        const char* const end = memchr(text + begin, '"', lexer->content.length - begin);
        if (end != 0)
        {
            result = (String8){ .pointer = (char*)text + begin, .length = (uint64_t)(end - text) - begin };
            lexer->at = (uint64_t)(end - text) + 1;
        }
    }
    else
    {
        result = linker_script_raw_name(lexer, BUSTER_LINKER_SCRIPT_FILE_STOPS);
    }
    return result;
}

// Whether the content at the lexer's place is an input description by its file pattern: a name and then `(`. The lexer
// stays there. A name of capitals and `_` alone is a command's (KEEP, SORT, EXCLUDE_FILE), a file's only in quotes.
static bool linker_script_at_file(const LinkerScriptParser* parser)
{
    LinkerScriptLexer lexer = parser->lexer;
    const String8 name = linker_script_file_name(&lexer);
    bool command = name.length == 0 || name.pointer[-1] != '"';
    for (uint64_t i = 0; i < name.length; i += 1)
    {
        command = command && ((name.pointer[i] >= 'A' && name.pointer[i] <= 'Z') || name.pointer[i] == '_');
    }
    return name.length != 0 && !command && linker_script_peek(&lexer) == '(';
}

// An input description, FILE(SECTION ...), into `content`: the file pattern may be any name, with `*`, `?` and `[...]`.
static bool linker_script_parse_input(LinkerScriptParser* parser, LinkerScriptContent* content)
{
    const String8 file = linker_script_file_name(&parser->lexer);
    content->kind = BUSTER_LINKER_SCRIPT_CONTENT_INPUT;
    content->file = linker_script_name_is(file, "*") ? (String8){ 0 } : file;
    return linker_script_expect(parser, '(') && linker_script_parse_patterns(parser, content);
}

// One statement inside a section command's braces, appended to `section`.
static bool linker_script_parse_content(LinkerScriptParser* parser, LinkerScriptSection* section)
{
    LinkerScriptContent content = { 0 };
    bool result = false;
    const uint32_t token = linker_script_peek(&parser->lexer);
    if (token == '*' || linker_script_at_file(parser))
    {
        result = linker_script_parse_input(parser, &content);
    }
    else if (token == BUSTER_LINKER_SCRIPT_TOKEN_IDENT)
    {
        const String8 word = parser->lexer.text;
        if (linker_script_name_is(word, "KEEP"))
        {
            (void)linker_script_take(&parser->lexer);
            content.keep = true;
            result = linker_script_expect(parser, '(') && (linker_script_peek(&parser->lexer) == '*' || linker_script_at_file(parser)) &&
                     linker_script_parse_input(parser, &content) && linker_script_expect(parser, ')');
        }
        else if (linker_script_name_is(word, "CONSTRUCTORS"))
        {
            (void)linker_script_take(&parser->lexer);
            content.kind = BUSTER_LINKER_SCRIPT_CONTENT_CONSTRUCTORS;
            result = true;
        }
        else if (linker_script_name_is(word, "ASSERT") && linker_script_peek_next(&parser->lexer) == '(')
        {
            content.kind = BUSTER_LINKER_SCRIPT_CONTENT_ASSERT;
            result = linker_script_parse_assert(parser, &content.expr, &content.text);
        }
        else if (linker_script_at_provide(parser))
        {
            content.kind = BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE;
            result = linker_script_parse_provide(parser, &content.name, &content.hidden, &content.conditional, &content.expr);
        }
        else if (linker_script_name_is(word, "BYTE") || linker_script_name_is(word, "SHORT") || linker_script_name_is(word, "LONG") ||
                 linker_script_name_is(word, "QUAD"))
        {
            content.kind = BUSTER_LINKER_SCRIPT_CONTENT_DATA;
            content.data_size = linker_script_name_is(word, "BYTE")  ? 1
                                : linker_script_name_is(word, "SHORT") ? 2
                                : linker_script_name_is(word, "LONG")  ? 4
                                                                       : 8;
            (void)linker_script_take(&parser->lexer);
            result = linker_script_expect(parser, '(');
            if (result)
            {
                content.expr = linker_script_parse_expr(parser);
                result = content.expr != NULL && linker_script_expect(parser, ')');
            }
        }
        else if (linker_script_name_is(word, "FILL") && linker_script_peek_next(&parser->lexer) == '(')
        {
            (void)linker_script_take(&parser->lexer);
            content.kind = BUSTER_LINKER_SCRIPT_CONTENT_FILL;
            result = linker_script_expect(parser, '(');
            if (result)
            {
                content.expr = linker_script_parse_expr(parser);
                result = content.expr != NULL && linker_script_expect(parser, ')');
            }
        }
        else if (linker_script_peek_next(&parser->lexer) == '(')
        {
            linker_script_fail(parser);
        }
        else
        {
            content.kind = BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN;
            result = linker_script_parse_assign(parser, &content.name, &content.plus, &content.expr);
        }
    }
    else
    {
        linker_script_fail(parser);
    }
    return result && linker_script_append_content(parser, section, &content);
}

// One section command at the lexer's place (the caller ruled out an assignment): name, optional address and
// (TYPE), ':', AT/ALIGN, contents, :phdr tags and an optional = fill.
static bool linker_script_parse_section_cmd(LinkerScriptParser* parser, LinkerScriptSection* section)
{
    bool result = false;
    *section = (LinkerScriptSection){ 0 };
    (void)linker_script_peek(&parser->lexer);
    linker_script_unread(&parser->lexer);
    section->name = linker_script_raw_name(&parser->lexer, ":({=");
    if (section->name.length != 0)
    {
        result = true;
        if (linker_script_peek(&parser->lexer) != ':' && linker_script_peek(&parser->lexer) != '(')
        {
            section->address = linker_script_parse_expr(parser);
            result = section->address != NULL;
        }
        if (result && linker_script_accept(parser, '('))
        {
            result = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
            if (result)
            {
                const String8 type = parser->lexer.text;
                if (linker_script_name_is(type, "INFO"))
                {
                    section->info = true;
                }
                else if (linker_script_name_is(type, "NOLOAD"))
                {
                    section->noload = true;
                }
                else
                {
                    result = false;
                }
                (void)linker_script_take(&parser->lexer);
                result = result && linker_script_expect(parser, ')');
            }
            if (!result)
            {
                linker_script_fail(parser);
            }
        }
        result = result && linker_script_expect(parser, ':');
        while (result && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT && linker_script_peek_next(&parser->lexer) == '(' &&
               (linker_script_name_is(parser->lexer.text, "AT") || linker_script_name_is(parser->lexer.text, "ALIGN")))
        {
            const bool at = linker_script_name_is(parser->lexer.text, "AT");
            (void)linker_script_take(&parser->lexer);
            if (linker_script_expect(parser, '('))
            {
                LinkerScriptExpr* value = linker_script_parse_expr(parser);
                result = value != NULL && linker_script_expect(parser, ')');
                if (at)
                {
                    section->at = value;
                }
                else
                {
                    section->align = value;
                }
            }
            else
            {
                result = false;
            }
        }
        result = result && linker_script_expect(parser, '{');
        while (result && linker_script_peek(&parser->lexer) != '}')
        {
            if (!linker_script_accept(parser, ';'))
            {
                result = linker_script_parse_content(parser, section);
            }
        }
        result = result && linker_script_expect(parser, '}');
        while (result && linker_script_accept(parser, ':'))
        {
            result = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
            if (result)
            {
                String8 phdr = parser->lexer.text;
                (void)linker_script_take(&parser->lexer);
                result = linker_script_reserve(parser, (void**)&section->phdrs, &section->phdr_count, &section->phdr_capacity, sizeof(String8));
                if (result)
                {
                    section->phdrs[section->phdr_count++] = phdr;
                }
            }
            else
            {
                linker_script_fail(parser);
            }
        }
        if (result && linker_script_accept(parser, '='))
        {
            section->fill = linker_script_parse_expr(parser);
            result = section->fill != NULL;
        }
    }
    else
    {
        linker_script_fail(parser);
    }
    return result;
}

// The statements of a SECTIONS block whose '{' is consumed, appended to `item`, up to and including '}'.
static bool linker_script_parse_sections(LinkerScriptParser* parser, LinkerScriptItem* item)
{
    bool result = !parser->failed;
    while (result && linker_script_peek(&parser->lexer) != '}')
    {
        // A section command's fill may trail a comma (the vDSO's .text does): it separates statements.
        while (linker_script_peek(&parser->lexer) == ',')
        {
            (void)linker_script_take(&parser->lexer);
        }
        if (linker_script_peek(&parser->lexer) == '}')
        {
            break;
        }
        LinkerScriptStmt stmt = { 0 };
        const LinkerScriptLexer saved = parser->lexer;
        if (linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT && linker_script_at_provide(parser))
        {
            stmt.kind = BUSTER_LINKER_SCRIPT_STMT_PROVIDE;
            result = linker_script_parse_provide(parser, &stmt.name, &stmt.hidden, &stmt.conditional, &stmt.expr);
        }
        else if (linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT && linker_script_name_is(parser->lexer.text, "ASSERT") &&
                 linker_script_peek_next(&parser->lexer) == '(')
        {
            stmt.kind = BUSTER_LINKER_SCRIPT_STMT_ASSERT;
            result = linker_script_parse_assert(parser, &stmt.expr, &stmt.text);
        }
        else
        {
            (void)linker_script_peek(&parser->lexer);
            linker_script_unread(&parser->lexer);
            const String8 name = linker_script_raw_name(&parser->lexer, ":({=");
            const uint32_t next = name.length != 0 ? linker_script_peek(&parser->lexer) : BUSTER_LINKER_SCRIPT_TOKEN_EOF;
            parser->lexer = saved;
            if (name.length == 0)
            {
                linker_script_fail(parser);
                result = false;
            }
            else if (next == '=' || next == BUSTER_LINKER_SCRIPT_TOKEN_PLUS_ASSIGN || next == BUSTER_LINKER_SCRIPT_TOKEN_MINUS_ASSIGN)
            {
                stmt.kind = BUSTER_LINKER_SCRIPT_STMT_ASSIGN;
                (void)linker_script_peek(&parser->lexer);
                result = linker_script_parse_assign(parser, &stmt.name, &stmt.plus, &stmt.expr);
            }
            else
            {
                stmt.kind = BUSTER_LINKER_SCRIPT_STMT_SECTION;
                result = linker_script_parse_section_cmd(parser, &stmt.section);
            }
        }
        result = result && linker_script_append_stmt(parser, item, &stmt);
    }
    return result && linker_script_expect(parser, '}');
}

// PHDRS { name TYPE [FLAGS(n)] [FILEHDR] [PHDRS] ; ... } with PHDRS not yet taken.
static bool linker_script_parse_phdrs(LinkerScriptParser* parser)
{
    bool result = false;
    (void)linker_script_take(&parser->lexer);
    if (linker_script_expect(parser, '{'))
    {
        result = true;
        while (result && linker_script_peek(&parser->lexer) != '}')
        {
            LinkerScriptPhdr phdr = { 0 };
            result = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
            if (result)
            {
                phdr.name = parser->lexer.text;
                (void)linker_script_take(&parser->lexer);
                result = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT ||
                         linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_NUMBER;
            }
            if (result && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_NUMBER)
            {
                // GNU ld takes a segment type as a number as well as a PT_ name (the vDSO's 0x6474e550).
                phdr.type = (uint32_t)parser->lexer.number;
                (void)linker_script_take(&parser->lexer);
            }
            else if (result)
            {
                const String8 type = parser->lexer.text;
                phdr.type = linker_script_name_is(type, "PT_LOAD")       ? 1
                            : linker_script_name_is(type, "PT_DYNAMIC")  ? 2
                            : linker_script_name_is(type, "PT_INTERP")   ? 3
                            : linker_script_name_is(type, "PT_NOTE")     ? 4
                            : linker_script_name_is(type, "PT_SHLIB")    ? 5
                            : linker_script_name_is(type, "PT_PHDR")     ? 6
                            : linker_script_name_is(type, "PT_TLS")      ? 7
                            : linker_script_name_is(type, "PT_GNU_EH_FRAME") ? 0x6474e550u
                            : linker_script_name_is(type, "PT_GNU_STACK")  ? 0x6474e551u
                            : linker_script_name_is(type, "PT_GNU_RELRO")  ? 0x6474e552u
                            : linker_script_name_is(type, "PT_GNU_PROPERTY") ? 0x6474e553u
                                                                             : 0;
                result = phdr.type != 0;
                (void)linker_script_take(&parser->lexer);
                if (!result)
                {
                    linker_script_fail(parser);
                }
            }
            while (result && linker_script_peek(&parser->lexer) != ';')
            {
                if (linker_script_peek(&parser->lexer) != BUSTER_LINKER_SCRIPT_TOKEN_IDENT)
                {
                    linker_script_fail(parser);
                    result = false;
                }
                else if (linker_script_name_is(parser->lexer.text, "FLAGS"))
                {
                    (void)linker_script_take(&parser->lexer);
                    result = linker_script_expect(parser, '(') && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_NUMBER;
                    if (result)
                    {
                        phdr.flags = (uint32_t)parser->lexer.number;
                        phdr.has_flags = true;
                        (void)linker_script_take(&parser->lexer);
                        result = linker_script_expect(parser, ')');
                    }
                }
                else if (linker_script_name_is(parser->lexer.text, "FILEHDR"))
                {
                    phdr.filehdr = true;
                    (void)linker_script_take(&parser->lexer);
                }
                else if (linker_script_name_is(parser->lexer.text, "PHDRS"))
                {
                    phdr.phdrs = true;
                    (void)linker_script_take(&parser->lexer);
                }
                else
                {
                    linker_script_fail(parser);
                    result = false;
                }
            }
            result = result && linker_script_expect(parser, ';');
            if (result)
            {
                result = linker_script_reserve(parser, (void**)&parser->script->phdrs, &parser->script->phdr_count, &parser->script->phdr_capacity,
                                               sizeof(LinkerScriptPhdr));
                if (result)
                {
                    parser->script->phdrs[parser->script->phdr_count++] = phdr;
                }
            }
        }
        result = result && linker_script_expect(parser, '}');
    }
    return result;
}

// One pattern appended to a version node's list.
static bool linker_script_version_pattern(LinkerScriptParser* parser, String8** patterns, uint32_t* count, uint32_t* capacity, String8 pattern)
{
    bool result = linker_script_reserve(parser, (void**)patterns, count, capacity, sizeof(String8));
    if (result)
    {
        (*patterns)[(*count)++] = pattern;
    }
    return result;
}

// VERSION { [name] { global: pattern; local: pattern; ... } [parent] ; ... }: a -T script's version
// definitions, held as a --version-script file's nodes are. An `extern "C"` block is not read.
static bool linker_script_parse_version(LinkerScriptParser* parser)
{
    bool result = false;
    (void)linker_script_take(&parser->lexer);
    if (linker_script_expect(parser, '{'))
    {
        result = true;
        while (result && linker_script_peek(&parser->lexer) != '}')
        {
            LinkerScriptVersionNode node = { 0 };
            const uint32_t kind = linker_script_peek(&parser->lexer);
            if (kind == BUSTER_LINKER_SCRIPT_TOKEN_IDENT || kind == BUSTER_LINKER_SCRIPT_TOKEN_STRING)
            {
                node.name = parser->lexer.text;
                (void)linker_script_take(&parser->lexer);
            }
            result = linker_script_expect(parser, '{');
            String8** patterns = 0;
            uint32_t* counts = 0;
            uint32_t* capacities = 0;
            while (result && linker_script_peek(&parser->lexer) != '}')
            {
                if (linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT &&
                    (linker_script_name_is(parser->lexer.text, "global") || linker_script_name_is(parser->lexer.text, "local")) &&
                    linker_script_peek_next(&parser->lexer) == ':')
                {
                    const bool globals = linker_script_name_is(parser->lexer.text, "global");
                    (void)linker_script_take(&parser->lexer);
                    result = linker_script_expect(parser, ':');
                    patterns = globals ? &node.globals : &node.locals;
                    counts = globals ? &node.global_count : &node.local_count;
                    capacities = globals ? &node.global_capacity : &node.local_capacity;
                }
                else if (patterns != 0)
                {
                    linker_script_unread(&parser->lexer);
                    String8 pattern = linker_script_raw_name(&parser->lexer, ";}");
                    if (pattern.length >= 2 && pattern.pointer[0] == '"' && pattern.pointer[pattern.length - 1] == '"')
                    {
                        pattern.pointer += 1;
                        pattern.length -= 2;
                    }
                    result = pattern.length != 0;
                    result = result && linker_script_version_pattern(parser, patterns, counts, capacities, pattern);
                    result = result && linker_script_expect(parser, ';');
                }
                else
                {
                    linker_script_fail(parser);
                    result = false;
                }
            }
            result = result && linker_script_expect(parser, '}');
            if (result)
            {
                const uint32_t parent_kind = linker_script_peek(&parser->lexer);
                if (parent_kind == BUSTER_LINKER_SCRIPT_TOKEN_IDENT || parent_kind == BUSTER_LINKER_SCRIPT_TOKEN_STRING)
                {
                    node.parent = parser->lexer.text;
                    (void)linker_script_take(&parser->lexer);
                }
                result = linker_script_expect(parser, ';');
            }
            if (result)
            {
                result = linker_script_reserve(parser, (void**)&parser->script->version_nodes, &parser->script->version_count,
                                               &parser->script->version_capacity, sizeof(LinkerScriptVersionNode));
                if (result)
                {
                    parser->script->version_nodes[parser->script->version_count++] = node;
                }
            }
        }
        result = result && linker_script_expect(parser, '}');
    }
    return result;
}

// The script's top-level statements: OUTPUT_FORMAT/ARCH, ENTRY, PHDRS, SECTIONS, assignments, PROVIDEs, ASSERTs.
static bool linker_script_parse_top(LinkerScriptParser* parser)
{
    bool result = !parser->failed;
    while (result && linker_script_peek(&parser->lexer) != BUSTER_LINKER_SCRIPT_TOKEN_EOF)
    {
        LinkerScriptItem item = { 0 };
        bool append = true;
        if (linker_script_peek(&parser->lexer) != BUSTER_LINKER_SCRIPT_TOKEN_IDENT)
        {
            linker_script_fail(parser);
            result = false;
        }
        else if (linker_script_name_is(parser->lexer.text, "OUTPUT_FORMAT"))
        {
            (void)linker_script_take(&parser->lexer);
            result = linker_script_expect(parser, '(') && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_STRING;
            if (result && linker_script_name_is(parser->lexer.text, "elf32-i386"))
            {
                parser->script->elf32 = true;
            }
            else if (result && !linker_script_name_is(parser->lexer.text, "elf64-x86-64"))
            {
                linker_script_fail(parser);
                result = false;
            }
            if (result)
            {
                (void)linker_script_take(&parser->lexer);
                result = linker_script_expect(parser, ')');
            }
            append = false;
        }
        else if (linker_script_name_is(parser->lexer.text, "OUTPUT_ARCH"))
        {
            (void)linker_script_take(&parser->lexer);
            result = linker_script_expect(parser, '(');
            while (result && linker_script_peek(&parser->lexer) != ')')
            {
                if (linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_EOF)
                {
                    linker_script_fail(parser);
                    result = false;
                }
                else
                {
                    (void)linker_script_take(&parser->lexer);
                }
            }
            result = result && linker_script_expect(parser, ')');
            append = false;
        }
        else if (linker_script_name_is(parser->lexer.text, "ENTRY"))
        {
            (void)linker_script_take(&parser->lexer);
            result = linker_script_expect(parser, '(') && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT;
            if (result)
            {
                parser->script->entry = parser->lexer.text;
                (void)linker_script_take(&parser->lexer);
                result = linker_script_expect(parser, ')');
            }
            append = false;
        }
        else if (linker_script_name_is(parser->lexer.text, "PHDRS"))
        {
            result = linker_script_parse_phdrs(parser);
            append = false;
        }
        else if (linker_script_name_is(parser->lexer.text, "VERSION"))
        {
            result = linker_script_parse_version(parser);
            append = false;
        }
        else if (linker_script_name_is(parser->lexer.text, "SECTIONS"))
        {
            (void)linker_script_take(&parser->lexer);
            item.kind = BUSTER_LINKER_SCRIPT_ITEM_SECTIONS;
            result = linker_script_expect(parser, '{') && linker_script_parse_sections(parser, &item);
            if (result && linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT &&
                linker_script_name_is(parser->lexer.text, "INSERT"))
            {
                (void)linker_script_take(&parser->lexer);
                result = linker_script_peek(&parser->lexer) == BUSTER_LINKER_SCRIPT_TOKEN_IDENT &&
                         (linker_script_name_is(parser->lexer.text, "AFTER") || linker_script_name_is(parser->lexer.text, "BEFORE"));
                if (result)
                {
                    item.after = linker_script_name_is(parser->lexer.text, "AFTER");
                    (void)linker_script_take(&parser->lexer);
                    item.name = linker_script_raw_name(&parser->lexer, ";");
                    result = item.name.length != 0 && linker_script_expect(parser, ';');
                    item.kind = BUSTER_LINKER_SCRIPT_ITEM_INSERTED;
                }
            }
        }
        else if (linker_script_name_is(parser->lexer.text, "ASSERT") && linker_script_peek_next(&parser->lexer) == '(')
        {
            item.kind = BUSTER_LINKER_SCRIPT_ITEM_ASSERT;
            result = linker_script_parse_assert(parser, &item.expr, &item.text);
        }
        else if (linker_script_at_provide(parser))
        {
            item.kind = BUSTER_LINKER_SCRIPT_ITEM_PROVIDE;
            result = linker_script_parse_provide(parser, &item.name, &item.hidden, &item.conditional, &item.expr);
        }
        else if (linker_script_peek_next(&parser->lexer) == '(')
        {
            linker_script_fail(parser);
            result = false;
        }
        else
        {
            item.kind = BUSTER_LINKER_SCRIPT_ITEM_ASSIGN;
            result = linker_script_parse_assign(parser, &item.name, &item.plus, &item.expr);
        }
        if (result)
        {
            // GNU ld tolerates a stray ';' after a top-level statement (ENTRY(...); in the vDSO scripts).
            (void)linker_script_accept(parser, ';');
        }
        result = result && (!append || linker_script_append_item(parser, &item));
    }
    return result;
}

// Parses `content` (a linker script's bytes, kept in `arena`) into a tree there: null with `*error_offset` at
// the first offense on failure.
static BUSTER_MAYBE_UNUSED LinkerScript* linker_script_parse(String8 content, Arena* arena, uint64_t* error_offset)
{
    LinkerScript* result = arena_push(arena, sizeof(LinkerScript), 8);
    if (result != NULL)
    {
        memset(result, 0, sizeof(LinkerScript));
        LinkerScriptParser parser = {
            .lexer = { .content = content },
            .arena = arena,
            .script = result,
        };
        bool ok = linker_script_parse_top(&parser);
        ok = ok && linker_script_peek(&parser.lexer) == BUSTER_LINKER_SCRIPT_TOKEN_EOF;
        if (!ok)
        {
            linker_script_fail(&parser);
            *error_offset = parser.error_offset;
            result = NULL;
        }
    }
    else
    {
        *error_offset = 0;
    }
    return result;
}

static bool linker_script_glob(String8 pattern, String8 text);

// Whether an input description in `script` names files other than `*`'s.
static BUSTER_MAYBE_UNUSED bool linker_script_names_files(const LinkerScript* script)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < script->item_count; i += 1)
    {
        for (uint32_t s = 0; !result && s < script->items[i].stmt_count; s += 1)
        {
            const LinkerScriptSection* section = &script->items[i].stmts[s].section;
            for (uint32_t c = 0; !result && script->items[i].stmts[s].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && c < section->content_count; c += 1)
            {
                result = section->contents[c].file.length != 0;
            }
        }
    }
    return result;
}

// Whether any input description pattern in `script` matches the section `name` (a /DISCARD/'s included).
static BUSTER_MAYBE_UNUSED bool linker_script_matches_name(const LinkerScript* script, String8 name)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        if (item->kind != BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
        {
            continue;
        }
        for (uint32_t s = 0; !result && s < item->stmt_count; s += 1)
        {
            const LinkerScriptSection* section = &item->stmts[s].section;
            if (item->stmts[s].kind != BUSTER_LINKER_SCRIPT_STMT_SECTION)
            {
                continue;
            }
            for (uint32_t c = 0; !result && c < section->content_count; c += 1)
            {
                const LinkerScriptContent* content = &section->contents[c];
                if (content->kind != BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
                {
                    continue;
                }
                for (uint32_t p = 0; !result && p < content->pattern_count; p += 1)
                {
                    result = linker_script_glob(content->patterns[p].text, name);
                }
            }
        }
    }
    return result;
}

// Whether any plain assignment in `script` defines `name`.
static BUSTER_MAYBE_UNUSED bool linker_script_defines(const LinkerScript* script, String8 name)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < script->defined_count; i += 1)
    {
        const String8 defined = script->defined[i];
        result = defined.length == name.length && (name.length == 0 || memcmp(defined.pointer, name.pointer, name.length) == 0);
    }
    return result;
}

// Whether any PROVIDE in `script` offers `name`.
static BUSTER_MAYBE_UNUSED bool linker_script_provides(const LinkerScript* script, String8 name)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < script->provided_count; i += 1)
    {
        const String8 provided = script->provided[i];
        result = provided.length == name.length && (name.length == 0 || memcmp(provided.pointer, name.pointer, name.length) == 0);
    }
    return result;
}

// One character class at `pattern[*at]` ('['): whether `c` matches, having advanced `at` past the closing ']'
// when the class is well formed (an unclosed '[' matches only '[' itself, the rest left for the caller).
static bool linker_script_class_match(const char* pattern, uint64_t length, uint64_t* at, char c)
{
    bool result = false;
    uint64_t i = *at + 1;
    const bool negate = i < length && (pattern[i] == '!' || pattern[i] == '^');
    i += negate ? 1 : 0;
    uint64_t probe = i;
    bool closed = false;
    while (probe < length && !closed)
    {
        closed = pattern[probe] == ']' && probe > i;
        probe += 1;
    }
    if (closed)
    {
        bool member = false;
        uint64_t j = i;
        while (j < probe - 1)
        {
            const char lo = pattern[j];
            if (j + 2 < probe - 1 && pattern[j + 1] == '-' && (uint8_t)lo <= (uint8_t)pattern[j + 2])
            {
                member = member || ((uint8_t)c >= (uint8_t)lo && (uint8_t)c <= (uint8_t)pattern[j + 2]);
                j += 3;
            }
            else
            {
                member = member || c == lo;
                j += 1;
            }
        }
        result = negate ? !member : member;
        *at = probe;
    }
    else
    {
        result = c == '[';
        *at += 1;
    }
    return result;
}

// Whether the whole of `text` matches the section pattern `pattern` (`*`, `?` and `[...]` globs, as GNU ld's).
static BUSTER_MAYBE_UNUSED bool linker_script_glob(String8 pattern, String8 text)
{
    bool result = false;
    uint64_t p = 0;
    uint64_t s = 0;
    uint64_t star_p = 0;
    uint64_t star_s = 0;
    bool starred = false;
    bool mismatched = false;
    while (!mismatched && s < text.length)
    {
        bool matched = false;
        uint64_t next_p = p;
        if (p < pattern.length)
        {
            const char pc = pattern.pointer[p];
            if (pc == '*')
            {
                while (p < pattern.length && pattern.pointer[p] == '*')
                {
                    p += 1;
                }
                starred = true;
                star_p = p;
                star_s = s;
                continue;
            }
            if (pc == '?')
            {
                matched = true;
                next_p = p + 1;
            }
            else if (pc == '[')
            {
                uint64_t probe = p;
                matched = linker_script_class_match(pattern.pointer, pattern.length, &probe, text.pointer[s]);
                next_p = probe;
            }
            else
            {
                matched = pc == text.pointer[s];
                next_p = p + 1;
            }
        }
        if (matched)
        {
            p = next_p;
            s += 1;
        }
        else if (starred)
        {
            p = star_p;
            s = star_s + 1;
            star_s = s;
        }
        else
        {
            mismatched = true;
        }
    }
    while (p < pattern.length && pattern.pointer[p] == '*')
    {
        p += 1;
    }
    result = !mismatched && p >= pattern.length;
    return result;
}

// A binary operator on two values: false for a division by zero.
static BUSTER_MAYBE_UNUSED bool linker_script_apply(uint32_t op, uint64_t left, uint64_t right, uint64_t* out)
{
    bool result = true;
    *out = 0;
    if (op == '+')
    {
        *out = left + right;
    }
    else if (op == '-')
    {
        *out = left - right;
    }
    else if (op == '*')
    {
        *out = left * right;
    }
    else if (op == '/' || op == '%')
    {
        if (right == 0)
        {
            result = false;
        }
        else
        {
            *out = op == '/' ? left / right : left % right;
        }
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_SHL)
    {
        // Modulo 64, as GNU ld on x86-64 and lld take a count.
        *out = left << (right & 63);
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_SHR)
    {
        *out = left >> (right & 63);
    }
    else if (op == '&')
    {
        *out = left & right;
    }
    else if (op == '|')
    {
        *out = left | right;
    }
    else if (op == '^')
    {
        *out = left ^ right;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_EQ)
    {
        *out = left == right;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_NE)
    {
        *out = left != right;
    }
    else if (op == '<')
    {
        *out = left < right;
    }
    else if (op == '>')
    {
        *out = left > right;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_LE)
    {
        *out = left <= right;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_GE)
    {
        *out = left >= right;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_LAND)
    {
        *out = left != 0 && right != 0;
    }
    else if (op == BUSTER_LINKER_SCRIPT_TOKEN_LOR)
    {
        *out = left != 0 || right != 0;
    }
    return result;
}
