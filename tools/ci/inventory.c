// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Holds tests/inventory.txt, which names every test, gate and check, to what there is (#6269, docs/structure.md, "The
// inventory"; the file's first lines have its format):
//
//   inventory check [ROOT]     both directions, from the repository's root or ROOT
//   inventory --self-test      small repositories with one mistake each
//
// - Every way that an entry says it runs exists: a row of correctness.tests, a gate or a fixture suite of wf_gates, a fixture
//   of 9700x.yml's glue or policy job, a job or a step of a workflow, or an option of a tool.
// - Every row, gate, suite and fixture has an entry. So has every step of a workflow whose job has none, unless its first
//   word says that it prepares, keeps or reports something (inventory_quiet), or it stands in the list at the file's end.
// - Every file in tests/ci is named by a workflow or another tool there, and every test command of build/compiler by
//   correctness.tests, so that no test stands there unrun.
//
// Exit status: 0 when both agree, 1 when they don't, with a line for each difference, 2 on input that can't be read or a
// wrong use.
//
// Layout: the inventory (Entry, Way, inventory_read); what there is (Fact and the facts_* readers); inventory_check; the
// self-test; main. It is CI tooling outside the compile path and has no vector path.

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
    return a.length == b.length && memcmp(a.bytes, b.bytes, a.length) == 0;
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
    bool quiet;
    char last[512]; // for the self-test
};

__attribute__((format(printf, 2, 3))) static void problem(Problems* problems, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(problems->last, sizeof(problems->last), format, arguments);
    va_end(arguments);
    problems->count += 1;
    if (!problems->quiet)
    {
        printf("inventory: %s\n", problems->last);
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
// What there is
// ---------------------------------------------------------------------------

typedef enum Kind
{
    KIND_ROW,
    KIND_GATE,
    KIND_SUITE,
    KIND_FIXTURE,
    KIND_JOB,
    KIND_STEP,
} Kind;

static const char* const kind_names[] = { "row of correctness.tests", "gate of wf_gates", "fixture suite of wf_gates", "fixture of 9700x.yml", "job", "step" };

typedef struct Fact Fact;
struct Fact
{
    Kind kind;
    Slice file; // of a job or a step: the workflow's name
    Slice name;
    size_t job; // of a step: its job's index, or SIZE_MAX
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

static size_t fact_add(Facts* facts, Kind kind, Slice file, Slice name, size_t job)
{
    facts->items = source_grow(facts->items, &facts->capacity, facts->count + 1, sizeof(Fact));
    facts->items[facts->count] = (Fact){ .kind = kind, .file = file, .name = name, .job = job };
    facts->count += 1;
    return facts->count - 1;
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

// `== HEADING [N CPUs]`.
static void facts_rows(Facts* facts)
{
    Slice rest = facts_file(facts, "tools/ci/correctness.tests");
    Slice line = { 0 };
    while (slice_line(&rest, &line))
    {
        if (slice_starts(line, "== "))
        {
            Slice name = slice_from(line, 3);
            const char* bracket = memrchr(name.bytes, '[', name.length);
            name.length = bracket != NULL && name.bytes[name.length - 1] == ']' ? (size_t)(bracket - name.bytes) : name.length;
            fact_add(facts, KIND_ROW, (Slice){ 0 }, slice_trimmed(name), SIZE_MAX);
        }
    }
}

// The names at the start of each line of `text` that has the form BEFORE name AFTER.
static size_t facts_quoted(Facts* facts, Kind kind, Slice text, const char* before, const char* after)
{
    size_t found = 0;
    Slice line = { 0 };
    while (slice_line(&text, &line))
    {
        const Slice trimmed = slice_trimmed(line);
        const Slice name = slice_starts(trimmed, before) ? slice_from(trimmed, strlen(before)) : (Slice){ 0 };
        const size_t end = slice_find(name, after);
        bool plain = end != SIZE_MAX && end != 0;
        for (size_t i = 0; plain && i < end; i += 1)
        {
            plain = (name.bytes[i] >= 'a' && name.bytes[i] <= 'z') || (name.bytes[i] >= '0' && name.bytes[i] <= '9') || name.bytes[i] == '-';
        }
        if (plain)
        {
            fact_add(facts, kind, (Slice){ 0 }, (Slice){ .bytes = name.bytes, .length = end }, SIZE_MAX);
            found += 1;
        }
    }
    return found;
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
    facts_need(facts_quoted(facts, KIND_GATE, facts_file(facts, "tools/wavefront/wf_gates.c"), "{ \"", "\", wf_gate_"), "wf_gates' gates");
    // The suites are the first list of names in wf_fx_main.
    const Slice source = facts_file(facts, "tools/wavefront/wf_gates_fixtures.c");
    const size_t start = slice_find(source, "static int wf_fx_main(");
    Slice list = start != SIZE_MAX ? slice_from(source, start) : (Slice){ 0 };
    const size_t open = slice_find(list, "names[] = {");
    list = open != SIZE_MAX ? slice_from(list, open) : (Slice){ 0 };
    const size_t close = slice_find(list, "};");
    size_t found = 0;
    for (size_t i = 0; close != SIZE_MAX && i < close;)
    {
        const char* quote = memchr(list.bytes + i, '"', close - i);
        const char* end = quote ? memchr(quote + 1, '"', (size_t)(list.bytes + close - quote - 1)) : NULL;
        if (end)
        {
            fact_add(facts, KIND_SUITE, (Slice){ 0 }, (Slice){ .bytes = quote + 1, .length = (size_t)(end - quote - 1) }, SIZE_MAX);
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

// The named jobs and steps of a workflow, by the indentation that every file here has: a job at 2, its keys at 4, a step at 6
// and its keys at 8.
static void facts_workflow(Facts* facts, Slice file, Slice text)
{
    Slice line = { 0 };
    bool jobs = false;
    size_t job = SIZE_MAX;
    while (slice_line(&text, &line))
    {
        size_t indent = 0;
        while (indent < line.length && line.bytes[indent] == ' ')
        {
            indent += 1;
        }
        const Slice body = slice_from(line, indent);
        const bool comment = body.length == 0 || body.bytes[0] == '#';
        if (!comment && indent == 0)
        {
            jobs = slice_starts(body, "jobs:");
        }
        else if (!comment && jobs && indent == 2)
        {
            const char* colon = memchr(body.bytes, ':', body.length);
            job = fact_add(facts, KIND_JOB, file, (Slice){ .bytes = body.bytes, .length = colon ? (size_t)(colon - body.bytes) : body.length }, SIZE_MAX);
        }
        else if (!comment && jobs && indent == 4 && job != SIZE_MAX && slice_starts(body, "name:"))
        {
            facts->items[job].name = yaml_text(slice_from(body, 5));
        }
        else if (!comment && jobs && ((indent == 6 && slice_starts(body, "- name:")) || (indent == 8 && slice_starts(body, "name:"))))
        {
            fact_add(facts, KIND_STEP, file, yaml_text(slice_from(body, indent == 6 ? 7 : 5)), job);
        }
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

// The first words of a step that prepares, keeps or reports something. A step that begins with another word is taken for a
// check.
static bool inventory_quiet(Slice name)
{
    static const char* const words[] = {
        "Account", "Acquire", "Admit", "Assign", "Bind", "Build", "Cancel", "Capture", "Damage", "Decide", "Download",
        "Fetch", "Harvest", "Install", "Keep", "Leave", "Look", "Name", "Open", "Pack", "Prepare", "Preserve", "Publish",
        "Read", "Record", "Remove", "Report", "Resolve", "Restore", "Retain", "Retrieve", "Seal", "Set", "Stage", "Take",
        "Upload", "Use", "Wait", "Write",
    };
    size_t length = 0;
    while (length < name.length && is_identifier_start(name.bytes[length]))
    {
        length += 1;
    }
    const Slice word = { .bytes = name.bytes, .length = length };
    const bool seeds = slice_starts(name, "Seed ") && !slice_starts(name, "Seed and fuzz ");
    return is_word_of(word, words, sizeof(words) / sizeof(words[0])) || seeds || slice_starts(name, "Check out ");
}

// Whether a workflow's `name`, in which ${{ ... }} stands for anything, is `text`.
static bool name_matches(Slice name, Slice text)
{
    bool matches = false;
    const size_t open = slice_find(name, "${{");
    if (open == SIZE_MAX)
    {
        matches = slice_same(name, text);
    }
    else if (text.length >= open && memcmp(name.bytes, text.bytes, open) == 0)
    {
        const size_t close = slice_find(slice_from(name, open), "}}");
        const Slice rest = close != SIZE_MAX ? slice_from(name, open + close + 2) : (Slice){ 0 };
        // The rest up to the next expression has to follow somewhere; what lies between is the expression's.
        const size_t next = slice_find(rest, "${{");
        const Slice plain = { .bytes = rest.bytes, .length = next != SIZE_MAX ? next : rest.length };
        for (size_t at = open; !matches && at + plain.length <= text.length; at += 1)
        {
            const bool here = memcmp(text.bytes + at, plain.bytes, plain.length) == 0;
            matches = here && (next == SIZE_MAX ? at + plain.length == text.length : at + plain.length <= text.length);
        }
    }
    return matches;
}

static bool file_has(const char* root, Slice path, Slice text)
{
    char full[PATH_MAX];
    Text bytes = { 0 };
    const bool fits = snprintf(full, sizeof(full), "%s/%.*s", root, (int)path.length, path.bytes) < (int)sizeof(full);
    const bool has = fits && access(full, R_OK) == 0 && read_file(full, &bytes) && text.length != 0 && memmem(bytes.bytes, bytes.length, text.bytes, text.length) != NULL;
    free(bytes.bytes);
    return has;
}

// Marks what a way names; false when there is nothing of the kind.
static bool way_find(Facts* facts, const Way* way)
{
    const Slice text = way->text;
    const size_t colon = slice_find(text, ": ");
    const Slice before = { .bytes = text.bytes, .length = colon != SIZE_MAX ? colon : text.length };
    const Slice after = colon != SIZE_MAX ? slice_from(text, colon + 2) : (Slice){ 0 };
    Kind kind = KIND_STEP;
    Slice name = after;
    bool found = false;
    if (slice_same(before, slice_of("correctness.tests")))
    {
        kind = KIND_ROW;
    }
    else if (slice_same(before, slice_of("9700x.yml, glue")) || slice_same(before, slice_of("9700x.yml, policy")))
    {
        kind = KIND_FIXTURE;
    }
    else if (slice_starts(text, "wf_gates --fixture "))
    {
        kind = KIND_SUITE;
        name = slice_from(text, strlen("wf_gates --fixture "));
    }
    else if (slice_starts(text, "wf_gates "))
    {
        kind = KIND_GATE;
        name = slice_from(before, strlen("wf_gates "));
    }
    else if (memchr(before.bytes, '/', before.length) != NULL)
    {
        found = file_has(facts->root, before, after);
    }
    for (size_t i = 0; i < facts->count; i += 1)
    {
        Fact* fact = facts->items + i;
        const bool here = kind == KIND_STEP ? (fact->kind == KIND_STEP || fact->kind == KIND_JOB) && slice_same(fact->file, before) && name_matches(fact->name, name)
                                            : fact->kind == kind && slice_same(fact->name, name);
        if (here)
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
        const bool step = fact->kind == KIND_STEP;
        const bool by_job = step && fact->job != SIZE_MAX && facts->items[fact->job].covered;
        const bool quiet = step && inventory_quiet(fact->name);
        if (fact->listed && (fact->covered || by_job || quiet))
        {
            problem(problems, "%.*s: '%.*s' needn't stand in the list at the end", (int)fact->file.length, fact->file.bytes, (int)fact->name.length, fact->name.bytes);
        }
        else if (fact->kind != KIND_JOB && !fact->covered && !by_job && !quiet && !fact->listed)
        {
            problem(problems, "%.*s%s'%.*s', a %s, has no entry in tests/inventory.txt", (int)fact->file.length, fact->file.length ? fact->file.bytes : "", fact->file.length ? ": " : "",
                    (int)fact->name.length, fact->name.bytes, kind_names[fact->kind]);
        }
    }
}

// No test stands there unrun: each file of tests/ci is named by a workflow, by a tool or by another file there, and each test
// command of build/compiler by correctness.tests.
static void check_unrun(Facts* facts, Problems* problems)
{
    static const char* const readers[] = { ".github/workflows", "tools/ci", "tests/ci" };
    char** tests = directory_names(facts->root, "tests/ci", "");
    for (size_t t = 0; tests[t] != NULL; t += 1)
    {
        bool named = false;
        for (size_t r = 0; !named && r < sizeof(readers) / sizeof(readers[0]); r += 1)
        {
            char** files = directory_names(facts->root, readers[r], "");
            for (size_t f = 0; files[f] != NULL; f += 1)
            {
                char path[PATH_MAX];
                snprintf(path, sizeof(path), "%s/%s", readers[r], files[f]);
                struct stat status;
                char full[PATH_MAX + 16];
                snprintf(full, sizeof(full), "%s/%s", facts->root, path);
                const bool itself = r == 2 && strcmp(files[f], tests[t]) == 0;
                named = named || (!itself && stat(full, &status) == 0 && S_ISREG(status.st_mode) && file_has(facts->root, slice_of(path), slice_of(tests[t])));
                free(files[f]);
            }
            free(files);
        }
        if (!named)
        {
            problem(problems, "tests/ci/%s: no workflow and no tool runs it", tests[t]);
        }
        free(tests[t]);
    }
    free(tests);
    Slice source = facts_file(facts, "src/buster/compiler/main.c");
    for (size_t at = slice_find(source, "\"test-"); at != SIZE_MAX; at = slice_find(source, "\"test-"))
    {
        source = slice_from(source, at + 1);
        const char* quote = memchr(source.bytes, '"', source.length);
        const Slice command = { .bytes = source.bytes, .length = quote ? (size_t)(quote - source.bytes) : 0 };
        if (command.length != 0 && memchr(command.bytes, ' ', command.length) == NULL && !file_has(facts->root, slice_of("tools/ci/correctness.tests"), command))
        {
            problem(problems, "%.*s: no row of correctness.tests runs this command of build/compiler", (int)command.length, command.bytes);
        }
    }
}

static void inventory_check(const char* root, Problems* problems, size_t counts[2])
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/tests/inventory.txt", root);
    Inventory inventory = { 0 };
    if (!inventory_read(path, &inventory, problems))
    {
        exit(2);
    }
    Facts facts = { .root = root };
    facts_rows(&facts);
    facts_gates(&facts);
    char** workflows = directory_names(root, ".github/workflows", ".yml");
    for (size_t i = 0; workflows[i] != NULL; i += 1)
    {
        snprintf(path, sizeof(path), ".github/workflows/%s", workflows[i]);
        const Slice text = facts_file(&facts, path);
        facts_workflow(&facts, slice_of(workflows[i]), text);
        if (strcmp(workflows[i], "9700x.yml") == 0)
        {
            facts_need(facts_quoted(&facts, KIND_FIXTURE, text, "'", "|"), "9700x.yml's fixtures");
        }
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
    check_unrun(&facts, problems);
    counts[0] = inventory.entry_count;
    counts[1] = inventory.way_count;
    for (size_t i = 0; workflows[i] != NULL; i += 1)
    {
        free(workflows[i]);
    }
    free(workflows);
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

static bool self_test(void)
{
    static const Source repository[] = {
        { "tests/inventory.txt",
          "# A comment\n\nlinker/one\n  proves   it links\n  owner    runner\n  needs    x86-64 linux\n  expects  a program\n  goes     Mod 4\n"
          "  today    correctness.tests: Link one\n  today    checks.yml: Verify the link of ${{ x }}\n\n"
          "compiler/two\n  proves   it compiles\n  owner    build\n  today    wf_gates self: what is in it\n\n"
          "compiler/three\n  proves   it refuses\n  owner    runner\n  today    wf_gates --fixture diag\n  today    9700x.yml, glue: three\n\n"
          "ci/four\n  proves   its job runs\n  owner    ci\n  today    checks.yml: A job of its own\n  today    tools/ci/tool.c: --four\n\n"
          "- checks.yml: Verify the host\n" },
        { "tools/ci/correctness.tests", "# rows\n== Link one [2 CPUs]\n\"$C\" test-one\n" },
        { "tools/wavefront/wf_gates.c", "static const X gates[] = {\n    { \"self\", wf_gate_self },\n};\n" },
        { "tools/wavefront/wf_gates_fixtures.c", "static int wf_fx_main(int argc, char** argv)\n{\n    static const char* const names[] = {\n        \"diag\",\n    };\n}\n" },
        { ".github/workflows/9700x.yml", "name: Tests\njobs:\n  glue:\n    name: Glue\n    steps:\n      - name: Set up\n        run: |\n            'three|clang tests/ci/three.c'\n" },
        { ".github/workflows/checks.yml",
          "name: Checks\non:\n  push:\njobs:\n  one:\n    name: One\n    steps:\n      - name: Check out the tree\n      - id: x\n        name: \"Verify the link of ${{ matrix.y }}\"\n"
          "      - name: Verify the host\n        with:\n          name: Verify-artifact\n  own:\n    name: A job of its own\n    steps:\n      - name: Verify something in it\n" },
        { "src/buster/compiler/main.c", "if (is(\"test-one\"))\n" },
        { "tools/ci/tool.c", "\"--four\"\n" },
        { "tests/ci/three.c", "int main(void)\n" },
    };
    // One file written over, and what the check has to say then; the first is right.
    static const struct
    {
        Source change;
        const char* says;
    } cases[] = {
        { { "tests/ci/three.c", "int main(void)\n" }, NULL },
        { { "tools/ci/correctness.tests", "== Link one [2 CPUs]\ntest-one\n== Link two\n" }, "'Link two', a row of correctness.tests, has no entry" },
        { { "tools/ci/correctness.tests", "== Link another\ntest-one\n" }, "'Link another', a row" },
        { { "tools/ci/correctness.tests", "== Link one\nnothing\n" }, "test-one: no row" },
        { { "tools/wavefront/wf_gates.c", "    { \"self\", wf_gate_self },\n    { \"new\", wf_gate_new },\n" }, "'new', a gate of wf_gates, has no entry" },
        { { "tools/wavefront/wf_gates_fixtures.c", "static int wf_fx_main(void)\n{\n names[] = {\n \"diag\", \"more\",\n };\n" }, "'more', a fixture suite" },
        { { ".github/workflows/9700x.yml", "jobs:\n  glue:\n    steps:\n            'three|clang tests/ci/three.c'\n            'four|clang'\n" }, "'four', a fixture of 9700x.yml, has no entry" },
        { { ".github/workflows/new.yml", "jobs:\n  a:\n    steps:\n      - name: Compare two trees\n" }, "new.yml: 'Compare two trees', a step, has no entry" },
        { { ".github/workflows/new.yml", "jobs:\n  a:\n    steps:\n      - name: Restore two trees\n" }, NULL },
        { { "tests/ci/four.c", "int main(void)\n" }, "tests/ci/four.c: no workflow" },
        { { "tools/ci/tool.c", "\"--five\"\n" }, "names nothing that there is: 'tools/ci/tool.c: --four'" },
        { { "tests/inventory.txt", "linker/one\n  proves   it links\n  owner    runner\n" }, "" },
        { { "tests/inventory.txt", "linker/one\n  proves   x\n  owner    nobody\n  today    wf_gates self\n" }, "" },
        { { "tests/inventory.txt", "linker/one\n  proves   x\n  owner    ci\n  needs    luck\n  today    wf_gates self\n" }, "" },
        { { "tests/inventory.txt", "linker/one\n  owner    ci\n  proves   x\n  today    wf_gates self\n" }, "" },
        { { "tests/inventory.txt", "Linker\n  proves   x\n  owner    ci\n  today    wf_gates self\n" }, "" },
        { { "tests/inventory.txt", "" }, "" },
    };
    char root[] = "/tmp/inventory.XXXXXX";
    bool ok = mkdtemp(root) != NULL;
    char remove[PATH_MAX];
    snprintf(remove, sizeof(remove), "rm -rf %s/*", root);
    for (size_t c = 0; ok && c < sizeof(cases) / sizeof(cases[0]); c += 1)
    {
        ok = system(remove) == 0;
        for (size_t i = 0; i < sizeof(repository) / sizeof(repository[0]); i += 1)
        {
            write_source(root, repository[i].path, repository[i].text);
        }
        write_source(root, cases[c].change.path, cases[c].change.text);
        Problems problems = { .quiet = true };
        size_t counts[2];
        inventory_check(root, &problems, counts);
        ok = ok && (cases[c].says == NULL ? problems.count == 0 : problems.count != 0 && strstr(problems.last, cases[c].says) != NULL);
        if (!ok)
        {
            printf("::error::inventory's self-test, case %zu (%s): %zu problems, the last '%s'\n", c, cases[c].change.path, problems.count, problems.last);
        }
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
