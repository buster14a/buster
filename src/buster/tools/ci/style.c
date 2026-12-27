// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The coding style's layout rules (docs/coding-style.md, "Language, formatting, and naming" and "Explicit control
// flow"), checked mechanically (#5338, part of #5337). It needs no compiler build:
// `clang -O2 -o build/style src/buster/tools/ci/style.c`.
//
//   style list                 print `rule path count` for every file that breaks a rule: the allowlist's format
//   style show                 print every break as `path:line: rule: what`
//   style lines PATH           print clang-format's `--lines=N:N` for PATH's lines that break braces, brace-line or
//                              statements: `clang-format --style=file:src/buster/tools/ci/style.clang-format $(... |
//                              style lines PATH) -i PATH` lays those lines out, and no others
//   style check ALLOWED        fail on a break the allowlist doesn't cover, and on an entry nothing needs
//   style self-test            run each rule on samples that keep it and samples that break it
//
// list, show, lines and check read every tracked path from standard input, NUL-separated (`git ls-files -z`); a
// terminal or empty input is refused with the command to pipe, e.g.
// `git ls-files -z | style check src/buster/tools/ci/style-allowed.txt`. C sources
// and headers under src/ (style_scan_file has the exceptions) are lexed once each (comments, literals and preprocessor directives skipped;
// each #elif/#else arm starts from its #if's state and #endif resumes from the first arm's end, as single_return.c
// does) and checked against:
//
//   braces       the body of `if`, `else`, `for`, `while`, `switch` or `do` is a `{ }` block (`else if` is fine)
//   brace-line   the opening brace of a function, a control statement, a block, or a struct, union or enum body is
//                the first thing on its line, and `else` doesn't share a line with the brace before it
//   statements   nothing follows a statement's `;` on its line, except the `break;` that ends a one-line `case` arm
//                (a `for` header's semicolons are inside its parentheses)
//   fields       a struct or union member declares one field, and an enumerator has its own line
//   tabs         no tab characters
//   goto         no `goto`
//   macros       a `#define`'s name starts with `BUSTER_`, or with `_` (a feature-test macro's), or is the name its
//                own `#ifndef` tests (a fallback for a system name the headers may lack), or is lower-case (it
//                renames an identifier: `#define main tool_main`)
//
// and the comments of those files, and the whole of every Markdown file, against:
//
//   paths        a repository path it names (src/..., tools/..., docs/..., cmake/..., tests/..., ...) with a file
//                extension is tracked
//
// The allowlist holds `rule path count` lines (`#` starts a comment): the file may break the rule that many times.
// A file breaks a rule more often than its entry allows, or without one: check fails and says where. An entry whose
// file no longer breaks its rule, or isn't an input: check fails too, so the list only shrinks. An entry higher than
// its file needs is reported, not failed, so that changes to different parts of one file don't collide on its line.
// Exit status: 0, 1 when check or self-test fails, 2 on unreadable input, unbalanced braces or a wrong command.
//
// Layout: the results (Style, style_break); the tracked paths (style_track, style_tracked); the paths rule
// (style_scan_paths); the lexer (style_next_token); the layout rules (StyleState, style_token, style_scan_source);
// reading the inputs (style_scan_inputs); the allowlist (style_check); the samples (style_self_test); main.
// It is CI tooling outside the compile path and has no vector path: it reads the repository's sources once a run.

#define _GNU_SOURCE
#include "source_scan.h"

#define BUSTER_STYLE_MAX_DEPTH 256
#define BUSTER_STYLE_MAX_CONDITIONALS 64

typedef enum StyleRule
{
    STYLE_RULE_BRACES,
    STYLE_RULE_BRACE_LINE,
    STYLE_RULE_STATEMENTS,
    STYLE_RULE_FIELDS,
    STYLE_RULE_TABS,
    STYLE_RULE_GOTO,
    STYLE_RULE_MACROS,
    STYLE_RULE_PATHS,
    STYLE_RULE_COUNT,
} StyleRule;

static const char* const style_rule_names[STYLE_RULE_COUNT] = {
    [STYLE_RULE_BRACES] = "braces",
    [STYLE_RULE_BRACE_LINE] = "brace-line",
    [STYLE_RULE_STATEMENTS] = "statements",
    [STYLE_RULE_FIELDS] = "fields",
    [STYLE_RULE_TABS] = "tabs",
    [STYLE_RULE_GOTO] = "goto",
    [STYLE_RULE_MACROS] = "macros",
    [STYLE_RULE_PATHS] = "paths",
};

typedef struct StyleFile StyleFile;
struct StyleFile
{
    size_t path;
    uint32_t counts[STYLE_RULE_COUNT];
};

typedef struct StyleBreak StyleBreak;
struct StyleBreak
{
    size_t file;
    size_t what;
    uint32_t line;
    StyleRule rule;
};

// Every scanned file and break; `text` holds their strings and the tracked paths, which `tracked` indexes by hash
// (offset + 1, open addressing).
typedef struct Style Style;
struct Style
{
    Text text;
    StyleFile* files;
    size_t file_count;
    size_t file_capacity;
    StyleBreak* breaks;
    size_t break_count;
    size_t break_capacity;
    size_t* tracked;
    size_t tracked_count;
    size_t tracked_capacity;
};

static size_t style_add_file(Style* style, const char* path)
{
    style->files = source_grow(style->files, &style->file_capacity, style->file_count + 1, sizeof(StyleFile));
    size_t file = style->file_count;
    style->files[file] = (StyleFile) { .path = text_append(&style->text, path, strlen(path)) };
    style->file_count += 1;
    return file;
}

// Records one break: `what` is the message, and `detail`, when it has bytes, the name or path the message is about.
static void style_break(Style* style, size_t file, StyleRule rule, uint32_t line, const char* what, const char* detail, size_t detail_length)
{
    size_t offset = text_append(&style->text, what, strlen(what));
    if (detail_length)
    {
        // The detail follows the message in place of its NUL, after a colon and a space.
        style->text.length -= 1;
        text_append(&style->text, ": ", 2);
        style->text.length -= 1;
        text_append(&style->text, detail, detail_length);
    }
    style->breaks = source_grow(style->breaks, &style->break_capacity, style->break_count + 1, sizeof(StyleBreak));
    style->breaks[style->break_count] = (StyleBreak) { .file = file, .what = offset, .line = line, .rule = rule };
    style->break_count += 1;
    style->files[file].counts[rule] += 1;
}

static uint64_t style_hash(const char* bytes, size_t length)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < length; i += 1)
    {
        hash = (hash ^ (uint8_t)bytes[i]) * UINT64_C(0x100000001b3);
    }
    return hash;
}

// The slot that holds these bytes, or the empty one where they would go.
static size_t style_tracked_slot(const Style* style, const char* bytes, size_t length)
{
    size_t mask = style->tracked_capacity - 1;
    size_t slot = (size_t)style_hash(bytes, length) & mask;
    bool found = false;
    while (!found && style->tracked[slot])
    {
        const char* held = style->text.bytes + style->tracked[slot] - 1;
        found = strlen(held) == length && memcmp(held, bytes, length) == 0;
        slot = found ? slot : (slot + 1) & mask;
    }
    return slot;
}

static bool style_tracked(const Style* style, const char* bytes, size_t length)
{
    return style->tracked_capacity && style->tracked[style_tracked_slot(style, bytes, length)] != 0;
}

static void style_track_one(Style* style, const char* bytes, size_t length)
{
    if ((style->tracked_count + 1) * 2 > style->tracked_capacity)
    {
        size_t old_capacity = style->tracked_capacity;
        size_t* old = style->tracked;
        style->tracked_capacity = old_capacity ? old_capacity * 2 : 4096;
        style->tracked = calloc(style->tracked_capacity, sizeof(size_t));
        if (!style->tracked)
        {
            fprintf(stderr, "out of memory\n");
            exit(2);
        }
        for (size_t i = 0; i < old_capacity; i += 1)
        {
            if (old[i])
            {
                const char* held = style->text.bytes + old[i] - 1;
                style->tracked[style_tracked_slot(style, held, strlen(held))] = old[i];
            }
        }
        free(old);
    }
    if (!style_tracked(style, bytes, length))
    {
        size_t offset = text_append(&style->text, bytes, length);
        style->tracked[style_tracked_slot(style, style->text.bytes + offset, length)] = offset + 1;
        style->tracked_count += 1;
    }
}

// Tracks a path and each directory above it.
static void style_track(Style* style, const char* path)
{
    size_t length = strlen(path);
    style_track_one(style, path, length);
    for (size_t i = 1; i < length; i += 1)
    {
        if (path[i] == '/')
        {
            style_track_one(style, path, i);
        }
    }
}

static bool style_is_path_part(char c)
{
    return is_identifier_part(c) || c == '.' || c == '/' || c == '-' || c == '+';
}

// The length of the directory that starts the bytes, or 0: one of the root's, or one below src/buster/ or src/, which a text may
// leave out (style_is_there).
static size_t style_root_length(const char* bytes, size_t length)
{
    static const char* const roots[] = {
        "src/",
        "docs/",
        "cmake/",
        "web/",
        ".github/",
        ".githooks/",
        ".claude/",
        ".agents/",
        "app/",
        "compiler/",
        "linker/",
        "tools/",
        "tests/",
        "samples/",
    };
    size_t result = 0;
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i += 1)
    {
        size_t root = strlen(roots[i]);
        if (!result && root <= length && memcmp(bytes, roots[i], root) == 0)
        {
            result = root;
        }
    }
    return result;
}

// Whether a path that isn't tracked names a file that should be: it has a file extension, no `..`, no component in
// capitals (a placeholder such as NAME.c or ARCH-O3.costs), and isn't under docs/measurements, which is
// buster-performance's.
static bool style_path_is_missing(const char* path, size_t length)
{
    static const char measurements[] = "docs/measurements";
    bool candidate = !(length >= sizeof(measurements) - 1 && memcmp(path, measurements, sizeof(measurements) - 1) == 0);
    size_t component = 0;
    bool extension = false;
    for (size_t i = 0; i <= length; i += 1)
    {
        if (i == length || path[i] == '/')
        {
            size_t stem = component;
            bool capitals = false;
            bool placeholder = true;
            while (stem < i && path[stem] != '.')
            {
                char c = path[stem];
                capitals = capitals || (c >= 'A' && c <= 'Z');
                placeholder = placeholder && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-');
                stem += 1;
            }
            candidate = candidate && !(capitals && placeholder) && !(i - component == 2 && path[component] == '.' && path[component + 1] == '.');
            // The last component's extension: a dot past its first byte, with a letter or digit after it.
            extension = i == length && stem > component && stem + 1 < i && is_identifier_part(path[stem + 1]);
            component = i + 1;
        }
    }
    return candidate && extension;
}

// Whether a path is tracked as it stands, or below src/buster/ or src/.
static bool style_is_there(const Style* style, const char* path, size_t length)
{
    static const char* const above[] = { "", "src/buster/", "src/" };
    bool there = false;
    for (size_t i = 0; !there && i < sizeof(above) / sizeof(above[0]); i += 1)
    {
        char full[1024];
        const int written = snprintf(full, sizeof(full), "%s%.*s", above[i], (int)length, path);
        there = written > 0 && (size_t)written < sizeof(full) && style_tracked(style, full, (size_t)written);
    }
    return there;
}

// Reports the repository paths these bytes name that aren't tracked. A path starts at one of the root directories,
// not inside a longer path or word, runs over path characters, and loses the sentence's punctuation at its end; one
// that runs into `*`, `{`, `<`, `$`, `[` or `%` is a pattern, not a path.
static void style_scan_paths(Style* style, size_t file, const char* bytes, size_t length, uint32_t first_line)
{
    uint32_t line = first_line;
    size_t i = 0;
    while (i < length)
    {
        size_t next = i + 1;
        bool boundary = i == 0 || !(style_is_path_part(bytes[i - 1]) || bytes[i - 1] == '$' || bytes[i - 1] == '}' || bytes[i - 1] == '~');
        size_t root = boundary ? style_root_length(bytes + i, length - i) : 0;
        if (root)
        {
            size_t end = i + root;
            while (end < length && style_is_path_part(bytes[end]))
            {
                end += 1;
            }
            bool pattern = end < length && (bytes[end] == '*' || bytes[end] == '{' || bytes[end] == '<' || bytes[end] == '$' || bytes[end] == '[' || bytes[end] == '%');
            size_t trimmed = end;
            while (trimmed > i + root && (bytes[trimmed - 1] == '.' || bytes[trimmed - 1] == '/' || bytes[trimmed - 1] == '-'))
            {
                trimmed -= 1;
            }
            if (!pattern && !style_is_there(style, bytes + i, trimmed - i) && style_path_is_missing(bytes + i, trimmed - i))
            {
                style_break(style, file, STYLE_RULE_PATHS, line, "names a path that isn't in the repository", bytes + i, trimmed - i);
            }
            next = end;
        }
        for (size_t k = i; k < next; k += 1)
        {
            line += bytes[k] == '\n';
        }
        i = next;
    }
}

typedef enum TokenKind
{
    TOKEN_END,
    TOKEN_IDENTIFIER,
    TOKEN_NUMBER,
    TOKEN_LITERAL,
    TOKEN_PUNCTUATION,
    TOKEN_DIRECTIVE,
} TokenKind;

typedef struct Token Token;
struct Token
{
    const char* bytes;
    size_t length;
    size_t directive_name;
    uint32_t line;
    TokenKind kind;
    DirectiveKind directive;
    bool first_on_line;
};

typedef struct Cursor Cursor;
struct Cursor
{
    size_t at;
    uint32_t line;
    bool line_has_token;
};

// The next token at or after the cursor, TOKEN_END's when there is none. Comments go to the paths rule on the way;
// a directive is one token, which doesn't count as a token of its line.
static Token style_next_token(Style* style, size_t file, const char* bytes, size_t length, Cursor* cursor)
{
    Token token = { .kind = TOKEN_END };
    size_t i = cursor->at;
    uint32_t line = cursor->line;
    bool has_token = cursor->line_has_token;
    while (token.kind == TOKEN_END && i < length)
    {
        char c = bytes[i];
        size_t start = i;
        uint32_t start_line = line;
        TokenKind kind = TOKEN_END;
        if (c == '\n')
        {
            line += 1;
            has_token = false;
            i += 1;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            i += 1;
        }
        else if (c == '\\' && i + 1 < length && bytes[i + 1] == '\n')
        {
            line += 1;
            i += 2;
        }
        else if (c == '/' && i + 1 < length && bytes[i + 1] == '/')
        {
            while (i < length && bytes[i] != '\n')
            {
                i += 1;
            }
            style_scan_paths(style, file, bytes + start, i - start, start_line);
        }
        else if (c == '/' && i + 1 < length && bytes[i + 1] == '*')
        {
            i = skip_block_comment(bytes, length, i + 2, &line);
            style_scan_paths(style, file, bytes + start, i - start, start_line);
        }
        else if (c == '#' && !has_token)
        {
            token.directive = directive_kind(bytes, length, i, &token.directive_name);
            i = skip_directive(bytes, length, i, &line);
            kind = TOKEN_DIRECTIVE;
        }
        else if (c == '"' || c == '\'')
        {
            i = skip_literal(bytes, length, i + 1, c, &line);
            kind = TOKEN_LITERAL;
        }
        else if (is_identifier_start(c))
        {
            while (i < length && is_identifier_part(bytes[i]))
            {
                i += 1;
            }
            kind = TOKEN_IDENTIFIER;
        }
        else if (c >= '0' && c <= '9')
        {
            // A preprocessing number, its exponent signs included.
            i += 1;
            while (i < length && (is_identifier_part(bytes[i]) || bytes[i] == '.' || ((bytes[i] == '+' || bytes[i] == '-') && (bytes[i - 1] | 0x20) == 'e')))
            {
                i += 1;
            }
            kind = TOKEN_NUMBER;
        }
        else
        {
            i += 1;
            kind = TOKEN_PUNCTUATION;
        }
        if (kind != TOKEN_END)
        {
            token.kind = kind;
            token.bytes = bytes + start;
            token.length = i - start;
            token.line = start_line;
            token.first_on_line = !has_token;
            has_token = has_token || kind != TOKEN_DIRECTIVE;
        }
    }
    cursor->at = i;
    cursor->line = line;
    cursor->line_has_token = has_token;
    return token;
}

// What a pair of braces holds. The file itself is BLOCK_FILE, below every open brace.
typedef enum BlockKind
{
    BLOCK_FILE,
    BLOCK_STATEMENTS,
    BLOCK_DO,
    BLOCK_AGGREGATE,
    BLOCK_ENUM,
    BLOCK_INITIALIZER,
} BlockKind;

// An open brace: its kind, and the parenthesis depth around it, which its closing brace restores.
typedef struct Block Block;
struct Block
{
    uint32_t paren_depth;
    BlockKind kind;
};

typedef enum BodyKind
{
    BODY_NONE,
    BODY_CONTROL,
    BODY_ELSE,
    BODY_DO,
} BodyKind;

typedef enum HeaderState
{
    HEADER_NONE,
    HEADER_WANTED,
    HEADER_OPEN,
} HeaderState;

// The rules' state at one point of a file, saved at each conditional directive.
typedef struct StyleState StyleState;
struct StyleState
{
    Block blocks[BUSTER_STYLE_MAX_DEPTH];
    uint32_t depth;
    uint32_t paren_depth;
    // The control statement whose parenthesized header is awaited or open, and the parenthesis and brace depths its
    // `(` opened at: a compound literal inside the header has parentheses of its own.
    HeaderState header;
    uint32_t header_paren_depth;
    uint32_t header_block_depth;
    bool header_is_do_tail;
    // The body the next token must open with a brace, and the keyword and line that ask for it.
    BodyKind body;
    const char* body_keyword;
    size_t body_keyword_length;
    uint32_t body_line;
    // `struct`, `union` or `enum` seen (1), then its tag (2), at this parenthesis depth: a `{` opens its body.
    uint32_t aggregate;
    uint32_t aggregate_paren_depth;
    BlockKind aggregate_kind;
    // The previous token.
    char previous;
    uint32_t previous_line;
    bool after_do_block;
    // File scope: an `=` since the declaration began, so that its `{` opens an initializer, not a function.
    bool assigned;
    // The line a statement ended on, the line an enumerator's comma is on, and whether this member has a comma.
    uint32_t statement_end_line;
    // The line that a `case` or `default` label starts, whose arm may end in `break;` on that line.
    uint32_t case_line;
    uint32_t enumerator_comma_line;
    bool member_comma;
};

// One open #if: the state its arms start from, and the state its first arm ended in, which #endif resumes.
typedef struct StyleConditional StyleConditional;
struct StyleConditional
{
    StyleState at_if;
    StyleState first_end;
    bool past_first;
};

static BlockKind style_block_kind(const StyleState* s)
{
    return s->depth ? s->blocks[s->depth - 1].kind : BLOCK_FILE;
}

// Opens a brace of this kind; false when the braces nest deeper than the state holds.
static bool style_open_block(StyleState* s, BlockKind kind)
{
    bool fits = s->depth < BUSTER_STYLE_MAX_DEPTH;
    if (fits)
    {
        s->blocks[s->depth] = (Block) { .paren_depth = s->paren_depth, .kind = kind };
        s->depth += 1;
        s->paren_depth = 0;
    }
    s->aggregate = 0;
    return fits;
}

// The kind of block a `{` opens when no control statement asked for it, and whether it has to start its line.
static BlockKind style_classify_brace(const StyleState* s, bool* own_line)
{
    BlockKind parent = style_block_kind(s);
    BlockKind kind = BLOCK_INITIALIZER;
    bool needs_line = false;
    if (s->aggregate && s->paren_depth == s->aggregate_paren_depth)
    {
        kind = s->aggregate_kind;
        needs_line = true;
    }
    else if (parent == BLOCK_FILE)
    {
        // A function's body follows its parameter list or the attribute after it.
        if (s->previous == ')' && !s->assigned && s->paren_depth == 0)
        {
            kind = BLOCK_STATEMENTS;
            needs_line = true;
        }
    }
    else if (parent == BLOCK_STATEMENTS || parent == BLOCK_DO)
    {
        // A block of its own follows a statement, a brace or a label; after anything else the brace is a value's.
        if (s->paren_depth == 0 && (s->previous == ';' || s->previous == '{' || s->previous == '}' || s->previous == ':'))
        {
            kind = BLOCK_STATEMENTS;
            needs_line = true;
        }
    }
    *own_line = needs_line;
    return kind;
}

// Applies the layout rules to one token; false when braces or parentheses don't balance.
static bool style_token(Style* style, size_t file, StyleState* s, const Token* token)
{
    bool balanced = true;
    bool identifier = token->kind == TOKEN_IDENTIFIER;
    char c = token->kind == TOKEN_PUNCTUATION ? token->bytes[0] : 0;
    bool closes_do = false;
    bool brace_opened = false;

    if (token->first_on_line)
    {
        s->case_line = identifier && (slice_is(token->bytes, token->length, "case") || slice_is(token->bytes, token->length, "default")) ? token->line : 0;
    }
    bool arm_break = identifier && s->case_line == token->line && slice_is(token->bytes, token->length, "break");
    if (s->statement_end_line == token->line && !arm_break)
    {
        style_break(style, file, STYLE_RULE_STATEMENTS, token->line, "follows a statement on its line; start a new line", 0, 0);
    }
    s->statement_end_line = 0;
    if (s->enumerator_comma_line == token->line && c != '}')
    {
        style_break(style, file, STYLE_RULE_FIELDS, token->line, "a second enumerator on the line; give each its own", 0, 0);
    }
    s->enumerator_comma_line = 0;

    if (s->body != BODY_NONE)
    {
        if (c == '{')
        {
            if (!token->first_on_line)
            {
                style_break(style, file, STYLE_RULE_BRACE_LINE, token->line, "put the opening brace on its own line", 0, 0);
            }
            balanced = style_open_block(s, s->body == BODY_DO ? BLOCK_DO : BLOCK_STATEMENTS);
            brace_opened = true;
        }
        else if (!(s->body == BODY_ELSE && identifier && slice_is(token->bytes, token->length, "if")))
        {
            style_break(style, file, STYLE_RULE_BRACES, s->body_line, "its body needs braces", s->body_keyword, s->body_keyword_length);
        }
        s->body = BODY_NONE;
    }

    if (identifier)
    {
        const char* word = token->bytes;
        size_t length = token->length;
        if (slice_is(word, length, "if") || slice_is(word, length, "for") || slice_is(word, length, "while") || slice_is(word, length, "switch"))
        {
            s->header = HEADER_WANTED;
            s->header_is_do_tail = s->after_do_block && slice_is(word, length, "while");
            s->body_keyword = word;
            s->body_keyword_length = length;
            s->body_line = token->line;
        }
        else if (slice_is(word, length, "else") || slice_is(word, length, "do"))
        {
            if (word[0] == 'e' && s->previous == '}' && s->previous_line == token->line)
            {
                style_break(style, file, STYLE_RULE_BRACE_LINE, token->line, "put `else` on the line after the closing brace", 0, 0);
            }
            s->body = word[0] == 'e' ? BODY_ELSE : BODY_DO;
            s->body_keyword = word;
            s->body_keyword_length = length;
            s->body_line = token->line;
        }
        else if (slice_is(word, length, "goto"))
        {
            style_break(style, file, STYLE_RULE_GOTO, token->line, "`goto`; use structured control flow", 0, 0);
        }
        else if (slice_is(word, length, "struct") || slice_is(word, length, "union") || slice_is(word, length, "enum"))
        {
            s->aggregate = 1;
            s->aggregate_paren_depth = s->paren_depth;
            s->aggregate_kind = word[0] == 'e' ? BLOCK_ENUM : BLOCK_AGGREGATE;
        }
        else if (s->aggregate && s->paren_depth == s->aggregate_paren_depth && !is_attribute(word, length))
        {
            // The tag; a second name is a declarator, and what follows isn't the type's body.
            s->aggregate = s->aggregate == 1 ? 2 : 0;
        }
    }
    else if (c == '(')
    {
        if (s->header == HEADER_WANTED)
        {
            s->header = HEADER_OPEN;
            s->header_paren_depth = s->paren_depth;
            s->header_block_depth = s->depth;
        }
        s->paren_depth += 1;
    }
    else if (c == ')')
    {
        balanced = s->paren_depth > 0;
        s->paren_depth -= balanced;
        if (balanced && s->header == HEADER_OPEN && s->paren_depth == s->header_paren_depth && s->depth == s->header_block_depth)
        {
            s->header = HEADER_NONE;
            s->body = s->header_is_do_tail ? BODY_NONE : BODY_CONTROL;
        }
    }
    else if (c == '{' && !brace_opened)
    {
        bool own_line = false;
        BlockKind kind = style_classify_brace(s, &own_line);
        if (own_line && !token->first_on_line)
        {
            style_break(style, file, STYLE_RULE_BRACE_LINE, token->line, "put the opening brace on its own line", 0, 0);
        }
        balanced = style_open_block(s, kind);
    }
    else if (c == '}')
    {
        balanced = s->depth > 0;
        if (balanced)
        {
            s->depth -= 1;
            closes_do = s->blocks[s->depth].kind == BLOCK_DO;
            s->paren_depth = s->blocks[s->depth].paren_depth;
            s->assigned = s->assigned && !(s->depth == 0 && s->blocks[0].kind == BLOCK_STATEMENTS);
        }
    }
    else if (c == ';' && s->paren_depth == 0)
    {
        BlockKind kind = style_block_kind(s);
        if (kind != BLOCK_INITIALIZER && kind != BLOCK_ENUM)
        {
            s->statement_end_line = token->line;
        }
        s->assigned = s->assigned && kind != BLOCK_FILE;
        s->member_comma = false;
    }
    else if (c == ',' && s->paren_depth == 0)
    {
        BlockKind kind = style_block_kind(s);
        if (kind == BLOCK_AGGREGATE && !s->member_comma)
        {
            style_break(style, file, STYLE_RULE_FIELDS, token->line, "several fields in one declaration; declare each on its own line", 0, 0);
            s->member_comma = true;
        }
        s->enumerator_comma_line = kind == BLOCK_ENUM ? token->line : 0;
    }
    else if (c == '=' && s->depth == 0 && s->paren_depth == 0)
    {
        s->assigned = true;
    }

    // A header keyword that no `(` follows isn't a statement's (a macro's name, say).
    if (s->header == HEADER_WANTED && !(identifier && token->bytes == s->body_keyword))
    {
        s->header = HEADER_NONE;
    }
    // The type's body can only follow its keyword, its tag and attributes.
    bool in_attribute = s->paren_depth > s->aggregate_paren_depth || (c == ')' && s->paren_depth == s->aggregate_paren_depth);
    if (s->aggregate && (s->paren_depth < s->aggregate_paren_depth || (!identifier && !in_attribute)))
    {
        s->aggregate = 0;
    }
    s->after_do_block = closes_do;
    s->previous = c;
    s->previous_line = token->line;
    return balanced;
}

// The first word after a directive's name: its start, and its end in *end.
static size_t style_directive_word(const char* bytes, size_t length, size_t after, size_t* end)
{
    size_t start = after;
    while (start < length && (bytes[start] == ' ' || bytes[start] == '\t'))
    {
        start += 1;
    }
    size_t stop = start;
    while (stop < length && is_identifier_part(bytes[stop]))
    {
        stop += 1;
    }
    *end = stop;
    return start;
}

// Checks one C source's layout, and its comments' paths; false when it doesn't balance.
static bool style_scan_source(Style* style, size_t file, const char* path, const char* bytes, size_t length)
{
    StyleConditional* conditionals = calloc(BUSTER_STYLE_MAX_CONDITIONALS, sizeof(StyleConditional));
    StyleState* s = calloc(1, sizeof(StyleState));
    if (!conditionals || !s)
    {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    uint32_t conditional_count = 0;
    Cursor cursor = { .line = 1 };
    bool balanced = true;
    bool more = true;
    // The name the innermost open `#ifndef` tests, which a `#define` under it may give a fallback: a system name.
    size_t guard_start = 0;
    size_t guard_length = 0;
    uint32_t tab_line = 0;
    uint32_t line = 1;
    for (size_t i = 0; i < length; i += 1)
    {
        if (bytes[i] == '\t' && tab_line != line)
        {
            style_break(style, file, STYLE_RULE_TABS, line, "a tab; indent with four spaces", 0, 0);
            tab_line = line;
        }
        line += bytes[i] == '\n';
    }
    while (balanced && more)
    {
        Token token = style_next_token(style, file, bytes, length, &cursor);
        more = token.kind != TOKEN_END;
        if (token.kind == TOKEN_DIRECTIVE)
        {
            if (token.directive == DIRECTIVE_IF)
            {
                static const char ifndef[] = "ifndef";
                bool tests_absence = token.directive_name >= sizeof(ifndef) - 1 && memcmp(bytes + token.directive_name - (sizeof(ifndef) - 1), ifndef, sizeof(ifndef) - 1) == 0;
                size_t guard_end = 0;
                guard_start = tests_absence ? style_directive_word(bytes, length, token.directive_name, &guard_end) : 0;
                guard_length = tests_absence ? guard_end - guard_start : 0;
                balanced = conditional_count < BUSTER_STYLE_MAX_CONDITIONALS;
                if (balanced)
                {
                    conditionals[conditional_count].at_if = *s;
                    conditionals[conditional_count].first_end = *s;
                    conditionals[conditional_count].past_first = false;
                    conditional_count += 1;
                }
            }
            else if (token.directive == DIRECTIVE_ELSE)
            {
                guard_length = 0;
                balanced = conditional_count > 0;
                if (balanced)
                {
                    StyleConditional* open = &conditionals[conditional_count - 1];
                    if (!open->past_first)
                    {
                        open->first_end = *s;
                    }
                    open->past_first = true;
                    *s = open->at_if;
                }
            }
            else if (token.directive == DIRECTIVE_ENDIF)
            {
                guard_length = 0;
                balanced = conditional_count > 0;
                if (balanced)
                {
                    conditional_count -= 1;
                    if (conditionals[conditional_count].past_first)
                    {
                        *s = conditionals[conditional_count].first_end;
                    }
                }
            }
            else if (token.directive == DIRECTIVE_DEFINE)
            {
                size_t end = 0;
                size_t start = style_directive_word(bytes, length, token.directive_name, &end);
                static const char prefix[] = "BUSTER_";
                bool named = end - start >= sizeof(prefix) - 1 && memcmp(bytes + start, prefix, sizeof(prefix) - 1) == 0;
                bool fallback = guard_length != 0 && end - start == guard_length && memcmp(bytes + start, bytes + guard_start, guard_length) == 0;
                // A lower-case name renames an identifier (`#define main tool_main`, `#define open wf_sys_open`).
                bool renames = true;
                for (size_t k = start; k < end; k += 1)
                {
                    renames = renames && !(bytes[k] >= 'A' && bytes[k] <= 'Z');
                }
                if (end > start && !named && !fallback && !renames && bytes[start] != '_')
                {
                    style_break(style, file, STYLE_RULE_MACROS, token.line, "the macro's name lacks the BUSTER_ prefix", bytes + start, end - start);
                }
            }
        }
        else if (more)
        {
            balanced = style_token(style, file, s, &token);
        }
    }
    balanced = balanced && s->depth == 0 && s->paren_depth == 0 && conditional_count == 0;
    if (!balanced)
    {
        fprintf(stderr, "%s:%u: unbalanced braces, parentheses or conditionals; the check can't read this file\n", path, cursor.line);
    }
    free(conditionals);
    free(s);
    return balanced;
}

static bool style_has_suffix(const char* path, const char* suffix)
{
    size_t length = strlen(path);
    size_t suffix_length = strlen(suffix);
    return length >= suffix_length && memcmp(path + length - suffix_length, suffix, suffix_length) == 0;
}

static bool style_has_prefix(const char* path, const char* prefix)
{
    return strncmp(path, prefix, strlen(prefix)) == 0;
}

// Scans one file by its kind: a C source under src/ that is no sample and no program of src/tests/tools/ci/, a Markdown file, or
// nothing.
static bool style_scan_file(Style* style, const char* path, const char* bytes, size_t length)
{
    bool ok = true;
    bool covered = style_has_prefix(path, "src/") && !style_has_prefix(path, "src/samples/") && !style_has_prefix(path, "src/tests/tools/ci/");
    bool source = covered && (style_has_suffix(path, ".c") || style_has_suffix(path, ".h"));
    // The notices name files of the works they credit, which aren't this repository's.
    bool markdown = style_has_suffix(path, ".md") && strcmp(path, "THIRD_PARTY_NOTICES.md") != 0;
    if (source || markdown)
    {
        size_t file = style_add_file(style, path);
        if (source)
        {
            ok = style_scan_source(style, file, path, bytes, length);
        }
        else
        {
            style_scan_paths(style, file, bytes, length, 1);
        }
    }
    return ok;
}

// Reads the NUL-separated paths on standard input, tracks them all, and scans each file the rules cover.
static bool style_scan_inputs(Style* style, const char* command, const char* argument)
{
    Text paths = { 0 };
    Text contents = { 0 };
    bool ok = read_path_list(&paths, "style", "git ls-files -z |", command, argument);
    for (int pass = 0; ok && pass < 2; pass += 1)
    {
        size_t start = 0;
        while (start < paths.length)
        {
            const char* path = paths.bytes + start;
            size_t path_length = strnlen(path, paths.length - start);
            bool terminated = start + path_length < paths.length;
            bool covered = terminated && ((style_has_suffix(path, ".c") || style_has_suffix(path, ".h")) || style_has_suffix(path, ".md"));
            if (pass == 0 && terminated && path_length)
            {
                style_track(style, path);
            }
            else if (pass == 1 && covered)
            {
                ok = read_file(path, &contents) && style_scan_file(style, path, contents.bytes, contents.length) && ok;
            }
            start += path_length + 1;
        }
    }
    free(paths.bytes);
    free(contents.bytes);
    return ok;
}

static void style_show(const Style* style)
{
    for (size_t k = 0; k < style->break_count; k += 1)
    {
        const StyleBreak* item = &style->breaks[k];
        printf("%s:%u: %s: %s\n", style->text.bytes + style->files[item->file].path, item->line, style_rule_names[item->rule], style->text.bytes + item->what);
    }
}

static void style_list(const Style* style)
{
    for (size_t file = 0; file < style->file_count; file += 1)
    {
        for (size_t rule = 0; rule < STYLE_RULE_COUNT; rule += 1)
        {
            if (style->files[file].counts[rule])
            {
                printf("%s %s %u\n", style_rule_names[rule], style->text.bytes + style->files[file].path, style->files[file].counts[rule]);
            }
        }
    }
}

// Prints clang-format's `--lines=N:N` arguments, one a line, for the lines of `path` that break a rule laying the
// line out again fixes: braces, brace-line and statements.
static void style_lines(const Style* style, const char* path)
{
    uint32_t printed = 0;
    for (size_t k = 0; k < style->break_count; k += 1)
    {
        const StyleBreak* item = &style->breaks[k];
        bool layout = item->rule == STYLE_RULE_BRACES || item->rule == STYLE_RULE_BRACE_LINE || item->rule == STYLE_RULE_STATEMENTS;
        if (layout && item->line != printed && strcmp(style->text.bytes + style->files[item->file].path, path) == 0)
        {
            printf("--lines=%u:%u\n", item->line, item->line);
            printed = item->line;
        }
    }
}

// Prints one file's breaks of one rule on standard error.
static void style_report_breaks(const Style* style, size_t file, size_t rule)
{
    for (size_t k = 0; k < style->break_count; k += 1)
    {
        const StyleBreak* item = &style->breaks[k];
        if (item->file == file && (size_t)item->rule == rule)
        {
            fprintf(stderr, "%s:%u: %s: %s (docs/coding-style.md)\n", style->text.bytes + style->files[file].path, item->line, style_rule_names[rule], style->text.bytes + item->what);
        }
    }
}

// Compares the breaks with the allowlist's text; returns the exit status.
static int style_check(const Style* style, const char* allowed_path, char* allowed, size_t allowed_length)
{
    uint32_t* ceilings = calloc(style->file_count ? style->file_count * STYLE_RULE_COUNT : 1, sizeof(uint32_t));
    if (!ceilings)
    {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    size_t failures = 0;
    size_t slack = 0;
    bool readable = true;
    uint32_t line = 0;
    size_t start = 0;
    while (start < allowed_length)
    {
        size_t end = start;
        while (end < allowed_length && allowed[end] != '\n')
        {
            end += 1;
        }
        // The buffer has room past its length (read_file), so a last line without a newline ends here too.
        allowed[end] = 0;
        line += 1;
        char rule_name[32];
        char path[1024];
        unsigned count = 0;
        const char* text = allowed + start;
        if (text[0] && text[0] != '#')
        {
            size_t rule = STYLE_RULE_COUNT;
            size_t file = style->file_count;
            bool parsed = sscanf(text, "%31s %1023s %u", rule_name, path, &count) == 3 && count > 0;
            for (size_t k = 0; parsed && k < STYLE_RULE_COUNT; k += 1)
            {
                rule = strcmp(rule_name, style_rule_names[k]) == 0 ? k : rule;
            }
            for (size_t k = 0; parsed && k < style->file_count; k += 1)
            {
                file = strcmp(path, style->text.bytes + style->files[k].path) == 0 ? k : file;
            }
            if (!parsed || rule == STYLE_RULE_COUNT)
            {
                fprintf(stderr, "%s:%u: expected `rule path count`\n", allowed_path, line);
                readable = false;
            }
            else if (file == style->file_count || style->files[file].counts[rule] == 0 || ceilings[file * STYLE_RULE_COUNT + rule])
            {
                fprintf(stderr, "%s:%u: %s no longer breaks `%s`, isn't checked, or is listed twice; remove the entry\n", allowed_path, line, path, rule_name);
                failures += 1;
            }
            else
            {
                ceilings[file * STYLE_RULE_COUNT + rule] = count;
                if (style->files[file].counts[rule] < count)
                {
                    printf("%s:%u: %s breaks `%s` %u times, not %u; lower the entry\n", allowed_path, line, path, rule_name, style->files[file].counts[rule], count);
                    slack += 1;
                }
            }
        }
        start = end + 1;
    }
    for (size_t file = 0; file < style->file_count; file += 1)
    {
        for (size_t rule = 0; rule < STYLE_RULE_COUNT; rule += 1)
        {
            uint32_t count = style->files[file].counts[rule];
            uint32_t ceiling = ceilings[file * STYLE_RULE_COUNT + rule];
            if (count > ceiling && ceiling == 0)
            {
                style_report_breaks(style, file, rule);
                failures += 1;
            }
            else if (count > ceiling)
            {
                fprintf(stderr, "%s: breaks `%s` %u times, and %s allows %u: the change adds %u; `style show` lists the file's\n", style->text.bytes + style->files[file].path, style_rule_names[rule], count, allowed_path, ceiling, count - ceiling);
                failures += 1;
            }
        }
    }
    free(ceilings);
    printf("style: %zu %s, %zu %s the allowlist could lower\n", failures, failures == 1 ? "failure" : "failures", slack, slack == 1 ? "entry" : "entries");
    return !readable ? 2 : failures ? 1 : 0;
}

// A sample: the rule it is about, how often it breaks that rule, and its text. It breaks no other rule.
typedef struct StyleSample StyleSample;
struct StyleSample
{
    const char* path;
    StyleRule rule;
    uint32_t breaks;
    const char* text;
};

static const StyleSample style_samples[] = {
    {
        "src/braces-kept.c",
        STYLE_RULE_BRACES,
        0,
        "static int f(int a)\n{\n    int r = 0;\n    if (a)\n    {\n        r = 1;\n    }\n    else if (a > 2)\n    {\n        r = 2;\n    }\n    else\n    {\n        r = 3;\n    }\n"
        "    for (int i = 0; i < a; i += 1)\n    {\n        r += i;\n    }\n    do\n    {\n        r -= 1;\n    } while (r > 9);\n    while (r > 5)\n    {\n        r -= 1;\n    }\n"
        "    switch (a)\n    {\n        case 1:\n            r = 4;\n            break;\n        default:\n            break;\n    }\n    if (f((int[2]) { f(a), 1 }[0]))\n    {\n        r = 5;\n    }\n    return r;\n}\n",
    },
    {
        "src/braces-broken.c",
        STYLE_RULE_BRACES,
        6,
        "static int f(int a)\n{\n    int r = 0;\n    if (a)\n        r = 1;\n    else\n        r = 3;\n    for (int i = 0; i < a; i += 1)\n        r += i;\n    while (r > 5)\n        r -= 1;\n"
        "    do\n        r -= 1;\n    while (r > 9);\n    return r;\n}\n",
    },
    {
        "src/brace-line-kept.c",
        STYLE_RULE_BRACE_LINE,
        0,
        "typedef struct A A;\nstruct A\n{\n    int x;\n};\ntypedef enum E\n{\n    E_ONE,\n} E;\nstatic const int table[2] = {\n    1,\n    2,\n};\n"
        "static A g(int a)\n{\n    A r = { .x = a };\n    if (a)\n    {\n        r = (A) { .x = 2 };\n    }\n    switch (a)\n    {\n        case 3:\n        {\n            r.x = 4;\n        }\n        break;\n    }\n    return r;\n}\n",
    },
    {
        "src/brace-line-broken.c",
        STYLE_RULE_BRACE_LINE,
        6,
        "struct A {\n    int x;\n};\nenum E {\n    E_ONE,\n};\nstatic int g(int a) {\n    int r = 0;\n    if (a) {\n        r = 1;\n    } else {\n        r = 2;\n    }\n    return r;\n}\n",
    },
    {
        "src/statements-kept.c",
        STYLE_RULE_STATEMENTS,
        0,
        "static int h(int a)\n{\n    int r = a; // one\n    switch (a)\n    {\n        case 1: r = 4; break;\n        default: break;\n    }\n    for (int i = 0; i < a; i += 1)\n    {\n        r += i;\n    }\n    r = ({ int t = r; t + 1; });\n    return r;\n}\n",
    },
    {
        "src/statements-broken.c",
        STYLE_RULE_STATEMENTS,
        4,
        "struct A\n{\n    int x; int y;\n};\nstatic int h(int a)\n{\n    int r = a; r += 1;\n    switch (a)\n    {\n        case 1: r = 4; r += 1; break;\n    }\n    return r; }\n",
    },
    {
        "src/fields-kept.c",
        STYLE_RULE_FIELDS,
        0,
        "struct A\n{\n    int x;\n    int (*call)(int a, int b);\n    int bits : 3;\n    struct\n    {\n        int inner;\n    } nested;\n};\nenum E\n{\n    E_ONE,\n    E_TWO = 2,\n};\nstatic const int t[3] = { 1, 2, 3 };\n",
    },
    {
        "src/fields-broken.c",
        STYLE_RULE_FIELDS,
        3,
        "struct A\n{\n    int x, y, z;\n    int a : 1, b : 2;\n};\nenum E\n{\n    E_ONE, E_TWO,\n};\n",
    },
    {
        "src/tabs-kept.c",
        STYLE_RULE_TABS,
        0,
        "static const char* s = \"a\\tb\";\n",
    },
    {
        "src/tabs-broken.c",
        STYLE_RULE_TABS,
        2,
        "static int a;\t// one\n\tstatic int b;\t\n",
    },
    {
        "src/goto-kept.c",
        STYLE_RULE_GOTO,
        0,
        "// goto in a comment, and \"goto\" in a string\nstatic const char* s = \"goto\";\n",
    },
    {
        "src/goto-broken.c",
        STYLE_RULE_GOTO,
        1,
        "static int k(int a)\n{\n    if (a)\n    {\n        goto out;\n    }\n    a += 1;\nout:\n    return a;\n}\n",
    },
    {
        "src/macros-kept.c",
        STYLE_RULE_MACROS,
        0,
        "#define _GNU_SOURCE\n#define BUSTER_LIMIT 4\n#  define BUSTER_MAX(a, b) \\\n    ((a) > (b) ? (a) : (b))\n#undef LIMIT\n#ifndef MADV_COLLAPSE\n#define MADV_COLLAPSE 25\n#endif\n#define main tool_main\n#define open wf_sys_open\n",
    },
    {
        "src/macros-broken.c",
        STYLE_RULE_MACROS,
        4,
        "#define LIMIT 4\n#  define WF_MAX(a, b) ((a) > (b) ? (a) : (b))\n#ifndef MADV_COLLAPSE\n#define COLLAPSE 25\n#endif\n#define MADV_COLLAPSE 25\n",
    },
    {
        "docs/paths-kept.md",
        STYLE_RULE_PATHS,
        0,
        "See `src/a.c`, src/a.c. and [it](src/a.c#L3), the directory src/buster/tools/ci, a pattern src/*.c or src/a_{b,c}.c,\nanother repository's buster-performance/docs/gone.md and docs/measurements/x.md, a placeholder docs/NAME.md,\n"
        "a link https://example.org/blob/abc/docs/gone.md, a build path build/src/gone.c and -Isrc/gone.h.\n"
        "Without the first directories, linker/gc.c and `tests/lane.c`.\n",
    },
    {
        "docs/paths-broken.md",
        STYLE_RULE_PATHS,
        5,
        "See `src/gone.c`, and docs/gone.md.\nAlso src/buster/tools/ci/gone.sh\nand linker/gone.c and tests/style.c.\n",
    },
    {
        "src/paths-comments.c",
        STYLE_RULE_PATHS,
        2,
        "// See src/gone.c and src/a.c.\n/* and\n   docs/gone.md */\nstatic const char* s = \"src/gone.c\";\n",
    },
    {
        "src/conditional-arms.c",
        STYLE_RULE_BRACES,
        1,
        "static int m(int a)\n{\n#if defined(A)\n    if (a)\n    {\n#else\n    if (!a)\n    {\n#endif\n        a += 1;\n    }\n    if (a) a += 2;\n    return a;\n}\n",
    },
};

// Runs every sample; a sample fails when a rule's count differs from what it names. Returns the exit status.
static int style_self_test(void)
{
    size_t failed = 0;
    size_t sample_count = sizeof(style_samples) / sizeof(style_samples[0]);
    for (size_t k = 0; k < sample_count; k += 1)
    {
        const StyleSample* sample = &style_samples[k];
        Style style = { 0 };
        style_track(&style, "src/a.c");
        style_track(&style, "src/buster/tools/ci/style.c");
        style_track(&style, "src/buster/linker/gc.c");
        style_track(&style, "src/tests/lane.c");
        bool scanned = style_scan_file(&style, sample->path, sample->text, strlen(sample->text));
        bool ok = scanned && style.file_count == 1;
        for (size_t rule = 0; ok && rule < STYLE_RULE_COUNT; rule += 1)
        {
            uint32_t expected = rule == (size_t)sample->rule ? sample->breaks : 0;
            // A sample about another rule may also break `statements` and `brace-line`: only its own count is pinned
            // when it breaks its rule, and every count when it keeps it.
            bool pinned = rule == (size_t)sample->rule || sample->breaks == 0;
            if (pinned && style.files[0].counts[rule] != expected)
            {
                fprintf(stderr, "self-test: %s breaks `%s` %u times, expected %u\n", sample->path, style_rule_names[rule], style.files[0].counts[rule], expected);
                ok = false;
            }
        }
        if (!ok)
        {
            style_show(&style);
            failed += 1;
        }
        free(style.text.bytes);
        free(style.files);
        free(style.breaks);
        free(style.tracked);
    }
    printf("style self-test: %zu of %zu samples pass\n", sample_count - failed, sample_count);
    return failed ? 1 : 0;
}

int main(int argc, char** argv)
{
    int status = 2;
    bool list = argc == 2 && strcmp(argv[1], "list") == 0;
    bool show = argc == 2 && strcmp(argv[1], "show") == 0;
    bool check = argc == 3 && strcmp(argv[1], "check") == 0;
    bool lines = argc == 3 && strcmp(argv[1], "lines") == 0;
    if (argc == 2 && strcmp(argv[1], "self-test") == 0)
    {
        status = style_self_test();
    }
    else if (list || show || check || lines)
    {
        Style style = { 0 };
        Text allowed = { 0 };
        bool scanned = style_scan_inputs(&style, argv[1], check || lines ? argv[2] : 0);
        if (scanned && list)
        {
            style_list(&style);
            status = 0;
        }
        else if (scanned && show)
        {
            style_show(&style);
            status = 0;
        }
        else if (scanned && lines)
        {
            style_lines(&style, argv[2]);
            status = 0;
        }
        else if (scanned && read_file(argv[2], &allowed))
        {
            status = style_check(&style, argv[2], allowed.bytes, allowed.length);
        }
        free(allowed.bytes);
        free(style.text.bytes);
        free(style.files);
        free(style.breaks);
        free(style.tracked);
    }
    else
    {
        fprintf(stderr, "usage: git ls-files -z | style list\n"
            "       git ls-files -z | style show\n"
            "       git ls-files -z | style lines PATH\n"
            "       git ls-files -z | style check src/buster/tools/ci/style-allowed.txt\n"
            "       style self-test\n"
            "(paths on standard input are NUL-separated, as `git ls-files -z` prints them; a terminal or empty input is refused)\n");
    }
    return status;
}
