// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Whether two revisions make the same machine code (#6269, docs/structure.md, "The same code"):
//
//   same-code revisions DIR [BASE [HEAD [PROGRAM...]]]  builds the shipped programs of both in DIR and compares them: HEAD
//                                                       and its merge base with origin/main, unless others are named
//   same-code text PROGRAM BASE.s HEAD.s [OPTION...]    compares two assembly texts of a program
//   same-code programs BASE HEAD [--hot NAME...]        compares two linked programs
//   same-code --self-test FIXTURE.c                     plants every kind of difference in FIXTURE.c and finds it
//
//   --names FILE    old and new names, two words a line: of what another file sees, and in the texts that a program prints
//   --allow FILE    the functions that may differ; `revisions` reads HEAD's src/buster/tools/ci/same-code-allowed.txt
//   --strict        no exception at all: takes neither --names nor --allow, and leaves HEAD's list unread
//   --file          the linked programs must be the same files too, byte for byte
//
// Each shipped program is one translation unit, and clang's text of it (-S -fno-verbose-asm) names all that its object has:
// instructions, constants, tables, what each reference points to, sections, alignment, binding, visibility and the start
// functions. Assembled with the program's -march it gives the object of a direct compile, byte for byte (the self-test,
// and all five programs at 98cfd653). So two texts that agree but for their internal names are the same code. Such a name
// must stand for one name of the other text wherever it occurs. A name that another file sees, exported, weak or
// undefined, must be the same, or its new name must be in --names' file.
//
// The linked programs are compared for what a text doesn't have: the entry, the segments, the sections' flags and
// alignment, the dynamic names with their sizes, the functions that run at start and exit in their order, and each
// function's place. A function is the one of its name, or of the new name that the texts or --names have given it, never
// just the next one: two of one size that changed places are two differences. Code that only moves can cost up to 1%, so a
// hot function (src/buster/tools/dev/hot_functions.h) that has moved in its cache line or page is named, and then a
// comparison on the 9700X belongs to the change.
//
// Exit status: 0 the same, 1 different, 2 a wrong command or an input that can't be read or built. A hot function that has
// moved is reported and doesn't change it, but one that isn't in both programs exactly once does.
//
// `revisions` ends with lines of evidence for src/buster/tools/ci/receipt.c: with --strict whether the code is the same, which is
// asked of the parent with the new names, and without it where the hot functions are, which is asked of the parent as
// it is.
//
// Layout: Listing (an assembly text: listing_names finds its symbols, listing_pieces cuts it into functions and objects);
// Comparison (compare_name, compare_text, compare_line, compare_listings); Image (a linked program, compare_images);
// revisions (its jobs); the self-test; main. It is CI tooling outside the compile path and has no vector path.

#define _GNU_SOURCE
#include "../dev/dbg_obj.h"
#include "../dev/driver_flags.h"
#include "../dev/hot_functions.h"
#include "../dev/revisions.h"
#include "source_scan.h"

#include <elf.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define BUSTER_SAME_NONE UINT32_MAX
#define BUSTER_SAME_SHOWN 12u
#define BUSTER_SAME_HOT 16u

typedef struct Slice Slice;
struct Slice
{
    const char* bytes;
    size_t length;
};

static Slice slice_of(const char* text)
{
    return (Slice){ .bytes = text, .length = strlen(text) };
}

static bool slice_same(Slice a, Slice b)
{
    return a.length == b.length && memcmp(a.bytes, b.bytes, a.length) == 0;
}

static bool slice_word(Slice text, const char* word)
{
    return slice_same(text, slice_of(word));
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

__attribute__((noreturn, format(printf, 1, 2))) static void same_die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fflush(stdout);
    fprintf(stderr, "same-code: ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    va_end(arguments);
    exit(2);
}

// ---------------------------------------------------------------------------
// An assembly text
// ---------------------------------------------------------------------------

typedef struct Symbol Symbol;
struct Symbol
{
    Slice name;
    uint32_t partner; // the other text's symbol that this one stands for
    bool defined;     // it has a label, or its own storage by .comm
    bool local;
    bool seen;        // .globl or .weak: another file can see it
};

// A function with the constants before it and the jump tables behind it, or an object, or what stands between them.
typedef struct Piece Piece;
struct Piece
{
    uint32_t first;
    uint32_t count;
    Slice name;
    bool function;
};

typedef struct Listing Listing;
struct Listing
{
    const char* path;
    Text bytes;
    Slice* lines;
    size_t line_count;
    size_t line_capacity;
    Symbol* symbols;
    size_t symbol_count;
    size_t symbol_capacity;
    uint32_t* slots; // a hash table of symbols
    size_t slot_count;
    Piece* pieces;
    size_t piece_count;
    size_t piece_capacity;
};

static bool is_name_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || (unsigned char)c >= 0x80;
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static size_t name_length(Slice text)
{
    size_t length = 0;
    while (length < text.length && is_name_byte(text.bytes[length]))
    {
        length += 1;
    }
    return length;
}

static uint64_t name_hash(Slice name)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < name.length; i += 1)
    {
        hash = (hash ^ (unsigned char)name.bytes[i]) * UINT64_C(0x100000001b3);
    }
    return hash ^ (hash >> 29);
}

// The slot of `name`, or the empty one where it would go.
static size_t listing_slot(const Listing* listing, Slice name)
{
    size_t slot = name_hash(name) & (listing->slot_count - 1);
    while (listing->slots[slot] != BUSTER_SAME_NONE && !slice_same(listing->symbols[listing->slots[slot]].name, name))
    {
        slot = (slot + 1) & (listing->slot_count - 1);
    }
    return slot;
}

static uint32_t listing_find(const Listing* listing, Slice name)
{
    return listing->slots[listing_slot(listing, name)];
}

static Symbol* listing_symbol(Listing* listing, Slice name)
{
    if (2 * (listing->symbol_count + 1) > listing->slot_count)
    {
        free(listing->slots);
        listing->slot_count = listing->slot_count ? 2 * listing->slot_count : 1024;
        listing->slots = malloc(listing->slot_count * sizeof(uint32_t));
        if (!listing->slots)
        {
            same_die("out of memory");
        }
        memset(listing->slots, 0xff, listing->slot_count * sizeof(uint32_t));
        for (uint32_t i = 0; i < listing->symbol_count; i += 1)
        {
            listing->slots[listing_slot(listing, listing->symbols[i].name)] = i;
        }
    }
    const size_t slot = listing_slot(listing, name);
    if (listing->slots[slot] == BUSTER_SAME_NONE)
    {
        listing->symbols = source_grow(listing->symbols, &listing->symbol_capacity, listing->symbol_count + 1, sizeof(Symbol));
        listing->symbols[listing->symbol_count] = (Symbol){ .name = name, .partner = BUSTER_SAME_NONE };
        listing->slots[slot] = (uint32_t)listing->symbol_count;
        listing->symbol_count += 1;
    }
    return listing->symbols + listing->slots[slot];
}

// A line's directive with its dot, or nothing.
static Slice line_directive(Slice line)
{
    size_t start = 0;
    while (start < line.length && (line.bytes[start] == '\t' || line.bytes[start] == ' '))
    {
        start += 1;
    }
    const Slice rest = slice_from(line, start);
    const bool directive = start != 0 && rest.length != 0 && rest.bytes[0] == '.';
    return (Slice){ .bytes = rest.bytes, .length = directive ? name_length(rest) : 0 };
}

// The first name behind a line's directive.
static Slice line_operand(Slice line, Slice directive)
{
    size_t start = (size_t)(directive.bytes - line.bytes) + directive.length;
    while (start < line.length && (line.bytes[start] == '\t' || line.bytes[start] == ' ' || line.bytes[start] == '"'))
    {
        start += 1;
    }
    const Slice rest = slice_from(line, start);
    return (Slice){ .bytes = rest.bytes, .length = name_length(rest) };
}

// The name that a line defines, or nothing: a label starts its line and ends it with a colon.
static Slice line_label(Slice line)
{
    const size_t length = name_length(line);
    return (Slice){ .bytes = line.bytes, .length = length != 0 && length + 1 == line.length && line.bytes[length] == ':' ? length : 0 };
}

static void listing_names(Listing* listing)
{
    for (size_t i = 0; i < listing->line_count; i += 1)
    {
        const Slice line = listing->lines[i];
        const Slice label = line_label(line);
        const Slice directive = line_directive(line);
        if (label.length != 0)
        {
            listing_symbol(listing, label)->defined = true;
        }
        else if (slice_word(directive, ".globl") || slice_word(directive, ".weak"))
        {
            listing_symbol(listing, line_operand(line, directive))->seen = true;
        }
        else if (slice_word(directive, ".local"))
        {
            listing_symbol(listing, line_operand(line, directive))->local = true;
        }
        else if (slice_word(directive, ".comm") || slice_word(directive, ".set"))
        {
            Symbol* symbol = listing_symbol(listing, line_operand(line, directive));
            symbol->defined = true;
            // Storage that isn't .local is one that every file shares.
            symbol->seen = symbol->seen || (slice_word(directive, ".comm") && !symbol->local);
        }
    }
}

static bool is_setup(Slice directive)
{
    static const char* const setup[] = {
        ".section", ".text", ".data", ".bss", ".p2align", ".prefalign", ".globl", ".weak", ".hidden", ".protected", ".internal", ".local", ".addrsig", ".ident",
    };
    bool found = false;
    for (size_t i = 0; i < sizeof(setup) / sizeof(setup[0]); i += 1)
    {
        found = found || slice_word(directive, setup[i]);
    }
    return found;
}

// Cuts the text into its functions and objects, so that a difference in one doesn't hide those in the others. The setup lines
// behind a piece's end wait for the line that says whose they are: a jump table is the function's before them, a constant's
// or an object's label starts the next piece.
static void listing_pieces(Listing* listing)
{
    bool closed = true;
    bool constants = false;
    size_t waiting = SIZE_MAX;
    Piece piece = { 0 };
    for (size_t i = 0; i <= listing->line_count; i += 1)
    {
        const bool end = i == listing->line_count;
        const Slice line = end ? (Slice){ 0 } : listing->lines[i];
        const Slice directive = line_directive(line);
        const Slice label = line_label(line);
        const bool type = slice_word(directive, ".type");
        const bool setup = is_setup(directive);
        const bool table = slice_starts(label, ".LJTI");
        const bool named = piece.name.length != 0;
        const bool starts = end || (closed && !setup && !table && (type || waiting != SIZE_MAX)) || (type && named);
        if (closed && setup && waiting == SIZE_MAX)
        {
            waiting = i;
        }
        if (starts)
        {
            const size_t first = end ? i : waiting != SIZE_MAX ? waiting : i;
            piece.count = (uint32_t)first - piece.first;
            if (piece.count != 0)
            {
                listing->pieces = source_grow(listing->pieces, &listing->piece_capacity, listing->piece_count + 1, sizeof(Piece));
                listing->pieces[listing->piece_count] = piece;
                listing->piece_count += 1;
            }
            piece = (Piece){ .first = (uint32_t)first };
            closed = false;
            constants = false;
            waiting = SIZE_MAX;
        }
        else if (table)
        {
            waiting = SIZE_MAX;
        }
        if (type)
        {
            piece.name = line_operand(line, directive);
            piece.function = memmem(line.bytes, line.length, "@function", 9) != NULL;
        }
        // An object without a type, such as an entry of .init_array, ends where the next setup line stands. A function's
        // constants wait for the function.
        constants = constants || slice_starts(label, ".LCPI");
        const bool untyped = !end && !setup && !type && !constants && piece.name.length == 0 && label.length == 0;
        closed = closed || slice_word(directive, ".size") || slice_word(directive, ".comm") || untyped;
    }
}

static Listing listing_of(const char* path)
{
    Listing listing = { .path = path };
    if (!read_file(path, &listing.bytes))
    {
        same_die("there is no text to compare");
    }
    for (size_t start = 0; start < listing.bytes.length;)
    {
        const char* line = listing.bytes.bytes + start;
        const char* newline = memchr(line, '\n', listing.bytes.length - start);
        const size_t length = newline ? (size_t)(newline - line) : listing.bytes.length - start;
        const Slice text = { .bytes = line, .length = length };
        // The source file's name isn't loaded and is no part of the code.
        if (length != 0 && !slice_word(line_directive(text), ".file"))
        {
            listing.lines = source_grow(listing.lines, &listing.line_capacity, listing.line_count + 1, sizeof(Slice));
            listing.lines[listing.line_count] = text;
            listing.line_count += 1;
        }
        start += length + 1;
    }
    if (listing.line_count == 0 || listing.line_count >= BUSTER_SAME_NONE)
    {
        same_die("%s is no assembly text", path);
    }
    listing_symbol(&listing, slice_of(""));
    listing_names(&listing);
    listing_pieces(&listing);
    return listing;
}

static void listing_free(Listing* listing)
{
    free(listing->bytes.bytes);
    free(listing->lines);
    free(listing->symbols);
    free(listing->slots);
    free(listing->pieces);
    *listing = (Listing){ 0 };
}

// ---------------------------------------------------------------------------
// Two texts
// ---------------------------------------------------------------------------

typedef struct Rename Rename;
struct Rename
{
    Slice old_name;
    Slice new_name;
};

typedef struct Rules Rules;
struct Rules
{
    Text names;
    Rename* renames;
    size_t rename_count;
    size_t rename_capacity;
    Text allowed; // lines "PROGRAM/FUNCTION", each followed by its reasons
    bool strict;  // no function may differ, whatever a list says
    // What compare_listings found an internal function of the base to be called in the head, where that is another name.
    Rename* learned;
    size_t learned_count;
    size_t learned_capacity;
};

typedef struct Difference Difference;
struct Difference
{
    Slice name;
    Slice base;
    Slice head;
};

typedef struct Comparison Comparison;
struct Comparison
{
    Listing base;
    Listing head;
    const Rules* rules;
    const char* program;
    bool by_name;        // the report's second look: internal names are compared by their text, and .L labels within one piece
    int64_t size_change; // of the piece's texts by --names, which its .size line has too
    uint32_t functions;
    uint32_t objects;
    uint32_t renamed_texts;
    uint32_t allowed;
    uint32_t differences;
    Difference shown[BUSTER_SAME_SHOWN];
};

static bool is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// The words of a rules file, whose comments start with #; two a line.
static void rules_names(Rules* rules, const char* path)
{
    if (!read_file(path, &rules->names))
    {
        same_die("--names' file can't be read");
    }
    size_t line_number = 1;
    for (size_t start = 0; start < rules->names.length; line_number += 1)
    {
        const char* line = rules->names.bytes + start;
        const char* newline = memchr(line, '\n', rules->names.length - start);
        const size_t length = newline ? (size_t)(newline - line) : rules->names.length - start;
        Slice words[3] = { 0 };
        size_t count = 0;
        for (size_t i = 0; i < length && line[0] != '#';)
        {
            size_t end = i;
            while (end < length && !is_blank(line[end]))
            {
                end += 1;
            }
            if (end != i && count < 3)
            {
                words[count] = (Slice){ .bytes = line + i, .length = end - i };
                count += 1;
            }
            i = end + 1;
        }
        if (count != 0 && count != 2)
        {
            same_die("%s:%zu: a line has an old and a new name", path, line_number);
        }
        if (count == 2)
        {
            rules->renames = source_grow(rules->renames, &rules->rename_capacity, rules->rename_count + 1, sizeof(Rename));
            rules->renames[rules->rename_count] = (Rename){ .old_name = words[0], .new_name = words[1] };
            rules->rename_count += 1;
        }
        start += length + 1;
    }
}

static bool rules_allow(const Rules* rules, const char* program, Slice function)
{
    bool allowed = false;
    for (size_t start = 0; !rules->strict && !allowed && start < rules->allowed.length;)
    {
        const char* line = rules->allowed.bytes + start;
        const char* newline = memchr(line, '\n', rules->allowed.length - start);
        const size_t length = newline ? (size_t)(newline - line) : rules->allowed.length - start;
        const Slice entry = { .bytes = line, .length = length };
        const size_t prefix = strlen(program);
        allowed = slice_starts(entry, program) && length == prefix + 1 + function.length && line[prefix] == '/' && slice_same(slice_from(entry, prefix + 1), function);
        start += length + 1;
    }
    return allowed;
}

// Takes the exceptions of a tree's own list at `path`, if there is one and --allow named none. --strict leaves it unread.
static bool rules_take_list(Rules* rules, const char* path)
{
    Text allowed = { 0 };
    const bool taken = !rules->strict && rules->allowed.length == 0 && access(path, R_OK) == 0 && read_file(path, &allowed);
    if (taken)
    {
        rules->allowed = allowed;
    }
    return taken;
}

// How many functions the list lets through: its lines that aren't a comment or a reason.
static uint32_t rules_entries(const Rules* rules)
{
    uint32_t entries = 0;
    bool first = true; // of its line
    for (size_t i = 0; i < rules->allowed.length; i += 1)
    {
        const char c = rules->allowed.bytes[i];
        entries += first && c != '#' && c != ' ' && c != '\n' ? 1 : 0;
        first = c == '\n';
    }
    return entries;
}

// Whether `base` becomes `head` when every old name in it becomes its new one.
static bool same_renamed(const Rules* rules, Slice base, Slice head)
{
    size_t h = 0;
    bool same = true;
    for (size_t b = 0; same && b < base.length;)
    {
        const Rename* rename = NULL;
        for (size_t i = 0; rename == NULL && i < rules->rename_count; i += 1)
        {
            const Slice old_name = rules->renames[i].old_name;
            rename = b + old_name.length <= base.length && memcmp(base.bytes + b, old_name.bytes, old_name.length) == 0 ? rules->renames + i : NULL;
        }
        const Slice piece = rename != NULL ? rename->new_name : (Slice){ .bytes = base.bytes + b, .length = 1 };
        same = h + piece.length <= head.length && memcmp(head.bytes + h, piece.bytes, piece.length) == 0;
        h += piece.length;
        b += rename != NULL ? rename->old_name.length : 1;
    }
    return same && h == head.length;
}

// Whether --names gives `base` the new name `head`.
static bool has_new_name(const Rules* rules, Slice base, Slice head)
{
    bool found = false;
    for (size_t i = 0; !found && i < rules->rename_count; i += 1)
    {
        found = slice_same(rules->renames[i].old_name, base) && slice_same(rules->renames[i].new_name, head);
    }
    return found;
}

static bool symbol_internal(const Symbol* symbol)
{
    return (symbol->defined || symbol->local) && !symbol->seen;
}

// Whether two names stand for the same thing: internal ones for each other alone, others by their text or its new name.
static bool compare_name(Comparison* c, Slice base, Slice head)
{
    const uint32_t b = listing_find(&c->base, base);
    const uint32_t h = listing_find(&c->head, head);
    const bool base_internal = b != BUSTER_SAME_NONE && symbol_internal(c->base.symbols + b);
    const bool head_internal = h != BUSTER_SAME_NONE && symbol_internal(c->head.symbols + h);
    bool same = false;
    if (base_internal && head_internal && c->by_name && (!slice_starts(base, ".L") || !slice_starts(head, ".L")))
    {
        same = slice_same(base, head);
    }
    else if (base_internal && head_internal)
    {
        Symbol* base_symbol = c->base.symbols + b;
        Symbol* head_symbol = c->head.symbols + h;
        if (base_symbol->partner == BUSTER_SAME_NONE && head_symbol->partner == BUSTER_SAME_NONE)
        {
            base_symbol->partner = h;
            head_symbol->partner = b;
        }
        same = base_symbol->partner == h && head_symbol->partner == b;
    }
    else if (!base_internal && !head_internal)
    {
        same = slice_same(base, head) || has_new_name(c->rules, base, head);
    }
    return same;
}

// A section's name ends in its function's or object's with -ffunction-sections.
static bool compare_section(Comparison* c, Slice base, Slice head)
{
    size_t suffix[2] = { 0, 0 };
    const Slice names[2] = { base, head };
    const Listing* listings[2] = { &c->base, &c->head };
    for (int arm = 0; arm < 2; arm += 1)
    {
        for (size_t i = 1; suffix[arm] == 0 && i < names[arm].length; i += 1)
        {
            const uint32_t symbol = names[arm].bytes[i - 1] == '.' ? listing_find(listings[arm], slice_from(names[arm], i)) : BUSTER_SAME_NONE;
            suffix[arm] = symbol != BUSTER_SAME_NONE && symbol_internal(listings[arm]->symbols + symbol) ? i : 0;
        }
    }
    bool same = false;
    if (suffix[0] != 0 && suffix[1] != 0)
    {
        same = slice_same((Slice){ .bytes = base.bytes, .length = suffix[0] }, (Slice){ .bytes = head.bytes, .length = suffix[1] }) &&
               compare_name(c, slice_from(base, suffix[0]), slice_from(head, suffix[1]));
    }
    else if (suffix[0] == 0 && suffix[1] == 0)
    {
        same = slice_same(base, head) || same_renamed(c->rules, base, head);
    }
    return same;
}

// The length of the quoted text at the start of `text`, its quotes included.
static size_t quoted_length(Slice text)
{
    size_t length = 1;
    while (length < text.length && text.bytes[length] != '"')
    {
        length += text.bytes[length] == '\\' ? 2 : 1;
    }
    return length < text.length ? length + 1 : text.length;
}

static bool compare_line(Comparison* c, Slice base, Slice head)
{
    const Slice directive = line_directive(base);
    const bool section = slice_word(directive, ".section");
    const bool size = slice_word(directive, ".size");
    bool same = slice_same(directive, line_directive(head));
    // An instruction's and a directive's first word, a register, a mask's {z} and what follows an @ are no symbols, whatever
    // functions are called.
    bool plain = line_label(base).length == 0;
    bool first_operand = true;
    size_t b = 0;
    size_t h = 0;
    while (same && b < base.length && h < head.length)
    {
        const Slice rest_base = slice_from(base, b);
        const Slice rest_head = slice_from(head, h);
        const char x = rest_base.bytes[0];
        const char y = rest_head.bytes[0];
        if (x == '"' && y == '"')
        {
            const Slice text_base = { .bytes = rest_base.bytes, .length = quoted_length(rest_base) };
            const Slice text_head = { .bytes = rest_head.bytes, .length = quoted_length(rest_head) };
            if (!slice_same(text_base, text_head))
            {
                same = same_renamed(c->rules, text_base, text_head);
                c->renamed_texts += same ? 1 : 0;
                c->size_change += (int64_t)text_head.length - (int64_t)text_base.length;
            }
            b += text_base.length;
            h += text_head.length;
            plain = false;
        }
        else if (is_name_byte(x) && is_name_byte(y))
        {
            const Slice name_base = { .bytes = rest_base.bytes, .length = name_length(rest_base) };
            const Slice name_head = { .bytes = rest_head.bytes, .length = name_length(rest_head) };
            if (is_digit(x) && size && c->size_change != 0)
            {
                same = strtoll(name_base.bytes, NULL, 0) + c->size_change == strtoll(name_head.bytes, NULL, 0);
            }
            else if (plain || is_digit(x))
            {
                same = slice_same(name_base, name_head);
            }
            else if (section && first_operand)
            {
                same = compare_section(c, name_base, name_head);
            }
            else
            {
                same = compare_name(c, name_base, name_head);
            }
            first_operand = first_operand && plain;
            b += name_base.length;
            h += name_head.length;
            plain = false;
        }
        else
        {
            same = x == y;
            plain = x == '%' || x == '@' || x == '{' || (plain && (x == '\t' || x == ' '));
            b += 1;
            h += 1;
        }
    }
    return same && b == base.length && h == head.length;
}

static void compare_piece(Comparison* c, const Piece* base, const Piece* head)
{
    const Slice nothing = { .bytes = "(nothing)", .length = 9 };
    Difference difference = { .name = base->name };
    bool same = base->count == head->count && base->function == head->function;
    const uint32_t count = base->count > head->count ? base->count : head->count;
    c->size_change = 0;
    bool looking = true;
    for (uint32_t i = 0; looking && i < count; i += 1)
    {
        const Slice line_base = i < base->count ? c->base.lines[base->first + i] : nothing;
        const Slice line_head = i < head->count ? c->head.lines[head->first + i] : nothing;
        looking = i < base->count && i < head->count && compare_line(c, line_base, line_head);
        if (!looking)
        {
            same = false;
            difference.base = line_base;
            difference.head = line_head;
        }
    }
    if (!same)
    {
        if (c->differences < BUSTER_SAME_SHOWN)
        {
            c->shown[c->differences] = difference;
        }
        c->differences += 1;
    }
}

static void print_line(const char* label, Slice line)
{
    size_t start = 0;
    while (start < line.length && is_blank(line.bytes[start]))
    {
        start += 1;
    }
    const size_t length = line.length - start > 150 ? 150 : line.length - start;
    printf("      %s %.*s\n", label, (int)length, line.bytes + start);
}

static void print_differences(const Comparison* c, uint32_t count)
{
    for (uint32_t i = 0; i < count && i < BUSTER_SAME_SHOWN; i += 1)
    {
        const Difference d = c->shown[i];
        printf("    %.*s\n", d.name.length ? (int)d.name.length : 9, d.name.length ? d.name.bytes : "(unnamed)");
        print_line("base", d.base);
        print_line("head", d.head);
    }
    if (count > BUSTER_SAME_SHOWN)
    {
        printf("    and %u more\n", count - BUSTER_SAME_SHOWN);
    }
}

// The piece that defines `name`, or none.
static uint32_t* listing_places(const Listing* listing)
{
    uint32_t* places = malloc(listing->symbol_count * sizeof(uint32_t));
    if (!places)
    {
        same_die("out of memory");
    }
    memset(places, 0xff, listing->symbol_count * sizeof(uint32_t));
    for (uint32_t i = 0; i < listing->piece_count; i += 1)
    {
        const uint32_t symbol = listing->pieces[i].name.length != 0 ? listing_find(listing, listing->pieces[i].name) : BUSTER_SAME_NONE;
        if (symbol != BUSTER_SAME_NONE)
        {
            places[symbol] = i;
        }
    }
    return places;
}

static void forget_partners(Listing* listing)
{
    for (size_t i = 0; i < listing->symbol_count; i += 1)
    {
        listing->symbols[i].partner = BUSTER_SAME_NONE;
    }
}

// What changed, with each function and object beside the one of the same name: for a report on revisions whose functions
// aren't the same ones, where the order pairs nothing.
static void report_by_name(Comparison* c)
{
    uint32_t* base_places = listing_places(&c->base);
    uint32_t* head_places = listing_places(&c->head);
    uint32_t only_base = 0;
    uint32_t only_head = 0;
    c->by_name = true;
    c->differences = 0;
    for (size_t i = 0; i < c->base.piece_count; i += 1)
    {
        const Piece* piece = c->base.pieces + i;
        const bool named = piece->name.length != 0 && !slice_starts(piece->name, ".L");
        const uint32_t symbol = named ? listing_find(&c->head, piece->name) : BUSTER_SAME_NONE;
        const uint32_t place = symbol != BUSTER_SAME_NONE ? head_places[symbol] : BUSTER_SAME_NONE;
        only_base += named && place == BUSTER_SAME_NONE ? 1 : 0;
        if (place != BUSTER_SAME_NONE)
        {
            forget_partners(&c->base);
            forget_partners(&c->head);
            compare_piece(c, piece, c->head.pieces + place);
        }
    }
    for (size_t i = 0; i < c->head.piece_count; i += 1)
    {
        const Piece* piece = c->head.pieces + i;
        const bool named = piece->name.length != 0 && !slice_starts(piece->name, ".L");
        const uint32_t symbol = named ? listing_find(&c->base, piece->name) : BUSTER_SAME_NONE;
        only_head += named && (symbol == BUSTER_SAME_NONE || base_places[symbol] == BUSTER_SAME_NONE) ? 1 : 0;
    }
    printf("  by name: %u functions and objects changed, %u are in base alone, %u in head alone\n", c->differences, only_base, only_head);
    print_differences(c, c->differences);
    free(base_places);
    free(head_places);
}

static Slice slice_kept(Slice text)
{
    char* bytes = malloc(text.length + 1);
    if (!bytes)
    {
        same_die("out of memory");
    }
    memcpy(bytes, text.bytes, text.length);
    bytes[text.length] = 0;
    return (Slice){ .bytes = bytes, .length = text.length };
}

static void rules_forget(Rules* rules)
{
    for (size_t i = 0; i < rules->learned_count; i += 1)
    {
        free((char*)rules->learned[i].old_name.bytes);
        free((char*)rules->learned[i].new_name.bytes);
    }
    rules->learned_count = 0;
}

// The new names of the base's functions, for the comparison of the linked programs.
static void rules_learn(Rules* rules, const Comparison* c)
{
    rules_forget(rules);
    for (size_t i = 0; i < c->base.piece_count; i += 1)
    {
        const Piece* piece = c->base.pieces + i;
        const Symbol* symbol = piece->function ? c->base.symbols + listing_find(&c->base, piece->name) : NULL;
        const Symbol* partner = symbol != NULL && symbol->partner != BUSTER_SAME_NONE ? c->head.symbols + symbol->partner : NULL;
        if (partner != NULL && !slice_same(symbol->name, partner->name))
        {
            rules->learned = source_grow(rules->learned, &rules->learned_capacity, rules->learned_count + 1, sizeof(Rename));
            rules->learned[rules->learned_count] = (Rename){ .old_name = slice_kept(symbol->name), .new_name = slice_kept(partner->name) };
            rules->learned_count += 1;
        }
    }
}

static bool compare_listings(const char* program, const char* base, const char* head, Rules* rules, bool quiet)
{
    Comparison c = { .base = listing_of(base), .head = listing_of(head), .rules = rules, .program = program };
    const size_t pieces = c.base.piece_count < c.head.piece_count ? c.base.piece_count : c.head.piece_count;
    for (size_t i = 0; i < pieces; i += 1)
    {
        const Piece* piece = c.base.pieces + i;
        c.functions += piece->function ? 1 : 0;
        c.objects += piece->function ? 0 : 1;
        if (piece->function && rules_allow(rules, program, piece->name))
        {
            c.allowed += 1;
        }
        else
        {
            compare_piece(&c, piece, c.head.pieces + i);
        }
    }
    const bool same = c.differences == 0 && c.base.piece_count == c.head.piece_count;
    rules_learn(rules, &c);
    if (!quiet && same)
    {
        printf("%s: the same code: %u functions and %u other pieces", program, c.functions, c.objects);
        if (c.renamed_texts != 0)
        {
            printf(", %u texts with new names", c.renamed_texts);
        }
        printf(c.allowed ? ", %u functions that may differ\n" : "\n", c.allowed);
        // What a list lets through isn't compared at all, so it is named each time.
        for (size_t i = 0; c.allowed != 0 && i < pieces; i += 1)
        {
            const Slice name = c.base.pieces[i].name;
            if (c.base.pieces[i].function && rules_allow(rules, program, name))
            {
                printf("  not compared: %.*s\n", (int)name.length, name.bytes);
            }
        }
    }
    else if (!quiet && c.base.piece_count == c.head.piece_count && c.differences <= pieces / 8)
    {
        printf("%s: different code: %u of %zu functions and other pieces\n", program, c.differences, pieces);
        print_differences(&c, c.differences);
    }
    else if (!quiet)
    {
        printf("%s: different code: %zu functions and other pieces became %zu\n", program, c.base.piece_count, c.head.piece_count);
        report_by_name(&c);
    }
    listing_free(&c.base);
    listing_free(&c.head);
    return same;
}

// ---------------------------------------------------------------------------
// Two linked programs
// ---------------------------------------------------------------------------

typedef struct Function Function;
struct Function
{
    uint64_t address;
    uint64_t size;
    const char* name;
    bool another; // of an address that has a function before it here
    bool taken;   // the partner of one of the other program's
};

typedef struct Image Image;
struct Image
{
    const char* path;
    Text bytes;
    const Elf64_Ehdr* header;
    const Elf64_Phdr* segments;
    const Elf64_Shdr* sections;
    const char* section_names;
    Function* functions; // by address
    size_t function_count;
    size_t function_capacity;
    uint32_t* by_name; // the functions' order by name, then address
};

static const void* image_at(const Image* image, uint64_t offset, uint64_t size, uint64_t alignment)
{
    if (offset > image->bytes.length || size > image->bytes.length - offset || offset % alignment != 0)
    {
        same_die("%s: a table lies outside the file", image->path);
    }
    return image->bytes.bytes + offset;
}

static int function_order(const void* a, const void* b)
{
    const Function* x = a;
    const Function* y = b;
    int order = x->address < y->address ? -1 : x->address > y->address ? 1 : 0;
    order = order != 0 ? order : x->size > y->size ? -1 : x->size < y->size ? 1 : 0;
    return order != 0 ? order : strcmp(x->name, y->name);
}

static int by_name_order(const void* a, const void* b, void* functions)
{
    const uint32_t x = *(const uint32_t*)a;
    const uint32_t y = *(const uint32_t*)b;
    const int order = strcmp(((const Function*)functions)[x].name, ((const Function*)functions)[y].name);
    return order != 0 ? order : x < y ? -1 : x > y ? 1 : 0;
}

static const char* image_string(const Image* image, const Elf64_Shdr* table, uint32_t offset)
{
    const char* strings = image_at(image, table->sh_offset, table->sh_size, 1);
    if (offset >= table->sh_size || memchr(strings + offset, 0, table->sh_size - offset) == NULL)
    {
        same_die("%s: a name lies outside its table", image->path);
    }
    return strings + offset;
}

static Image image_of(const char* path)
{
    Image image = { .path = path };
    if (!read_file(path, &image.bytes))
    {
        same_die("there is no program to compare");
    }
    const Elf64_Ehdr* header = image_at(&image, 0, sizeof(Elf64_Ehdr), 1);
    if (memcmp(header->e_ident, ELFMAG, SELFMAG) != 0 || header->e_ident[EI_CLASS] != ELFCLASS64 || header->e_ident[EI_DATA] != ELFDATA2LSB ||
        (header->e_type != ET_EXEC && header->e_type != ET_DYN) || header->e_shentsize != sizeof(Elf64_Shdr) || header->e_shstrndx >= header->e_shnum)
    {
        same_die("%s is no linked program for x86-64", path);
    }
    image.header = header;
    image.segments = image_at(&image, header->e_phoff, (uint64_t)header->e_phnum * sizeof(Elf64_Phdr), 8);
    image.sections = image_at(&image, header->e_shoff, (uint64_t)header->e_shnum * sizeof(Elf64_Shdr), 8);
    for (uint32_t s = 0; s < header->e_shnum; s += 1)
    {
        const Elf64_Shdr* table = image.sections + s;
        const bool symbols = table->sh_type == SHT_SYMTAB && table->sh_link < header->e_shnum;
        const Elf64_Sym* symbol = symbols ? image_at(&image, table->sh_offset, table->sh_size, 8) : NULL;
        for (uint64_t i = 0; symbols && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
        {
            if (ELF64_ST_TYPE(symbol[i].st_info) == STT_FUNC && symbol[i].st_shndx != SHN_UNDEF)
            {
                image.functions = source_grow(image.functions, &image.function_capacity, image.function_count + 1, sizeof(Function));
                image.functions[image.function_count] =
                    (Function){ .address = symbol[i].st_value, .size = symbol[i].st_size, .name = image_string(&image, image.sections + table->sh_link, symbol[i].st_name) };
                image.function_count += 1;
            }
        }
    }
    if (image.function_count == 0)
    {
        same_die("%s names no function", path);
    }
    qsort(image.functions, image.function_count, sizeof(Function), function_order);
    image.by_name = malloc(image.function_count * sizeof(uint32_t));
    if (!image.by_name)
    {
        same_die("out of memory");
    }
    for (size_t i = 0; i < image.function_count; i += 1)
    {
        image.functions[i].another = i != 0 && image.functions[i].address == image.functions[i - 1].address;
        image.by_name[i] = (uint32_t)i;
    }
    qsort_r(image.by_name, image.function_count, sizeof(uint32_t), by_name_order, image.functions);
    return image;
}

static void image_free(Image* image)
{
    free(image->bytes.bytes);
    free(image->functions);
    free(image->by_name);
    *image = (Image){ 0 };
}

__attribute__((format(printf, 3, 4))) static bool image_differs(bool quiet, bool differs, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    if (differs && !quiet)
    {
        printf("    ");
        vprintf(format, arguments);
        printf("\n");
    }
    va_end(arguments);
    return differs;
}

static uint32_t image_loaded(const Image* image, uint32_t section)
{
    uint32_t next = section;
    while (next < image->header->e_shnum && (image->sections[next].sh_flags & SHF_ALLOC) == 0)
    {
        next += 1;
    }
    return next;
}

// The names that the loader and other files see (.dynsym), each found in the other program with its binding, type,
// visibility and size. A static program has none.
static bool images_dynamic_differ(const Image* a, const Image* b, bool quiet)
{
    bool differ = false;
    for (uint32_t s = 0; s < a->header->e_shnum; s += 1)
    {
        const Elf64_Shdr* table = a->sections + s;
        const bool dynamic = table->sh_type == SHT_DYNSYM && table->sh_link < a->header->e_shnum;
        const Elf64_Sym* symbol = dynamic ? image_at(a, table->sh_offset, table->sh_size, 8) : NULL;
        for (uint64_t i = 1; dynamic && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
        {
            const char* name = image_string(a, a->sections + table->sh_link, symbol[i].st_name);
            bool found = false;
            for (uint32_t t = 0; !found && t < b->header->e_shnum; t += 1)
            {
                const Elf64_Shdr* other = b->sections + t;
                const bool read = other->sh_type == SHT_DYNSYM && other->sh_link < b->header->e_shnum;
                const Elf64_Sym* candidate = read ? image_at(b, other->sh_offset, other->sh_size, 8) : NULL;
                for (uint64_t k = 1; read && !found && k < other->sh_size / sizeof(Elf64_Sym); k += 1)
                {
                    found = candidate[k].st_info == symbol[i].st_info && candidate[k].st_other == symbol[i].st_other && candidate[k].st_size == symbol[i].st_size &&
                            (candidate[k].st_shndx == SHN_UNDEF) == (symbol[i].st_shndx == SHN_UNDEF) &&
                            strcmp(image_string(b, b->sections + other->sh_link, candidate[k].st_name), name) == 0;
                }
            }
            differ = image_differs(quiet, !found, "%s has the dynamic name %s, and %s doesn't have it so", a->path, name, b->path) || differ;
        }
    }
    return differ;
}

// How the functions lie: how many moved at all, in their cache line and in their page, and which of the hot ones did.
typedef struct Moves Moves;
struct Moves
{
    size_t moved;
    size_t in_line;
    size_t in_page;
    size_t hot;
    size_t unseen; // hot functions that aren't in both programs, each exactly once
};

static size_t image_count(const Image* image, const char* name)
{
    size_t count = 0;
    for (size_t i = 0; i < image->function_count; i += 1)
    {
        count += strcmp(image->functions[i].name, name) == 0 ? 1 : 0;
    }
    return count;
}

// Where a hot function is in both programs. It has to be in each exactly once, under its name or the new one that the texts have
// proved: of one that isn't there, nobody could say that it didn't move. PROGRAM, if there is one, is for its line of evidence.
static bool image_hot(const Image* a, const Image* b, Function* const* partners, const char* name, const char* program, bool quiet, Moves* moves)
{
    size_t at = 0;
    while (at < a->function_count && strcmp(a->functions[at].name, name) != 0)
    {
        at += 1;
    }
    const size_t before = image_count(a, name);
    const Function* p = before != 0 ? a->functions + at : NULL;
    const Function* q = before != 0 ? partners[at] : NULL;
    const size_t after = image_count(b, q != NULL ? q->name : name);
    const bool found = before == 1 && after == 1 && q != NULL;
    if (found)
    {
        const bool in_line = p->address % 64 != q->address % 64;
        const bool in_page = p->address % 4096 != q->address % 4096;
        moves->hot += in_line || in_page ? 1 : 0;
        if (!quiet)
        {
            printf("    hot function %s: %#lx became %#lx, %s\n", name, (unsigned long)p->address, (unsigned long)q->address,
                   in_line ? "at another place of its line" : in_page ? "at another place of its page" : "at the same place of line and page");
        }
        if (program != NULL)
        {
            printf("evidence result hot %s %s %s %#lx %#lx\n", program, name, in_line || in_page ? "moved" : "stays", (unsigned long)p->address, (unsigned long)q->address);
        }
    }
    else
    {
        moves->unseen += 1;
        image_differs(quiet, true, "hot function %s is in the base %zu times and in the head %zu times, not once in each", name, before, after);
    }
    return found;
}

static Function* image_function(const Image* image, uint64_t address)
{
    Function* found = NULL;
    for (size_t i = 0; found == NULL && i < image->function_count; i += 1)
    {
        found = image->functions[i].address == address ? image->functions + i : NULL;
    }
    return found;
}

// The name in the head of the base's function `name`.
static const char* image_new_name(const Rules* rules, const char* name)
{
    const char* result = name;
    const Slice old_name = slice_of(name);
    for (size_t i = 0; result == name && i < rules->learned_count; i += 1)
    {
        result = slice_same(rules->learned[i].old_name, old_name) ? rules->learned[i].new_name.bytes : name;
    }
    return result;
}

static bool image_renamed(const Rules* rules, const char* name, const char* other)
{
    return strcmp(name, other) == 0 || has_new_name(rules, slice_of(name), slice_of(other));
}

// The base's functions' partners in the head, each of the base's name or of its new one. Several files of the C library
// have a static function of one name: the first one here is the first one there.
static Function** image_partners(const Image* a, const Image* b, const Rules* rules)
{
    Function** partners = calloc(a->function_count, sizeof(Function*));
    if (!partners)
    {
        same_die("out of memory");
    }
    for (size_t i = 0; i < a->function_count; i += 1)
    {
        const char* name = image_new_name(rules, a->functions[i].name);
        size_t low = 0;
        size_t high = b->function_count;
        while (low < high)
        {
            const size_t middle = low + (high - low) / 2;
            const bool before = strcmp(b->functions[b->by_name[middle]].name, name) < 0;
            low = before ? middle + 1 : low;
            high = before ? high : middle;
        }
        for (size_t k = low; partners[i] == NULL && k < b->function_count && strcmp(b->functions[b->by_name[k]].name, name) == 0; k += 1)
        {
            Function* candidate = b->functions + b->by_name[k];
            partners[i] = candidate->taken ? NULL : candidate;
        }
        // --names' new names are few, and the C library's names are found above.
        for (size_t r = 0; partners[i] == NULL && r < rules->rename_count; r += 1)
        {
            for (size_t k = 0; partners[i] == NULL && k < b->function_count; k += 1)
            {
                Function* candidate = b->functions + k;
                partners[i] = !candidate->taken && strcmp(candidate->name, a->functions[i].name) != 0 && image_renamed(rules, a->functions[i].name, candidate->name) ? candidate : NULL;
            }
        }
        if (partners[i] != NULL)
        {
            partners[i]->taken = true;
        }
    }
    return partners;
}

// Whether `there` is where the base's function at `here` is now.
static bool image_same_target(const Image* a, const Image* b, Function* const* partners, uint64_t here, uint64_t there)
{
    const Function* function = image_function(a, here);
    const Function* partner = function != NULL ? partners[function - a->functions] : NULL;
    return partner != NULL ? partner->address == there : function == NULL && image_function(b, there) == NULL && here == there;
}

// What the loaded program has at an address of an array of calls: an address of its own, or a symbol that the loader looks
// up, and an offset.
typedef struct Target Target;
struct Target
{
    const char* symbol;
    uint64_t value;
};

static Target image_target(const Image* image, uint64_t address)
{
    Target target = { 0 };
    bool found = false;
    for (uint32_t s = 0; !found && s < image->header->e_shnum; s += 1)
    {
        const Elf64_Shdr* table = image->sections + s;
        const bool read = table->sh_type == SHT_RELA && (table->sh_flags & SHF_ALLOC) != 0;
        const Elf64_Rela* relocation = read ? image_at(image, table->sh_offset, table->sh_size, 8) : NULL;
        for (uint64_t i = 0; read && !found && i < table->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            found = relocation[i].r_offset <= address + 7 && address <= relocation[i].r_offset + 7;
            const uint64_t type = found ? ELF64_R_TYPE(relocation[i].r_info) : 0;
            target.value = found ? (uint64_t)relocation[i].r_addend : 0;
            if (found && type == R_X86_64_64 && relocation[i].r_offset == address && table->sh_link < image->header->e_shnum)
            {
                const Elf64_Shdr* symbols = image->sections + table->sh_link;
                const uint64_t index = ELF64_R_SYM(relocation[i].r_info);
                const Elf64_Sym* symbol = image_at(image, symbols->sh_offset + index * sizeof(Elf64_Sym), sizeof(Elf64_Sym), 8);
                target.symbol = symbols->sh_link < image->header->e_shnum ? image_string(image, image->sections + symbols->sh_link, symbol->st_name) : "";
            }
            else if (found && (type != R_X86_64_RELATIVE || relocation[i].r_offset != address))
            {
                same_die("%s: an array of calls has a relocation of type %lu, which this tool can't compare yet", image->path, (unsigned long)type);
            }
        }
    }
    for (uint32_t i = 0; !found && i < image->header->e_phnum; i += 1)
    {
        const Elf64_Phdr* segment = image->segments + i;
        found = segment->p_type == PT_LOAD && address >= segment->p_vaddr && address + 8 <= segment->p_vaddr + segment->p_filesz;
        if (found)
        {
            memcpy(&target.value, image_at(image, segment->p_offset + (address - segment->p_vaddr), 8, 1), 8);
        }
    }
    return target;
}

// EVIDENCE is the program's name for lines of evidence, or null.
static bool compare_images(const char* base_path, const char* head_path, const Rules* rules, const char* const* hot, size_t hot_count, const char* evidence, bool same_file, bool quiet, Moves* moves)
{
    Image a = image_of(base_path);
    Image b = image_of(head_path);
    Function** partners = image_partners(&a, &b, rules);
    const Elf64_Ehdr* x = a.header;
    const Elf64_Ehdr* y = b.header;
    bool differ = image_differs(quiet, x->e_type != y->e_type || x->e_machine != y->e_machine || x->e_flags != y->e_flags, "the ELF headers' type, machine or flags differ");
    differ = image_differs(quiet, !image_same_target(&a, &b, partners, x->e_entry, y->e_entry), "the entry is another function") || differ;
    differ = image_differs(quiet, x->e_phnum != y->e_phnum, "%u segments became %u", x->e_phnum, y->e_phnum) || differ;
    for (uint32_t i = 0; i < x->e_phnum && i < y->e_phnum; i += 1)
    {
        const Elf64_Phdr* p = a.segments + i;
        const Elf64_Phdr* q = b.segments + i;
        differ = image_differs(quiet, p->p_type != q->p_type || p->p_flags != q->p_flags || p->p_align != q->p_align,
                               "segment %u: type %#x flags %u align %#lx became type %#x flags %u align %#lx", i, p->p_type, p->p_flags, (unsigned long)p->p_align, q->p_type,
                               q->p_flags, (unsigned long)q->p_align) ||
                 differ;
        differ = image_differs(quiet, p->p_type == PT_TLS && q->p_type == PT_TLS && (p->p_memsz != q->p_memsz || p->p_filesz != q->p_filesz),
                               "thread-local storage: %lu bytes became %lu", (unsigned long)p->p_memsz, (unsigned long)q->p_memsz) ||
                 differ;
    }
    uint32_t i = image_loaded(&a, 0);
    uint32_t k = image_loaded(&b, 0);
    while (i < x->e_shnum && k < y->e_shnum)
    {
        const Elf64_Shdr* p = a.sections + i;
        const Elf64_Shdr* q = b.sections + k;
        const char* name = image_string(&a, a.sections + x->e_shstrndx, p->sh_name);
        const char* other = image_string(&b, b.sections + y->e_shstrndx, q->sh_name);
        differ = image_differs(quiet, strcmp(name, other) != 0 || p->sh_type != q->sh_type || p->sh_flags != q->sh_flags || p->sh_addralign != q->sh_addralign,
                               "section %s: type %#x flags %#lx align %lu became %s: type %#x flags %#lx align %lu", name, p->sh_type, (unsigned long)p->sh_flags,
                               (unsigned long)p->sh_addralign, other, q->sh_type, (unsigned long)q->sh_flags, (unsigned long)q->sh_addralign) ||
                 differ;
        const bool calls = p->sh_type == SHT_INIT_ARRAY || p->sh_type == SHT_FINI_ARRAY || p->sh_type == SHT_PREINIT_ARRAY;
        // What lld puts behind the relocated data up to the page's end has no contents: it says where the page ends.
        const bool padding = strcmp(name, ".relro_padding") == 0;
        const bool resized = (calls || p->sh_type == SHT_NOBITS) && !padding && p->sh_size != q->sh_size;
        differ = image_differs(quiet, resized, "section %s: %lu bytes became %lu", name, (unsigned long)p->sh_size, (unsigned long)q->sh_size) || differ;
        for (uint64_t at = 0; calls && !resized && at + 8 <= p->sh_size; at += 8)
        {
            const Target here = image_target(&a, p->sh_addr + at);
            const Target there = image_target(&b, q->sh_addr + at);
            const bool symbols = here.symbol != NULL && there.symbol != NULL;
            const bool same_call = symbols ? here.value == there.value && image_renamed(rules, here.symbol, there.symbol)
                                           : here.symbol == NULL && there.symbol == NULL && image_same_target(&a, &b, partners, here.value, there.value);
            const Function* function = here.symbol == NULL ? image_function(&a, here.value) : NULL;
            differ = image_differs(quiet, !same_call, "section %s: call %lu isn't %s any more", name, (unsigned long)(at / 8),
                                   here.symbol != NULL ? here.symbol : function != NULL ? function->name : "the same address") ||
                     differ;
        }
        i = image_loaded(&a, i + 1);
        k = image_loaded(&b, k + 1);
    }
    differ = image_differs(quiet, (i < x->e_shnum) != (k < y->e_shnum), "one program has more loaded sections") || differ;
    differ = images_dynamic_differ(&a, &b, quiet) || differ;
    differ = images_dynamic_differ(&b, &a, quiet) || differ;
    // Each function of the base: there, of its size, and behind the one that it was behind.
    size_t shown = 0;
    size_t functions = 0;
    uint64_t last = 0;
    *moves = (Moves){ 0 };
    for (size_t f = 0; f < a.function_count; f += 1)
    {
        const Function* p = a.functions + f;
        const Function* q = partners[f];
        const uint64_t address = q != NULL ? q->address : p->address;
        const bool in_line = p->address % 64 != address % 64;
        const bool in_page = p->address % 4096 != address % 4096;
        const bool resized = q != NULL && p->size != q->size;
        const bool passed = q != NULL && address < last;
        // Names that share an address there have to share it here, and no others.
        const Function* before = f != 0 ? partners[f - 1] : NULL;
        const bool parted = q != NULL && before != NULL && !passed && (before->address == q->address) != p->another;
        const bool silent = quiet || shown >= BUSTER_SAME_SHOWN;
        differ = image_differs(silent, q == NULL, "function %s isn't in the head; has it a new name?", p->name) || differ;
        differ = image_differs(silent, resized, "function %s: %lu bytes became %lu", p->name, (unsigned long)p->size, q ? (unsigned long)q->size : 0) || differ;
        differ = image_differs(silent, passed, "function %s stands before one that it was behind", p->name) || differ;
        differ = image_differs(silent, parted, "functions %s and %s %s an address", a.functions[f - (f != 0)].name, p->name, p->another ? "no longer share" : "now share") || differ;
        shown += q == NULL || resized || passed || parted ? 1 : 0;
        last = q != NULL && address > last ? address : last;
        functions += p->another ? 0 : 1;
        moves->moved += !p->another && p->address != address ? 1 : 0;
        moves->in_line += !p->another && in_line ? 1 : 0;
        moves->in_page += !p->another && in_page ? 1 : 0;
    }
    for (size_t f = 0; f < b.function_count; f += 1)
    {
        const Function* q = b.functions + f;
        differ = image_differs(quiet || shown >= BUSTER_SAME_SHOWN, !q->taken, "function %s isn't in the base", q->name) || differ;
        shown += q->taken ? 0 : 1;
    }
    if (shown > BUSTER_SAME_SHOWN && !quiet)
    {
        printf("    and %zu more functions that differ\n", shown - BUSTER_SAME_SHOWN);
    }
    for (size_t n = 0; n < hot_count; n += 1)
    {
        differ = !image_hot(&a, &b, partners, hot[n], evidence, quiet, moves) || differ;
    }
    const bool file = a.bytes.length == b.bytes.length && memcmp(a.bytes.bytes, b.bytes.bytes, a.bytes.length) == 0;
    differ = image_differs(quiet, same_file && !file, "the two files aren't the same") || differ;
    if (!quiet)
    {
        printf("  linked: %s, %zu functions, %zu at another address, %zu elsewhere in their line, %zu in their page\n",
               file ? "the same file" : differ ? "different programs" : "the same from outside", functions, moves->moved, moves->in_line, moves->in_page);
    }
    free(partners);
    image_free(&a);
    image_free(&b);
    return !differ;
}

// ---------------------------------------------------------------------------
// Two revisions
// ---------------------------------------------------------------------------

// A shipped program: how a tree at DIR/ARM makes its text ARM.s/NAME.s, and the program itself. The drivers' flags are in
// their list, the linker's in its own build. revisions.h has the places in an old tree and a new one.
typedef struct Program Program;
struct Program
{
    const char* name;
    const char* unit; // of BUSTER_REVISION_PLACES
    bool driver; // wavefront driver built from each revision's drivers.flags; false for a program of CMake's
    const char* hot[BUSTER_SAME_HOT];
};

static const Program same_programs[] = {
    { "buster-cc", "$rev_cc", true, { BUSTER_WF_HOT_ENGINE } },
    { "buster-opt", "$rev_opt", true, { BUSTER_WF_HOT_ENGINE, BUSTER_WF_HOT_OPTIMIZER } },
    { "buster-cxx", "$rev_cxx", true, { BUSTER_WF_HOT_CXX } },
    { "buster-ld", "$rev_ld", false, { BUSTER_WF_HOT_LINKER } },
    { "buster-ldc", "$rev_ldc", false, { BUSTER_WF_HOT_CLIENT } },
};

#define BUSTER_SAME_PROGRAMS (sizeof(same_programs) / sizeof(same_programs[0]))

__attribute__((format(printf, 1, 2))) static char* same_text(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    if (vasprintf(&text, format, arguments) < 0)
    {
        same_die("out of memory");
    }
    va_end(arguments);
    return text;
}

static pid_t same_start(const char* command, const char* log)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        if (freopen(log, "w", stdout) != NULL && dup2(STDOUT_FILENO, STDERR_FILENO) >= 0)
        {
            execl("/bin/sh", "sh", "-c", command, (char*)NULL);
        }
        _exit(127);
    }
    if (child < 0)
    {
        same_die("can't start a process");
    }
    return child;
}

// Runs the commands, as many at once as the machine has processors, and ends with the first failure's log.
static void same_run(char* const* commands, char* const* logs, size_t count)
{
    const long processors = sysconf(_SC_NPROCESSORS_ONLN);
    const size_t limit = processors > 0 ? (size_t)processors : 1;
    pid_t* children = calloc(count, sizeof(pid_t));
    size_t started = 0;
    size_t running = 0;
    size_t failed = SIZE_MAX;
    while (children != NULL && ((failed == SIZE_MAX && started < count) || running != 0))
    {
        if (failed == SIZE_MAX && started < count && running < limit)
        {
            children[started] = same_start(commands[started], logs[started]);
            started += 1;
            running += 1;
        }
        else
        {
            int status = 0;
            const pid_t child = wait(&status);
            for (size_t i = 0; child > 0 && i < started; i += 1)
            {
                failed = children[i] == child && status != 0 && failed == SIZE_MAX ? i : failed;
            }
            running -= 1;
        }
    }
    free(children);
    if (failed != SIZE_MAX)
    {
        Text log = { 0 };
        const bool read = read_file(logs[failed], &log);
        const size_t shown = read && log.length > 4000 ? 4000 : read ? log.length : 0;
        fwrite(log.bytes + (log.length - shown), 1, shown, stderr);
        same_die("a build failed: %s", logs[failed]);
    }
}

static bool same_wanted(const char* name, char* const* wanted, size_t wanted_count)
{
    bool found = wanted_count == 0;
    for (size_t i = 0; i < wanted_count; i += 1)
    {
        found = found || strcmp(wanted[i], name) == 0;
    }
    return found;
}

// A name for a shell command: a path or a revision.
static const char* same_plain(const char* text)
{
    if (text[0] == 0 || text[0] == '-' || strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/~^@-") != strlen(text))
    {
        same_die("not a plain name: '%s'", text);
    }
    return text;
}

// One program of two revisions, its listing and what is linked from it. The receipt doesn't see the exit status, so with --strict the evidence says
// "same" only if both are.
static bool compare_program(const char* name, const char* base, const char* head, const char* const* hot, size_t hot_count, Rules* rules, bool same_file, bool quiet)
{
    Moves moves;
    const bool text = compare_listings(name, same_text("%s.s", base), same_text("%s.s", head), rules, quiet);
    const bool image = compare_images(base, head, rules, hot, hot_count, rules->strict ? NULL : name, same_file, quiet, &moves);
    if (rules->strict)
    {
        printf("evidence result code %s %s\n", name, text && image ? "same" : "different");
    }
    return text && image;
}

static int same_revisions(const char* directory, const char* base, const char* head, char* const* wanted, size_t wanted_count, Rules* rules, bool same_file)
{
    static const char* const arms[2] = { "base", "head" };
    const char* revisions[2] = { base != NULL ? same_plain(base) : same_text("$(git merge-base origin/main %s)", same_plain(head)), same_plain(head) };
    same_plain(directory);
    for (size_t i = 0; i < wanted_count; i += 1)
    {
        bool known = false;
        for (size_t p = 0; p < BUSTER_SAME_PROGRAMS; p += 1)
        {
            known = known || strcmp(same_programs[p].name, wanted[i]) == 0;
        }
        if (!known)
        {
            same_die("no shipped program is called %s", wanted[i]);
        }
    }
    char* commands[2 * (2 * BUSTER_SAME_PROGRAMS + 1)];
    char* logs[2 * (2 * BUSTER_SAME_PROGRAMS + 1)];
    size_t count = 0;
    for (int arm = 0; arm < 2; arm += 1)
    {
        // Each tree has its own flags. The configured build says how it compiles the linker.
        commands[count] = same_text("set -e; rm -rf '%s/%s' '%s/%s.out'; mkdir -p '%s/%s' '%s/%s.out'; git archive -o '%s/%s.tar' \"%s\"; echo \"$(git rev-parse \"%s^{commit}\") $(git rev-parse \"%s^{tree}\")\" > '%s/%s.out/revision'; tar -xf '%s/%s.tar' -C '%s/%s'; rm '%s/%s.tar'; cd '%s/%s'; "
                                    "BUSTER_HOST_ARCH=${BUSTER_HOST_ARCH:-znver5} ./build.sh print-host-flags | tr '\\0' ' ' > ../%s.out/host; "
                                    "BUSTER_HOST_ARCH=${BUSTER_HOST_ARCH:-znver5} BUSTER_DEBUG_INFO=0 ./build.sh configure --config Release; ls -d build/cmake/*/ > ../%s.out/tree",
                                    directory, arms[arm], directory, arms[arm], directory, arms[arm], directory, arms[arm], directory, arms[arm], revisions[arm], revisions[arm], revisions[arm], directory, arms[arm], directory, arms[arm],
                                    directory, arms[arm], directory, arms[arm], directory, arms[arm], arms[arm], arms[arm]);
        logs[count] = same_text("%s/%s.log", directory, arms[arm]);
        count += 1;
    }
    if (mkdir(directory, 0777) != 0 && access(directory, W_OK) != 0)
    {
        same_die("can't write to %s", directory);
    }
    same_run(commands, logs, count);
    count = 0;
    for (size_t p = 0; p < BUSTER_SAME_PROGRAMS; p += 1)
    {
        const Program* program = same_programs + p;
        for (int arm = 0; arm < 2 && same_wanted(program->name, wanted, wanted_count); arm += 1)
        {
            const char* o = same_text("../%s.out/%s", arms[arm], program->name);
            if (program->driver)
            {
                char compile_flags[2048];
                char link_flags[2048];
                const char* const flags_path = same_text("%s/%s/%s", directory, arms[arm], wf_driver_flags_place(same_text("%s/%s", directory, arms[arm])));
                if (!wf_driver_flags_resolve(flags_path, program->name, true, compile_flags, sizeof(compile_flags), link_flags, sizeof(link_flags), NULL))
                {
                    same_die("cannot resolve %s flags from %s", program->name, flags_path);
                }
                if (strcmp(program->name, "buster-cc") == 0 && access(same_text("%s/%s/src/buster/compiler/debug.c", directory, arms[arm]), F_OK) == 0)
                {
                    char self[PATH_MAX];
                    const ssize_t slen = readlink("/proc/self/exe", self, sizeof(self) - 1);
                    self[slen > 0 ? slen : 0] = '\0';
                    commands[count] = same_text("set -e; cd '%s/%s'; " BUSTER_REVISION_PLACES "; clang $(cat ../%s.out/host) %s -Isrc -fno-verbose-asm -S %s -o %s.s; clang $(cat ../%s.out/host) -c %s.s -o %s.o; "
                                                "clang $(cat ../%s.out/host) %s -DBUSTER_WF_DBG=1 -Isrc -c %s -o %s.dbg_raw.o; '%s' --rename-dbg-obj %s.dbg_raw.o %s.dbg.o; "
                                                "clang %s.o %s.dbg.o -o %s %s; rm -f %s.dbg_raw.o %s.dbg.o",
                                                directory, arms[arm], arms[arm], compile_flags, program->unit, o, arms[arm], o, o,
                                                arms[arm], compile_flags, program->unit, o, self, o, o, o, o, o, link_flags, o, o);
                }
                else
                {
                    commands[count] = same_text("set -e; cd '%s/%s'; " BUSTER_REVISION_PLACES "; clang $(cat ../%s.out/host) %s -Isrc -fno-verbose-asm -S %s -o %s.s; clang $(cat ../%s.out/host) -c %s.s -o %s.o; "
                                                "clang %s.o -o %s %s",
                                                directory, arms[arm], arms[arm], compile_flags, program->unit, o, arms[arm], o, o, o, o, link_flags);
                }
                logs[count] = same_text("%s/%s.out/%s.log", directory, arms[arm], program->name);
                count += 1;
            }
            else
            {
                // An assert's file and line are fixed in the text that is compared: they change wherever code moves to.
                commands[count] = same_text("set -e; cd '%s/%s'; " BUSTER_REVISION_PLACES "; tree=$(cat ../%s.out/tree); command=$(ninja -C $tree -f build-Release.ninja -t commands %s | grep -E -- \" -c .*/%s\\$\"); "
                                            "cd $tree; eval \"$(printf '%%s' \"$command\" | sed -E 's/ -M[DTF]( [^ ]*\\.o(\\.d)?)?//g; s/ -o [^ ]*\\.o / /; s/ -c / -S /') "
                                            "-fno-verbose-asm -Wno-builtin-macro-redefined -D__LINE__=1 -D__FILE__='\\\"file\\\"' -o $OLDPWD/%s.s\"",
                                            directory, arms[arm], arms[arm], program->name, program->unit, o);
                logs[count] = same_text("%s/%s.out/%s.log", directory, arms[arm], program->name);
                commands[count + 1] = same_text("set -e; cd '%s/%s'; tree=$(cat ../%s.out/tree); cmake --build $tree --config Release --target %s; cp $tree/Release/%s %s", directory,
                                                arms[arm], arms[arm], program->name, program->name, o);
                logs[count + 1] = same_text("%s/%s.out/%s.link.log", directory, arms[arm], program->name);
                count += 2;
            }
        }
    }
    same_run(commands, logs, count);
    const bool listed = rules_take_list(rules, same_text("%s/head/src/buster/tools/ci/same-code-allowed.txt", directory));
    printf("Exceptions: %u functions%s, %zu new names%s\n", rules_entries(rules), listed ? " in the head's src/buster/tools/ci/same-code-allowed.txt" : "", rules->rename_count, rules->strict ? " (--strict)" : "");
    bool same = true;
    for (size_t p = 0; p < BUSTER_SAME_PROGRAMS; p += 1)
    {
        const Program* program = same_programs + p;
        if (same_wanted(program->name, wanted, wanted_count))
        {
            size_t hot = 0;
            while (hot < BUSTER_SAME_HOT && program->hot[hot] != NULL)
            {
                hot += 1;
            }
            const char* b = same_text("%s/base.out/%s", directory, program->name);
            const char* h = same_text("%s/head.out/%s", directory, program->name);
            same = compare_program(program->name, b, h, program->hot, hot, rules, same_file, false) && same;
        }
    }
    // What was compared, for a record: other tools print the same hashes of these programs.
    fflush(stdout);
    if (system(same_text("cd '%s' && for a in base head; do echo \"$a: commit $(cut -d' ' -f1 $a.out/revision), tree $(cut -d' ' -f2 $a.out/revision)\" && "
                         "(cd $a.out && for p in *.s; do sha256sum \"${p%%.s}\" | cut -c1-16,65- | sed 's/^/  /'; done); done && "
                         "echo \"clang: $(clang --version | head -n 1), $(sha256sum \"$(readlink -f \"$(command -v clang)\")\" | cut -c1-16)\"",
                         directory)) != 0)
    {
        same_die("can't say which revisions these are");
    }
    // The same for src/buster/tools/ci/receipt.c.
    if (system(same_text("cd '%s' && for a in base head; do echo \"evidence $a $(cat $a.out/revision)\" && "
                         "(cd $a.out && for p in *.s; do echo \"evidence program $a ${p%%.s} $(sha256sum \"${p%%.s}\" | cut -c1-16)\"; done); done && "
                         "echo \"evidence toolchain clang $(sha256sum \"$(readlink -f \"$(command -v clang)\")\" | cut -c1-16)\" && echo evidence end",
                         directory)) != 0)
    {
        same_die("can't print the evidence");
    }
    printf(same ? "The programs have the same code.\n" : "The programs differ.\n");
    return same ? 0 : 1;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// What the fixture changes with -DCASE=name, and whether the code stays the same.
typedef struct Case Case;
struct Case
{
    const char* name;
    bool same;
    const char* names; // --names' file
};

static bool same_test_file(const char* path, const char* text)
{
    FILE* file = fopen(path, "w");
    const bool written = file != NULL && fputs(text, file) >= 0;
    return file != NULL && fclose(file) == 0 && written;
}

// Whether this program ends with `status` for the arguments.
static bool same_test_command(const char* arguments, int status)
{
    char self[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    self[length > 0 ? length : 0] = '\0';
    const int ended = system(same_text("'%s' %s > /dev/null 2>&1", self, arguments));
    return WIFEXITED(ended) && WEXITSTATUS(ended) == status;
}

// --strict. A message's length that is right only for the old name passes twice where the new names are an exception: the
// function that has them isn't compared, and with the old name in both nothing is wrong. Against a base with the new name
// it is found, whatever a list lets through. TEXTS are those of the fixture as it is, with the new name, with the fixed
// length, and with both.
static bool same_test_strict(const char* work, char* const texts[4])
{
    static const char list_text[] = "# a comment\nfixture/says\n  why  the program's new name\nfixture/other\n";
    const char* const list = same_text("%s/list", work);
    const char* const names = same_text("%s/names", work);
    bool ok = same_test_file(list, list_text) && same_test_file(names, "buster-older buster-new\n");
    Rules none = { 0 };
    Rules listed = { 0 };
    Rules strict = { .strict = true };
    rules_names(&listed, names);
    ok = ok && rules_take_list(&listed, list) && rules_entries(&listed) == 2 && !rules_take_list(&strict, list) && rules_entries(&strict) == 0;
    ok = ok && compare_listings("fixture", texts[0], texts[3], &listed, true) && compare_listings("fixture", texts[0], texts[2], &none, true);
    strict.allowed = listed.allowed; // it wouldn't count
    ok = ok && !compare_listings("fixture", texts[1], texts[3], &strict, true) && compare_listings("fixture", texts[1], texts[1], &strict, true);
    // The command takes no exception with it, not even an empty one.
    ok = ok && same_test_command(same_text("--strict text fixture '%s' '%s'", texts[1], texts[1]), 0) && same_test_command(same_text("--strict text fixture '%s' '%s'", texts[1], texts[3]), 1);
    ok = ok && same_test_command(same_text("--strict --allow '%s' text fixture '%s' '%s'", list, texts[1], texts[1]), 2);
    ok = ok && same_test_command(same_text("--names /dev/null --strict text fixture '%s' '%s'", texts[1], texts[1]), 2);
    ok = ok && same_test_command(same_text("--allow '%s' --names '%s' text fixture '%s' '%s'", list, names, texts[0], texts[3]), 0);
    if (!ok)
    {
        printf("::error::same-code's self-test: --strict lets an exception through, or finds a difference where none is.\n");
    }
    return ok;
}

// What --strict tells the receipt about a program: the same only if its listing and its linked program both are. Case 0 is the fixture as it is, case 3
// has another constant, and program 5 more zeroed data than program 0.
static bool same_test_told(const char* work)
{
    static const struct
    {
        int listing;
        int program;
        const char* said;
    } cases[] = {
        { 0, 0, "evidence result code told same" },
        { 3, 0, "evidence result code told different" },
        { 0, 5, "evidence result code told different" },
    };
    static const char* const hot[] = { "visible" };
    bool ok = true;
    const int out = dup(1);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        Rules strict = { .strict = true };
        ok = system(same_text("cd %s && cp program0 told0 && cp 0.s told0.s && cp program%d told1 && cp %d.s told1.s", work, cases[i].program, cases[i].listing)) == 0 && ok;
        fflush(stdout);
        const int file = open(same_text("%s/said", work), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        ok = out >= 0 && file >= 0 && dup2(file, 1) == 1 && ok;
        const bool same = compare_program("told", same_text("%s/told0", work), same_text("%s/told1", work), hot, 1, &strict, false, true);
        fflush(stdout);
        (void)dup2(out, 1);
        close(file);
        ok = same == (i == 0) && system(same_text("[ \"$(cat %s/said)\" = '%s' ]", work, cases[i].said)) == 0 && ok;
    }
    close(out);
    if (!ok)
    {
        printf("::error::same-code's self-test: the evidence calls a program the same whose listing or linked program isn't.\n");
    }
    return ok;
}

static bool same_self_test(const char* fixture)
{
    static const Case cases[] = {
        { "NOTHING", true, "" },
        { "OTHER_INTERNAL_NAMES", true, "" },
        { "OTHER_LINES", true, "" },
        { "ANOTHER_CONSTANT", false, "" },
        { "ANOTHER_BRANCH_TARGET", false, "" },
        { "ANOTHER_REFERENCE", false, "" },
        { "ANOTHER_CALLEE", false, "" },
        { "ANOTHER_LIBRARY_FUNCTION", false, "" },
        { "ANOTHER_DATA_BYTE", false, "" },
        { "ANOTHER_POINTER_IN_A_TABLE", false, "" },
        { "SWAPPED_FUNCTIONS", false, "" },
        { "ANOTHER_BINDING", false, "" },
        { "ANOTHER_VISIBILITY", false, "" },
        { "ANOTHER_ALIGNMENT", false, "" },
        { "LARGER_BSS", false, "" },
        { "LARGER_VISIBLE_OBJECT", false, "" },
        { "SWAPPED_TWINS", false, "" },
        { "FUNCTION_FOR_ALIAS", false, "" },
        { "LARGER_THREAD_STORAGE", false, "" },
        { "ANOTHER_THREAD_VALUE", false, "" },
        { "ANOTHER_SECTION_FLAG", false, "" },
        { "SWAPPED_START_FUNCTIONS", false, "" },
        { "ANOTHER_VISIBLE_NAME", false, "" },
        { "ANOTHER_VISIBLE_NAME", true, "visible visible_anew\n" },
        { "ANOTHER_TEXT", false, "" },
        { "ANOTHER_TEXT", true, "# the program's own name\nbuster-old buster-new-name\n" },
        { "ANOTHER_TEXT", false, "buster-old buster-other\n" },
        { "ONE_MORE_FUNCTION", false, "" },
        // same_test_strict takes these three by their places.
        { "NEW_NAME", false, "" },
        { "THE_OLD_LENGTH", true, "" },
        { "NEW_NAME_WITH_THE_OLD_LENGTH", false, "" },
    };
    char work[] = "/tmp/same-code.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        same_die("can't make a directory");
    }
    const size_t count = sizeof(cases) / sizeof(cases[0]);
    char* commands[sizeof(cases) / sizeof(cases[0])];
    char* logs[sizeof(cases) / sizeof(cases[0])];
    for (size_t i = 0; i < count; i += 1)
    {
        commands[i] = same_text("clang -O2 -fno-pie -Wall -Wextra -Werror -fno-verbose-asm -Wno-builtin-macro-redefined -D__LINE__=1 -D__FILE__='\"file\"' -D%s=1 -S '%s' -o %s/%zu.s",
                                cases[i].name, fixture, work, i);
        logs[i] = same_text("%s/%zu.log", work, i);
    }
    same_run(commands, logs, count);
    bool ok = true;
    const char* names_path = same_text("%s/names", work);
    for (size_t i = 0; i < count; i += 1)
    {
        Rules rules = { 0 };
        if (!same_test_file(names_path, cases[i].names))
        {
            same_die("can't write %s", names_path);
        }
        rules_names(&rules, names_path);
        const bool same = compare_listings("fixture", same_text("%s/0.s", work), same_text("%s/%zu.s", work, i), &rules, true);
        if (same != cases[i].same)
        {
            printf("::error::same-code's self-test: %s%s is taken for %s code.\n", cases[i].name, cases[i].names[0] ? " with its new name" : "", same ? "the same" : "different");
            ok = false;
        }
        free(rules.names.bytes);
        free(rules.renames);
    }
    // A function that may differ covers its own constants and jump table, and no other function.
    const char* const changed = same_text("%s/%d.s", work, 3);
    const char* const unchanged = same_text("%s/0.s", work);
    Rules allow = { 0 };
    text_append(&allow.allowed, "fixture/constant\n  why  a test\n", 31);
    ok = compare_listings("fixture", unchanged, changed, &allow, true) && !compare_listings("other", unchanged, changed, &allow, true) &&
         !compare_listings("fixture", unchanged, same_text("%s/%d.s", work, 8), &allow, true) && ok;
    printf(ok ? "" : "::error::same-code's self-test: a function that may differ is judged wrongly, or a case above is.\n");
    char* const texts[4] = { same_text("%s/0.s", work), same_text("%s/%zu.s", work, count - 3), same_text("%s/%zu.s", work, count - 2), same_text("%s/%zu.s", work, count - 1) };
    ok = same_test_strict(work, texts) && ok;
    // The linked programs: at other addresses, with other contents, and with other names, which the texts prove or nothing does.
#define BUSTER_SAME_STATIC "-fno-pie -no-pie -static -Wl,-e,start "
#define BUSTER_SAME_SHARED "-fPIC -shared -DPAD=0 "
    static const struct
    {
        const char* options;
        size_t base;  // the one that it is compared with
        bool learned; // with the new names that the texts have proved
        bool same;
        bool moved;
        bool in_line;
        bool in_page;
    } links[] = {
        { BUSTER_SAME_STATIC "-DPAD=0", 0, false, true, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=16", 0, false, true, true, true, true },
        { BUSTER_SAME_STATIC "-DPAD=64", 0, false, true, true, false, true },
        { BUSTER_SAME_STATIC "-DPAD=4096", 0, false, true, true, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DLARGER_THREAD_STORAGE=1", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DLARGER_BSS=1", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -Wl,-e,other_start", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -Wl,-z,execstack", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DSWAPPED_TWINS=1", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DSWAPPED_START_FUNCTIONS=1", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DOTHER_INTERNAL_NAMES=1", 0, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DOTHER_INTERNAL_NAMES=1", 0, true, true, false, false, false },
        { BUSTER_SAME_SHARED, 12, false, true, false, false, false },
        { BUSTER_SAME_SHARED "-DSWAPPED_START_FUNCTIONS=1", 12, false, false, false, false, false },
        { BUSTER_SAME_SHARED "-DLARGER_VISIBLE_OBJECT=1", 12, false, false, false, false, false },
        { BUSTER_SAME_SHARED "-DANOTHER_VISIBLE_NAME=1", 12, false, false, false, false, false },
        // The loader looks these start functions up by name.
        { BUSTER_SAME_SHARED "-DVISIBLE_START_FUNCTIONS=1", 16, false, true, false, false, false },
        { BUSTER_SAME_SHARED "-DVISIBLE_START_FUNCTIONS=1 -DSWAPPED_START_FUNCTIONS=1", 16, false, false, false, false, false },
        { BUSTER_SAME_STATIC "-DPAD=0 -DFUNCTION_FOR_ALIAS=1", 0, false, false, false, false, false },
    };
    static const char* const hot[] = { "visible" };
    const size_t link_count = sizeof(links) / sizeof(links[0]);
    Rules none = { 0 };
    Rules learned = { 0 };
    // Case 1 is OTHER_INTERNAL_NAMES.
    ok = compare_listings("fixture", unchanged, same_text("%s/1.s", work), &learned, true) && learned.learned_count != 0 && ok;
    for (size_t i = 0; i < link_count; i += 1)
    {
        commands[i] = same_text("clang -O2 -nostdlib -ffunction-sections -DLINKED=1 %s '%s' -o %s/program%zu", links[i].options, fixture, work, i);
        logs[i] = same_text("%s/program%zu.log", work, i);
    }
    same_run(commands, logs, link_count);
    for (size_t i = 0; i < link_count; i += 1)
    {
        Moves moves;
        const bool same =
            compare_images(same_text("%s/program%zu", work, links[i].base), same_text("%s/program%zu", work, i), links[i].learned ? &learned : &none, hot, 1, NULL, false, true, &moves);
        const bool right = same == links[i].same &&
                           (!same || ((moves.moved != 0) == links[i].moved && (moves.in_line != 0) == links[i].in_line && (moves.in_page != 0) == links[i].in_page &&
                                      moves.hot == (links[i].in_line || links[i].in_page ? 1u : 0u)));
        if (!right)
        {
            printf("::error::same-code's self-test: the program with %s%s is judged wrongly: %s, %zu moved, %zu in the line, %zu in the page, %zu hot.\n", links[i].options,
                   links[i].learned ? " and its new names" : "", same ? "the same" : "different", moves.moved, moves.in_line, moves.in_page, moves.hot);
            ok = false;
        }
    }
    ok = same_test_told(work) && ok;
    Moves unmoved;
    const bool files = compare_images(same_text("%s/program0", work), same_text("%s/program0", work), &none, hot, 1, NULL, true, true, &unmoved) &&
                       !compare_images(same_text("%s/program0", work), same_text("%s/program1", work), &none, hot, 1, NULL, true, true, &unmoved);
    // A hot function that is nowhere, one that is there twice, and one that only one of the two programs has.
    static const char* const nowhere[] = { "visible", "nowhere" };
    static const char* const twice[] = { "twice" };
    static const char* const once[] = { "once" };
    const bool made = system(same_text("cd %s && echo 'static __attribute__((noinline, used)) int twice(void) { return 1; } int other(void) { return twice(); }' > two.c && "
                                       "echo 'int other(void); static __attribute__((noinline, used)) int twice(void) { return 2; } __attribute__((noinline)) int once(void) { return 3; } void _start(void) { twice(); once(); other(); }' > one.c && "
                                       "sed 's/once/only/g' one.c > three.c && clang -O1 -nostdlib -static one.c two.c -o twice && clang -O1 -nostdlib -static three.c two.c -o only",
                                       work)) == 0;
    Moves unseen[4];
    const bool looked = made && !compare_images(same_text("%s/program0", work), same_text("%s/program0", work), &none, nowhere, 2, NULL, false, true, &unseen[0]) && unseen[0].unseen == 1 &&
                        !compare_images(same_text("%s/twice", work), same_text("%s/twice", work), &none, twice, 1, NULL, false, true, &unseen[1]) && unseen[1].unseen == 1 &&
                        compare_images(same_text("%s/twice", work), same_text("%s/twice", work), &none, once, 1, NULL, false, true, &unseen[2]) && unseen[2].unseen == 0 &&
                        !compare_images(same_text("%s/twice", work), same_text("%s/only", work), &none, once, 1, NULL, false, true, &unseen[3]) && unseen[3].unseen == 1;
    if (!looked)
    {
        printf("::error::same-code's self-test: a hot function that isn't there once in each program isn't noticed.\n");
        ok = false;
    }
    // The text says all that the object has: assembled, it is the object of a direct compile, with AVX-512's encodings too.
    char* const direct = same_text("cd %s && clang -O2 -march=x86-64-v4 -mprefer-vector-width=512 -fno-pie -c '%s' -o direct.o && clang -O2 -march=x86-64-v4 -mprefer-vector-width=512 -fno-pie -fno-verbose-asm -S '%s' -o text.s && "
                                   "clang -march=x86-64-v4 -c text.s -o text.o && grep -q zmm text.s && cmp direct.o text.o",
                                   work, same_text("%s", realpath(fixture, NULL)), same_text("%s", realpath(fixture, NULL)));
    const bool complete = system(direct) == 0;
    if (!files || !complete)
    {
        printf("::error::same-code's self-test: %s\n", files ? "a text doesn't give the object of a direct compile." : "--file is judged wrongly.");
        ok = false;
    }
    char* const remove = same_text("rm -rf %s", work);
    ok = system(remove) == 0 && ok;
    if (ok)
    {
        printf("same-code --self-test: %zu texts and %zu programs judged as planted, hot functions missed that aren't there or are there twice, and --strict takes no exception\n", count, link_count);
    }
    return ok;
}

int main(int argc, char** argv)
{
    int result = 2;
    Rules rules = { 0 };
    char* words[32];
    size_t count = 0;
    size_t hot = 0;
    bool same_file = false;
    bool excepted = false;
    for (int i = 1; i < argc; i += 1)
    {
        const bool value = i + 1 < argc;
        if (strcmp(argv[i], "--names") == 0 && value)
        {
            i += 1;
            excepted = true;
            rules_names(&rules, argv[i]);
        }
        else if (strcmp(argv[i], "--allow") == 0 && value)
        {
            i += 1;
            excepted = true;
            if (!read_file(argv[i], &rules.allowed))
            {
                same_die("--allow's file can't be read");
            }
        }
        else if (strcmp(argv[i], "--strict") == 0)
        {
            rules.strict = true;
        }
        else if (strcmp(argv[i], "--file") == 0)
        {
            same_file = true;
        }
        else if (count < sizeof(words) / sizeof(words[0]))
        {
            hot = strcmp(argv[i], "--hot") == 0 ? count : hot;
            words[count] = argv[i];
            count += 1;
        }
    }
    if (rules.strict && excepted)
    {
        same_die("--strict takes no exception, so neither --names nor --allow");
    }
    if (count >= 2 && strcmp(words[0], "revisions") == 0)
    {
        result = same_revisions(words[1], count >= 3 ? words[2] : NULL, count >= 4 ? words[3] : "HEAD", words + 4, count > 4 ? count - 4 : 0, &rules, same_file);
    }
    else if (count == 4 && strcmp(words[0], "text") == 0)
    {
        result = compare_listings(words[1], words[2], words[3], &rules, false) ? 0 : 1;
    }
    else if (strcmp(count > 0 ? words[0] : "", "programs") == 0 && (count == 3 || (hot == 3 && count > 4)))
    {
        Moves moves;
        result = compare_images(words[1], words[2], &rules, (const char* const*)words + 4, hot == 3 ? count - 4 : 0, NULL, same_file, false, &moves) ? 0 : 1;
    }
    else if (count == 2 && strcmp(words[0], "--self-test") == 0)
    {
        result = same_self_test(words[1]) ? 0 : 1;
    }
    else if (count == 3 && strcmp(words[0], "--rename-dbg-obj") == 0)
    {
        char err[256] = "";
        if (!wf_dbg_rename_obj(words[1], words[2], err, sizeof(err)))
        {
            fprintf(stderr, "same-code: --rename-dbg-obj: %s\n", err);
            result = 1;
        }
        else
        {
            result = 0;
        }
    }
    else
    {
        fputs("usage: same-code revisions DIR [BASE [HEAD [PROGRAM...]]] | text PROGRAM BASE.s HEAD.s | programs BASE HEAD [--hot NAME...] | --self-test FIXTURE.c\n"
              "       [--names FILE] [--allow FILE] [--strict] [--file]\n",
              stderr);
    }
    return result;
}
