// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Where a link puts some of its sections in the fixed layout (#5848): the output sections of a linker script's
// INSERT BEFORE and AFTER commands, and --symbol-ordering-file's order. Both become columns by atom that the writer's
// one permutation of the atoms reads (ExecutablePlacement, executable_bound_sections): the inserted section an atom
// goes in, and its rank among its output section's atoms. A link with neither option never comes here, and the writer
// tests one pointer.
//
// foreign_place runs once, on lane 0, on the converted link as it will be written: after section GC and the passes that
// rebuild its atoms.
//   - The script's statements are numbered in script order, and its section patterns indexed by their hashes, but for
//     the few with a wildcard. The start's code order that buster's own build passes has 2,300 names in 350 statements.
//   - Each object's name is matched once against the distinct file patterns. An object that one matches has its
//     sections' names hashed eight at a time (link_hash_names) and probed for; the first statement in script order
//     that takes a section has it, as GNU ld and lld decide.
//   - The ordered symbols' names are a hash table behind a filter that the link's symbols are tested against eight at a
//     time, so that one that isn't listed costs a lane.
//   - The placed atoms' ranks are sorted (executable_sort_ranks), and a walk along each inserted section gives its size,
//     which its ASSERTs read, and its labels' places. A `. += N` is an atom of N bytes, so that what is after it and a
//     label before it need no rule of their own.
//
// What an INSERT script may hold is checked as the option is read (foreign_place_script_valid): sections before or after
// .text, before or after .data and after .bss, of `label = .;`, `. += NUMBER;` and input descriptions without a SORT,
// an ALIGN(NUMBER), and ASSERTs that compare numbers and SIZEOFs of the inserted sections. Anything else is refused by
// name. foreign_driver.c includes this file.
#pragma once

// What an option asks to be placed: the INSERT scripts, in the order given, and the ordering file's names.
#define BUSTER_FOREIGN_PLACE_SCRIPTS 8

typedef struct ForeignPlaceRequest ForeignPlaceRequest;
struct ForeignPlaceRequest
{
    const LinkerScript* scripts[BUSTER_FOREIGN_PLACE_SCRIPTS];
    const char* paths[BUSTER_FOREIGN_PLACE_SCRIPTS];
    uint32_t script_count;
    // --symbol-ordering-file's names, in its order, and whether to warn of one the link can't order.
    String8* order;
    uint32_t order_count;
    bool ordered;
    bool quiet_order;
};

static bool foreign_place_is_label(const LinkerScriptContent* content)
{
    return content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN && !(content->name.length == 1 && content->name.pointer[0] == '.') && !content->plus &&
           !content->hidden && !content->conditional && content->expr != 0 && content->expr->kind == BUSTER_LINKER_SCRIPT_EXPR_DOT;
}

static bool foreign_place_is_gap(const LinkerScriptContent* content)
{
    return content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN && content->name.length == 1 && content->name.pointer[0] == '.' && content->plus &&
           content->expr != 0 && content->expr->kind == BUSTER_LINKER_SCRIPT_EXPR_NUMBER && content->expr->number <= INT32_MAX;
}

// The insertion point of an INSERT item, or EXECUTABLE_INSERT_COUNT for one that isn't taken.
static uint32_t foreign_place_point(const LinkerScriptItem* item)
{
    uint32_t result = EXECUTABLE_INSERT_COUNT;
    if (linker_script_name_is(item->name, ".text"))
    {
        result = item->after ? EXECUTABLE_INSERT_AFTER_TEXT : EXECUTABLE_INSERT_BEFORE_TEXT;
    }
    else if (linker_script_name_is(item->name, ".data"))
    {
        result = item->after ? EXECUTABLE_INSERT_AFTER_DATA : EXECUTABLE_INSERT_BEFORE_DATA;
    }
    else if (linker_script_name_is(item->name, ".bss") && item->after)
    {
        result = EXECUTABLE_INSERT_AFTER_BSS;
    }
    return result;
}

// An address or alignment that is absent or ALIGN of a power of two that the layout takes, whose log2 goes to `log2` if
// it is larger.
static bool foreign_place_align(const LinkerScriptExpr* expr, bool call, uint8_t* log2)
{
    const LinkerScriptExpr* number = expr;
    bool result = true;
    if (expr != 0)
    {
        const bool aligns = !call || (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL && linker_script_name_is(expr->name, "ALIGN") && expr->b == 0);
        number = call && aligns ? expr->a : expr;
        result = aligns && number != 0 && number->kind == BUSTER_LINKER_SCRIPT_EXPR_NUMBER && number->number != 0 && (number->number & (number->number - 1)) == 0 &&
                 number->number <= 1ull << BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2;
    }
    if (result && expr != 0)
    {
        const uint8_t given = (uint8_t)__builtin_ctzll(number->number);
        *log2 = given > *log2 ? given : *log2;
    }
    return result;
}

// Whether a name is an inserted section's of `script`.
static bool foreign_place_inserts(const LinkerScript* script, String8 name)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        for (uint32_t s = 0; !result && s < item->stmt_count; s += 1)
        {
            const String8 section = item->stmts[s].section.name;
            result = item->stmts[s].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && section.length == name.length && memcmp(section.pointer, name.pointer, name.length) == 0;
        }
    }
    return result;
}

// An ASSERT's operand: a number, or the SIZEOF of a section the script inserts.
static bool foreign_place_operand_valid(const LinkerScript* script, const LinkerScriptExpr* expr)
{
    return expr != 0 && (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_NUMBER ||
                         (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL && linker_script_name_is(expr->name, "SIZEOF") && foreign_place_inserts(script, expr->text)));
}

// Whether every item of an INSERT script is a form foreign_place takes; the first that isn't is reported.
static bool foreign_place_script_valid(const LinkerScript* script, const char* path)
{
    bool result = true;
    for (uint32_t i = 0; result && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        if (item->kind != BUSTER_LINKER_SCRIPT_ITEM_INSERTED)
        {
            fprintf(stderr, "link-foreign: %s: an INSERT script can hold nothing but SECTIONS { ... } INSERT commands\n", path);
            result = false;
        }
        else if (foreign_place_point(item) == EXECUTABLE_INSERT_COUNT)
        {
            fprintf(stderr, "link-foreign: %s: unsupported INSERT %s %.*s (only BEFORE or AFTER .text and .data, and AFTER .bss, are taken)\n", path,
                    item->after ? "AFTER" : "BEFORE", (int)item->name.length, item->name.pointer);
            result = false;
        }
        for (uint32_t s = 0; result && s < item->stmt_count; s += 1)
        {
            const LinkerScriptStmt* stmt = &item->stmts[s];
            const LinkerScriptSection* section = &stmt->section;
            uint8_t log2 = 0;
            if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSERT)
            {
                const LinkerScriptExpr* expr = stmt->expr;
                result = expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY ? foreign_place_operand_valid(script, expr->a) && foreign_place_operand_valid(script, expr->b) :
                                                                          foreign_place_operand_valid(script, expr);
                if (!result)
                {
                    fprintf(stderr, "link-foreign: %s: unsupported ASSERT in an INSERT script (only numbers and SIZEOFs of inserted sections, one operator, are taken)\n", path);
                }
            }
            else if (stmt->kind != BUSTER_LINKER_SCRIPT_STMT_SECTION)
            {
                fprintf(stderr, "link-foreign: %s: unsupported assignment of %.*s between an INSERT script's sections\n", path, (int)stmt->name.length, stmt->name.pointer);
                result = false;
            }
            else if (!foreign_place_align(section->address, true, &log2) || !foreign_place_align(section->align, false, &log2) || section->at != 0 || section->fill != 0 ||
                     section->phdr_count != 0 || section->info || section->name.length > BUSTER_EXECUTABLE_INSERTED_NAME_BYTES ||
                     (section->noload && foreign_place_point(item) != EXECUTABLE_INSERT_AFTER_BSS))
            {
                fprintf(stderr, "link-foreign: %s: unsupported address, type or fill of the INSERT script's section %.*s (only ALIGN of a power of two up to 2 MB, and NOLOAD after .bss, are taken)\n",
                        path, (int)section->name.length, section->name.pointer);
                result = false;
            }
            for (uint32_t c = 0; result && stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && c < section->content_count; c += 1)
            {
                const LinkerScriptContent* content = &section->contents[c];
                bool taken = foreign_place_is_label(content) || foreign_place_is_gap(content) || content->kind == BUSTER_LINKER_SCRIPT_CONTENT_INPUT;
                for (uint32_t p = 0; taken && p < content->pattern_count; p += 1)
                {
                    const String8 text = content->patterns[p].text;
                    taken = content->patterns[p].sort == 0 && memchr(text.pointer, '(', text.length) == 0;
                }
                if (!taken)
                {
                    fprintf(stderr, "link-foreign: %s: unsupported contents in the INSERT script's section %.*s (only NAME = .; . += NUMBER; and FILE(SECTION ...) without a SORT are taken)\n", path,
                            (int)section->name.length, section->name.pointer);
                    result = false;
                }
            }
        }
    }
    return result;
}

// Whether an INSERT script keeps a section from --gc-sections (KEEP), which this link's roots don't read.
static bool foreign_place_keeps(const LinkerScript* script)
{
    bool result = false;
    for (uint32_t i = 0; i < script->item_count; i += 1)
    {
        for (uint32_t s = 0; s < script->items[i].stmt_count; s += 1)
        {
            const LinkerScriptSection* section = &script->items[i].stmts[s].section;
            for (uint32_t c = 0; script->items[i].stmts[s].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && c < section->content_count; c += 1)
            {
                result = result || section->contents[c].keep;
            }
        }
    }
    return result;
}

// One statement of an inserted section, numbered from 1 in script order: its section, its content, and for an input
// description its file pattern among the distinct ones.
typedef struct ForeignPlaceStatement ForeignPlaceStatement;
struct ForeignPlaceStatement
{
    const LinkerScriptContent* content;
    uint32_t section;
    uint32_t file;
};

// A section pattern: its text, its statement, and the next one of the same hash slot's chain (0 for none).
typedef struct ForeignPlacePattern ForeignPlacePattern;
struct ForeignPlacePattern
{
    String8 text;
    uint64_t hash;
    uint32_t statement;
    uint32_t next;
};

// An ASSERT, evaluated once the sections have their sizes.
typedef struct ForeignPlaceAssert ForeignPlaceAssert;
struct ForeignPlaceAssert
{
    const LinkerScriptStmt* stmt;
    const char* path;
};

typedef struct ForeignPlacing ForeignPlacing;
struct ForeignPlacing
{
    const Foreign* foreign;
    ForeignLink* converted;
    Arena* arena;
    Arena* scratch;
    // The inserted sections in address order; by section, the point's class; each one's size once walked.
    ExecutableInserted* sections;
    uint64_t* sizes;
    uint32_t section_count;
    ForeignPlaceStatement* statements;
    uint32_t statement_count;
    ForeignPlaceAssert* asserts;
    uint32_t assert_count;
    String8* files;
    uint32_t file_count;
    // The patterns from 1, the exact ones chained by hash slot (`slots`, a power of two of them), then the wildcards.
    ForeignPlacePattern* patterns;
    uint32_t* slots;
    uint32_t slot_mask;
    uint32_t* wildcards;
    uint32_t wildcard_count;
    uint32_t* section_of;
    uint64_t* rank;
    uint32_t atom_capacity;
    bool failed;
};

static void foreign_place_memory(ForeignPlacing* place)
{
    if (!place->failed)
    {
        fprintf(stderr, "link-foreign: out of memory\n");
    }
    place->failed = true;
}

static bool foreign_place_wild(String8 text)
{
    bool result = false;
    for (uint64_t i = 0; i < text.length; i += 1)
    {
        result = result || text.pointer[i] == '*' || text.pointer[i] == '?' || text.pointer[i] == '[';
    }
    return result;
}

static const uint8_t foreign_place_classes[EXECUTABLE_INSERT_COUNT] = {
    [EXECUTABLE_INSERT_BEFORE_TEXT] = BUSTER_LINK_CLASS_TEXT,
    [EXECUTABLE_INSERT_AFTER_TEXT] = BUSTER_LINK_CLASS_TEXT,
    [EXECUTABLE_INSERT_BEFORE_DATA] = BUSTER_LINK_CLASS_DATA,
    [EXECUTABLE_INSERT_AFTER_DATA] = BUSTER_LINK_CLASS_DATA,
    [EXECUTABLE_INSERT_AFTER_BSS] = BUSTER_LINK_CLASS_BSS,
};

// The distinct index of a file pattern, adding it.
static uint32_t foreign_place_file(ForeignPlacing* place, String8 file)
{
    uint32_t result = 0;
    while (result < place->file_count && !(place->files[result].length == file.length && memcmp(place->files[result].pointer, file.pointer, file.length) == 0))
    {
        result += 1;
    }
    if (result == place->file_count)
    {
        place->files[place->file_count] = file;
        place->file_count += 1;
    }
    return result;
}

// The scripts' sections, statements, assertions and patterns, counted and then filled. The items inserted after one
// section go in with the last nearest to it, as GNU ld and lld insert each where the one before it already is; those
// before one, and an item's own sections, keep the script's order.
static void foreign_place_read(ForeignPlacing* place, const ForeignPlaceRequest* request)
{
    uint64_t sections = 0;
    uint64_t statements = 0;
    uint64_t asserts = 0;
    uint64_t patterns = 0;
    for (uint32_t f = 0; f < request->script_count; f += 1)
    {
        const LinkerScript* script = request->scripts[f];
        for (uint32_t i = 0; i < script->item_count; i += 1)
        {
            for (uint32_t s = 0; s < script->items[i].stmt_count; s += 1)
            {
                const LinkerScriptStmt* stmt = &script->items[i].stmts[s];
                const bool section = stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION;
                sections += section ? 1 : 0;
                asserts += section ? 0 : 1;
                statements += section ? stmt->section.content_count : 0;
                for (uint32_t c = 0; section && c < stmt->section.content_count; c += 1)
                {
                    patterns += stmt->section.contents[c].pattern_count;
                }
            }
        }
    }
    uint64_t slots = 16;
    while (slots < 2 * patterns)
    {
        slots *= 2;
    }
    const bool fits = sections < BUSTER_EXECUTABLE_INSERTED_SECTIONS && statements < UINT32_MAX && patterns < UINT32_MAX / 4;
    place->sections = fits ? BUSTER_ARENA_PUSH_ARRAY(place->arena, ExecutableInserted, sections + 1) : 0;
    place->sizes = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint64_t, sections + 1) : 0;
    place->statements = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, ForeignPlaceStatement, statements + 1) : 0;
    place->asserts = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, ForeignPlaceAssert, asserts + 1) : 0;
    place->files = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, String8, statements + 1) : 0;
    place->patterns = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, ForeignPlacePattern, patterns + 1) : 0;
    place->wildcards = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, patterns + 1) : 0;
    place->slots = fits ? BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, slots) : 0;
    place->slot_mask = (uint32_t)(slots - 1);
    if (!fits)
    {
        fprintf(stderr, "link-foreign: an INSERT script inserts more than %u sections\n", BUSTER_EXECUTABLE_INSERTED_SECTIONS - 1);
        place->failed = true;
    }
    else if (place->sections == 0 || place->sizes == 0 || place->statements == 0 || place->asserts == 0 || place->files == 0 || place->patterns == 0 || place->wildcards == 0 || place->slots == 0)
    {
        foreign_place_memory(place);
    }
    else
    {
        memset(place->slots, 0, slots * sizeof(*place->slots));
        // Each item's first section, from which its sections are numbered: the items that go after a section last first.
        uint32_t pattern_count = 0;
        for (uint32_t f = 0; f < request->script_count; f += 1)
        {
            const LinkerScript* script = request->scripts[f];
            for (uint32_t i = 0; i < script->item_count; i += 1)
            {
                const LinkerScriptItem* item = &script->items[i];
                const uint32_t point = foreign_place_point(item);
                uint32_t inserted = 0;
                for (uint32_t s = 0; s < item->stmt_count; s += 1)
                {
                    inserted += item->stmts[s].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION ? 1 : 0;
                }
                // Among the sections so far: at the front of the point's for AFTER, past them for BEFORE.
                uint32_t at = 0;
                while (at < place->section_count && (place->sections[at].point < point || (place->sections[at].point == point && !item->after)))
                {
                    at += 1;
                }
                memmove(place->sections + at + inserted, place->sections + at, (uint64_t)(place->section_count - at) * sizeof(*place->sections));
                for (uint32_t t = 1; t <= place->statement_count; t += 1)
                {
                    place->statements[t].section += place->statements[t].section >= at ? inserted : 0;
                }
                place->section_count += inserted;
                for (uint32_t s = 0; s < item->stmt_count; s += 1)
                {
                    const LinkerScriptStmt* stmt = &item->stmts[s];
                    if (stmt->kind != BUSTER_LINKER_SCRIPT_STMT_SECTION)
                    {
                        place->asserts[place->assert_count] = (ForeignPlaceAssert){ .stmt = stmt, .path = request->paths[f] };
                        place->assert_count += 1;
                    }
                    else
                    {
                        uint8_t log2 = 0;
                        (void)foreign_place_align(stmt->section.address, true, &log2);
                        (void)foreign_place_align(stmt->section.align, false, &log2);
                        place->sections[at] = (ExecutableInserted){ .name = stmt->section.name, .point = (uint8_t)point, .alignment_log2 = log2 };
                        for (uint32_t c = 0; c < stmt->section.content_count; c += 1)
                        {
                            const LinkerScriptContent* content = &stmt->section.contents[c];
                            place->statement_count += 1;
                            const bool input = content->kind == BUSTER_LINKER_SCRIPT_CONTENT_INPUT;
                            place->statements[place->statement_count] = (ForeignPlaceStatement){
                                .content = content,
                                .section = at,
                                .file = input ? foreign_place_file(place, content->file.length != 0 ? content->file : foreign_string("*")) : 0,
                            };
                            for (uint32_t p = 0; p < content->pattern_count; p += 1)
                            {
                                pattern_count += 1;
                                const String8 text = content->patterns[p].text;
                                const uint64_t hash = link_hash((const uint8_t*)text.pointer, text.length);
                                place->patterns[pattern_count] = (ForeignPlacePattern){ .text = text, .hash = hash, .statement = place->statement_count };
                                if (foreign_place_wild(text))
                                {
                                    place->wildcards[place->wildcard_count] = pattern_count;
                                    place->wildcard_count += 1;
                                }
                                else
                                {
                                    // Newest first: foreign_place_statement takes the least statement of the chain's matches.
                                    uint32_t* slot = &place->slots[hash & place->slot_mask];
                                    place->patterns[pattern_count].next = *slot;
                                    *slot = pattern_count;
                                }
                            }
                        }
                        at += 1;
                    }
                }
            }
        }
    }
}

// The first statement whose file pattern is in `matched` that takes a section of `name`, or 0.
static uint32_t foreign_place_statement(const ForeignPlacing* place, const uint64_t* matched, String8 name, uint64_t hash)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t p = place->slots[hash & place->slot_mask]; p != 0; p = place->patterns[p].next)
    {
        const ForeignPlacePattern* pattern = &place->patterns[p];
        const uint32_t file = place->statements[pattern->statement].file;
        const bool taken = pattern->statement < result && pattern->hash == hash && (matched[file / 64] >> (file % 64) & 1) != 0 && pattern->text.length == name.length &&
                           memcmp(pattern->text.pointer, name.pointer, name.length) == 0;
        result = taken ? pattern->statement : result;
    }
    for (uint32_t w = 0; w < place->wildcard_count; w += 1)
    {
        const ForeignPlacePattern* pattern = &place->patterns[place->wildcards[w]];
        const uint32_t file = place->statements[pattern->statement].file;
        const bool taken = pattern->statement < result && (matched[file / 64] >> (file % 64) & 1) != 0 && linker_script_glob(pattern->text, name);
        result = taken ? pattern->statement : result;
    }
    return result != UINT32_MAX ? result : 0;
}

// Whether a file pattern takes the object of `name` (foreign_place_object_name's), whose first `archive` bytes are its
// archive's path, or 0 for one of no archive: as in lld, `ARCHIVE:` takes every member of the archives it matches, and
// `:FILE` only objects of no archive.
static bool foreign_place_takes(String8 pattern, String8 name, uint64_t archive)
{
    const bool members = pattern.length != 0 && pattern.pointer[pattern.length - 1] == ':';
    const bool plain = !members && pattern.length != 0 && pattern.pointer[0] == ':';
    const String8 text = { .pointer = pattern.pointer + (plain ? 1 : 0), .length = pattern.length - (members || plain ? 1 : 0) };
    const String8 against = { .pointer = name.pointer, .length = members ? archive : name.length };
    return (!members || archive != 0) && (!plain || archive == 0) && linker_script_glob(text, against);
}

// An object's name as a script's file patterns match it: its path, or ARCHIVE:MEMBER for an archive's member.
static String8 foreign_place_object_name(ForeignPlacing* place, const ForeignObject* object, Arena* scratch)
{
    const Foreign* foreign = place->foreign;
    const ForeignInput* input = &foreign->inputs[object->input];
    String8 result = input->path;
    if (object->member != 0 && input->kind == FOREIGN_KIND_ARCHIVE && !input->lone && input->item < foreign->archive_count)
    {
        const String8 member = foreign->archives[input->item].members[object->member - 1].name;
        char* text = BUSTER_ARENA_PUSH_ARRAY(scratch, char, input->path.length + 1 + member.length + 1);
        if (text != 0)
        {
            memcpy(text, input->path.pointer, input->path.length);
            text[input->path.length] = ':';
            memcpy(text + input->path.length + 1, member.pointer, member.length);
            result = (String8){ .pointer = text, .length = input->path.length + 1 + member.length };
        }
        else
        {
            foreign_place_memory(place);
        }
    }
    return result;
}

// The inserted section and rank of every atom a statement takes: the rank's high half is the statement's number, which
// orders the section, and its low half the ordered symbols' (foreign_place_symbols), which orders a statement's atoms;
// atoms of one rank keep their order.
static void foreign_place_inputs(ForeignPlacing* place)
{
    const Foreign* foreign = place->foreign;
    const ForeignLink* converted = place->converted;
    const LinkAtoms* atoms = &converted->link.atoms;
    const uint32_t words = place->file_count / 64 + 1;
    uint64_t* matched = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint64_t, words);
    if (matched == 0)
    {
        foreign_place_memory(place);
    }
    for (uint32_t id = 1; !place->failed && id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        const ImportObject* imported = &converted->objects[id];
        const uint64_t mark = place->scratch->length;
        uint64_t any = 0;
        if (object->library == 0 && object->elf.section_count > 1)
        {
            const String8 name = foreign_place_object_name(place, object, place->scratch);
            const uint64_t path = foreign->inputs[object->input].path.length;
            const uint64_t archive = name.length != path ? path : 0;
            memset(matched, 0, words * sizeof(*matched));
            for (uint32_t f = 0; f < place->file_count; f += 1)
            {
                matched[f / 64] |= (uint64_t)foreign_place_takes(place->files[f], name, archive) << (f % 64);
                any |= matched[f / 64];
            }
        }
        if (any != 0)
        {
            const uint32_t count = object->elf.section_count;
            const uint8_t** names = BUSTER_ARENA_PUSH_ARRAY(place->scratch, const uint8_t*, count);
            uint32_t* lengths = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, count);
            uint32_t* found = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, count);
            uint64_t* hashes = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint64_t, count);
            uint32_t kept = 0;
            if (names == 0 || lengths == 0 || found == 0 || hashes == 0)
            {
                foreign_place_memory(place);
            }
            for (uint32_t s = 1; !place->failed && s < count; s += 1)
            {
                const AtomId atom = imported->section_atoms[s];
                const Elf64_Shdr header = import_section_header(&object->elf, s);
                String8 name = { 0 };
                if (atom != 0 && atom < atoms->count && place->section_of[atom] == 0 && import_section_name(&object->elf, &header, &name) && name.length <= UINT32_MAX)
                {
                    names[kept] = (const uint8_t*)name.pointer;
                    lengths[kept] = (uint32_t)name.length;
                    found[kept] = s;
                    kept += 1;
                }
            }
            if (!place->failed)
            {
                link_hash_names(names, lengths, kept, hashes);
            }
            for (uint32_t k = 0; !place->failed && k < kept; k += 1)
            {
                const String8 name = { .pointer = (char*)names[k], .length = lengths[k] };
                const uint32_t statement = foreign_place_statement(place, matched, name, hashes[k]);
                const AtomId atom = imported->section_atoms[found[k]];
                if (statement != 0)
                {
                    const uint32_t section = place->statements[statement].section;
                    const ExecutableInserted* inserted = &place->sections[section];
                    if (atoms->class[atom] != foreign_place_classes[inserted->point])
                    {
                        const String8 path = foreign->inputs[object->input].path;
                        fprintf(stderr, "link-foreign: section %.*s of %.*s can't go in the INSERT script's %.*s: it isn't %s\n", (int)name.length, name.pointer, (int)path.length, path.pointer,
                                (int)inserted->name.length, inserted->name.pointer,
                                foreign_place_classes[inserted->point] == BUSTER_LINK_CLASS_TEXT   ? "code" :
                                foreign_place_classes[inserted->point] == BUSTER_LINK_CLASS_DATA ? "initialized writable data" :
                                                                                                   "zero-filled data");
                        place->failed = true;
                    }
                    place->section_of[atom] = section + 1;
                    place->rank[atom] = (uint64_t)statement << 32;
                }
            }
        }
        arena_pop_to(place->scratch, mark);
    }
}

// Whether an atom's place among its class's is the linker's to choose: the classes whose order is what the program runs
// or whose atoms the layout packs keep it.
static bool foreign_place_orderable(uint8_t class)
{
    return !executable_class_is_ordered(class, true) && class != BUSTER_LINK_CLASS_NONE && class != BUSTER_LINK_CLASS_INIT_ARRAY && class != BUSTER_LINK_CLASS_FINI_ARRAY &&
           class != BUSTER_LINK_CLASS_PREINIT_ARRAY;
}

// --symbol-ordering-file: each listed symbol's atom, a local's too, gets its first listed symbol's place as its rank's
// low half, UINT32_MAX for the others in an inserted section, whose ranks have a high half. A name no symbol of the link
// has, and one that none of its symbols defines in an orderable section, are warned of, as lld does.
static void foreign_place_symbols(ForeignPlacing* place, const ForeignPlaceRequest* request)
{
    const Link* link = &place->converted->link;
    const uint32_t count = request->order_count;
    uint64_t slots = 64;
    while (slots < 2 * (uint64_t)count)
    {
        slots *= 2;
    }
    // A bit per hash in 32 times as many bits as names, at least 2,048: one lane in 32 passes at most.
    const uint64_t filter_bits = slots * 32;
    uint32_t* table = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, slots);
    uint32_t* filter = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, filter_bits / 32);
    uint64_t* hashes = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint64_t, (uint64_t)count + 1);
    uint8_t* seen = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint8_t, (uint64_t)count + 1);
    if (table == 0 || filter == 0 || hashes == 0 || seen == 0)
    {
        foreign_place_memory(place);
    }
    else
    {
        memset(table, 0, slots * sizeof(*table));
        memset(filter, 0, filter_bits / 8);
        memset(seen, 0, (uint64_t)count + 1);
        for (uint32_t i = 0; i < count; i += 1)
        {
            const String8 name = request->order[i];
            hashes[i] = link_hash((const uint8_t*)name.pointer, name.length);
            uint64_t slot = hashes[i] & (slots - 1);
            while (table[slot] != 0 && !(request->order[table[slot] - 1].length == name.length && memcmp(request->order[table[slot] - 1].pointer, name.pointer, name.length) == 0))
            {
                slot = (slot + 1) & (slots - 1);
            }
            // A name listed twice has its first place, and isn't warned of twice.
            seen[i] = table[slot] != 0 ? 2 : 0;
            table[slot] = table[slot] != 0 ? table[slot] : i + 1;
            const uint64_t bit = hashes[i] & (filter_bits - 1);
            filter[bit / 32] |= 1u << (bit % 32);
        }
        const __m512i bit_mask = _mm512_set1_epi64((long long)(filter_bits - 1));
        for (SymbolId first = 1; first < link->symbols.count; first += 8)
        {
            const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, link->symbols.count - first < 8 ? link->symbols.count - first : 8);
            const __m256i names = _mm256_maskz_loadu_epi32(lanes, link->symbols.name + first);
            const __mmask8 named = _mm256_mask_test_epi32_mask(lanes, names, names);
            const __m512i hash = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), named, names, link->names.hash, 8);
            const __m512i bits = _mm512_and_si512(hash, bit_mask);
            const __m256i filter_words = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), named, _mm512_srli_epi64(bits, 5), filter, 4);
            const __m256i shift = _mm256_and_si256(_mm512_cvtepi64_epi32(bits), _mm256_set1_epi32(31));
            uint32_t found = _mm256_mask_test_epi32_mask(named, _mm256_srlv_epi32(filter_words, shift), _mm256_set1_epi32(1));
            for (; found != 0; found &= found - 1)
            {
                const SymbolId symbol = first + (uint32_t)__builtin_ctz(found);
                const NameId name = link->symbols.name[symbol];
                const uint32_t length = link->names.length[name];
                uint64_t slot = link->names.hash[name] & (slots - 1);
                while (table[slot] != 0 && !(request->order[table[slot] - 1].length == length && memcmp(request->order[table[slot] - 1].pointer, link->names.bytes[name], length) == 0))
                {
                    slot = (slot + 1) & (slots - 1);
                }
                const AtomId atom = link->symbols.atom[symbol];
                const bool ordered = table[slot] != 0 && atom != 0 && foreign_place_orderable(link->atoms.class[atom]);
                if (table[slot] != 0)
                {
                    seen[table[slot] - 1] |= ordered ? 2 : 1;
                }
                if (ordered)
                {
                    const uint32_t low = (uint32_t)place->rank[atom];
                    place->rank[atom] = (place->rank[atom] >> 32 << 32) | (low == 0 || table[slot] < low ? table[slot] : low);
                }
            }
        }
        for (uint32_t i = 0; !request->quiet_order && i < count; i += 1)
        {
            if ((seen[i] & 2) == 0)
            {
                fprintf(stderr, "link-foreign: warning: symbol ordering file: %s: %.*s\n", seen[i] == 0 ? "no such symbol" : "unable to order symbol", (int)request->order[i].length,
                        request->order[i].pointer);
            }
        }
    }
}

// Gives the script's label `name` its place: `value` in `atom`.
static void foreign_place_label(ForeignPlacing* place, String8 name, AtomId atom, uint64_t value)
{
    ForeignLink* converted = place->converted;
    LinkSymbols* symbols = &converted->link.symbols;
    const uint32_t id = foreign_link_name_id(place->foreign, name);
    const SymbolId symbol = id != 0 ? converted->names[id - 1] : 0;
    // The command line refers to every label (foreign_driver_arguments), so that each has a symbol.
    if (symbol != 0)
    {
        symbols->atom[symbol] = atom;
        symbols->value[symbol] = value;
        symbols->source[symbol] = BUSTER_LINK_SOURCE_FOREIGN_OBJECT;
    }
}

// An atom of the linker's own in inserted section `section`: a gap's bytes, or none, for a label alone.
static AtomId foreign_place_add_atom(ForeignPlacing* place, uint32_t section, uint32_t statement, uint64_t size)
{
    const uint8_t class = foreign_place_classes[place->sections[section].point];
    const bool filled = size != 0 && !link_class_is_zero_fill(class);
    uint8_t* bytes = filled ? BUSTER_ARENA_PUSH_ARRAY(place->arena, uint8_t, size) : 0;
    AtomId atom = 0;
    if (!filled || bytes != 0)
    {
        if (filled)
        {
            memset(bytes, class == BUSTER_LINK_CLASS_TEXT ? BUSTER_EXECUTABLE_INT3 : 0, size);
        }
        atom = link_add_atom(&place->converted->link, class, 0, size, bytes, 0);
    }
    if (atom != 0 && atom < place->atom_capacity)
    {
        place->section_of[atom] = section + 1;
        place->rank[atom] = (uint64_t)statement << 32;
    }
    else
    {
        foreign_place_memory(place);
    }
    return atom;
}

// Each inserted section walked in its atoms' order: its size, as the layout will have it (its first atom at its own
// alignment's multiple, each other at the next multiple of its own), and its labels, each at the end of what is before
// it: the end of the atom before it, or the start of the one after it. A section with labels and no atoms has them at the
// end of the inserted section before it, where the location counter is, or in an atom of no bytes of its own.
static void foreign_place_walk(ForeignPlacing* place)
{
    LinkAtoms* atoms = &place->converted->link.atoms;
    uint32_t placed = 0;
    for (AtomId atom = 1; atom < atoms->count; atom += 1)
    {
        placed += place->section_of[atom] != 0 ? 1 : 0;
    }
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint64_t, 2 * (uint64_t)placed + 1);
    uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(place->scratch, uint32_t, 2 * (uint64_t)placed + 1);
    if (keys == 0 || order == 0)
    {
        foreign_place_memory(place);
    }
    else
    {
        uint32_t n = 0;
        for (AtomId atom = 1; atom < atoms->count; atom += 1)
        {
            if (place->section_of[atom] != 0)
            {
                // An ordered symbol's atom before the statement's others.
                const uint32_t low = (uint32_t)place->rank[atom];
                place->rank[atom] |= low == 0 ? UINT32_MAX : 0;
                keys[n] = place->rank[atom];
                order[n] = atom;
                n += 1;
            }
        }
        executable_sort_ranks(keys, order, keys + placed, order + placed, placed);
        // A section's statements have consecutive numbers, and so do its atoms' ranks: one pass over both.
        uint32_t at = 0;
        // The last atom of the inserted sections right before this one at its point, and the section walked last.
        AtomId last = 0;
        uint32_t last_section = UINT32_MAX;
        for (uint32_t first = 1; !place->failed && first <= place->statement_count;)
        {
            const uint32_t section = place->statements[first].section;
            const ExecutableInserted* inserted = &place->sections[section];
            uint32_t end = first;
            uint64_t size = 0;
            AtomId previous = 0;
            uint32_t waiting = first;
            const bool follows = last_section != UINT32_MAX && last_section + 1 == section && place->sections[last_section].point == inserted->point;
            last = follows ? last : 0;
            while (end <= place->statement_count && place->statements[end].section == section)
            {
                const LinkerScriptContent* content = place->statements[end].content;
                for (; at < placed && keys[at] >> 32 == end; at += 1)
                {
                    const AtomId atom = order[at];
                    const uint32_t log2 = executable_alignment_log2(atoms->class[atom], atoms->alignment_log2[atom], atoms->size[atom], true);
                    size = previous != 0 ? executable_align(size, 1ull << (log2 < 64 ? log2 : 0)) + atoms->size[atom] : atoms->size[atom];
                    for (; previous == 0 && waiting < end; waiting += 1)
                    {
                        if (foreign_place_is_label(place->statements[waiting].content))
                        {
                            foreign_place_label(place, place->statements[waiting].content->name, atom, 0);
                        }
                    }
                    previous = atom;
                }
                if (previous != 0 && foreign_place_is_label(content))
                {
                    foreign_place_label(place, content->name, previous, atoms->size[previous]);
                }
                end += 1;
            }
            for (; !place->failed && previous == 0 && waiting < end; waiting += 1)
            {
                if (foreign_place_is_label(place->statements[waiting].content))
                {
                    last = last != 0 && inserted->alignment_log2 == 0 ? last : foreign_place_add_atom(place, section, waiting, 0);
                    foreign_place_label(place, place->statements[waiting].content->name, last, atoms->size[last]);
                }
            }
            place->sizes[section] = size;
            last = previous != 0 ? previous : last;
            last_section = section;
            first = end;
        }
    }
}

static uint64_t foreign_place_operand(const ForeignPlacing* place, const LinkerScriptExpr* expr)
{
    uint64_t result = expr->number;
    for (uint32_t s = 0; expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL && s < place->section_count; s += 1)
    {
        const String8 name = place->sections[s].name;
        result = name.length == expr->text.length && memcmp(name.pointer, expr->text.pointer, name.length) == 0 ? place->sizes[s] : result;
    }
    return result;
}

static void foreign_place_check(ForeignPlacing* place)
{
    for (uint32_t a = 0; !place->failed && a < place->assert_count; a += 1)
    {
        const LinkerScriptStmt* stmt = place->asserts[a].stmt;
        const LinkerScriptExpr* expr = stmt->expr;
        uint64_t value = 0;
        if (expr->kind != BUSTER_LINKER_SCRIPT_EXPR_BINARY)
        {
            value = foreign_place_operand(place, expr);
        }
        else if (!linker_script_apply(expr->op, foreign_place_operand(place, expr->a), foreign_place_operand(place, expr->b), &value))
        {
            value = 0;
        }
        if (value == 0)
        {
            fprintf(stderr, "link-foreign: %s: assertion failed: %.*s\n", place->asserts[a].path, (int)stmt->text.length, stmt->text.pointer);
            place->failed = true;
        }
    }
}

// Fills `placement`, which borrows `arena`'s columns, for `converted`'s atoms, to which it adds the scripts' gaps. False,
// with the reason on standard error, for a section that can't go where a script puts it, a failed ASSERT and memory.
// Out of line, or its 20 KB are in the middle of foreign_driver_link, where few links run them.
static __attribute__((noinline)) bool foreign_place(const ForeignPlaceRequest* request, const Foreign* foreign, ForeignLink* converted, Arena* arena, ExecutablePlacement* placement)
{
    Scratch scratch = scratch_begin(arena);
    ForeignPlacing place = {
        .foreign = foreign,
        .converted = converted,
        .arena = arena,
        .scratch = scratch.arena,
    };
    foreign_place_read(&place, request);
    // Room for an atom a gap, and one a section for its labels.
    const uint64_t extra = (uint64_t)place.statement_count + place.section_count;
    const uint64_t capacity = converted->link.atoms.count + extra;
    if (!place.failed)
    {
        const bool grown = capacity < UINT32_MAX && link_reserve_atoms(&converted->link, arena, (uint32_t)extra);
        place.section_of = grown ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity) : 0;
        place.rank = place.section_of != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity) : 0;
        place.atom_capacity = (uint32_t)capacity;
        if (place.rank == 0)
        {
            foreign_place_memory(&place);
        }
    }
    if (!place.failed)
    {
        memset(place.section_of, 0, capacity * sizeof(*place.section_of));
        memset(place.rank, 0, capacity * sizeof(*place.rank));
        foreign_place_inputs(&place);
    }
    if (!place.failed && request->order_count != 0)
    {
        foreign_place_symbols(&place, request);
    }
    for (uint32_t t = 1; !place.failed && t <= place.statement_count; t += 1)
    {
        const LinkerScriptContent* content = place.statements[t].content;
        if (foreign_place_is_gap(content) && content->expr->number != 0)
        {
            (void)foreign_place_add_atom(&place, place.statements[t].section, t, content->expr->number);
        }
    }
    if (!place.failed && place.statement_count != 0)
    {
        foreign_place_walk(&place);
    }
    foreign_place_check(&place);
    if (!place.failed)
    {
        *placement = (ExecutablePlacement){
            .sections = place.sections,
            .section_count = place.section_count,
            .section_of = place.section_of,
            .rank = place.rank,
        };
    }
    scratch_end(scratch);
    return !place.failed;
}
