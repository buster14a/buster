// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Holds src/tests/inventory.txt, which names every test, gate and check, to what there is (#6269, docs/structure.md,
// "The inventory"; the file's first lines have its format):
//
//   inventory check [ROOT]     both directions, from the repository's root or ROOT
//   inventory --self-test      small repositories with one mistake each
//
// - Every way that an entry says it runs exists: a row of correctness.tests, a gate or a fixture suite of wf_gates, a fixture
//   of 9700x.yml, a step of a workflow by its job and its name, a job that calls another workflow, or an option of a tool.
// - Every row, gate, suite, fixture and calling job has an entry. So has every step that runs a command, or it stands in the
//   list at the file's end, which says that it checks nothing. A step that uses one of the actions below needs neither.
// - A step has a name of its own in its job, and a form that this tool can read; it refuses any other.
// - What stands there runs. A workflow that is only called has a caller. A file of src/tests/tools/ci is reached from a workflow
//   or a row: a command there, or in a program that is reached itself, compiles, runs or reads it (reach_literal has the
//   functions that count), or a line of the inventory says which program does, or which tool that is run by hand. A row runs
//   each test command of build/compiler. A comment, a message and a name that only contains the other one are no
//   evidence.
//
// It reads texts and traces nothing: a step whose condition never holds, or a call that is never made, looks like any other.
//
// Exit status: 0 when both agree, 1 when they don't, with a line for each difference, 2 on input that can't be read or a
// wrong use.
//
// Layout: the inventory (Entry, Way, inventory_read); the readers of commands (shell_runs) and C (source_scan_c); what there
// is (Fact and the facts_* readers); both directions (way_find, check_facts) and what runs (check_runs); the self-test; main.
// It is CI tooling outside the compile path and has no vector path.

#define _GNU_SOURCE
#include "source_scan.h"

#include <dirent.h>
#include <limits.h>
#include <stdarg.h>
#include <sys/stat.h>

typedef struct Slice Slice;
struct Slice
{
    const char* bytes;
    size_t length;
};

static bool slice_same(Slice a, Slice b)
{
    return a.length == b.length && (a.length == 0 || memcmp(a.bytes, b.bytes, a.length) == 0);
}

static Slice slice_of(const char* text)
{
    return (Slice){ .bytes = text, .length = strlen(text) };
}

static bool slice_starts(Slice text, const char* start)
{
    const size_t length = strlen(start);
    return text.length >= length && memcmp(text.bytes, start, length) == 0;
}

static Slice slice_from(Slice text, size_t start)
{
    return (Slice){ .bytes = text.bytes + start, .length = text.length - start };
}

static Slice slice_trimmed(Slice text)
{
    while (text.length != 0 && (text.bytes[0] == ' ' || text.bytes[0] == '\t'))
    {
        text = slice_from(text, 1);
    }
    while (text.length != 0 && (text.bytes[text.length - 1] == ' ' || text.bytes[text.length - 1] == '\r'))
    {
        text.length -= 1;
    }
    return text;
}

// Takes the next line off `rest`, without its newline; false at the end.
static bool slice_line(Slice* rest, Slice* line)
{
    const bool has = rest->length != 0;
    if (has)
    {
        const char* newline = memchr(rest->bytes, '\n', rest->length);
        const size_t length = newline ? (size_t)(newline - rest->bytes) : rest->length;
        *line = (Slice){ .bytes = rest->bytes, .length = length };
        *rest = slice_from(*rest, newline ? length + 1 : length);
    }
    return has;
}

static size_t slice_find(Slice text, const char* wanted)
{
    const char* found = text.length != 0 ? memmem(text.bytes, text.length, wanted, strlen(wanted)) : NULL;
    return found ? (size_t)(found - text.bytes) : SIZE_MAX;
}

typedef struct Problems Problems;
struct Problems
{
    size_t count;
    Text* kept; // for the self-test: they go here, a line each, and aren't printed
};

__attribute__((format(printf, 2, 3))) static void problem(Problems* problems, const char* format, ...)
{
    char line[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    problems->count += 1;
    if (problems->kept != NULL)
    {
        text_append(problems->kept, line, strlen(line));
        problems->kept->bytes[problems->kept->length - 1] = '\n';
    }
    else
    {
        printf("inventory: %s\n", line);
    }
}

// ---------------------------------------------------------------------------
// The inventory
// ---------------------------------------------------------------------------

typedef struct Entry Entry;
struct Entry
{
    Slice name;
    size_t line;
};

// A `today` line of an entry, or a line of the list at the end, whose entry is SIZE_MAX.
typedef struct Way Way;
struct Way
{
    Slice text;
    size_t entry;
    size_t line;
};

typedef struct Inventory Inventory;
struct Inventory
{
    Text bytes;
    Entry* entries;
    size_t entry_count;
    size_t entry_capacity;
    Way* ways;
    size_t way_count;
    size_t way_capacity;
};

typedef enum Field
{
    FIELD_PROVES,
    FIELD_OWNER,
    FIELD_NEEDS,
    FIELD_EXPECTS,
    FIELD_GOES,
    FIELD_TODAY,
    FIELD_COUNT,
} Field;

static const char* const field_names[FIELD_COUNT] = { "proves", "owner", "needs", "expects", "goes", "today" };

static bool is_word_of(Slice word, const char* const* words, size_t count)
{
    bool found = false;
    for (size_t i = 0; !found && i < count; i += 1)
    {
        found = slice_same(word, slice_of(words[i]));
    }
    return found;
}

static bool is_entry_name(Slice name)
{
    size_t slashes = 0;
    bool good = name.length != 0 && name.bytes[0] != '/' && name.bytes[name.length - 1] != '/';
    for (size_t i = 0; good && i < name.length; i += 1)
    {
        const char c = name.bytes[i];
        slashes += c == '/' ? 1 : 0;
        good = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '/';
    }
    return good && slashes == 1;
}

static void entry_field(Inventory* inventory, Problems* problems, Field field, Slice value, size_t line)
{
    static const char* const owners[] = { "build", "runner", "ci", "dev" };
    static const char* const needs[] = { "x86-64", "avx512", "linux", "9700x", "github" };
    const Slice name = inventory->entries[inventory->entry_count - 1].name;
    if (field == FIELD_OWNER && !is_word_of(value, owners, sizeof(owners) / sizeof(owners[0])))
    {
        problem(problems, "%.*s: no owner is called '%.*s'", (int)name.length, name.bytes, (int)value.length, value.bytes);
    }
    for (Slice rest = value; field == FIELD_NEEDS && rest.length != 0;)
    {
        const char* space = memchr(rest.bytes, ' ', rest.length);
        const Slice word = { .bytes = rest.bytes, .length = space ? (size_t)(space - rest.bytes) : rest.length };
        if (!is_word_of(word, needs, sizeof(needs) / sizeof(needs[0])))
        {
            problem(problems, "%.*s: '%.*s' is nothing that a machine can have here", (int)name.length, name.bytes, (int)word.length, word.bytes);
        }
        rest = slice_from(rest, space ? word.length + 1 : word.length);
    }
    if (field == FIELD_TODAY)
    {
        inventory->ways = source_grow(inventory->ways, &inventory->way_capacity, inventory->way_count + 1, sizeof(Way));
        inventory->ways[inventory->way_count] = (Way){ .text = value, .entry = inventory->entry_count - 1, .line = line };
        inventory->way_count += 1;
    }
}

static void entry_end(const Inventory* inventory, Problems* problems, uint32_t seen)
{
    static const Field required[] = { FIELD_PROVES, FIELD_OWNER, FIELD_TODAY };
    for (size_t i = 0; inventory->entry_count != 0 && i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        if ((seen & (1u << required[i])) == 0)
        {
            const Slice name = inventory->entries[inventory->entry_count - 1].name;
            problem(problems, "%.*s: the entry doesn't say '%s'", (int)name.length, name.bytes, field_names[required[i]]);
        }
    }
}

static bool inventory_read(const char* path, Inventory* inventory, Problems* problems)
{
    const bool read = read_file(path, &inventory->bytes);
    Slice rest = { .bytes = inventory->bytes.bytes, .length = read ? inventory->bytes.length : 0 };
    Slice line = { 0 };
    uint32_t seen = 0;
    for (size_t number = 1; slice_line(&rest, &line); number += 1)
    {
        if (line.length == 0 || line.bytes[0] == '#')
        {
            continue;
        }
        if (slice_starts(line, "- "))
        {
            inventory->ways = source_grow(inventory->ways, &inventory->way_capacity, inventory->way_count + 1, sizeof(Way));
            inventory->ways[inventory->way_count] = (Way){ .text = slice_trimmed(slice_from(line, 2)), .entry = SIZE_MAX, .line = number };
            inventory->way_count += 1;
        }
        else if (!slice_starts(line, "  "))
        {
            entry_end(inventory, problems, seen);
            seen = 0;
            for (size_t i = 0; i < inventory->entry_count; i += 1)
            {
                if (slice_same(inventory->entries[i].name, line))
                {
                    problem(problems, "line %zu: '%.*s' has an entry at line %zu", number, (int)line.length, line.bytes, inventory->entries[i].line);
                }
            }
            if (!is_entry_name(line))
            {
                problem(problems, "line %zu: '%.*s' is no entry's name: AREA/NAME in small letters, digits and dashes", number, (int)line.length, line.bytes);
            }
            inventory->entries = source_grow(inventory->entries, &inventory->entry_capacity, inventory->entry_count + 1, sizeof(Entry));
            inventory->entries[inventory->entry_count] = (Entry){ .name = line, .line = number };
            inventory->entry_count += 1;
        }
        else
        {
            const Slice text = slice_trimmed(line);
            const char* space = memchr(text.bytes, ' ', text.length);
            const Slice key = { .bytes = text.bytes, .length = space ? (size_t)(space - text.bytes) : text.length };
            uint32_t field = 0;
            while (field < FIELD_COUNT && !slice_same(key, slice_of(field_names[field])))
            {
                field += 1;
            }
            const Slice value = slice_trimmed(slice_from(text, key.length));
            // The fields come in one order, and only `today` more than once.
            const bool ordered = field < FIELD_COUNT && (seen >> field) == (field == FIELD_TODAY ? (seen >> field) & 1u : 0);
            if (inventory->entry_count == 0 || !ordered || value.length == 0)
            {
                problem(problems, "line %zu: '%.*s' is unknown, out of its order, or says nothing", number, (int)key.length, key.bytes);
            }
            else
            {
                seen |= 1u << field;
                entry_field(inventory, problems, (Field)field, value, number);
            }
        }
    }
    entry_end(inventory, problems, seen);
    if (read && inventory->entry_count == 0)
    {
        problem(problems, "%s has no entry", path);
    }
    return read;
}

// ---------------------------------------------------------------------------
// Commands and C
// ---------------------------------------------------------------------------

// Whether a word of a command is `wanted`, or for a path the same file below a variable or `.`, or a file in that directory.
static bool word_is(Slice word, const char* wanted)
{
    const size_t length = strlen(wanted);
    size_t start = 0;
    if (strchr(wanted, '/') != NULL && word.length > length && (word.bytes[0] == '$' || word.bytes[0] == '.' || word.bytes[0] == '%'))
    {
        const char* slash = memchr(word.bytes, '/', word.length);
        start = slash ? (size_t)(slash - word.bytes) + 1 : 0;
    }
    const Slice rest = slice_from(word, start);
    return slice_starts(rest, wanted) && (rest.length == length || (rest.bytes[length] == '/' && strchr(wanted, '/') != NULL));
}

static void text_byte(Text* text, char c)
{
    text->bytes = source_grow(text->bytes, &text->capacity, text->length + 1, 1);
    text->bytes[text->length] = c;
    text->length += 1;
}

// Whether a command of a shell's text compiles, runs or reads `wanted`: it is a word of its own behind a compiler, an
// interpreter or a program named by a path or a variable, or it is that program.
static bool shell_runs(Slice text, const char* wanted)
{
    static const char* const before[] = { "if", "then", "else", "elif", "while", "until", "do", "!", "{", "time", "exec", "env" };
    static const char* const programs[] = { "clang", "clang++", "cc", "gcc", "node", "sh", "bash", "timeout", "nice", "taskset" };
    Text word = { 0 };
    char quote = 0;
    bool inside = false; // a word
    bool first = true;   // of its command
    bool counts = false; // the command's program does
    bool found = false;
    for (size_t i = 0; !found && i <= text.length; i += 1)
    {
        const char c = i < text.length ? text.bytes[i] : '\n';
        if (c == '\\' && quote != '\'' && i + 1 < text.length)
        {
            // A character that stands for itself, or a line that goes on.
            i += 1;
            if (text.bytes[i] != '\n')
            {
                text_byte(&word, text.bytes[i]);
                inside = true;
            }
        }
        else if (quote == 0 && memchr(" \t\n;&|()<>", c, 10) != NULL)
        {
            const Slice it = { .bytes = word.length != 0 ? word.bytes : "", .length = word.length };
            const char* equals = it.length != 0 && is_identifier_start(it.bytes[0]) ? memchr(it.bytes, '=', it.length) : NULL;
            const bool assigns = equals != NULL && memchr(it.bytes, '/', (size_t)(equals - it.bytes)) == NULL;
            if (inside && first && !assigns && !is_word_of(it, before, sizeof(before) / sizeof(before[0])))
            {
                first = false;
                counts = is_word_of(it, programs, sizeof(programs) / sizeof(programs[0])) || (it.length != 0 && (it.bytes[0] == '$' || memchr(it.bytes, '/', it.length) != NULL));
            }
            found = inside && !first && counts && word_is(it, wanted);
            first = first || memchr("\n;&|()", c, 6) != NULL;
            word.length = 0;
            inside = false;
        }
        else if (quote == 0 && !inside && c == '#')
        {
            const char* end = memchr(text.bytes + i, '\n', text.length - i);
            i = end ? (size_t)(end - text.bytes) - 1 : text.length - 1;
        }
        else if (quote != 0 ? c == quote : c == '"' || c == '\'')
        {
            quote = quote == 0 ? c : 0;
            inside = true;
        }
        else
        {
            text_byte(&word, c);
            inside = true;
        }
    }
    free(word.bytes);
    return found;
}

// A string literal of a C source, joined with those that follow it, and the function whose argument it is, if any; or the
// name of an #include.
typedef struct Literal Literal;
struct Literal
{
    Slice text;
    Slice call;
    bool include;
};

typedef void LiteralSeen(void* context, Literal literal);

static void source_scan_c(Slice source, LiteralSeen* seen, void* context)
{
    Slice calls[64];
    size_t depth = 0;
    Slice name = { 0 };
    Text joined = { 0 };
    uint32_t line = 0;
    size_t line_start = 0;
    for (size_t i = 0; i < source.length;)
    {
        const char c = source.bytes[i];
        const char next = i + 1 < source.length ? source.bytes[i + 1] : 0;
        if (c == '/' && next == '/')
        {
            const char* end = memchr(source.bytes + i, '\n', source.length - i);
            i = end ? (size_t)(end - source.bytes) : source.length;
        }
        else if (c == '/' && next == '*')
        {
            i = skip_block_comment(source.bytes, source.length, i + 2, &line);
        }
        else if (c == '\'')
        {
            i = skip_literal(source.bytes, source.length, i + 1, '\'', &line);
        }
        else if (c == '"')
        {
            const Slice before = slice_trimmed((Slice){ .bytes = source.bytes + line_start, .length = i - line_start });
            joined.length = 0;
            for (bool more = true; more;)
            {
                const size_t end = skip_literal(source.bytes, source.length, i + 1, '"', &line);
                for (size_t k = i + 1; k + 1 < end; k += 1)
                {
                    const bool escape = source.bytes[k] == '\\' && k + 2 < end;
                    k += escape ? 1 : 0;
                    text_byte(&joined, escape && source.bytes[k] == 'n' ? '\n' : escape && source.bytes[k] == 't' ? '\t' : source.bytes[k]);
                }
                i = end;
                size_t after = end;
                while (after < source.length && (source.bytes[after] == ' ' || source.bytes[after] == '\n' || source.bytes[after] == '\t'))
                {
                    after += 1;
                }
                more = after < source.length && source.bytes[after] == '"';
                i = more ? after : end;
            }
            seen(context, (Literal){ .text = { .bytes = joined.length != 0 ? joined.bytes : "", .length = joined.length },
                                     .call = depth != 0 && depth <= 64 ? calls[depth - 1] : (Slice){ 0 },
                                     .include = slice_starts(before, "#") && slice_find(before, "include") != SIZE_MAX });
            name = (Slice){ 0 };
        }
        else if (is_identifier_start(c))
        {
            size_t end = i;
            while (end < source.length && is_identifier_part(source.bytes[end]))
            {
                end += 1;
            }
            name = (Slice){ .bytes = source.bytes + i, .length = end - i };
            i = end;
        }
        else
        {
            if (c == '(')
            {
                if (depth < 64)
                {
                    calls[depth] = name;
                }
                depth += 1;
            }
            depth -= c == ')' && depth != 0 ? 1 : 0;
            line_start = c == '\n' ? i + 1 : line_start;
            name = c == ' ' || c == '\n' ? name : (Slice){ 0 };
            i += 1;
        }
    }
    free(joined.bytes);
}

// ---------------------------------------------------------------------------
// What there is
// ---------------------------------------------------------------------------

typedef enum Kind
{
    KIND_ROW,
    KIND_GATE,
    KIND_SUITE,
    KIND_FIXTURE,
    KIND_CALL,
    KIND_STEP,
} Kind;

static const char* const kind_names[] = { "a row of correctness.tests", "a gate of wf_gates", "a fixture suite of wf_gates", "a fixture", "a job that calls another workflow", "a step" };

typedef struct Fact Fact;
struct Fact
{
    Kind kind;
    Slice file;     // of a fixture, a job or a step: the workflow's name, or an action's
    Slice job;      // its job's id
    Slice name;     // empty for a job
    Slice commands; // that it runs
    Slice uses;     // of a step or a job: the action or the workflow
    bool covered;
    bool listed;
};

typedef struct Facts Facts;
struct Facts
{
    const char* root;
    Fact* items;
    size_t count;
    size_t capacity;
    Text* files; // kept, since the facts point into them
    size_t file_count;
    size_t file_capacity;
};

static Fact* fact_add(Facts* facts, Fact fact)
{
    facts->items = source_grow(facts->items, &facts->capacity, facts->count + 1, sizeof(Fact));
    facts->items[facts->count] = fact;
    facts->count += 1;
    return facts->items + facts->count - 1;
}

// A file below the root, kept until the end.
static Slice facts_file(Facts* facts, const char* path)
{
    char full[PATH_MAX];
    if (snprintf(full, sizeof(full), "%s/%s", facts->root, path) >= (int)sizeof(full))
    {
        fprintf(stderr, "inventory: a path is too long\n");
        exit(2);
    }
    facts->files = source_grow(facts->files, &facts->file_capacity, facts->file_count + 1, sizeof(Text));
    facts->files[facts->file_count] = (Text){ 0 };
    if (!read_file(full, facts->files + facts->file_count))
    {
        exit(2);
    }
    const Text* text = facts->files + facts->file_count;
    facts->file_count += 1;
    return (Slice){ .bytes = text->bytes, .length = text->length };
}

// `== HEADING [N CPUs]`, and the commands up to the next one.
static void facts_rows(Facts* facts)
{
    Slice rest = facts_file(facts, "src/buster/tools/ci/correctness.tests");
    Slice line = { 0 };
    Fact* row = NULL;
    while (slice_line(&rest, &line))
    {
        if (slice_starts(line, "== "))
        {
            Slice name = slice_from(line, 3);
            const char* bracket = memrchr(name.bytes, '[', name.length);
            name.length = bracket != NULL && name.bytes[name.length - 1] == ']' ? (size_t)(bracket - name.bytes) : name.length;
            row = fact_add(facts, (Fact){ .kind = KIND_ROW, .name = slice_trimmed(name), .commands = { .bytes = rest.bytes, .length = 0 } });
        }
        else if (row != NULL)
        {
            row->commands.length = (size_t)(line.bytes + line.length - row->commands.bytes);
        }
    }
}

// The name that a line of the form BEFORE name AFTER has, in small letters, digits and dashes; empty for another line.
static Slice line_name(Slice line, const char* before, const char* after)
{
    const Slice trimmed = slice_trimmed(line);
    const Slice name = slice_starts(trimmed, before) ? slice_from(trimmed, strlen(before)) : (Slice){ 0 };
    const size_t end = slice_find(name, after);
    bool plain = end != SIZE_MAX;
    for (size_t i = 0; plain && i < end; i += 1)
    {
        plain = (name.bytes[i] >= 'a' && name.bytes[i] <= 'z') || (name.bytes[i] >= '0' && name.bytes[i] <= '9') || name.bytes[i] == '-';
    }
    return plain ? (Slice){ .bytes = name.bytes, .length = end } : (Slice){ 0 };
}

static void facts_need(size_t found, const char* what)
{
    if (found == 0)
    {
        fprintf(stderr, "inventory: %s have another form now: teach this tool to read them\n", what);
        exit(2);
    }
}

static void facts_gates(Facts* facts)
{
    Slice gates = facts_file(facts, "src/tests/compiler/gates.c");
    Slice line = { 0 };
    size_t found = 0;
    while (slice_line(&gates, &line))
    {
        const Slice name = line_name(line, "{ \"", "\", wf_gate_");
        if (name.length != 0)
        {
            fact_add(facts, (Fact){ .kind = KIND_GATE, .name = name });
            found += 1;
        }
    }
    facts_need(found, "wf_gates' gates");
    // The suites are the first list of names in wf_fx_main.
    const Slice source = facts_file(facts, "src/tests/compiler/gates_fixtures.c");
    const size_t start = slice_find(source, "static int wf_fx_main(");
    Slice list = start != SIZE_MAX ? slice_from(source, start) : (Slice){ 0 };
    const size_t open = slice_find(list, "names[] = {");
    list = open != SIZE_MAX ? slice_from(list, open) : (Slice){ 0 };
    const size_t close = slice_find(list, "};");
    found = 0;
    for (size_t i = 0; close != SIZE_MAX && i < close;)
    {
        const char* quote = memchr(list.bytes + i, '"', close - i);
        const char* end = quote ? memchr(quote + 1, '"', (size_t)(list.bytes + close - quote - 1)) : NULL;
        if (end)
        {
            fact_add(facts, (Fact){ .kind = KIND_SUITE, .name = { .bytes = quote + 1, .length = (size_t)(end - quote - 1) } });
            found += 1;
        }
        i = end ? (size_t)(end - list.bytes) + 1 : close;
    }
    facts_need(found, "wf_gates' fixture suites");
}

static Slice yaml_text(Slice value)
{
    Slice text = slice_trimmed(value);
    const bool quoted = text.length >= 2 && (text.bytes[0] == '"' || text.bytes[0] == '\'') && text.bytes[text.length - 1] == text.bytes[0];
    return quoted ? (Slice){ .bytes = text.bytes + 1, .length = text.length - 2 } : text;
}

// The key that a line begins with, and its value; false for a line that begins with something else.
static bool yaml_key(Slice line, Slice* key, Slice* value)
{
    size_t length = 0;
    while (length < line.length && (is_identifier_part(line.bytes[length]) || line.bytes[length] == '-'))
    {
        length += 1;
    }
    const bool is_key = length != 0 && length < line.length && line.bytes[length] == ':' && (length + 1 == line.length || line.bytes[length + 1] == ' ');
    *key = (Slice){ .bytes = line.bytes, .length = is_key ? length : 0 };
    *value = is_key ? yaml_text(slice_from(line, length + 1)) : (Slice){ 0 };
    return is_key;
}

// The reading of a workflow, or of an action whose steps stand two columns further left.
typedef struct Reading Reading;
struct Reading
{
    Facts* facts;
    Problems* problems;
    Slice file;
    Slice job;
    Fact step;
    size_t step_line; // 0 without a step
    Slice anchors[16];
    size_t anchor_count;
};

// Adds the step that has been read. It has a name of its own in the job, but for one that only uses an action.
static void reading_step(Reading* r)
{
    if (r->step_line != 0)
    {
        const Fact* step = &r->step;
        const bool runs = step->commands.bytes != NULL;
        if (runs == (step->uses.length != 0))
        {
            problem(r->problems, "%.*s, line %zu: a step runs a command or uses an action, and this one is read as neither or both", (int)r->file.length, r->file.bytes, r->step_line);
        }
        else if (runs && step->name.length == 0)
        {
            problem(r->problems, "%.*s, line %zu: a step that runs a command needs a name", (int)r->file.length, r->file.bytes, r->step_line);
        }
        for (size_t i = 0; i < r->facts->count; i += 1)
        {
            const Fact* other = r->facts->items + i;
            if (runs && other->kind == KIND_STEP && other->commands.bytes != NULL && slice_same(other->file, r->file) && slice_same(other->job, r->job) && slice_same(other->name, step->name))
            {
                problem(r->problems, "%.*s, line %zu: its job has another step '%.*s'", (int)r->file.length, r->file.bytes, r->step_line, (int)step->name.length, step->name.bytes);
            }
        }
        fact_add(r->facts, *step);
    }
    r->step = (Fact){ .kind = KIND_STEP, .file = r->file, .job = r->job };
    r->step_line = 0;
}

// A `steps:` list stands here, or has the name of one that stood here before.
static bool reading_steps(Reading* r, Slice value, size_t line)
{
    bool known = value.length == 0 || value.bytes[0] == '&';
    if (value.length != 0 && value.bytes[0] == '&' && r->anchor_count < sizeof(r->anchors) / sizeof(r->anchors[0]))
    {
        r->anchors[r->anchor_count] = slice_from(value, 1);
        r->anchor_count += 1;
    }
    for (size_t i = 0; !known && value.length != 0 && value.bytes[0] == '*' && i < r->anchor_count; i += 1)
    {
        known = slice_same(r->anchors[i], slice_from(value, 1));
    }
    if (!known)
    {
        problem(r->problems, "%.*s, line %zu: 'steps: %.*s' is a form that this tool can't read", (int)r->file.length, r->file.bytes, line, (int)value.length, value.bytes);
    }
    return known && (value.length == 0 || value.bytes[0] == '&');
}

// The jobs that call a workflow and the steps, by the indentation that every file here has: in a workflow a job at 2, its keys
// at 4, a step at 6 and its keys at 8, and two less in an action, which has no jobs. A step in another form is a problem.
static void facts_steps(Facts* facts, Problems* problems, Slice file, Slice text, bool action)
{
    const size_t base = action ? 2 : 4;
    Reading r = { .facts = facts, .problems = problems, .file = file };
    Slice line = { 0 };
    bool inside = false; // jobs: or runs:
    bool steps = false;
    bool running = false; // the lines of a step's `run: |`
    size_t block = SIZE_MAX;
    for (size_t number = 1; slice_line(&text, &line); number += 1)
    {
        size_t indent = 0;
        while (indent < line.length && line.bytes[indent] == ' ')
        {
            indent += 1;
        }
        Slice body = slice_from(line, indent);
        const Slice end = slice_trimmed(body);
        if (block != SIZE_MAX && (end.length == 0 || indent > block))
        {
            // Text, whatever it looks like.
            if (running)
            {
                const Slice fixture = line_name(line, "'", "|");
                const Slice command = fixture.length != 0 ? slice_from(end, fixture.length + 2) : (Slice){ 0 };
                if (command.length != 0 && command.bytes[command.length - 1] == '\'')
                {
                    fact_add(facts, (Fact){ .kind = KIND_FIXTURE, .file = file, .job = r.job, .name = fixture, .commands = { .bytes = command.bytes, .length = command.length - 1 } });
                }
                r.step.commands.length = (size_t)(line.bytes + line.length - r.step.commands.bytes);
            }
            continue;
        }
        block = SIZE_MAX;
        running = false;
        if (end.length == 0 || end.bytes[0] == '#')
        {
            continue;
        }
        Slice key = { 0 };
        Slice value = { 0 };
        const bool begins = steps && indent == base + 2 && slice_starts(body, "- ");
        if (begins)
        {
            reading_step(&r);
            r.step_line = number;
            body = slice_from(body, 2);
            indent += 2;
        }
        const bool plain = yaml_key(body, &key, &value);
        if (indent <= base)
        {
            reading_step(&r);
            steps = false;
        }
        if (indent == 0)
        {
            inside = slice_same(key, slice_of(action ? "runs" : "jobs")) && value.length == 0;
        }
        else if (inside && indent <= base && (!plain || indent % 2 != 0 || (indent < base && value.length != 0)))
        {
            problem(problems, "%.*s, line %zu: a job or its steps in a form that this tool can't read", (int)file.length, file.bytes, number);
        }
        else if (inside && indent < base)
        {
            r.job = key;
            r.step.job = key;
        }
        else if (inside && indent == base && slice_same(key, slice_of("steps")))
        {
            steps = reading_steps(&r, value, number);
        }
        else if (inside && indent == base && slice_same(key, slice_of("uses")))
        {
            fact_add(facts, (Fact){ .kind = KIND_CALL, .file = file, .job = r.job, .uses = value });
        }
        else if (steps && (indent < base + 4 || (indent == base + 4 && (!plain || r.step_line == 0)) || indent == base + 5))
        {
            problem(problems, "%.*s, line %zu: a step in a form that this tool can't read", (int)file.length, file.bytes, number);
        }
        else if (steps && indent == base + 4)
        {
            const bool run = slice_same(key, slice_of("run"));
            running = run && value.length != 0 && (value.bytes[0] == '|' || value.bytes[0] == '>');
            r.step.name = slice_same(key, slice_of("name")) ? value : r.step.name;
            r.step.uses = slice_same(key, slice_of("uses")) ? value : r.step.uses;
            r.step.commands = run ? (running ? (Slice){ .bytes = text.bytes, .length = 0 } : value) : r.step.commands;
        }
        block = plain && value.length != 0 && value.length <= 3 && (value.bytes[0] == '|' || value.bytes[0] == '>') ? indent : SIZE_MAX;
    }
    reading_step(&r);
    if (!action && r.job.length == 0)
    {
        problem(problems, "%.*s: this tool finds no job in it", (int)file.length, file.bytes);
    }
}

static int name_order(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// The names of a directory's files that end in `end`, in order; the last is followed by NULL.
static char** directory_names(const char* root, const char* directory, const char* end)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", root, directory);
    DIR* stream = opendir(path);
    if (!stream)
    {
        fprintf(stderr, "inventory: can't read %s\n", path);
        exit(2);
    }
    char** names = NULL;
    size_t count = 0;
    size_t capacity = 0;
    for (struct dirent* entry = readdir(stream); entry != NULL; entry = readdir(stream))
    {
        const size_t length = strlen(entry->d_name);
        const size_t tail = strlen(end);
        if (entry->d_name[0] != '.' && length >= tail && strcmp(entry->d_name + length - tail, end) == 0)
        {
            names = source_grow(names, &capacity, count + 2, sizeof(char*));
            names[count] = strdup(entry->d_name);
            count += 1;
        }
    }
    closedir(stream);
    names = source_grow(names, &capacity, count + 1, sizeof(char*));
    qsort(names, count, sizeof(char*), name_order);
    names[count] = NULL;
    return names;
}

// ---------------------------------------------------------------------------
// Both directions
// ---------------------------------------------------------------------------

// Whether a step only uses an action that gets, keeps or sets up something. Any other one needs an entry.
static bool action_prepares(Slice uses)
{
    static const char* const theirs[] = { "actions/checkout", "actions/cache", "actions/cache/restore", "actions/cache/save", "actions/upload-artifact", "actions/download-artifact" };
    static const char* const ours[] = { "download-artifact-retry", "hosted-tools", "release-inputs" };
    const size_t at = slice_find(uses, "@");
    const size_t own = slice_find(uses, ".github/actions/");
    const Slice name = { .bytes = uses.bytes, .length = at != SIZE_MAX ? at : uses.length };
    return own != SIZE_MAX ? is_word_of(slice_from(uses, own + strlen(".github/actions/")), ours, sizeof(ours) / sizeof(ours[0])) : is_word_of(name, theirs, sizeof(theirs) / sizeof(theirs[0]));
}

// An option of a tool: a string that the tool compares an argument with.
typedef struct Option Option;
struct Option
{
    Slice name;
    bool found;
};

static void option_seen(void* context, Literal literal)
{
    Option* option = context;
    option->found = option->found || (slice_same(literal.text, option->name) && slice_same(literal.call, slice_of("strcmp")));
}

// Takes apart what stands behind the colon of `PATH: OPTION [FILE]`, a tool that is run by hand. False if there are more words: a
// tool would refuse them.
static bool tool_words(Slice words, Slice* option, Slice* file)
{
    const size_t space = slice_find(words, " ");
    *option = (Slice){ .bytes = words.bytes, .length = space != SIZE_MAX ? space : words.length };
    *file = space != SIZE_MAX ? slice_from(words, space + 1) : (Slice){ 0 };
    return option->length != 0 && (space == SIZE_MAX || (file->length != 0 && slice_find(*file, " ") == SIZE_MAX));
}

// Marks what a way names; false when there is nothing of the kind. The forms are in the inventory's first lines.
static bool way_find(Facts* facts, const Way* way)
{
    const Slice text = way->text;
    const size_t colon = slice_find(text, ": ");
    const Slice before = { .bytes = text.bytes, .length = colon != SIZE_MAX ? colon : text.length };
    const char* space = memchr(before.bytes, ' ', before.length);
    const Slice first = { .bytes = before.bytes, .length = space ? (size_t)(space - before.bytes) : before.length };
    Slice job = slice_from(before, space ? first.length + 1 : first.length);
    const bool yaml = first.length > 4 && slice_same(slice_from(first, first.length - 4), slice_of(".yml"));
    Slice name = colon != SIZE_MAX ? slice_from(text, colon + 2) : (Slice){ 0 };
    Kind kind = KIND_ROW;
    bool found = false;
    if (yaml)
    {
        const size_t fixture = slice_find(job, " fixture");
        const bool is_fixture = fixture != SIZE_MAX && fixture + strlen(" fixture") == job.length;
        kind = is_fixture ? KIND_FIXTURE : colon != SIZE_MAX ? KIND_STEP : KIND_CALL;
        job.length = is_fixture ? fixture : job.length;
    }
    else if (slice_starts(text, "wf_gates --fixture "))
    {
        kind = KIND_SUITE;
        name = slice_from(text, strlen("wf_gates --fixture "));
    }
    else if (slice_starts(text, "wf_gates "))
    {
        kind = KIND_GATE;
        name = job;
    }
    else if (slice_starts(name, "src/tests/tools/ci/") || slice_starts(name, "src/samples/tools/ci/"))
    {
        // check_runs holds the program to it.
        found = true;
        name = (Slice){ 0 };
    }
    else if (!slice_same(before, slice_of("correctness.tests")))
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%.*s", facts->root, (int)before.length, before.bytes);
        // Behind the option may stand the one file that the tool then reads: check_runs looks at that.
        Slice file = { 0 };
        Option option = { 0 };
        if (tool_words(name, &option.name, &file) && access(path, R_OK) == 0)
        {
            snprintf(path, sizeof(path), "%.*s", (int)before.length, before.bytes);
            source_scan_c(facts_file(facts, path), option_seen, &option);
        }
        found = option.found;
        name = (Slice){ 0 };
    }
    for (size_t i = 0; i < facts->count; i += 1)
    {
        Fact* fact = facts->items + i;
        const bool there = !yaml || (slice_same(fact->file, first) && slice_same(fact->job, job));
        if (fact->kind == kind && there && slice_same(fact->name, name) && (name.length != 0 || kind == KIND_CALL))
        {
            fact->covered = fact->covered || way->entry != SIZE_MAX;
            fact->listed = fact->listed || way->entry == SIZE_MAX;
            found = true;
        }
    }
    return found;
}

static void check_facts(const Facts* facts, Problems* problems)
{
    for (size_t i = 0; i < facts->count; i += 1)
    {
        const Fact* fact = facts->items + i;
        const bool prepares = fact->kind == KIND_STEP && fact->commands.bytes == NULL && action_prepares(fact->uses);
        const Slice name = fact->kind == KIND_CALL ? fact->uses : fact->name.length != 0 ? fact->name : fact->uses;
        char where[256] = "";
        if (fact->file.length != 0)
        {
            snprintf(where, sizeof(where), "%.*s%s%.*s: ", (int)fact->file.length, fact->file.bytes, fact->job.length != 0 ? " " : "", (int)fact->job.length, fact->job.length != 0 ? fact->job.bytes : "");
        }
        if (fact->listed && (fact->covered || prepares))
        {
            problem(problems, "%s'%.*s' needn't stand in the list at the end", where, (int)name.length, name.bytes);
        }
        else if (!fact->covered && !fact->listed && !prepares)
        {
            const bool listable = fact->kind == KIND_STEP || fact->kind == KIND_CALL;
            problem(problems, "%s'%.*s', %s, has no entry in src/tests/inventory.txt%s", where, (int)name.length, name.bytes, kind_names[fact->kind],
                    listable ? ", nor a line in its list of what checks nothing" : "");
        }
    }
}

// ---------------------------------------------------------------------------
// What runs
// ---------------------------------------------------------------------------

// The files that something has to run or read, and the tools that may do it.
typedef struct Reached Reached;
struct Reached
{
    char* path;
    bool needed;
    bool reached;
    bool read;
};

// A line of the inventory that says which program runs or reads a file by a path that it puts together.
typedef struct Reference Reference;
struct Reference
{
    const Way* way;
    Slice program;
    Slice file;
    bool holds; // the program is reached, and has that path
};

typedef struct Reach Reach;
struct Reach
{
    Reached* files;
    size_t count;
    size_t capacity;
    Reference* references;
    size_t reference_count;
    size_t reference_capacity;
    const Reached* source; // that is being read
};

// A literal reaches a file as a command that one of these functions runs, as a path that one of them compiles or opens, or as
// an #include. In any other call it may be anything, so there the inventory has to have a line for it.
static void reach_literal(void* context, Literal literal)
{
    static const char* const running[] = { "system", "popen", "sh", "start_sh", "must_sh", "must_bash" };
    static const char* const opening[] = { "compile", "compile_tool", "fopen", "open", "opendir", "test_read_file" };
    Reach* reach = context;
    const bool command = is_word_of(literal.call, running, sizeof(running) / sizeof(running[0]));
    const bool path = is_word_of(literal.call, opening, sizeof(opening) / sizeof(opening[0]));
    const size_t directory = (size_t)(strrchr(reach->source->path, '/') - reach->source->path) + 1;
    for (size_t i = 0; i < reach->count; i += 1)
    {
        Reached* file = reach->files + i;
        const bool beside = literal.include && strncmp(file->path, reach->source->path, directory) == 0 && slice_same(literal.text, slice_of(file->path + directory));
        file->reached = file->reached || beside || (path && word_is(literal.text, file->path)) || (command && shell_runs(literal.text, file->path));
        for (size_t k = 0; k < reach->reference_count; k += 1)
        {
            Reference* reference = reach->references + k;
            if (slice_same(reference->program, slice_of(reach->source->path)) && slice_same(reference->file, slice_of(file->path)) && word_is(literal.text, file->path))
            {
                reference->holds = true;
                file->reached = true;
            }
        }
    }
}

static void reach_commands(Reach* reach, Slice commands)
{
    for (size_t i = 0; commands.bytes != NULL && i < reach->count; i += 1)
    {
        Reached* file = reach->files + i;
        file->reached = file->reached || (slice_find(commands, file->path) != SIZE_MAX && shell_runs(commands, file->path));
    }
}

// The test commands of build/compiler, which a row has to run.
typedef struct Commands Commands;
struct Commands
{
    const Facts* facts;
    Problems* problems;
};

static void command_seen(void* context, Literal literal)
{
    const Commands* commands = context;
    char name[128];
    const bool is_test = slice_starts(literal.text, "test-") && memchr(literal.text.bytes, ' ', literal.text.length) == NULL &&
                         snprintf(name, sizeof(name), "%.*s", (int)literal.text.length, literal.text.bytes) < (int)sizeof(name);
    bool runs = false;
    for (size_t i = 0; is_test && !runs && i < commands->facts->count; i += 1)
    {
        const Fact* fact = commands->facts->items + i;
        runs = fact->kind == KIND_ROW && shell_runs(fact->commands, name);
    }
    if (is_test && !runs)
    {
        problem(commands->problems, "%s: no row of correctness.tests runs this command of build/compiler", name);
    }
}

// No test stands there unrun: each file of src/tests/tools/ci and each sample of src/samples/tools/ci is reached from a workflow
// or a row, each test command of build/compiler has a row, and each workflow that is only called has a caller.
static void check_runs(Facts* facts, const Inventory* inventory, Problems* problems)
{
    static const char* const directories[] = { "src/tests/tools/ci", "src/samples/tools/ci", "src/buster/tools/ci" };
    const size_t tools = sizeof(directories) / sizeof(directories[0]) - 1;
    Reach reach = { 0 };
    for (size_t i = 0; i < inventory->way_count; i += 1)
    {
        const Way* way = inventory->ways + i;
        const size_t test = slice_find(way->text, ": src/tests/tools/ci/");
        const size_t colon = test != SIZE_MAX ? test : slice_find(way->text, ": src/samples/tools/ci/");
        if (colon != SIZE_MAX)
        {
            reach.references = source_grow(reach.references, &reach.reference_capacity, reach.reference_count + 1, sizeof(Reference));
            reach.references[reach.reference_count] = (Reference){ .way = way, .program = { .bytes = way->text.bytes, .length = colon }, .file = slice_from(way->text, colon + 2) };
            reach.reference_count += 1;
        }
    }
    for (size_t d = 0; d <= tools; d += 1)
    {
        char** names = directory_names(facts->root, directories[d], d != tools ? "" : ".c");
        for (size_t i = 0; names[i] != NULL; i += 1)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", directories[d], names[i]);
            reach.files = source_grow(reach.files, &reach.capacity, reach.count + 1, sizeof(Reached));
            reach.files[reach.count] = (Reached){ .path = strdup(path), .needed = d != tools };
            reach.count += 1;
            free(names[i]);
        }
        free(names);
    }
    for (size_t i = 0; i < facts->count; i += 1)
    {
        reach_commands(&reach, facts->items[i].commands);
    }
    // A tool that is run by hand, by its option, reads what stands behind that.
    for (size_t i = 0; i < inventory->way_count; i += 1)
    {
        const Way* way = inventory->ways + i;
        const size_t colon = slice_find(way->text, ".c: --");
        Slice option = { 0 };
        Slice file = { 0 };
        // One with more words is no command: way_find has said so.
        const bool tool = colon != SIZE_MAX && tool_words(slice_from(way->text, colon + 4), &option, &file);
        bool known = !tool || file.length == 0;
        for (size_t k = 0; !known && k < reach.count; k += 1)
        {
            known = slice_same(file, slice_of(reach.files[k].path));
            reach.files[k].reached = reach.files[k].reached || known;
        }
        if (!known)
        {
            problem(problems, "line %zu: '%.*s', but there is no such file", way->line, (int)way->text.length, way->text.bytes);
        }
    }
    for (bool more = true; more;)
    {
        more = false;
        for (size_t i = 0; i < reach.count; i += 1)
        {
            Reached* file = reach.files + i;
            const size_t length = strlen(file->path);
            if (file->reached && !file->read && strcmp(file->path + length - 2, ".c") == 0)
            {
                file->read = true;
                more = true;
                reach.source = file;
                source_scan_c(facts_file(facts, file->path), reach_literal, &reach);
            }
        }
    }
    for (size_t i = 0; i < reach.count; i += 1)
    {
        if (reach.files[i].needed && !reach.files[i].reached)
        {
            problem(problems, "%s: this tool finds nothing that runs and that compiles, runs or reads it", reach.files[i].path);
        }
    }
    for (size_t i = 0; i < reach.reference_count; i += 1)
    {
        const Way* way = reach.references[i].way;
        if (!reach.references[i].holds)
        {
            problem(problems, "line %zu: '%.*s', but that program doesn't run or doesn't have that path", way->line, (int)way->text.length, way->text.bytes);
        }
    }
    for (size_t i = 0; i < reach.count; i += 1)
    {
        free(reach.files[i].path);
    }
    free(reach.files);
    free(reach.references);
    Commands commands = { .facts = facts, .problems = problems };
    source_scan_c(facts_file(facts, "src/buster/app/main.c"), command_seen, &commands);
}

// A workflow that others only call, by its keys below `on:`, is called by a job.
static void check_called(const Facts* facts, Slice file, Slice text, Problems* problems)
{
    Slice line = { 0 };
    bool triggers = false;
    size_t count = 0;
    bool only_called = false;
    while (slice_line(&text, &line))
    {
        Slice key = { 0 };
        Slice value = { 0 };
        const bool top = yaml_key(line, &key, &value);
        triggers = top ? slice_same(key, slice_of("on")) : triggers;
        if (triggers && slice_starts(line, "  ") && yaml_key(slice_from(line, 2), &key, &value))
        {
            count += 1;
            only_called = count == 1 && slice_same(key, slice_of("workflow_call"));
        }
    }
    bool called = !only_called;
    for (size_t i = 0; !called && i < facts->count; i += 1)
    {
        const Fact* fact = facts->items + i;
        const size_t name = fact->kind == KIND_CALL ? slice_find(fact->uses, ".github/workflows/") : SIZE_MAX;
        called = name != SIZE_MAX && slice_same(slice_from(fact->uses, name + strlen(".github/workflows/")), file);
    }
    if (!called)
    {
        problem(problems, "%.*s: no job calls this workflow, and nothing else starts it", (int)file.length, file.bytes);
    }
}

static void inventory_check(const char* root, Problems* problems, size_t counts[2])
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/src/tests/inventory.txt", root);
    Inventory inventory = { 0 };
    if (!inventory_read(path, &inventory, problems))
    {
        exit(2);
    }
    Facts facts = { .root = root };
    facts_rows(&facts);
    facts_gates(&facts);
    char** workflows = directory_names(root, ".github/workflows", ".yml");
    char** actions = directory_names(root, ".github/actions", "");
    Slice* texts = NULL;
    size_t capacity = 0;
    size_t count = 0;
    for (; workflows[count] != NULL; count += 1)
    {
        snprintf(path, sizeof(path), ".github/workflows/%s", workflows[count]);
        texts = source_grow(texts, &capacity, count + 1, sizeof(Slice));
        texts[count] = facts_file(&facts, path);
        facts_steps(&facts, problems, slice_of(workflows[count]), texts[count], false);
    }
    for (size_t i = 0; actions[i] != NULL; i += 1)
    {
        snprintf(path, sizeof(path), ".github/actions/%s/action.yml", actions[i]);
        const Slice text = facts_file(&facts, path);
        // An action goes by its directory's name, as in hosted-tools/action.yml.
        char* name = NULL;
        if (asprintf(&name, "%s/action.yml", actions[i]) < 0)
        {
            exit(2);
        }
        free(actions[i]);
        actions[i] = name;
        facts_steps(&facts, problems, slice_of(name), text, true);
    }
    for (size_t i = 0; i < inventory.way_count; i += 1)
    {
        const Way* way = inventory.ways + i;
        if (!way_find(&facts, way))
        {
            const Slice name = way->entry != SIZE_MAX ? inventory.entries[way->entry].name : slice_of("the list at the end");
            problem(problems, "%.*s: line %zu names nothing that there is: '%.*s'", (int)name.length, name.bytes, way->line, (int)way->text.length, way->text.bytes);
        }
    }
    check_facts(&facts, problems);
    check_runs(&facts, &inventory, problems);
    for (size_t i = 0; i < count; i += 1)
    {
        check_called(&facts, slice_of(workflows[i]), texts[i], problems);
        free(workflows[i]);
    }
    for (size_t i = 0; actions[i] != NULL; i += 1)
    {
        free(actions[i]);
    }
    counts[0] = inventory.entry_count;
    counts[1] = inventory.way_count;
    free(workflows);
    free(actions);
    free(texts);
    for (size_t i = 0; i < facts.file_count; i += 1)
    {
        free(facts.files[i].bytes);
    }
    free(facts.files);
    free(facts.items);
    free(inventory.bytes.bytes);
    free(inventory.entries);
    free(inventory.ways);
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

typedef struct Source Source;
struct Source
{
    const char* path;
    const char* text;
};

static void write_source(const char* root, const char* path, const char* text)
{
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s", root, path);
    for (char* slash = strchr(full + strlen(root) + 1, '/'); slash != NULL; slash = strchr(slash + 1, '/'))
    {
        *slash = 0;
        mkdir(full, 0777);
        *slash = '/';
    }
    FILE* file = fopen(full, "w");
    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0)
    {
        fprintf(stderr, "inventory: can't write %s\n", full);
        exit(2);
    }
}

// The self-test's inventory, with what its tool's option reads.
#define BUSTER_INVENTORY_TEXT(four) \
    "# A comment\n\nlinker/one\n  proves   it links\n  owner    runner\n  needs    x86-64 linux\n  expects  a program\n  goes     Mod 4\n" \
    "  today    correctness.tests: Link one\n  today    checks.yml one: Verify the link of ${{ matrix.y }}\n\n" \
    "compiler/two\n  proves   it compiles\n  owner    build\n  today    wf_gates self: what is in it\n\n" \
    "compiler/three\n  proves   it refuses\n  owner    runner\n  today    wf_gates --fixture diag\n  today    9700x.yml glue fixture: three\n\n" \
    "ci/four\n  proves   its tool runs\n  owner    ci\n  today    checks.yml own: Verify something in it\n  today    src/buster/tools/ci/tool.c: " four "\n  today    src/buster/tools/ci/tool.c: src/tests/tools/ci/data\n  today    set-up/action.yml: Verify the tools\n\n" \
    "- checks.yml one: Verify the host\n- 9700x.yml glue: Run them\n- 9700x.yml call\n"
#define BUSTER_INVENTORY_STEPS "jobs:\n  a:\n    steps:\n"

static bool self_test(void)
{
    static const Source repository[] = {
        { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four src/tests/tools/ci/by-hand") },
        { "src/buster/tools/ci/correctness.tests", "# rows\n== Link one [2 CPUs]\n# why\n\"$C\" test-one --all\n" },
        { "src/tests/compiler/gates.c", "static const X gates[] = {\n    { \"self\", wf_gate_self },\n};\n" },
        { "src/tests/compiler/gates_fixtures.c", "static int wf_fx_main(int argc, char** argv)\n{\n    static const char* const names[] = {\n        \"diag\",\n    };\n}\n" },
        { ".github/workflows/9700x.yml",
          "name: Tests\non:\n  push:\njobs:\n  glue:\n    name: Glue\n    steps:\n      - uses: actions/checkout@1234 # v6\n      - name: Run them\n        run: |\n          fixtures=(\n"
          "            'three|clang src/tests/tools/ci/three.c -o \"$T/three\" && \"$T/three\" src/samples/tools/ci/rows'\n          )\n  call:\n    uses: ./.github/workflows/checks.yml\n" },
        { ".github/workflows/checks.yml",
          "name: Checks\non:\n  workflow_call:\njobs:\n  one:\n    name: One\n    steps: &steps\n      - name: Check out the tree\n        uses: actions/checkout@1234\n      - id: x\n"
          "        name: \"Verify the link of ${{ matrix.y }}\"\n        run: ./link\n      - name: Verify the host\n        run: |\n          clang src/buster/tools/ci/tool.c -o \"$T/tool\"\n"
          "  two:\n    steps: *steps\n  own:\n    name: A job of its own\n    steps:\n      - name: Verify something in it\n        run: ./something\n" },
        { ".github/actions/set-up/action.yml", "name: Set up\nruns:\n  using: composite\n  steps:\n    - name: Verify the tools\n      shell: bash\n      run: ./verify\n" },
        { "src/buster/app/main.c", "if (is(\"test-one\"))\n" },
        { "src/buster/tools/ci/tool.c", "if (strcmp(argv[1], \"--four\") == 0) join(path, \"%s/src/tests/tools/ci/data/one\", root);\n" },
        { "src/tests/tools/ci/three.c", "#include \"three.h\"\nint main(void) { return system(\"cc \" \"\\\"$root/src/tests/tools/ci/helper.c\\\" -o helper\"); }\n" },
        { "src/tests/tools/ci/three.h", "\n" },
        { "src/tests/tools/ci/helper.c", "int main(void)\n" },
        { "src/tests/tools/ci/data/one", "\n" },
        { "src/samples/tools/ci/rows/one", "\n" },
        { "src/tests/tools/ci/by-hand", "\n" },
    };
    // One file written over, and what the check has to say then; the first is right.
    static const struct
    {
        Source change;
        const char* says;
    } cases[] = {
        { { "src/tests/tools/ci/three.h", "\n" }, NULL },
        // Rows, gates, suites and fixtures.
        { { "src/buster/tools/ci/correctness.tests", "== Link one [2 CPUs]\n$C test-one\n== Link two\n" }, "'Link two', a row of correctness.tests, has no entry" },
        { { "src/buster/tools/ci/correctness.tests", "== Link another\n$C test-one\n" }, "'Link another', a row" },
        { { "src/tests/compiler/gates.c", "    { \"self\", wf_gate_self },\n    { \"new\", wf_gate_new },\n" }, "'new', a gate of wf_gates, has no entry" },
        { { "src/tests/compiler/gates_fixtures.c", "static int wf_fx_main(void)\n{\n names[] = {\n \"diag\", \"more\",\n };\n" }, "'more', a fixture suite" },
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - name: Verify the host\n        run: |\n            'four|clang'\n" }, "'four', a fixture, has no entry" },
        // Steps: a new one, one whose name sounds harmless, one without a name, one in a job that has an entry, one of a name that
        // another job's has, two of a name, an action that nobody knows, and one that is there no more.
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - name: Compare two trees\n        run: ./compare\n" }, "new.yml a: 'Compare two trees', a step, has no entry" },
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - name: Restore two trees\n        run: ./restore\n" }, "new.yml a: 'Restore two trees', a step, has no entry" },
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - run: ./compare\n" }, "'', a step, has no entry" },
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - uses: actions/upload-artifact@1234\n" }, NULL },
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - uses: someone/scan@1234\n" }, "'someone/scan@1234', a step, has no entry" },
        { { ".github/actions/new/action.yml", "runs:\n  using: composite\n  steps:\n    - name: Compare\n      run: ./compare\n" }, "new/action.yml: 'Compare', a step, has no entry" },
        { { ".github/workflows/checks.yml",
            "on: [push]\njobs:\n  one:\n    steps:\n      - name: Verify the host\n        run: clang src/buster/tools/ci/tool.c\n      - name: \"Verify the link of ${{ matrix.y }}\"\n        run: x\n  own:\n    steps:\n"
            "      - name: Verify something in it\n        run: x\n      - name: Verify more\n        run: x\n" },
          "checks.yml own: 'Verify more', a step, has no entry" },
        { { ".github/workflows/checks.yml",
            "on: [push]\njobs:\n  one:\n    steps:\n      - name: Verify the host\n        run: clang src/buster/tools/ci/tool.c\n      - name: \"Verify the link of ${{ matrix.y }}\"\n        run: x\n  own:\n    steps:\n"
            "      - name: Verify something in it\n        run: x\n  new:\n    steps:\n      - name: Verify something in it\n        run: x\n" },
          "checks.yml new: 'Verify something in it', a step, has no entry" },
        { { ".github/workflows/checks.yml",
            "on: [push]\njobs:\n  one:\n    steps:\n      - name: Verify the host\n        run: clang src/buster/tools/ci/tool.c\n      - name: \"Verify the link of ${{ matrix.y }}\"\n        run: x\n  own:\n    steps:\n"
            "      - name: Verify something in it\n        run: x\n      - name: Verify something in it\n        run: y\n" },
          "its job has another step 'Verify something in it'" },
        { { ".github/workflows/checks.yml",
            "on: [push]\njobs:\n  one:\n    steps:\n      - name: Verify the host\n        run: clang src/buster/tools/ci/tool.c\n      - name: \"Verify the link of ${{ matrix.y }}\"\n        run: x\n" },
          "names nothing that there is: 'checks.yml own: Verify something in it'" },
        // Forms that this tool can't read.
        { { ".github/workflows/new.yml", "jobs:\n  a:\n    steps:\n    - name: Compare two trees\n      run: ./compare\n" }, "a form that this tool can't read" },
        { { ".github/workflows/new.yml", "jobs:\n  a:\n    steps: [{ run: ./compare }]\n" }, "a form that this tool can't read" },
        { { ".github/workflows/new.yml", BUSTER_INVENTORY_STEPS "      - { run: ./compare }\n" }, "read as neither or both" },
        { { ".github/workflows/new.yml", "jobs:\n  a: { steps: [{ run: ./compare }] }\n" }, "a job or its steps in a form that this tool can't read" },
        { { ".github/workflows/new.yml", "jobs: { a: { steps: [{ run: ./compare }] } }\n" }, "finds no job" },
        // Calls: one without an entry, and a workflow that nothing calls.
        { { ".github/workflows/new.yml", "jobs:\n  a:\n    uses: ./.github/workflows/checks.yml\n" }, "a job that calls another workflow, has no entry" },
        { { ".github/workflows/new.yml", "on:\n  workflow_call:\njobs:\n  a:\n    steps:\n      - uses: actions/checkout@1\n" }, "new.yml: no job calls this workflow" },
        // What runs: named by nothing, in a comment, in a message, in a longer name, as another directory's file, by a file that
        // doesn't run itself, or only printed; and in two forms that do run it.
        { { "src/tests/tools/ci/four.c", "int main(void)\n" }, "src/tests/tools/ci/four.c: this tool finds nothing" },
        { { "src/samples/tools/ci/unread/one", "\n" }, "src/samples/tools/ci/unread: this tool finds nothing" },
        { { "src/tests/tools/ci/helper.c", "// src/tests/tools/ci/four.c\n/* compile(\"src/tests/tools/ci/four.c\") */\n" }, NULL },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\n// cc src/tests/tools/ci/helper.c\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\nfprintf(stderr, \"see src/tests/tools/ci/helper.c\\n\");\nprintf(\"src/tests/tools/ci/helper.c\");\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\ncompile(\"src/tests/tools/ci/helper.cc\");\ncompile(\"src/tests/tools/ci/my-helper.c\");\ncompile(\"src/buster/tools/ci/helper.c\");\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\nsystem(\"echo src/tests/tools/ci/helper.c\");\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\nstatic const char* files = \"src/tests/tools/ci/helper.c\";\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\nprintf(\"cc src/tests/tools/ci/helper.c -o helper\\n\");\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\nremember(\"src/tests/tools/ci/helper.c\", 1);\n" }, "src/tests/tools/ci/helper.c: this tool finds nothing" },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\ncompile(\"src/tests/tools/ci/helper.c\", out);\n" }, NULL },
        { { "src/tests/tools/ci/three.c", "#include \"three.h\"\n#include \"helper.c\"\n" }, NULL },
        // A line that says which program reads a file, and the program that doesn't have it, or only in a comment, or doesn't run.
        { { "src/buster/tools/ci/tool.c", "strcmp(a, \"--four\"); // src/tests/tools/ci/data\n" }, "'src/buster/tools/ci/tool.c: src/tests/tools/ci/data', but that program doesn't run or doesn't have that path" },
        { { ".github/workflows/checks.yml",
            "on: [push]\njobs:\n  one:\n    steps:\n      - name: Verify the host\n        run: x\n      - name: \"Verify the link of ${{ matrix.y }}\"\n        run: x\n  own:\n    steps:\n"
            "      - name: Verify something in it\n        run: x\n" },
          "'src/buster/tools/ci/tool.c: src/tests/tools/ci/data', but that program doesn't run" },
        // What a tool reads that is run by hand.
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four") }, "src/tests/tools/ci/by-hand: this tool finds nothing" },
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four src/tests/tools/ci/by-foot") }, "'src/buster/tools/ci/tool.c: --four src/tests/tools/ci/by-foot', but there is no such file" },
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--six src/tests/tools/ci/by-hand") }, "names nothing that there is: 'src/buster/tools/ci/tool.c: --six src/tests/tools/ci/by-hand'" },
        // Words that such a tool would refuse.
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four --six src/tests/tools/ci/by-hand") }, "names nothing that there is: 'src/buster/tools/ci/tool.c: --four --six src/tests/tools/ci/by-hand'" },
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four src/tests/tools/ci/by-hand --six") }, "names nothing that there is: 'src/buster/tools/ci/tool.c: --four src/tests/tools/ci/by-hand --six'" },
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four --six") }, "'src/buster/tools/ci/tool.c: --four --six', but there is no such file" },
        { { "src/tests/inventory.txt", BUSTER_INVENTORY_TEXT("--four  src/tests/tools/ci/by-hand") }, "names nothing that there is: 'src/buster/tools/ci/tool.c: --four  src/tests/tools/ci/by-hand'" },
        // Commands and options, the same way.
        { { "src/buster/tools/ci/correctness.tests", "== Link one\nnothing\n" }, "test-one: no row" },
        { { "src/buster/tools/ci/correctness.tests", "== Link one\n# \"$C\" test-one\necho test-one\n\"$C\" test-one-more\n\"$C\" my-test-one\n" }, "test-one: no row" },
        { { "src/buster/app/main.c", "if (is(\"test-one\")) // \"test-two\"\n" }, NULL },
        { { "src/buster/tools/ci/tool.c", "strcmp(a, \"--five\"); // --four\njoin(\"src/tests/tools/ci/data/one\"); puts(\"--four\"); puts(\"[--four]\");\n" }, "names nothing that there is: 'src/buster/tools/ci/tool.c: --four src/tests/tools/ci/by-hand'" },
        // The file itself.
        { { "src/tests/inventory.txt", "linker/one\n  proves   it links\n  owner    runner\n" }, "" },
        { { "src/tests/inventory.txt", "linker/one\n  proves   x\n  owner    nobody\n  today    wf_gates self\n" }, "" },
        { { "src/tests/inventory.txt", "linker/one\n  proves   x\n  owner    ci\n  needs    luck\n  today    wf_gates self\n" }, "" },
        { { "src/tests/inventory.txt", "linker/one\n  owner    ci\n  proves   x\n  today    wf_gates self\n" }, "" },
        { { "src/tests/inventory.txt", "Linker\n  proves   x\n  owner    ci\n  today    wf_gates self\n" }, "" },
        { { "src/tests/inventory.txt", "" }, "" },
    };
    char root[] = "/tmp/inventory.XXXXXX";
    bool ok = mkdtemp(root) != NULL;
    char remove[PATH_MAX];
    snprintf(remove, sizeof(remove), "rm -rf %s && mkdir %s", root, root);
    for (size_t c = 0; ok && c < sizeof(cases) / sizeof(cases[0]); c += 1)
    {
        ok = system(remove) == 0;
        for (size_t i = 0; i < sizeof(repository) / sizeof(repository[0]); i += 1)
        {
            write_source(root, repository[i].path, repository[i].text);
        }
        write_source(root, cases[c].change.path, cases[c].change.text);
        Text kept = { 0 };
        text_append(&kept, "", 0);
        Problems problems = { .kept = &kept };
        size_t counts[2];
        inventory_check(root, &problems, counts);
        const Slice said = { .bytes = kept.bytes, .length = kept.length };
        ok = ok && (cases[c].says == NULL ? problems.count == 0 : problems.count != 0 && (cases[c].says[0] == 0 || slice_find(said, cases[c].says) != SIZE_MAX));
        if (!ok)
        {
            printf("::error::inventory's self-test, case %zu (%s), has to say '%s', and it says:\n%.*s", c, cases[c].change.path, cases[c].says != NULL ? cases[c].says : "nothing", (int)kept.length - 1,
                   kept.bytes + 1);
        }
        free(kept.bytes);
    }
    snprintf(remove, sizeof(remove), "rm -rf %s", root);
    ok = system(remove) == 0 && ok;
    if (ok)
    {
        printf("inventory --self-test: %zu repositories judged as planted\n", sizeof(cases) / sizeof(cases[0]));
    }
    return ok;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = self_test() ? 0 : 1;
    }
    else if ((argc == 2 || argc == 3) && strcmp(argv[1], "check") == 0)
    {
        Problems problems = { 0 };
        size_t counts[2];
        inventory_check(argc == 3 ? argv[2] : ".", &problems, counts);
        printf("inventory: %zu entries, %zu ways to run them, %zu problems\n", counts[0], counts[1], problems.count);
        result = problems.count == 0 ? 0 : 1;
    }
    else
    {
        fputs("usage: inventory check [ROOT] | --self-test\n", stderr);
    }
    return result;
}
