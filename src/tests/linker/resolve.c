// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The foreign inputs' tests (linker/resolve.c), for the test-foreign command:
//
//   build/compiler test-foreign [--seed N] [--functions N] [--directory PATH] [--cross-check] [--keep]
//   build/compiler test-foreign --resolution-matrix [--replay TOKEN] [--plant-wrong-winner] [--directory PATH] [--keep]
//
// The second form runs only the resolution-v1 matrix below. It always needs both reference linkers.
// --replay takes one printed token. --plant-wrong-winner runs the two-weak-object control as a failing
// case. The full matrix also requires that control to fail for both the winner and the program's result.
//
// It uses tests/linker/link.c (link_test_program_options and its sets' names), tests/process.c (test_run, test_read_file, test_write_file), link_program.c and
// linker/runtime.c (the system's C runtime, runtime_linker_name). Every resolution runs by both paths and with groups of 1, 2, 3 and 8 lanes, which
// must describe it alike, byte for byte (foreign_test_describe: the loaded objects, every name's resolution and
// winner, every symbol's name id and every group's fate):
//   - Programs: test-link's sets, each unit's object clang's (link_program.c), resolved four ways: every unit an
//     object; the units after the first in an archive after it; split between an archive and a thin archive; and an
//     archive before the first unit, which only lld's back references load. Every name must be defined, but the
//     linker's (runtime_linker_name), the weak references to nothing, and for the sets that call libc, libc's, which
//     bind to libc.so.6 through the system's libc.so script, with the crt objects and libgcc as GCC's driver gives them.
//   - Compiled programs: sources clang compiles (and g++, for COMDAT groups from inline functions and templates), in cases
//     of commons, GNU ld's common rule, weak and strong definitions, archives (two of one name, a thin one, a whole one,
//     -u, back references), a shared library beside an archive in each order, a duplicate, undefined names and a PIE
//     linked with libc as GCC's driver links one: each with what its resolution must be (foreign_test_outcomes).
//   - With --cross-check, which needs ld.bfd, ld.lld, clang and (for COMDAT groups) g++: each case linked by GNU ld and by
//     lld, whose members (--trace twice, --why-extract), winners (the output's .symtab against the map's input
//     sections), groups (the map) and -y lines must be the resolution's, and whose failures must be its undefined and
//     duplicate names; a case says where a linker differs, as linker/resolve.c documents, and those differences are
//     counted apart.
//   - Malformed inputs, each refused naming its place: one field of a compiled object changed (a symbol's binding,
//     type, section index, alignment or name, the symbol table's first global, a relocation section's link, target or
//     type), a broken archive member (refused only when it loads), a thin archive's missing member, a member that isn't
//     an object, a script that doesn't parse, a -l name no directory has, a missing file and an unknown option.
//   - Page edges: inputs given in memory, ending at a PROT_NONE page: every prefix of an object and of an archive, and
//     the object with each byte set to 0, 0xff and a random value; both paths must resolve each alike or refuse it
//     alike, and a read past the end faults.
// The inputs go in a new directory under --directory ($TMPDIR, or /tmp), removed at the end unless --keep. The exit
// status is 1 if the arguments are invalid or a check fails.

#include <tests/linker/resolve.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime.h>
#include <buster/linker/runtime_internal.h>
#include <buster/linker/write_internal.h>
#include <buster/linker/resolve.h>
#include <buster/linker/resolve_internal.h>
#include <tests/linker/bounds.h>
#include <tests/linker/convert.h>
#include <tests/linker/copy.h>
#include <tests/linker/debug.h>
#include <tests/linker/driver.h>
#include <tests/linker/driver_dedup.h>
#include <tests/linker/driver_pipeline.h>
#include <tests/linker/driver_symbols.h>
#include <tests/linker/dynamic.h>
#include <tests/linker/dynamic_image.h>
#include <tests/linker/gc.h>
#include <tests/linker/gc_link.h>
#include <tests/linker/icf.h>
#include <tests/linker/link.h>
#include <tests/linker/link_program.h>
#include <tests/linker/literals.h>
#include <tests/linker/order.h>
#include <tests/linker/place.h>
#include <tests/linker/relink_frames.h>
#include <tests/linker/section_flags.h>
#include <tests/linker/section_order.h>
#include <tests/linker/stack.h>
#include <tests/linker/unwind.h>
#include <tests/linker/unwind_runtime.h>
#include <tests/linker/versions.h>
#include <tests/paths.h>
#include <tests/process.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

// ---------------------------------------------------------------------------------------------------------------------
// The tally

#define BUSTER_FOREIGN_TEST_REPORTED 20

#define BUSTER_FOREIGN_TEST_ARENA_BYTES (1ull << 34)

const uint32_t foreign_test_lanes[] = {
    1,
    2,
    3,
    8,
};

void foreign_test_expect(ForeignTestTally* tally, bool condition, const char* what, const char* detail)
{
    tally->checked += 1;
    if (!condition)
    {
        if (tally->failures < BUSTER_FOREIGN_TEST_REPORTED && !tally->quiet)
        {
            printf("  %s: %s%s%s\n", tally->check, what, detail != 0 ? ": " : "", detail != 0 ? detail : "");
        }
        tally->failures += 1;
    }
}

// An .eh_frame atom's FDEs by the linker's walk, whose marks go to scratch memory; UINT32_MAX for an atom it refuses.
uint32_t foreign_test_frame_count(const Link* link, AtomId atom)
{
    Scratch scratch = scratch_begin(0);
    uint8_t* marks = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)link->atoms.fixup_count[atom] + 1);
    ExecutableCieCache cache = { 0 };
    const uint32_t count = marks != 0 ? executable_eh_frame_walk(link, atom, marks, &cache) : UINT32_MAX;
    scratch_end(scratch);
    return count;
}

bool foreign_test_report(const ForeignTestTally* tally)
{
    printf("%s: %llu checks, %llu failures\n", tally->check, (unsigned long long)tally->checked, (unsigned long long)tally->failures);
    return tally->failures == 0;
}

static const char* const foreign_test_errors[] = {
    [FOREIGN_ERROR_NONE] = "none",
    [FOREIGN_ERROR_ARGUMENTS] = "arguments",
    [FOREIGN_ERROR_FILE] = "file",
    [FOREIGN_ERROR_NOT_FOUND] = "not found",
    [FOREIGN_ERROR_FORMAT] = "format",
    [FOREIGN_ERROR_MALFORMED] = "malformed",
    [FOREIGN_ERROR_UNSUPPORTED] = "unsupported",
    [FOREIGN_ERROR_PLUGIN] = "plugin",
    [FOREIGN_ERROR_MEMORY] = "memory",
    [FOREIGN_ERROR_LANES] = "lanes",
    [FOREIGN_ERROR_LIBRARY_UNDEFINED] = "library undefined",
    [FOREIGN_ERROR_LIBRARY_VERSION] = "library version",
    [FOREIGN_ERROR_STATIC] = "static",
};

static const char* const foreign_test_resolutions[FOREIGN_RESOLUTIONS] = {
    [FOREIGN_RESOLUTION_UNDEFINED] = "undefined",
    [FOREIGN_RESOLUTION_STRONG] = "strong",
    [FOREIGN_RESOLUTION_COMMON] = "common",
    [FOREIGN_RESOLUTION_WEAK] = "weak",
    [FOREIGN_RESOLUTION_SHARED] = "shared",
    [FOREIGN_RESOLUTION_WEAK_UNDEFINED] = "weak-undefined",
};

// ---------------------------------------------------------------------------------------------------------------------
// Descriptions
//
// A resolution's description is text that holds everything it found: each input's kind, each loaded object (its
// position, input and member), and each name's resolution, definition, counts, common size and alignment, visibility
// and flags, with each symbol's name id and each group's fate. Two resolutions are the same when their descriptions are,
// byte for byte, which is how the paths and the lane counts are compared.

typedef struct ForeignTestText ForeignTestText;
struct ForeignTestText
{
    char* bytes;
    uint64_t length;
    uint64_t capacity;
};

static void foreign_test_print(ForeignTestText* text, const char* format, ...) __attribute__((format(printf, 2, 3)));

static void foreign_test_print(ForeignTestText* text, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const uint64_t room = text->capacity - text->length;
    const int written = vsnprintf(text->bytes + text->length, room, format, arguments);
    va_end(arguments);
    text->length += written > 0 && (uint64_t)written < room ? (uint64_t)written : 0;
}

// An object's name as lld prints it in its map and traces: its path, or archive(member).
static void foreign_test_object_name(const Foreign* foreign, uint32_t id, char* buffer, uint64_t size)
{
    const ForeignObject* object = &foreign->objects[id];
    if (id == 0)
    {
        snprintf(buffer, size, "(command line)");
    }
    else if (object->member == 0)
    {
        snprintf(buffer, size, "%.*s", (int)foreign->inputs[object->input].path.length, foreign->inputs[object->input].path.pointer);
    }
    else
    {
        const ForeignInput* input = &foreign->inputs[object->input];
        const String8 member = foreign->archives[input->item].members[object->member - 1].name;
        snprintf(buffer, size, "%.*s(%.*s)", (int)input->path.length, input->path.pointer, (int)member.length, member.pointer);
    }
}

// A thin archive's member that is a member of another archive (ImportMember.nested): its name there, from its header in
// that archive (its file's mapping, the object's), up to the '/' that ends it; false for any other object.
static bool foreign_test_nested_name(const Foreign* foreign, uint32_t id, String8* name)
{
    const ForeignObject* object = &foreign->objects[id];
    const ImportMember* member = id != 0 && object->member != 0 ? &foreign->archives[foreign->inputs[object->input].item].members[object->member - 1] : 0;
    const bool result = member != 0 && member->nested != 0 && object->mapping.length >= member->nested - 1 + 16;
    if (result)
    {
        const char* field = object->mapping.pointer + member->nested - 1;
        const char* slash = memchr(field, '/', 16);
        name->pointer = (char*)field;
        name->length = slash != 0 ? (uint64_t)(slash - field) : 16;
    }
    return result;
}

// Whether an object is a thin archive's member of its own file, which GNU ld names by its path alone (the test's thin
// archives name their members by absolute paths).
static bool foreign_test_thin_member(const Foreign* foreign, uint32_t id)
{
    const ForeignObject* object = &foreign->objects[id];
    String8 nested = { 0 };
    return id != 0 && object->member != 0 && foreign->archives[foreign->inputs[object->input].item].thin && !foreign_test_nested_name(foreign, id, &nested);
}

// An object's name as a linker prints it: lld's, or GNU ld's, which is a thin archive member's path alone, or for a
// member of another archive that archive's path (as the thin archive names it) and the member's name there.
static void foreign_test_linker_name(const Foreign* foreign, uint32_t id, bool bfd, char* buffer, uint64_t size)
{
    const ForeignObject* object = &foreign->objects[id];
    String8 nested = { 0 };
    if (bfd && foreign_test_thin_member(foreign, id))
    {
        const String8 member = foreign->archives[foreign->inputs[object->input].item].members[object->member - 1].name;
        snprintf(buffer, size, "%.*s", (int)member.length, member.pointer);
    }
    else if (bfd && foreign_test_nested_name(foreign, id, &nested))
    {
        const String8 member = foreign->archives[foreign->inputs[object->input].item].members[object->member - 1].name;
        snprintf(buffer, size, "%.*s(%.*s)", (int)member.length, member.pointer, (int)nested.length, nested.pointer);
    }
    else
    {
        foreign_test_object_name(foreign, id, buffer, size);
    }
}

// The name of a section of an object, or COMMON or ABS for those symbols' sections.
static String8 foreign_test_section_name(const Foreign* foreign, uint32_t id, uint32_t section)
{
    const ForeignObject* object = &foreign->objects[id];
    String8 result = BUSTER_S8("?");
    if (section == BUSTER_FOREIGN_SECTION_COMMON)
    {
        result = BUSTER_S8("COMMON");
    }
    else if (section == BUSTER_FOREIGN_SECTION_ABS)
    {
        result = BUSTER_S8("ABS");
    }
    else if (section != SHN_UNDEF && section < object->elf.section_count)
    {
        const Elf64_Shdr header = import_section_header(&object->elf, section);
        import_section_name(&object->elf, &header, &result);
    }
    return result;
}

static void foreign_test_describe(const Foreign* foreign, ForeignTestText* text)
{
    text->length = 0;
    char name[BUSTER_FOREIGN_TEST_PATH_BYTES];
    foreign_test_print(text, "failure %d input %u member %u import %d %u %u %llu\n", foreign->failure.error, foreign->failure.input, foreign->failure.member,
                       foreign->failure.import.error, foreign->failure.import.section, foreign->failure.import.symbol, (unsigned long long)foreign->failure.import.offset);
    for (uint32_t i = 0; foreign->failure.error == FOREIGN_ERROR_NONE && i < foreign->input_count; i += 1)
    {
        const ForeignInput* input = &foreign->inputs[i];
        foreign_test_print(text, "input %u %d %.*s\n", i, input->kind, (int)input->path.length, input->path.pointer);
    }
    for (uint32_t id = 0; foreign->failure.error == FOREIGN_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        const ForeignObject* object = &foreign->objects[id];
        foreign_test_object_name(foreign, id, name, sizeof(name));
        foreign_test_print(text, "object %u %llx %s globals %u+%u groups %u+%u relocations %u\n", id, (unsigned long long)object->position, name, object->global_begin,
                           object->global_count, object->group_begin, object->group_count, object->relocation_count);
    }
    const ForeignNames* names = &foreign->names;
    for (uint32_t n = 0; foreign->failure.error == FOREIGN_ERROR_NONE && n < names->count; n += 1)
    {
        const uint8_t resolution = names->resolution[n];
        const bool defined = resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_COMMON || resolution == FOREIGN_RESOLUTION_WEAK;
        name[0] = 0;
        if (defined)
        {
            foreign_test_object_name(foreign, foreign_symbol_object(foreign, names->symbol[n]), name, sizeof(name));
        }
        foreign_test_print(text, "name %u %.*s %s %u %u %s defs %u second %u common %llu/%u vis %u flags %u\n", n, (int)names->length[n], names->bytes[n],
                           resolution < FOREIGN_RESOLUTIONS ? foreign_test_resolutions[resolution] : "?", names->symbol[n], names->library[n], name, names->definitions[n],
                           names->second[n], (unsigned long long)names->common_size[n], names->common_alignment[n], names->visibility[n], names->flags[n]);
    }
    for (uint32_t r = 0; foreign->failure.error == FOREIGN_ERROR_NONE && r < foreign->round_count; r += 1)
    {
        const ForeignRound* round = &foreign->rounds[r];
        foreign_test_print(text, "round %u objects %u-%u symbols %u+%u groups %u+%u\n", r, round->first_object, round->end_object, round->first_symbol, round->symbol_count,
                           round->first_group, round->group_count);
        for (uint32_t s = 0; s < round->symbol_count; s += 1)
        {
            foreign_test_print(text, "%u ", round->symbols.name_id[s]);
        }
        foreign_test_print(text, "\n");
        for (uint32_t g = 0; g < round->group_count; g += 1)
        {
            foreign_test_print(text, "%u", round->groups.kept[g]);
        }
        foreign_test_print(text, "\n");
    }
}

bool foreign_test_command(ForeignCommand* command, char** arguments, uint32_t count, Arena* arena)
{
    return foreign_arguments(command, (int)count, arguments, arena).error == FOREIGN_ERROR_NONE;
}

static void foreign_test_resolve(ForeignTestTally* tally, const char* what, const ForeignCommand* given, Foreign* kept, Arena* arena)
{
    ForeignCommand spread = *given;
    spread.partition_records = BUSTER_FOREIGN_TEST_PARTITION_RECORDS;
    const ForeignCommand* command = &spread;
    const uint64_t length = arena->length;
    ForeignTestText reference = {
        .capacity = 64ull << 20,
    };
    ForeignTestText text = reference;
    reference.bytes = arena_push(arena, reference.capacity, 64);
    text.bytes = arena_push(arena, text.capacity, 64);
    bool first = true;
    *kept = (Foreign){ 0 };
    for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
    {
        Foreign foreign;
        foreign_run(&foreign, command, foreign_test_lanes[l], 0);
        foreign_test_describe(&foreign, first ? &reference : &text);
        if (!first)
        {
            char detail[128];
            snprintf(detail, sizeof(detail), "the vector path on %u lanes differs from one lane", foreign_test_lanes[l]);
            foreign_test_expect(tally, text.length == reference.length && memcmp(text.bytes, reference.bytes, text.length) == 0, what, detail);
        }
        if (first)
        {
            *kept = foreign;
        }
        else
        {
            foreign_release(&foreign);
        }
        first = false;
    }
    foreign_test_expect(tally, reference.bytes != 0 && text.bytes != 0, what, "room for the descriptions");
    arena_pop_to(arena, length);
}

// The name id of `text` in a resolution, plus 1, or 0.
uint32_t foreign_test_name(const Foreign* foreign, const char* text)
{
    const uint64_t length = strlen(text);
    return foreign_find_name(foreign, (const uint8_t*)text, (uint32_t)length, link_hash((const uint8_t*)text, length));
}

// ---------------------------------------------------------------------------------------------------------------------
// Files
//
// The test writes its inputs into a directory of its own: the generated programs' objects (clang's), the C
// programs' (clang's), and archives of them, which it writes itself (foreign_test_write_archive): GNU's format, the symbol
// index of every member's global definitions (commons, weak and absolute ones among them) in member order, as GNU ar
// writes it, long names in "//", and for a thin archive, the members' headers alone with their paths as names.

#define BUSTER_FOREIGN_TEST_MAX_MEMBERS 1024
String8 foreign_test_read(Arena* arena, const char* path)
{
    return test_read_file(arena, path);
}

bool foreign_test_write(const char* path, const void* bytes, uint64_t size)
{
    return test_write_file(path, bytes, size);
}
// The global symbols an object defines, as GNU ar indexes them: their names' offsets in `names` (a copy, NUL after each).
static uint32_t foreign_test_defined(String8 bytes, char* names, uint64_t capacity, uint64_t* used)
{
    ImportElf elf;
    ImportSymbols symbols;
    uint32_t result = 0;
    if (import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE && symbols.section != 0)
    {
        const uint32_t first = import_section_header(&elf, symbols.section).sh_info;
        for (uint32_t i = first; i < symbols.count; i += 1)
        {
            const Elf64_Sym symbol = import_symbol(&symbols, i);
            const uint32_t binding = ELF64_ST_BIND(symbol.st_info);
            String8 name = { 0 };
            if (symbol.st_shndx != SHN_UNDEF && (binding == STB_GLOBAL || binding == STB_WEAK || binding == STB_GNU_UNIQUE) && import_string(symbols.names, symbol.st_name, &name) &&
                *used + name.length + 1 <= capacity)
            {
                memcpy(names + *used, name.pointer, name.length);
                names[*used + name.length] = 0;
                *used += name.length + 1;
                result += 1;
            }
        }
    }
    return result;
}

void foreign_test_header(char* header, const char* name, uint64_t size)
{
    char text[80];
    memset(header, ' ', BUSTER_IMPORT_ARCHIVE_HEADER_BYTES);
    memcpy(header, name, strlen(name) < 16 ? strlen(name) : 16);
    snprintf(text, sizeof(text), "%-12s%-6s%-6s%-8s%-10llu", "0", "0", "0", "644", (unsigned long long)size);
    memcpy(header + 16, text, 42);
    header[58] = '`';
    header[59] = '\n';
}

// Writes an archive of the objects at `members` (paths) to `path`; a thin one names them by their paths as given.
bool foreign_test_write_archive(const char* path, char* const* members, uint32_t count, bool thin, Arena* arena)
{
    const uint64_t mark = arena->length;
    String8* contents = BUSTER_ARENA_PUSH_ARRAY(arena, String8, count + 1);
    const uint64_t names_capacity = 16ull << 20;
    char* names = arena_push(arena, names_capacity, 1);
    uint32_t* member_symbols = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count + 1);
    bool result = contents != 0 && names != 0 && member_symbols != 0 && count <= BUSTER_FOREIGN_TEST_MAX_MEMBERS;
    uint64_t used = 0;
    uint64_t symbols = 0;
    uint64_t long_names = 0;
    for (uint32_t m = 0; result && m < count; m += 1)
    {
        contents[m] = foreign_test_read(arena, members[m]);
        result = contents[m].pointer != 0;
        member_symbols[m] = result ? foreign_test_defined(contents[m], names, names_capacity, &used) : 0;
        symbols += member_symbols[m];
        const char* slash = strrchr(members[m], '/');
        long_names += strlen(thin || slash == 0 ? members[m] : slash + 1) + 2;
    }
    // The index's size, the long names' size and every member's place, then the bytes.
    const uint64_t index_size = 4 + 4 * symbols + used;
    uint64_t size = 8 + (symbols != 0 ? BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + index_size + (index_size & 1) : 0) + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + long_names + (long_names & 1);
    uint64_t* places = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1);
    result = result && places != 0;
    for (uint32_t m = 0; result && m < count; m += 1)
    {
        const uint64_t data = thin ? 0 : contents[m].length;
        places[m] = size;
        size += BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + data + (data & 1);
    }
    char* bytes = result ? arena_push(arena, size, 1) : 0;
    result = result && bytes != 0 && size <= UINT32_MAX;
    if (result)
    {
        memset(bytes, '\n', size);
        memcpy(bytes, thin ? BUSTER_IMPORT_THIN_ARCHIVE_MAGIC : BUSTER_IMPORT_ARCHIVE_MAGIC, 8);
        uint64_t at = 8;
        if (symbols != 0)
        {
            foreign_test_header(bytes + at, "/", index_size);
            char* index = bytes + at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES;
            index[0] = (char)(symbols >> 24);
            index[1] = (char)(symbols >> 16);
            index[2] = (char)(symbols >> 8);
            index[3] = (char)symbols;
            uint64_t entry = 0;
            for (uint32_t m = 0; m < count; m += 1)
            {
                for (uint32_t k = 0; k < member_symbols[m]; k += 1)
                {
                    char* field = index + 4 + 4 * entry;
                    field[0] = (char)(places[m] >> 24);
                    field[1] = (char)(places[m] >> 16);
                    field[2] = (char)(places[m] >> 8);
                    field[3] = (char)places[m];
                    entry += 1;
                }
            }
            memcpy(index + 4 + 4 * symbols, names, used);
            at += BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + index_size + (index_size & 1);
        }
        foreign_test_header(bytes + at, "//", long_names);
        char* table = bytes + at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES;
        uint64_t offset = 0;
        for (uint32_t m = 0; m < count; m += 1)
        {
            // A thin archive's member is named by its path; another by its file's name, as ar names it.
            char name[32];
            const char* slash = strrchr(members[m], '/');
            const char* member = thin || slash == 0 ? members[m] : slash + 1;
            const uint64_t length = strlen(member);
            memcpy(table + offset, member, length);
            memcpy(table + offset + length, "/\n", 2);
            snprintf(name, sizeof(name), "/%llu", (unsigned long long)offset);
            offset += length + 2;
            foreign_test_header(bytes + places[m], name, contents[m].length);
            if (!thin)
            {
                memcpy(bytes + places[m] + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, contents[m].pointer, contents[m].length);
            }
        }
        result = foreign_test_write(path, bytes, size);
    }
    arena_pop_to(arena, mark);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The linkers
//
// With --cross-check, each case's command line is linked by GNU ld (--trace twice, -Map and -y) and by lld
// (--why-extract, -Map and -y), and what each did is compared with the resolution:
//   - the members loaded: GNU ld's trace lists each as (archive)member, lld's --why-extract as archive(member);
//   - each name defined by a loaded object: its symbol's value in the output's .symtab falls in the input section, in
//     the map, of the object and section the resolution chose (a common one's in the object's COMMON);
//   - each COMDAT group of a loaded object: kept exactly when its first section is in the map's memory map;
//   - for up to BUSTER_FOREIGN_TEST_TRACED names, -y's lines about loaded objects: a definition (a common one too) or a
//     reference per symbol of the name, a definition in a discarded group being a reference;
//   - a link that fails names each name the resolution leaves undefined, or defined twice.
// A case says which linker's result the resolution's must be (both, or one where they differ: GNU ld's common rule,
// which lld lacks; lld's back references, which GNU ld doesn't follow).

#define BUSTER_FOREIGN_TEST_TRACED 24

typedef struct ForeignTestLinked ForeignTestLinked;
struct ForeignTestLinked
{
    int status;
    String8 output;
    String8 errors;
    String8 map;
    String8 why;
    String8 executable;
};

// Links `count` arguments by `linker` ("ld.bfd" or "ld.lld") into `directory`/`name`.<linker>, with the map, the trace
// and -y for `traced` names.
static void foreign_test_link(ForeignTestLinked* linked, const char* linker, char** arguments, uint32_t count, const char* const* traced, uint32_t traced_count,
                              const char* directory, const char* name, Arena* arena)
{
    const bool bfd = strcmp(linker, "ld.bfd") == 0;
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char map[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    char map_path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char why[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    char why_path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char stdout_path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char stderr_path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(output, sizeof(output), "%s/%s.%s", directory, name, linker);
    snprintf(map_path, sizeof(map_path), "%s/%s.%s.map", directory, name, linker);
    snprintf(why_path, sizeof(why_path), "%s/%s.%s.why", directory, name, linker);
    snprintf(stdout_path, sizeof(stdout_path), "%s/%s.%s.out", directory, name, linker);
    snprintf(stderr_path, sizeof(stderr_path), "%s/%s.%s.err", directory, name, linker);
    snprintf(map, sizeof(map), "-Map=%s", map_path);
    snprintf(why, sizeof(why), "--why-extract=%s", why_path);
    char* argv[BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 2 * BUSTER_FOREIGN_TEST_TRACED + 16];
    uint32_t at = 0;
    argv[at++] = (char*)(bfd ? "ld.bfd" : "ld.lld");
    argv[at++] = (char*)"-o";
    argv[at++] = output;
    argv[at++] = map;
    if (bfd)
    {
        argv[at++] = (char*)"--no-demangle";
        argv[at++] = (char*)"--trace";
        argv[at++] = (char*)"--trace";
    }
    else
    {
        argv[at++] = why;
    }
    for (uint32_t t = 0; t < traced_count; t += 1)
    {
        argv[at++] = (char*)"-y";
        argv[at++] = (char*)traced[t];
    }
    for (uint32_t i = 0; i < count && at < BUSTER_ARRAY_LENGTH(argv) - 1; i += 1)
    {
        argv[at++] = arguments[i];
    }
    argv[at] = 0;
    unlink(map_path);
    unlink(why_path);
    unlink(output);
    *linked = (ForeignTestLinked){ 0 };
    linked->status = test_run(argv, stdout_path, stderr_path);
    linked->output = foreign_test_read(arena, stdout_path);
    linked->errors = foreign_test_read(arena, stderr_path);
    linked->map = foreign_test_read(arena, map_path);
    linked->why = bfd ? (String8){ 0 } : foreign_test_read(arena, why_path);
    linked->executable = linked->status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
}

// Text's lines: the next line from *at, without its newline; false at the end.
static bool foreign_test_line(String8 text, uint64_t* at, String8* line)
{
    const bool result = text.pointer != 0 && *at < text.length;
    if (result)
    {
        const char* start = text.pointer + *at;
        const char* end = memchr(start, '\n', text.length - *at);
        const uint64_t length = end != 0 ? (uint64_t)(end - start) : text.length - *at;
        line->pointer = (char*)start;
        line->length = length;
        *at += length + (end != 0 ? 1 : 0);
    }
    return result;
}

static bool foreign_test_equal(String8 string, const char* text)
{
    return string.length == strlen(text) && memcmp(string.pointer, text, string.length) == 0;
}

// Whether `line` is in `text` as a line of its own.
static bool foreign_test_has_line(String8 text, const char* line)
{
    uint64_t at = 0;
    String8 next;
    bool result = false;
    while (!result && foreign_test_line(text, &at, &next))
    {
        result = foreign_test_equal(next, line);
    }
    return result;
}

// Whether a member line (archive(member)) is in a linker's list of the members it loaded: GNU ld's trace, whose lines
// are (archive)member, or lld's --why-extract, whose second field is archive(member).
static bool foreign_test_linker_loaded(const ForeignTestLinked* linked, bool bfd, const char* member)
{
    uint64_t at = 0;
    String8 line;
    bool result = false;
    char text[BUSTER_FOREIGN_TEST_PATH_BYTES * 2];
    while (!result && foreign_test_line(bfd ? linked->output : linked->why, &at, &line))
    {
        if (bfd && line.length > 2 && line.pointer[0] == '(')
        {
            const char* close = memchr(line.pointer, ')', line.length);
            if (close != 0)
            {
                const uint64_t archive = (uint64_t)(close - line.pointer - 1);
                snprintf(text, sizeof(text), "%.*s(%.*s)", (int)archive, line.pointer + 1, (int)(line.length - archive - 2), close + 1);
                result = strcmp(text, member) == 0;
            }
        }
        else if (!bfd)
        {
            const char* tab = memchr(line.pointer, '\t', line.length);
            const char* second = tab != 0 ? memchr(tab + 1, '\t', line.length - (uint64_t)(tab + 1 - line.pointer)) : 0;
            if (second != 0)
            {
                snprintf(text, sizeof(text), "%.*s", (int)(second - tab - 1), tab + 1);
                result = strcmp(text, member) == 0;
            }
        }
    }
    return result;
}

// How many members a linker loaded.
static uint32_t foreign_test_linker_member_count(const ForeignTestLinked* linked, bool bfd)
{
    uint64_t at = 0;
    String8 line;
    uint32_t result = 0;
    bool header = !bfd;
    while (foreign_test_line(bfd ? linked->output : linked->why, &at, &line))
    {
        result += bfd ? (line.length > 2 && line.pointer[0] == '(' ? 1 : 0) : (header || line.length == 0 ? 0 : 1);
        header = false;
    }
    return result;
}

// An input section in a map: its object's name (a path, or archive(member)), its name, and where it is in the output.
typedef struct ForeignTestRange ForeignTestRange;
struct ForeignTestRange
{
    String8 file;
    String8 section;
    uint64_t start;
    uint64_t size;
};

static bool foreign_test_hex(String8 token, uint64_t* value)
{
    bool result = token.length > 2 && token.pointer[0] == '0' && token.pointer[1] == 'x';
    uint64_t number = 0;
    for (uint64_t i = 2; result && i < token.length; i += 1)
    {
        const char c = token.pointer[i];
        const bool digit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        result = digit;
        number = number * 16 + (uint64_t)(c >= 'a' ? c - 'a' + 10 : c - '0');
    }
    *value = number;
    return result;
}

static bool foreign_test_plain_hex(String8 token, uint64_t* value)
{
    bool result = token.length != 0;
    uint64_t number = 0;
    for (uint64_t i = 0; result && i < token.length; i += 1)
    {
        const char c = token.pointer[i];
        result = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        number = number * 16 + (uint64_t)(c >= 'a' ? c - 'a' + 10 : c - '0');
    }
    *value = number;
    return result;
}

// The whitespace-separated tokens of a line, up to `capacity`.
static uint32_t foreign_test_tokens(String8 line, String8* tokens, uint32_t capacity)
{
    uint32_t count = 0;
    uint64_t i = 0;
    while (i < line.length && count < capacity)
    {
        while (i < line.length && line.pointer[i] == ' ')
        {
            i += 1;
        }
        const uint64_t start = i;
        while (i < line.length && line.pointer[i] != ' ')
        {
            i += 1;
        }
        if (i > start)
        {
            tokens[count] = (String8){
                .pointer = line.pointer + start,
                .length = i - start,
            };
            count += 1;
        }
    }
    return count;
}

// A map's input sections. GNU ld's memory map (after "Linker script and memory map") has a line per input section, a
// space, its name, its address, size and object, the name alone on a line of its own when it is long and the rest on
// the next; lld's has VMA, LMA, size and alignment columns, then the input section indented by 8 as object:(name).
static uint32_t foreign_test_ranges(String8 map, bool bfd, ForeignTestRange* ranges, uint32_t capacity)
{
    uint64_t at = 0;
    String8 line;
    uint32_t count = 0;
    bool memory = !bfd;
    String8 pending = { 0 };
    while (foreign_test_line(map, &at, &line) && count < capacity)
    {
        String8 tokens[8];
        if (bfd && foreign_test_equal(line, "Linker script and memory map"))
        {
            memory = true;
        }
        else if (bfd && memory)
        {
            const uint32_t n = foreign_test_tokens(line, tokens, 8);
            const bool section_line = line.length > 1 && line.pointer[0] == ' ' && line.pointer[1] != ' ' && line.pointer[1] != '*';
            uint64_t start = 0;
            uint64_t size = 0;
            if (section_line && n == 1)
            {
                pending = tokens[0];
            }
            else if (section_line && n == 4 && foreign_test_hex(tokens[1], &start) && foreign_test_hex(tokens[2], &size))
            {
                ranges[count] = (ForeignTestRange){ tokens[3], tokens[0], start, size };
                count += 1;
                pending = (String8){ 0 };
            }
            else if (!section_line && pending.length != 0 && n == 3 && foreign_test_hex(tokens[0], &start) && foreign_test_hex(tokens[1], &size))
            {
                ranges[count] = (ForeignTestRange){ tokens[2], pending, start, size };
                count += 1;
                pending = (String8){ 0 };
            }
            else
            {
                pending = (String8){ 0 };
            }
        }
        else if (!bfd)
        {
            // The text after the four columns, 8 spaces in for an input section.
            const uint32_t n = foreign_test_tokens(line, tokens, 8);
            uint64_t start = 0;
            uint64_t size = 0;
            const char* text = n >= 5 ? tokens[4].pointer : 0;
            const uint64_t indent = text != 0 ? (uint64_t)(text - (tokens[3].pointer + tokens[3].length)) - 1 : 0;
            if (n == 5 && indent == 8 && foreign_test_plain_hex(tokens[0], &start) && foreign_test_plain_hex(tokens[2], &size))
            {
                const String8 input = tokens[4];
                const char* colon = 0;
                for (uint64_t i = 0; i + 1 < input.length; i += 1)
                {
                    colon = input.pointer[i] == ':' && input.pointer[i + 1] == '(' ? input.pointer + i : colon;
                }
                if (colon != 0 && input.pointer[input.length - 1] == ')')
                {
                    const uint64_t file = (uint64_t)(colon - input.pointer);
                    ranges[count] = (ForeignTestRange){
                        .file = { input.pointer, file },
                        .section = { (char*)colon + 2, input.length - file - 3 },
                        .start = start,
                        .size = size,
                    };
                    count += 1;
                }
            }
        }
    }
    return count;
}

// A global or weak symbol's address in an executable, from its .symtab: false if it has none of that name. A TLS symbol's
// value is its offset in the TLS segment, whose address (PT_TLS's) it adds.
bool foreign_test_symbol_value(String8 executable, const char* name, uint64_t* value)
{
    Elf64_Ehdr header;
    bool result = false;
    uint64_t tls = 0;
    if (executable.length >= sizeof(header))
    {
        memcpy(&header, executable.pointer, sizeof(header));
        for (uint32_t p = 0; header.e_phoff != 0 && p < header.e_phnum && header.e_phoff + ((uint64_t)p + 1) * sizeof(Elf64_Phdr) <= executable.length; p += 1)
        {
            Elf64_Phdr segment;
            memcpy(&segment, executable.pointer + header.e_phoff + (uint64_t)p * sizeof(Elf64_Phdr), sizeof(segment));
            tls = segment.p_type == PT_TLS ? segment.p_vaddr : tls;
        }
        for (uint32_t s = 0; !result && header.e_shoff != 0 && s < header.e_shnum && header.e_shoff + ((uint64_t)s + 1) * sizeof(Elf64_Shdr) <= executable.length; s += 1)
        {
            Elf64_Shdr table;
            memcpy(&table, executable.pointer + header.e_shoff + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(table));
            Elf64_Shdr strings = { 0 };
            if (table.sh_type == SHT_SYMTAB && table.sh_link < header.e_shnum)
            {
                memcpy(&strings, executable.pointer + header.e_shoff + (uint64_t)table.sh_link * sizeof(Elf64_Shdr), sizeof(strings));
            }
            const uint64_t count = table.sh_type == SHT_SYMTAB && table.sh_offset + table.sh_size <= executable.length ? table.sh_size / sizeof(Elf64_Sym) : 0;
            for (uint64_t i = 0; !result && i < count; i += 1)
            {
                Elf64_Sym symbol;
                memcpy(&symbol, executable.pointer + table.sh_offset + i * sizeof(Elf64_Sym), sizeof(symbol));
                const uint32_t binding = ELF64_ST_BIND(symbol.st_info);
                const bool named = symbol.st_name < strings.sh_size && strings.sh_offset + strings.sh_size <= executable.length &&
                                   strcmp(executable.pointer + strings.sh_offset + symbol.st_name, name) == 0;
                result = named && (binding == STB_GLOBAL || binding == STB_WEAK || binding == STB_GNU_UNIQUE) && symbol.st_shndx != SHN_UNDEF;
                *value = symbol.st_value + (ELF64_ST_TYPE(symbol.st_info) == STT_TLS ? tls : 0);
            }
        }
    }
    return result;
}

// Whether the map has an input section of `file` named `section` holding `value` (its start up to its end).
static bool foreign_test_in_range(const ForeignTestRange* ranges, uint32_t count, const char* file, String8 section, uint64_t value)
{
    bool result = false;
    for (uint32_t r = 0; !result && r < count; r += 1)
    {
        const ForeignTestRange* range = &ranges[r];
        result = foreign_test_equal(range->file, file) && range->section.length == section.length && memcmp(range->section.pointer, section.pointer, section.length) == 0 &&
                 value >= range->start && value <= range->start + range->size;
    }
    return result;
}

static bool foreign_test_has_section(const ForeignTestRange* ranges, uint32_t count, const char* file, String8 section)
{
    bool result = false;
    for (uint32_t r = 0; !result && r < count; r += 1)
    {
        result = foreign_test_equal(ranges[r].file, file) && ranges[r].section.length == section.length && memcmp(ranges[r].section.pointer, section.pointer, section.length) == 0;
    }
    return result;
}

// The columns of a global symbol, and its place in them.
const ForeignSymbols* foreign_test_symbols(const Foreign* foreign, uint32_t symbol, uint32_t* at)
{
    const ForeignRound* round = foreign_symbol_round(foreign, symbol);
    *at = symbol - round->first_symbol;
    return &round->symbols;
}

// Whether a symbol's definition was discarded with its group.
static bool foreign_test_discarded(const Foreign* foreign, uint32_t symbol)
{
    uint32_t at = 0;
    const ForeignSymbols* symbols = foreign_test_symbols(foreign, symbol, &at);
    const ForeignObject* object = &foreign->objects[foreign_symbol_object(foreign, symbol)];
    const uint32_t section = symbols->section[at];
    return object->discarded != 0 && section != SHN_UNDEF && section < object->elf.section_count && object->discarded[section] != 0;
}

// The names to trace with -y: those with symbols in two loaded objects or more, but the linker's, up to
// BUSTER_FOREIGN_TEST_TRACED, by id.
static uint32_t foreign_test_traced(const Foreign* foreign, const char** traced, char* storage, uint64_t storage_capacity)
{
    uint32_t count = 0;
    uint64_t used = 0;
    Scratch scratch = scratch_begin(0);
    uint32_t* seen = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)foreign->names.count + 1);
    if (seen != 0)
    {
        memset(seen, 0, ((uint64_t)foreign->names.count + 1) * sizeof(uint32_t));
        for (uint32_t r = 0; r < foreign->round_count; r += 1)
        {
            const ForeignRound* round = &foreign->rounds[r];
            for (uint32_t s = 0; s < round->symbol_count; s += 1)
            {
                seen[round->symbols.name_id[s]] += 1;
            }
        }
        for (uint32_t n = 0; n < foreign->names.count && count < BUSTER_FOREIGN_TEST_TRACED; n += 1)
        {
            // GNU ld credits the first input with a name it defines itself (_GLOBAL_OFFSET_TABLE_).
            const bool linker = runtime_linker_name(RUNTIME_KIND_STATIC, foreign->names.bytes[n], foreign->names.length[n]) ||
                                runtime_linker_name(RUNTIME_KIND_DYNAMIC, foreign->names.bytes[n], foreign->names.length[n]);
            if (seen[n] >= 2 && !linker && used + foreign->names.length[n] + 1 <= storage_capacity)
            {
                memcpy(storage + used, foreign->names.bytes[n], foreign->names.length[n]);
                storage[used + foreign->names.length[n]] = 0;
                traced[count] = storage + used;
                used += foreign->names.length[n] + 1;
                count += 1;
            }
        }
    }
    scratch_end(scratch);
    return count;
}

// Whether -y's lines in a linker's output about a name are the resolution's. The resolution's: for each loaded object's
// symbol of the name, "object: definition of NAME" or "object: reference to NAME" (a definition in a discarded group
// being a reference), but the command line's (-u). GNU ld prints a line for every symbol of the name in every object
// it loads, after its own path and ": ", so its lines about loaded objects must be the resolution's, every one. lld
// prints a definition only when it takes the name's symbol over (and "common definition" for a common one), so its
// lines about loaded objects must each be one of the resolution's. Lines about other files (shared libraries, lld's
// lazy definitions of members it doesn't load) aren't about loaded objects.
#define BUSTER_FOREIGN_TEST_TRACE_LINES 256

static bool foreign_test_same_trace(const Foreign* foreign, const ForeignTestLinked* linked, bool bfd, const char* traced, Arena* arena)
{
    const uint64_t mark = arena->length;
    char object[BUSTER_FOREIGN_TEST_PATH_BYTES];
    ForeignTestPath* ours = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestPath, BUSTER_FOREIGN_TEST_TRACE_LINES);
    bool* matched = BUSTER_ARENA_PUSH_ARRAY(arena, bool, BUSTER_FOREIGN_TEST_TRACE_LINES);
    uint32_t our_count = 0;
    bool result = ours != 0 && matched != 0;
    const uint32_t name = foreign_test_name(foreign, traced);
    // The earliest regular definition of the name (strong or weak, not common): GNU ld skips a weak definition after
    // one, before it would trace it, so that one's line is the resolution's but GNU ld needn't print it.
    uint64_t earliest = BUSTER_FOREIGN_NO_POSITION;
    for (uint32_t r = 0; name != 0 && r < foreign->round_count; r += 1)
    {
        const ForeignRound* round = &foreign->rounds[r];
        for (uint32_t s = 0; s < round->symbol_count; s += 1)
        {
            const uint32_t symbol = round->first_symbol + s;
            const uint32_t section = round->symbols.section[s];
            const bool regular = section != SHN_UNDEF && section != BUSTER_FOREIGN_SECTION_COMMON && !foreign_test_discarded(foreign, symbol);
            const uint64_t position = foreign->objects[foreign_symbol_object(foreign, symbol)].position;
            earliest = round->symbols.name_id[s] == name - 1 && regular && position < earliest ? position : earliest;
        }
    }
    for (uint32_t r = 0; result && name != 0 && r < foreign->round_count; r += 1)
    {
        const ForeignRound* round = &foreign->rounds[r];
        for (uint32_t s = 0; result && s < round->symbol_count; s += 1)
        {
            const uint32_t symbol = round->first_symbol + s;
            const uint32_t id = foreign_symbol_object(foreign, symbol);
            const ForeignObject* holder = &foreign->objects[id];
            // A library's versioned reference is traced as name@VERSION, not by this bare-name -y request.
            const bool versioned = holder->library != 0 &&
                                   foreign->libraries[holder->library - 1].library.references.version[symbol - holder->global_begin] > VER_NDX_GLOBAL;
            if (round->symbols.name_id[s] == name - 1 && id != 0 && !versioned && our_count < BUSTER_FOREIGN_TEST_TRACE_LINES)
            {
                const bool definition = round->symbols.section[s] != SHN_UNDEF && !foreign_test_discarded(foreign, symbol);
                const bool weak = ELF64_ST_BIND(round->symbols.info[s]) == STB_WEAK && round->symbols.section[s] != BUSTER_FOREIGN_SECTION_COMMON;
                foreign_test_linker_name(foreign, id, bfd, object, sizeof(object));
                snprintf(ours[our_count], sizeof(ours[0]), "%s: %s %s", object, definition ? "definition of" : "reference to", traced);
                matched[our_count] = bfd && definition && weak && foreign->objects[id].position > earliest;
                our_count += 1;
            }
        }
    }
    // Their lines, from both outputs: each about one of the resolution's objects must be one of its lines.
    const String8 texts[2] = {
        linked->output,
        linked->errors,
    };
    char line[BUSTER_FOREIGN_TEST_PATH_BYTES * 2];
    for (uint32_t t = 0; result && t < 2; t += 1)
    {
        uint64_t at = 0;
        String8 next;
        while (result && foreign_test_line(texts[t], &at, &next))
        {
            // GNU ld's lines start with its own path and ": ".
            String8 rest = next;
            const char* colon = bfd ? memchr(next.pointer, ':', next.length) : 0;
            if (bfd && colon != 0 && (uint64_t)(colon - next.pointer) + 2 <= next.length && colon[1] == ' ')
            {
                rest.pointer = (char*)colon + 2;
                rest.length = next.length - (uint64_t)(colon - next.pointer) - 2;
            }
            snprintf(line, sizeof(line), "%.*s", (int)rest.length, rest.pointer);
            char* common = strstr(line, ": common definition of ");
            if (common != 0)
            {
                memmove(common + 2, common + 9, strlen(common + 9) + 1);
            }
            const char* kind = strstr(line, ": definition of ");
            kind = kind != 0 ? kind : strstr(line, ": reference to ");
            const uint64_t file_length = kind != 0 ? (uint64_t)(kind - line) : 0;
            const char* traced_name = kind != 0 ? strchr(kind + 2, ' ') : 0;
            traced_name = traced_name != 0 ? strchr(traced_name + 1, ' ') : 0;
            const bool about = kind != 0 && traced_name != 0 && strcmp(traced_name + 1, traced) == 0;
            // About one of the resolution's objects: a line of the resolution's for some symbol of it.
            bool ours_object = false;
            for (uint32_t i = 0; about && i < our_count; i += 1)
            {
                ours_object = ours_object || (strncmp(ours[i], line, file_length) == 0 && ours[i][file_length] == ':');
            }
            bool found = !about || !ours_object;
            for (uint32_t i = 0; !found && i < our_count; i += 1)
            {
                found = strcmp(ours[i], line) == 0;
                matched[i] = matched[i] || found;
            }
            result = found;
        }
    }
    // GNU ld's lines are every one of the resolution's.
    for (uint32_t i = 0; result && bfd && i < our_count; i += 1)
    {
        result = matched[i];
    }
    arena_pop_to(arena, mark);
    return result;
}

// Whether a section of an object is SHF_MERGE: linkers merge such sections' contents, so a symbol in one is in no input
// section of the map.
static bool foreign_test_merged(const Foreign* foreign, uint32_t id, uint32_t section)
{
    const ForeignObject* object = &foreign->objects[id];
    return section != SHN_UNDEF && section < object->elf.section_count && (import_section_header(&object->elf, section).sh_flags & SHF_MERGE) != 0;
}

// The resolver deliberately keeps a library's versioned reference under its bare name for executable exports.
// That bare name can remain undefined while ld resolves name@VERSION to a nondefault shared-library export.
static bool foreign_test_only_versioned_references(const Foreign* foreign, uint32_t name)
{
    bool versioned = false;
    bool unversioned = (foreign->names.flags[name] & BUSTER_FOREIGN_NAME_REGULAR_REFERENCED) != 0;
    for (uint32_t l = 0; !unversioned && l < foreign->library_count; l += 1)
    {
        const ForeignLibrary* library = &foreign->libraries[l];
        const ImportReferences* references = &library->library.references;
        for (uint32_t r = 0; library->needed && !unversioned && r < references->count; r += 1)
        {
            const bool same = references->weak[r] == 0 && references->length[r] == foreign->names.length[name] &&
                              memcmp(references->name[r], foreign->names.bytes[name], references->length[r]) == 0;
            if (same)
            {
                versioned = versioned || references->version[r] > VER_NDX_GLOBAL;
                unversioned = references->version[r] <= VER_NDX_GLOBAL;
            }
        }
    }
    return versioned && !unversioned;
}

// The cross-check of one case: the linkers' links of `linker_arguments`, against `foreign`'s resolution. With `bfd` and
// `lld`, the linker's result must be the resolution's; a linker the case leaves out is still run, and its differences
// are counted apart, quietly: they are the documented ones, and the count shows they still are.
static void foreign_test_against(ForeignTestTally* tally, const char* what, const Foreign* foreign, char** linker_arguments, uint32_t count, bool bfd, bool lld,
                                 const char* directory, Arena* arena)
{
    const uint64_t mark = arena->length;
    const char* traced[BUSTER_FOREIGN_TEST_TRACED];
    char storage[BUSTER_FOREIGN_TEST_TRACED * 256];
    const uint32_t traced_count = foreign_test_traced(foreign, traced, storage, sizeof(storage));
    char name[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char detail[BUSTER_FOREIGN_TEST_PATH_BYTES * 2];
    // A name the resolution leaves undefined, but those the linkers define (runtime_linker_name), or defines twice.
    char undefined[512] = "";
    bool duplicate = false;
    for (uint32_t n = 0; n < foreign->names.count; n += 1)
    {
        const bool linker_name = runtime_linker_name(RUNTIME_KIND_STATIC, foreign->names.bytes[n], foreign->names.length[n]) ||
                                 runtime_linker_name(RUNTIME_KIND_DYNAMIC, foreign->names.bytes[n], foreign->names.length[n]);
        if (foreign->names.resolution[n] == FOREIGN_RESOLUTION_UNDEFINED && !linker_name && undefined[0] == 0 && !foreign_test_only_versioned_references(foreign, n))
        {
            snprintf(undefined, sizeof(undefined), "%.*s", (int)foreign->names.length[n], foreign->names.bytes[n]);
        }
        duplicate = duplicate || foreign->names.definitions[n] > 1;
    }
    for (uint32_t which = 0; which < 2; which += 1)
    {
        const bool is_bfd = which == 0;
        const bool counted = is_bfd ? bfd : lld;
        ForeignTestTally local = {
            .check = tally->check,
            .quiet = true,
        };
        ForeignTestTally* checks = counted ? tally : &local;
        ForeignTestLinked linked;
        char case_name[64];
        snprintf(case_name, sizeof(case_name), "case%llu", (unsigned long long)(tally->checked + which));
        foreign_test_link(&linked, is_bfd ? "ld.bfd" : "ld.lld", linker_arguments, count, traced, traced_count, directory, case_name, arena);
        const char* linker = is_bfd ? "GNU ld" : "lld";
        if (linked.status != 0)
        {
            // A link that fails must be one whose resolution leaves a name undefined or defines one twice.
            snprintf(detail, sizeof(detail), "%s fails (%.*s) where the resolution has no undefined or duplicate name", linker,
                     (int)(linked.errors.length < 300 ? linked.errors.length : 300), linked.errors.pointer != 0 ? linked.errors.pointer : "");
            foreign_test_expect(checks, undefined[0] != 0 || duplicate, what, detail);
        }
        else
        {
            snprintf(detail, sizeof(detail), "%s links what the resolution leaves undefined (%s) or defines twice (%s)", linker, undefined, duplicate ? "yes" : "no");
            foreign_test_expect(checks, undefined[0] == 0 && !duplicate, what, detail);
            // The members: GNU ld traces a whole archive's too, and names a thin archive's by its path alone; lld's
            // --why-extract lists the members references extracted.
            uint32_t members = 0;
            for (uint32_t id = 1; id < foreign->object_count; id += 1)
            {
                const ForeignObject* object = &foreign->objects[id];
                const bool whole = object->member != 0 && foreign->archives[foreign->inputs[object->input].item].whole;
                const bool thin = foreign_test_thin_member(foreign, id);
                if (object->member != 0 && (is_bfd || !whole))
                {
                    foreign_test_linker_name(foreign, id, is_bfd, name, sizeof(name));
                    const bool loaded = is_bfd && thin ? foreign_test_has_line(linked.output, name) : foreign_test_linker_loaded(&linked, is_bfd, name);
                    snprintf(detail, sizeof(detail), "%s doesn't load %s", linker, name);
                    foreign_test_expect(checks, loaded, what, detail);
                    members += is_bfd && thin ? 0 : 1;
                }
            }
            snprintf(detail, sizeof(detail), "%s loads %u members, the resolution %u", linker, foreign_test_linker_member_count(&linked, is_bfd), members);
            foreign_test_expect(checks, foreign_test_linker_member_count(&linked, is_bfd) == members, what, detail);
            // The winners, by where their symbols are in the output.
            ForeignTestRange* ranges = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestRange, 1u << 20);
            const uint32_t range_count = ranges != 0 ? foreign_test_ranges(linked.map, is_bfd, ranges, 1u << 20) : 0;
            for (uint32_t n = 0; ranges != 0 && n < foreign->names.count; n += 1)
            {
                const uint8_t resolution = foreign->names.resolution[n];
                if (resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_COMMON || resolution == FOREIGN_RESOLUTION_WEAK)
                {
                    const uint32_t symbol = foreign->names.symbol[n];
                    const uint32_t id = foreign_symbol_object(foreign, symbol);
                    uint32_t at = 0;
                    const ForeignSymbols* symbols = foreign_test_symbols(foreign, symbol, &at);
                    const uint32_t section = symbols->section[at];
                    const String8 section_name = foreign_test_section_name(foreign, id, section);
                    char text[1024];
                    snprintf(text, sizeof(text), "%.*s", (int)foreign->names.length[n], foreign->names.bytes[n]);
                    uint64_t value = 0;
                    foreign_test_linker_name(foreign, id, is_bfd, name, sizeof(name));
                    if (section != BUSTER_FOREIGN_SECTION_ABS && !foreign_test_merged(foreign, id, section) && foreign_test_symbol_value(linked.executable, text, &value))
                    {
                        snprintf(detail, sizeof(detail), "%s puts %s (0x%llx) outside %s's %.*s", linker, text, (unsigned long long)value, name, (int)section_name.length,
                                 section_name.pointer);
                        foreign_test_expect(checks, foreign_test_in_range(ranges, range_count, name, section_name, value), what, detail);
                    }
                }
            }
            // The groups.
            for (uint32_t id = 1; ranges != 0 && id < foreign->object_count; id += 1)
            {
                const ForeignObject* object = &foreign->objects[id];
                const ForeignRound* round = object->group_count != 0 ? foreign_group_round(foreign, object->group_begin) : 0;
                foreign_test_linker_name(foreign, id, is_bfd, name, sizeof(name));
                for (uint32_t g = 0; g < object->group_count; g += 1)
                {
                    const ImportGroup* group = &object->group_list[g];
                    const bool kept = round->groups.kept[object->group_begin - round->first_group + g] != 0;
                    const String8 first = group->count != 0 ? foreign_test_section_name(foreign, id, object->group_sections[group->first]) : BUSTER_S8("");
                    snprintf(detail, sizeof(detail), "%s %s %s's group %.*s", linker, kept ? "drops" : "keeps", name, (int)group->signature.length, group->signature.pointer);
                    foreign_test_expect(checks, group->count == 0 || foreign_test_has_section(ranges, range_count, name, first) == kept, what, detail);
                }
            }
            // -y's lines.
            for (uint32_t t = 0; t < traced_count; t += 1)
            {
                snprintf(detail, sizeof(detail), "%s's -y %s isn't the resolution's", linker, traced[t]);
                foreign_test_expect(checks, foreign_test_same_trace(foreign, &linked, is_bfd, traced[t], arena), what, detail);
            }
        }
        if (!counted)
        {
            printf("  %s: %s: %s differs, as documented (%llu differences)\n", tally->check, what, linker, (unsigned long long)local.failures);
        }
    }
    arena_pop_to(arena, mark);
}

// The system's C runtime, as runtime.c finds it.
void foreign_test_system(ForeignTestSystem* system)
{
    Runtime runtime;
    *system = (ForeignTestSystem){ 0 };
    if (runtime_discover(&runtime, RUNTIME_KIND_DYNAMIC) == RUNTIME_ERROR_NONE)
    {
        for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
        {
            snprintf(system->objects[i], sizeof(system->objects[i]), "%.*s", (int)runtime.object_paths[i].length, runtime.object_paths[i].pointer);
        }
        const String8 libc = foreign_directory(runtime.libc_script);
        snprintf(system->directories[0], sizeof(system->directories[0]), "-L%.*s", (int)runtime.gcc_directory.length, runtime.gcc_directory.pointer);
        snprintf(system->directories[1], sizeof(system->directories[1]), "-L%.*s", (int)libc.length, libc.pointer);
        snprintf(system->directories[2], sizeof(system->directories[2]), "-L/lib");
        system->found = true;
    }
    runtime_release(&runtime);
}

void foreign_test_add(ForeignTestLine* line, char* argument, bool ours, bool theirs)
{
    if (ours && line->our_count < BUSTER_FOREIGN_TEST_MAX_ARGUMENTS)
    {
        line->ours[line->our_count] = argument;
        line->our_count += 1;
    }
    if (theirs && line->their_count < BUSTER_FOREIGN_TEST_MAX_ARGUMENTS)
    {
        line->theirs[line->their_count] = argument;
        line->their_count += 1;
    }
}

// GCC's driver's line around a PIE's inputs: the linkers' options and the crt objects before them...
void foreign_test_pie_begin(ForeignTestLine* line, ForeignTestSystem* system)
{
    foreign_test_add(line, (char*)"-pie", false, true);
    foreign_test_add(line, (char*)"-dynamic-linker", false, true);
    foreign_test_add(line, (char*)"/lib64/ld-linux-x86-64.so.2", false, true);
    for (uint32_t i = 0; i < RUNTIME_OBJECT_END; i += 1)
    {
        foreign_test_add(line, system->objects[i], true, true);
    }
}

// ... and libgcc, libc and the crt objects after them.
void foreign_test_pie_end(ForeignTestLine* line, ForeignTestSystem* system)
{
    static char* const libraries[] = {
        "-lgcc",
        "--as-needed",
        "-lgcc_s",
        "--no-as-needed",
        "-lc",
        "-lgcc",
        "--as-needed",
        "-lgcc_s",
        "--no-as-needed",
    };
    for (uint32_t d = 0; d < 3; d += 1)
    {
        foreign_test_add(line, system->directories[d], true, true);
    }
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(libraries); i += 1)
    {
        foreign_test_add(line, libraries[i], true, true);
    }
    for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
    {
        foreign_test_add(line, system->objects[i], true, true);
    }
}

// Copies each unit's object of a generated program (clang's, link_program.c) into `directory` as <name>_u<unit>.o.
bool foreign_test_write_program(const LinkProgram* program, uint32_t unit_count, const char* directory, const char* name, ForeignTestPath* paths, Arena* arena)
{
    BUSTER_UNUSED(arena);
    bool result = true;
    for (uint32_t unit = 0; result && unit < unit_count; unit += 1)
    {
        snprintf(paths[unit], BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/%s_u%u.o", directory, name, unit);
        result = link_program_copy_object(program, unit, paths[unit]);
    }
    return result;
}

// The most units of a program the test writes: test-link's sets have 16 at most.
#define BUSTER_FOREIGN_TEST_MAX_UNITS 64

// The ways a generated program's units go on the command line.
typedef enum ForeignTestLayout
{
    FOREIGN_TEST_OBJECTS,
    FOREIGN_TEST_ARCHIVE,
    FOREIGN_TEST_THIN,
    FOREIGN_TEST_BACK,
    FOREIGN_TEST_LAYOUTS,
} ForeignTestLayout;

static const char* const foreign_test_layout_names[FOREIGN_TEST_LAYOUTS] = {
    [FOREIGN_TEST_OBJECTS] = "objects",
    [FOREIGN_TEST_ARCHIVE] = "an archive after the first unit",
    [FOREIGN_TEST_THIN] = "an archive and a thin archive",
    [FOREIGN_TEST_BACK] = "an archive before the first unit",
};

// The checks every generated program's resolution passes: no failure, every name defined but libc's (bound to a shared
// library), the weak references to nothing the programs and the crt objects have, and the names the linker defines
// (runtime_linker_name: the arrays' bounds, _GLOBAL_OFFSET_TABLE_), which the layout will; and no duplicate.
static void foreign_test_program_checks(ForeignTestTally* tally, const char* what, const Foreign* foreign, bool libc)
{
    char detail[256];
    snprintf(detail, sizeof(detail), "fails: %s", foreign_test_errors[foreign->failure.error]);
    foreign_test_expect(tally, foreign->failure.error == FOREIGN_ERROR_NONE, what, detail);
    for (uint32_t n = 0; foreign->failure.error == FOREIGN_ERROR_NONE && n < foreign->names.count; n += 1)
    {
        const uint8_t resolution = foreign->names.resolution[n];
        const bool linker = runtime_linker_name(libc ? RUNTIME_KIND_DYNAMIC : RUNTIME_KIND_STATIC, foreign->names.bytes[n], foreign->names.length[n]);
        const bool allowed = resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_COMMON || resolution == FOREIGN_RESOLUTION_WEAK ||
                             resolution == FOREIGN_RESOLUTION_WEAK_UNDEFINED || (libc && resolution == FOREIGN_RESOLUTION_SHARED) ||
                             (resolution == FOREIGN_RESOLUTION_UNDEFINED && linker);
        snprintf(detail, sizeof(detail), "%.*s is %s", (int)foreign->names.length[n], foreign->names.bytes[n], foreign_test_resolutions[resolution]);
        foreign_test_expect(tally, allowed && foreign->names.definitions[n] <= 1, what, detail);
    }
}

static bool foreign_test_programs(uint64_t seed, uint32_t functions, bool cross_check, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    ForeignTestTally tally = {
        .check = "programs",
    };
    LinkProgramOptions options[BUSTER_LINK_TEST_PROGRAMS];
    link_test_program_options(options, seed, functions);
    static char archives[3][BUSTER_FOREIGN_TEST_PATH_BYTES];
    ForeignTestPath* paths = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestPath, BUSTER_FOREIGN_TEST_MAX_UNITS);
    ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
    foreign_test_expect(&tally, paths != 0 && line != 0, "room for the programs' paths and line", 0);
    for (uint32_t i = 0; paths != 0 && line != 0 && i < BUSTER_ARRAY_LENGTH(options); i += 1)
    {
        LinkProgram program;
        const bool generated = link_program_generate(&program, options[i]);
        const uint32_t units = options[i].units < BUSTER_FOREIGN_TEST_MAX_UNITS ? options[i].units : BUSTER_FOREIGN_TEST_MAX_UNITS;
        char name[32];
        snprintf(name, sizeof(name), "p%u", i);
        const bool written = generated && foreign_test_write_program(&program, units, directory, name, paths, arena);
        foreign_test_expect(&tally, written, link_test_program_names[i], "the program's objects written");
        const bool libc = options[i].libc;
        for (uint32_t layout = 0; written && (!libc || system->found) && layout < FOREIGN_TEST_LAYOUTS; layout += 1)
        {
            char what[256];
            snprintf(what, sizeof(what), "%s, %s", link_test_program_names[i], foreign_test_layout_names[layout]);
            *line = (ForeignTestLine){ 0 };
            if (libc)
            {
                foreign_test_pie_begin(line, system);
            }
            else
            {
                foreign_test_add(line, (char*)"-static", false, true);
                foreign_test_add(line, (char*)"-e", false, true);
                foreign_test_add(line, (char*)"_start", false, true);
            }
            // The archives: the units after the first, all in one, or split in half, the second half in a thin one.
            const uint32_t split = layout == FOREIGN_TEST_THIN ? 1 + (units - 1) / 2 : units;
            snprintf(archives[0], sizeof(archives[0]), "%s/%s_%u.a", directory, name, layout);
            snprintf(archives[1], sizeof(archives[1]), "%s/%s_%u_thin.a", directory, name, layout);
            char* members[BUSTER_FOREIGN_TEST_MAX_UNITS];
            for (uint32_t u = 0; u < units; u += 1)
            {
                members[u] = paths[u];
            }
            bool made = true;
            if (layout != FOREIGN_TEST_OBJECTS && units > 1)
            {
                made = foreign_test_write_archive(archives[0], members + 1, split - 1, false, arena);
                made = made && (split == units || foreign_test_write_archive(archives[1], members + split, units - split, true, arena));
            }
            foreign_test_expect(&tally, made, what, "the archives written");
            if (layout == FOREIGN_TEST_BACK && units > 1)
            {
                foreign_test_add(line, archives[0], true, true);
            }
            foreign_test_add(line, paths[0], true, true);
            for (uint32_t u = 1; layout == FOREIGN_TEST_OBJECTS && u < units; u += 1)
            {
                foreign_test_add(line, paths[u], true, true);
            }
            if ((layout == FOREIGN_TEST_ARCHIVE || layout == FOREIGN_TEST_THIN) && units > 1)
            {
                foreign_test_add(line, archives[0], true, true);
            }
            if (layout == FOREIGN_TEST_THIN && split < units)
            {
                foreign_test_add(line, archives[1], true, true);
            }
            if (libc)
            {
                foreign_test_pie_end(line, system);
            }
            ForeignCommand command;
            Foreign foreign = { 0 };
            const bool commanded = made && foreign_test_command(&command, line->ours, line->our_count, arena);
            foreign_test_expect(&tally, commanded, what, "the arguments read");
            if (commanded)
            {
                foreign_test_resolve(&tally, what, &command, &foreign, arena);
                foreign_test_program_checks(&tally, what, &foreign, libc);
                if (cross_check)
                {
                    // GNU ld doesn't follow back references: only lld's result must be the resolution's there.
                    foreign_test_against(&tally, what, &foreign, line->theirs, line->their_count, layout != FOREIGN_TEST_BACK || units == 1, true, directory, arena);
                }
                foreign_release(&foreign);
            }
        }
        link_program_release(&program);
    }
    return foreign_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// Compiled programs
//
// Small C (and, where g++ exists, C++) sources that clang compiles, each case a command line of their objects, archives of
// them (thin ones too), shared libraries clang links from them, and -u, linked without libc (-e main) unless a case says:
//   - commons (-fcommon): common symbols of two sizes (the larger wins, its alignment the largest), a common beside a
//     strong definition (the strong one wins) and beside a weak one (the common wins);
//   - GNU ld's common rule: a common symbol that an archive member defines as global data loads the member, one that
//     members define as a function, weakly or as another common doesn't; lld loads none of them (documented);
//   - weak and strong: a weak definition keeps an archive's strong one out, a weak reference loads nothing, a strong
//     reference loads the member whose other definitions then win;
//   - archives: a name two archives define (the first loads), a member that needs another archive's, a member that
//     needs an earlier member of its own archive, a thin archive, --whole-archive, and -u;
//   - back references: an archive before the object that needs it, which lld follows and GNU ld doesn't (documented);
//   - shared libraries: a name a shared library and an archive both define, in every order of the two and the object
//     that refers to it, which GNU ld and lld resolve alike but where the archive comes before the object;
//   - duplicates and undefined names, which both linkers refuse;
//   - COMDAT groups from g++'s inline functions and templates, in objects and in archive members loaded in member order;
//     and one member loaded after a later one, whose group GNU ld and lld keep (they load it first) where this linker
//     keeps the earlier member's (documented);
//   - a C program linked as GCC's driver links a PIE: the crt objects, libgcc, and libc through libc.so's script.

typedef struct ForeignTestSource ForeignTestSource;
struct ForeignTestSource
{
    const char* name;
    const char* flags;
    const char* text;
};

static const ForeignTestSource foreign_test_sources[] = {
    { "cm_main.c", "-fcommon", "int com_int; long com_array[2]; int com_strong; int com_weak;\nint main(void) { return (int)(com_int + com_array[0] + com_strong + com_weak); }\n" },
    { "cm_bigger.c", "-fcommon", "long com_array[8] __attribute__((aligned(32))); int com_strong = 3;\n" },
    { "cm_weak.c", "", "__attribute__((weak)) int com_weak = 5; __attribute__((weak)) int com_int = 7;\n" },
    { "rule_main.c", "-fcommon", "int rule_data; int rule_function; int rule_weak; int rule_common;\nint main(void) { return rule_data + rule_function + rule_weak + rule_common; }\n" },
    { "rule_data.c", "", "int rule_data = 9;\n" },
    { "rule_function.c", "", "int rule_function(void) { return 1; }\n" },
    { "rule_weak.c", "", "__attribute__((weak)) int rule_weak = 2;\n" },
    { "rule_common.c", "-fcommon", "int rule_common; int rule_common_other(void) { return 0; }\n" },
    { "wk_main.c", "",
      "extern int weak_only(void) __attribute__((weak)); extern int strong_in_archive(void); int kept_out(void) __attribute__((weak));\n"
      "int kept_out(void) { return 1; }\n"
      "int main(void) { return strong_in_archive() + kept_out() + (weak_only ? weak_only() : 0); }\n" },
    { "wk_m1.c", "", "extern int m2_name(void); int strong_in_archive(void) { return m2_name(); } __attribute__((weak)) int shared_weak(void) { return 1; }\n" },
    { "wk_m2.c", "", "int m2_name(void) { return 2; } int weak_only(void) { return 3; } int shared_weak(void) { return 2; }\n" },
    { "wk_m3.c", "", "int kept_out(void) { return 4; }\n" },
    { "ar_main.c", "", "extern int first(void); extern int needs_earlier(void);\nint main(void) { return first() + needs_earlier(); }\n" },
    { "ar_first_a.c", "", "extern int second(void); int first(void) { return second(); }\n" },
    { "ar_first_b.c", "", "int first(void) { return 100; }\n" },
    { "ar_second.c", "", "int second(void) { return 2; }\n" },
    { "ar_early.c", "", "int early(void) { return 5; }\n" },
    { "ar_late.c", "", "extern int early(void); int needs_earlier(void) { return early(); }\n" },
    { "ar_undefined.c", "", "int forced(void) { return 6; }\n" },
    { "sh_main.c", "", "extern int shared_name(void); int main(void) { return shared_name(); }\n" },
    { "sh_archive.c", "", "int shared_name(void) { return 1; }\n" },
    { "sh_library.c", "-fPIC", "int shared_name(void) { return 2; } int library_only(void) { return 3; }\n" },
    { "dup_a.c", "", "int duplicate(void) { return 1; } int main(void) { return duplicate(); }\n" },
    { "dup_b.c", "", "int duplicate(void) { return 2; }\n" },
    { "undef_main.c", "", "extern int nowhere(void); extern int weak_nowhere(void) __attribute__((weak));\nint main(void) { return nowhere() + (weak_nowhere ? 1 : 0); }\n" },
    { "hello.c", "", "#include <stdio.h>\nint main(void) { puts(\"hello\"); return 0; }\n" },
    { "co_main.cc", "",
      "#include \"co.h\"\nint a_function(int); int b_function(int);\nint main() { return a_function(1) + b_function(2) + twice(3) + thrice<long>(4) - 39; }\n" },
    { "co_a.cc", "", "#include \"co.h\"\nint a_function(int v) { return twice(v) + thrice(v) + Counter<int>::count(); }\n" },
    { "co_b.cc", "", "#include \"co.h\"\nint c_function(int); int b_function(int v) { return twice(v) + thrice<long>(v) + c_function(v); }\n" },
    { "co_c.cc", "", "#include \"co.h\"\nint c_function(int v) { return thrice(v) + Counter<int>::count(); }\n" },
    { "co_early.cc", "", "#include \"co.h\"\nint early_function(int v) { return twice(v) + 1; }\n" },
    { "co_late.cc", "", "#include \"co.h\"\nint early_function(int); int late_function(int v) { return twice(v) + early_function(v); }\n" },
    { "co_back_main.cc", "", "int late_function(int); int main() { return late_function(1); }\n" },
    { "pb_main.c", "", "extern int probed(void); int main(void) { return probed(); }\n" },
    { "pb_strong.c", "", "int probed(void) { return 1; }\n" },
    { "pb_weak.c", "", "__attribute__((weak)) int probed(void) { return 2; }\n" },
    { "pb_late.c", "", "int probed(void) { return 3; }\n" },
    { "dep_main.c", "", "extern int dependent(void); int main(void) { return dependent(); }\n" },
    { "dep_plain.c", "", "int main(void) { return 0; }\n" },
    { "dep_library.c", "-fPIC", "extern int dep_foo(void); int dependent(void) { return dep_foo(); }\n" },
    { "dep_foo.c", "", "int dep_foo(void) { return 4; }\n" },
    { "ver_main.c", "", "extern int ver_call(void); int main(void) { return ver_call(); }\n" },
    { "ver_start.s", "", ".text\n.globl _start\n.type _start,@function\n_start:\ncall ver_call\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n.section .note.GNU-stack,\"\",@progbits\n" },
    { "ver_weak_main.c", "", "extern int ver_weak_call(void); int main(void) { return ver_weak_call(); }\n" },
    { "ver_reference.c", "", "extern int ver_foo(void); int ver_direct(void) { return ver_foo(); }\n" },
    { "ver_member.c", "", "int ver_foo(void) { return 99; }\n" },
    { "ver_a.c", "-fPIC", "extern int ver_foo(void); int ver_call(void) { return ver_foo(); }\n" },
    { "ver_weak.c", "-fPIC", "extern int ver_foo(void) __attribute__((weak)); int ver_weak_call(void) { return ver_foo ? ver_foo() : 0; }\n" },
    { "ver_base.c", "-fPIC", "int ver_foo(void) { return 11; }\n" },
    { "ver_b.c", "-fPIC", "int ver_impl(void) { return 11; }\n__asm__(\".symver ver_impl,ver_foo@VER_1\");\n" },
    { "clash_main.c", "", "extern int clash_payload(void); int main(void) { return clash_payload(); }\n" },
    { "clash_a.c", "-fPIC", "int clash_first(void) { return 11; }\n" },
    { "clash_b.c", "-fPIC", "int clash_payload(void) { return 37; }\n" },
    { "clash_other.c", "-fPIC", "int clash_payload(void) { return 26; }\n" },
    { "clash_both_main.c", "", "extern int clash_first(void); extern int clash_payload(void); int main(void) { return clash_first() + clash_payload(); }\n" },
    { "clash_late_main.c", "", "extern int clash_head(void); extern int clash_payload(void); int main(void) { return clash_head() + clash_payload(); }\n" },
    { "clash_head.c", "", "extern int clash_first(void); int clash_head(void) { return clash_first(); }\n" },
    { "clash_tail.c", "", "int clash_payload(void) { return 30; }\n" },
};

static const char foreign_test_header_text[] =
    "inline int twice(int v) { return v * 2; }\n"
    "template <typename T> T thrice(T v) { return v * 3; }\n"
    "template <typename T> struct Counter { static int count() { static int calls; calls += 1; return calls; } };\n";

// Compiles the sources into `directory`: each one's object there, by clang or (for .cc) g++. Returns whether C and C++
// each compiled.
static void foreign_test_compile(const char* directory, bool* c, bool* cplusplus, Arena* arena)
{
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char object[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char header[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char include[BUSTER_FOREIGN_TEST_PATH_BYTES + 2];
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char errors[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(header, sizeof(header), "%s/co.h", directory);
    snprintf(include, sizeof(include), "-I%s", directory);
    snprintf(output, sizeof(output), "%s/compile.out", directory);
    snprintf(errors, sizeof(errors), "%s/compile.err", directory);
    *c = true;
    *cplusplus = foreign_test_write(header, foreign_test_header_text, strlen(foreign_test_header_text));
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_test_sources); i += 1)
    {
        const ForeignTestSource* source = &foreign_test_sources[i];
        const bool is_cplusplus = strstr(source->name, ".cc") != 0;
        snprintf(path, sizeof(path), "%s/%s", directory, source->name);
        snprintf(object, sizeof(object), "%s/%.*s.o", directory, (int)(strrchr(source->name, '.') - source->name), source->name);
        // C++ at -O0, so that its inline functions stay out of line, each in its group.
        char* arguments[] = {
            (char*)(is_cplusplus ? "g++" : BUSTER_TEST_CC),
            (char*)"-c",
            (char*)(is_cplusplus ? "-O0" : "-O1"),
            include,
            path,
            (char*)"-o",
            object,
            source->flags[0] != 0 ? (char*)source->flags : 0,
            0,
        };
        const bool written = foreign_test_write(path, source->text, strlen(source->text));
        const bool compiled = written && test_run(arguments, output, errors) == 0;
        *c = *c && (is_cplusplus || compiled);
        *cplusplus = *cplusplus && (!is_cplusplus || compiled);
    }
    BUSTER_UNUSED(arena);
}

// A path in the test's directory.
char* foreign_test_path(const char* directory, const char* name, Arena* arena)
{
    const uint64_t length = strlen(directory) + 1 + strlen(name) + 1;
    char* result = arena_push(arena, length, 1);
    if (result != 0)
    {
        snprintf(result, length, "%s/%s", directory, name);
    }
    return result;
}

// An archive in the test's directory of the objects named (without directory), its path.
char* foreign_test_archive(const char* directory, const char* name, const char* const* objects, uint32_t count, bool thin, Arena* arena)
{
    char* members[16];
    char* result = foreign_test_path(directory, name, arena);
    for (uint32_t i = 0; i < count && i < 16; i += 1)
    {
        members[i] = foreign_test_path(directory, objects[i], arena);
    }
    return result != 0 && foreign_test_write_archive(result, members, count, thin, arena) ? result : 0;
}

// A case: its name, its command line (names in the test's directory, or options as they are, with "@pie" for GCC's
// driver's line around them), whose results the linkers' must be, and checks of the resolution of its own.
typedef struct ForeignTestCase ForeignTestCase;
struct ForeignTestCase
{
    const char* name;
    const char* arguments[24];
    bool bfd;
    bool lld;
    bool cplusplus;
};

// Each case's command line names files the test makes: the objects (x.o), the archives below, libsh.so, and options.
static const ForeignTestCase foreign_test_cases[] = {
    { "commons", { "cm_main.o", "cm_bigger.o", "cm_weak.o" }, true, true, false },
    { "GNU ld's common rule", { "rule_main.o", "librule.a" }, true, false, false },
    { "weak and strong", { "wk_main.o", "libwk.a" }, true, true, false },
    { "the first archive", { "ar_main.o", "libfirst_a.a", "libfirst_b.a", "libsecond.a", "liblate.a" }, true, true, false },
    { "the first archive, swapped", { "ar_main.o", "libfirst_b.a", "libfirst_a.a", "libsecond.a", "liblate.a" }, true, true, false },
    { "a thin archive", { "ar_main.o", "libfirst_thin.a", "libsecond.a", "liblate.a" }, true, true, false },
    { "whole archives", { "ar_main.o", "--whole-archive", "libfirst_a.a", "--no-whole-archive", "libsecond.a", "liblate.a", "libfirst_b.a" }, true, true, false },
    { "-u", { "-u", "forced", "ar_main.o", "libfirst_a.a", "libsecond.a", "liblate.a", "libforced.a" }, true, true, false },
    { "back references", { "libsecond.a", "liblate.a", "ar_main.o", "libfirst_a.a" }, false, true, false },
    { "shared: object, archive, library", { "sh_main.o", "libsh.a", "libsh.so" }, true, true, false },
    { "shared: object, library, archive", { "sh_main.o", "libsh.so", "libsh.a" }, true, true, false },
    { "shared: archive, object, library", { "libsh.a", "sh_main.o", "libsh.so" }, false, true, false },
    { "shared: archive, library, object", { "libsh.a", "libsh.so", "sh_main.o" }, true, true, false },
    { "shared: library, archive, object", { "libsh.so", "libsh.a", "sh_main.o" }, true, true, false },
    { "a duplicate", { "dup_a.o", "dup_b.o" }, true, true, false },
    { "undefined names", { "undef_main.o" }, true, true, false },
    { "a PIE with libc", { "@pie", "hello.o" }, true, true, false },
    { "COMDAT groups", { "co_main.o", "co_a.o", "libco.a" }, true, true, true },
    { "COMDAT groups, members loaded later first", { "co_back_main.o", "libco_back.a" }, false, false, true },
    { "a later weak definition", { "pb_main.o", "libpb.a", "pb_weak.o" }, true, true, false },
    { "a later strong definition", { "pb_main.o", "libpb.a", "pb_late.o" }, true, true, false },
    { "a library's reference", { "dep_main.o", "libdep.so", "libdepfoo.a" }, true, true, false },
    { "an as-needed library's reference", { "dep_main.o", "--as-needed", "libdep.so", "--no-as-needed", "libdepfoo.a" }, true, true, false },
    { "an as-needed library nothing needs", { "dep_plain.o", "--as-needed", "libdep.so", "--no-as-needed", "libdepfoo.a" }, true, false, false },
    { "a versioned library reference skips an unversioned member", { "ver_main.o", "libverA.so", "libverfoo.a", "libverB.so" }, true, true, false },
    { "an as-needed versioned library reference skips an unversioned member", { "ver_main.o", "--as-needed", "libverA.so", "--no-as-needed", "libverfoo.a", "libverB.so" }, true, true, false },
    { "a weak versioned library reference skips an unversioned member", { "ver_weak_main.o", "libverWeak.so", "libverfoo.a", "libverB.so" }, true, true, false },
    { "an object's unversioned reference still loads the member", { "ver_main.o", "ver_reference.o", "libverA.so", "libverfoo.a", "libverB.so" }, true, true, false },
    { "an executable definition beside a versioned library reference", { "ver_main.o", "ver_member.o", "libverA.so", "libverfoo.a", "libverB.so" }, true, true, false },
    { "a versioned reference cannot predate a later ordinary reference", { "ver_main.o", "libverA.so", "libverfoo.a", "ver_member.o", "ver_reference.o", "libverB.so" }, true, true, false },
    { "a thin archive of another archive's member", { "ar_main.o", "libnest.a", "libsecond.a", "liblate.a" }, true, false, false },
    // Two files by one soname (#4194): the loader gets one of them for it, the first needed one.
    { "two libraries by one soname", { "clash_main.o", "libclash_a.so", "libclash_b.so" }, true, true, false },
    { "an as-needed library by an earlier needed one's soname", { "clash_main.o", "libclash_a.so", "--as-needed", "libclash_b.so", "--no-as-needed" }, true, true, false },
    { "an unneeded as-needed library and a later one by its soname", { "clash_main.o", "--as-needed", "libclash_a.so", "libclash_b.so", "--no-as-needed" }, true, false, false },
    { "one as-needed library before and after its reference", { "--as-needed", "libclash_b.so", "clash_main.o", "libclash_b.so", "--no-as-needed" }, true, true, false },
    // A library needed in the same round as an earlier one of its name, which shadows it: its name goes to the next
    // library that exports it; and one needed in an earlier round: its name goes to the archive member after it.
    { "a library shadowed in the round that needs it", { "clash_both_main.o", "--as-needed", "libclash_a.so", "libclash_b.so", "libclash_other.so", "--no-as-needed" }, true, true, false },
    { "a library shadowed a round after it is needed", { "clash_late_main.o", "libclash_head.a", "--as-needed", "libclash_a.so", "libclash_b.so", "--no-as-needed", "libclash_tail.a" }, true, true, false },
};

// What a compiled case's resolution must be, whatever the linkers say: names, each with its resolution and where its
// definition is (the end of its object's name, or of its library's path), a common one's size and alignment, how
// many strong definitions; and the members it loads, each by the end of its name, and how many.
typedef struct ForeignTestExpected ForeignTestExpected;
struct ForeignTestExpected
{
    const char* name;
    uint8_t resolution;
    const char* where;
    uint64_t common_size;
    uint8_t common_alignment;
    uint32_t definitions;
};

typedef struct ForeignTestOutcome ForeignTestOutcome;
struct ForeignTestOutcome
{
    const char* name;
    ForeignTestExpected names[8];
    const char* members[8];
    int32_t member_count;
};

static const ForeignTestOutcome foreign_test_outcomes[] = {
    {
        "commons",
        {
            { "com_int", FOREIGN_RESOLUTION_COMMON, "cm_main.o", 4, 2, 0 },
            { "com_array", FOREIGN_RESOLUTION_COMMON, "cm_bigger.o", 64, 5, 0 },
            { "com_strong", FOREIGN_RESOLUTION_STRONG, "cm_bigger.o", 0, 0, 1 },
            { "com_weak", FOREIGN_RESOLUTION_COMMON, "cm_main.o", 4, 2, 0 },
        },
        { 0 },
        0,
    },
    {
        "GNU ld's common rule",
        {
            { "rule_data", FOREIGN_RESOLUTION_STRONG, "librule.a(rule_data.o)", 0, 0, 1 },
            { "rule_function", FOREIGN_RESOLUTION_COMMON, "rule_main.o", 4, 2, 0 },
            { "rule_weak", FOREIGN_RESOLUTION_COMMON, "rule_main.o", 4, 2, 0 },
            { "rule_common", FOREIGN_RESOLUTION_COMMON, "rule_main.o", 4, 2, 0 },
        },
        { "librule.a(rule_data.o)" },
        1,
    },
    {
        "weak and strong",
        {
            { "strong_in_archive", FOREIGN_RESOLUTION_STRONG, "libwk.a(wk_m1.o)", 0, 0, 1 },
            { "weak_only", FOREIGN_RESOLUTION_STRONG, "libwk.a(wk_m2.o)", 0, 0, 1 },
            { "kept_out", FOREIGN_RESOLUTION_WEAK, "wk_main.o", 0, 0, 0 },
            { "shared_weak", FOREIGN_RESOLUTION_STRONG, "libwk.a(wk_m2.o)", 0, 0, 1 },
        },
        { "libwk.a(wk_m1.o)", "libwk.a(wk_m2.o)" },
        2,
    },
    {
        "the first archive",
        {
            { "first", FOREIGN_RESOLUTION_STRONG, "libfirst_a.a(ar_first_a.o)", 0, 0, 1 },
            { "second", FOREIGN_RESOLUTION_STRONG, "libsecond.a(ar_second.o)", 0, 0, 1 },
            { "early", FOREIGN_RESOLUTION_STRONG, "liblate.a(ar_early.o)", 0, 0, 1 },
        },
        { "libfirst_a.a(ar_first_a.o)", "libsecond.a(ar_second.o)", "liblate.a(ar_late.o)", "liblate.a(ar_early.o)" },
        4,
    },
    {
        "the first archive, swapped",
        {
            { "first", FOREIGN_RESOLUTION_STRONG, "libfirst_b.a(ar_first_b.o)", 0, 0, 1 },
        },
        { "libfirst_b.a(ar_first_b.o)", "liblate.a(ar_late.o)", "liblate.a(ar_early.o)" },
        3,
    },
    {
        "a thin archive",
        {
            { "first", FOREIGN_RESOLUTION_STRONG, "ar_first_a.o)", 0, 0, 1 },
        },
        { "ar_first_a.o)", "libsecond.a(ar_second.o)" },
        4,
    },
    {
        "whole archives",
        {
            { "first", FOREIGN_RESOLUTION_STRONG, "libfirst_a.a(ar_first_a.o)", 0, 0, 1 },
        },
        { "libsecond.a(ar_second.o)", "libfirst_a.a(ar_first_a.o)" },
        4,
    },
    {
        "-u",
        {
            { "forced", FOREIGN_RESOLUTION_STRONG, "libforced.a(ar_undefined.o)", 0, 0, 1 },
        },
        { "libforced.a(ar_undefined.o)" },
        5,
    },
    {
        "back references",
        {
            { "first", FOREIGN_RESOLUTION_STRONG, "libfirst_a.a(ar_first_a.o)", 0, 0, 1 },
            { "second", FOREIGN_RESOLUTION_STRONG, "libsecond.a(ar_second.o)", 0, 0, 1 },
        },
        { "libsecond.a(ar_second.o)", "liblate.a(ar_late.o)", "liblate.a(ar_early.o)" },
        4,
    },
    {
        "shared: object, archive, library",
        {
            { "shared_name", FOREIGN_RESOLUTION_STRONG, "libsh.a(sh_archive.o)", 0, 0, 1 },
        },
        { "libsh.a(sh_archive.o)" },
        1,
    },
    {
        "shared: object, library, archive",
        {
            { "shared_name", FOREIGN_RESOLUTION_SHARED, "libsh.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "shared: archive, object, library",
        {
            { "shared_name", FOREIGN_RESOLUTION_STRONG, "libsh.a(sh_archive.o)", 0, 0, 1 },
        },
        { "libsh.a(sh_archive.o)" },
        1,
    },
    {
        "shared: archive, library, object",
        {
            { "shared_name", FOREIGN_RESOLUTION_SHARED, "libsh.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "shared: library, archive, object",
        {
            { "shared_name", FOREIGN_RESOLUTION_SHARED, "libsh.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "a duplicate",
        {
            { "duplicate", FOREIGN_RESOLUTION_STRONG, "dup_a.o", 0, 0, 2 },
        },
        { 0 },
        0,
    },
    {
        "undefined names",
        {
            { "nowhere", FOREIGN_RESOLUTION_UNDEFINED, "", 0, 0, 0 },
            { "weak_nowhere", FOREIGN_RESOLUTION_WEAK_UNDEFINED, "", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "a PIE with libc",
        {
            { "puts", FOREIGN_RESOLUTION_SHARED, "libc.so.6", 0, 0, 0 },
            { "main", FOREIGN_RESOLUTION_STRONG, "hello.o", 0, 0, 1 },
        },
        { 0 },
        -1,
    },
    {
        "COMDAT groups",
        {
            { "_Z5twicei", FOREIGN_RESOLUTION_WEAK, "co_main.o", 0, 0, 0 },
            { "_Z6thriceIiET_S0_", FOREIGN_RESOLUTION_WEAK, "co_a.o", 0, 0, 0 },
            { "_Z6thriceIlET_S0_", FOREIGN_RESOLUTION_WEAK, "co_main.o", 0, 0, 0 },
        },
        { "libco.a(co_b.o)", "libco.a(co_c.o)" },
        2,
    },
    {
        "COMDAT groups, members loaded later first",
        {
            { "_Z5twicei", FOREIGN_RESOLUTION_WEAK, "libco_back.a(co_early.o)", 0, 0, 0 },
        },
        { "libco_back.a(co_early.o)", "libco_back.a(co_late.o)" },
        2,
    },
    {
        "a later weak definition",
        {
            { "probed", FOREIGN_RESOLUTION_STRONG, "libpb.a(pb_strong.o)", 0, 0, 1 },
        },
        { "libpb.a(pb_strong.o)" },
        1,
    },
    {
        "a later strong definition",
        {
            { "probed", FOREIGN_RESOLUTION_STRONG, "libpb.a(pb_strong.o)", 0, 0, 2 },
        },
        { "libpb.a(pb_strong.o)" },
        1,
    },
    {
        "a library's reference",
        {
            { "dependent", FOREIGN_RESOLUTION_SHARED, "libdep.so", 0, 0, 0 },
            { "dep_foo", FOREIGN_RESOLUTION_STRONG, "libdepfoo.a(dep_foo.o)", 0, 0, 1 },
        },
        { "libdepfoo.a(dep_foo.o)" },
        1,
    },
    {
        "an as-needed library's reference",
        {
            { "dependent", FOREIGN_RESOLUTION_SHARED, "libdep.so", 0, 0, 0 },
            { "dep_foo", FOREIGN_RESOLUTION_STRONG, "libdepfoo.a(dep_foo.o)", 0, 0, 1 },
        },
        { "libdepfoo.a(dep_foo.o)" },
        1,
    },
    {
        "an as-needed library nothing needs",
        {
            { "main", FOREIGN_RESOLUTION_STRONG, "dep_plain.o", 0, 0, 1 },
        },
        { 0 },
        0,
    },
    {
        "two libraries by one soname",
        {
            { "clash_payload", FOREIGN_RESOLUTION_UNDEFINED, "", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "an as-needed library by an earlier needed one's soname",
        {
            { "clash_payload", FOREIGN_RESOLUTION_UNDEFINED, "", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "an unneeded as-needed library and a later one by its soname",
        {
            { "clash_payload", FOREIGN_RESOLUTION_SHARED, "libclash_b.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "one as-needed library before and after its reference",
        {
            { "clash_payload", FOREIGN_RESOLUTION_SHARED, "libclash_b.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "a library shadowed in the round that needs it",
        {
            { "clash_first", FOREIGN_RESOLUTION_SHARED, "libclash_a.so", 0, 0, 0 },
            { "clash_payload", FOREIGN_RESOLUTION_SHARED, "libclash_other.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "a library shadowed a round after it is needed",
        {
            { "clash_head", FOREIGN_RESOLUTION_STRONG, "libclash_head.a(clash_head.o)", 0, 0, 1 },
            { "clash_first", FOREIGN_RESOLUTION_SHARED, "libclash_a.so", 0, 0, 0 },
            { "clash_payload", FOREIGN_RESOLUTION_STRONG, "libclash_tail.a(clash_tail.o)", 0, 0, 1 },
        },
        { "libclash_head.a(clash_head.o)", "libclash_tail.a(clash_tail.o)" },
        2,
    },
    {
        "a versioned library reference skips an unversioned member",
        {
            { "ver_call", FOREIGN_RESOLUTION_SHARED, "libverA.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "an as-needed versioned library reference skips an unversioned member",
        {
            { "ver_call", FOREIGN_RESOLUTION_SHARED, "libverA.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "a weak versioned library reference skips an unversioned member",
        {
            { "ver_weak_call", FOREIGN_RESOLUTION_SHARED, "libverWeak.so", 0, 0, 0 },
        },
        { 0 },
        0,
    },
    {
        "an object's unversioned reference still loads the member",
        {
            { "ver_call", FOREIGN_RESOLUTION_SHARED, "libverA.so", 0, 0, 0 },
            { "ver_foo", FOREIGN_RESOLUTION_STRONG, "libverfoo.a(ver_member.o)", 0, 0, 1 },
        },
        { "libverfoo.a(ver_member.o)" },
        1,
    },
    {
        "an executable definition beside a versioned library reference",
        {
            { "ver_call", FOREIGN_RESOLUTION_SHARED, "libverA.so", 0, 0, 0 },
            { "ver_foo", FOREIGN_RESOLUTION_STRONG, "ver_member.o", 0, 0, 1 },
        },
        { 0 },
        0,
    },
    {
        "a versioned reference cannot predate a later ordinary reference",
        {
            { "ver_call", FOREIGN_RESOLUTION_SHARED, "libverA.so", 0, 0, 0 },
            { "ver_foo", FOREIGN_RESOLUTION_STRONG, "ver_member.o", 0, 0, 1 },
        },
        { 0 },
        0,
    },
    {
        "a thin archive of another archive's member",
        {
            { "first", FOREIGN_RESOLUTION_STRONG, "libnest_inner.a)", 0, 0, 1 },
        },
        { "libnest_inner.a)", "libsecond.a(ar_second.o)" },
        4,
    },
};

static bool foreign_test_ends_with(const char* text, const char* end)
{
    const uint64_t length = strlen(text);
    const uint64_t end_length = strlen(end);
    return length >= end_length && strcmp(text + length - end_length, end) == 0;
}

static void foreign_test_compiled_checks(ForeignTestTally* tally, const ForeignTestCase* test, const Foreign* foreign)
{
    char detail[BUSTER_FOREIGN_TEST_PATH_BYTES * 2];
    char where[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(detail, sizeof(detail), "fails: %s", foreign_test_errors[foreign->failure.error]);
    foreign_test_expect(tally, foreign->failure.error == FOREIGN_ERROR_NONE, test->name, detail);
    const ForeignTestOutcome* outcome = 0;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_test_outcomes); i += 1)
    {
        outcome = strcmp(foreign_test_outcomes[i].name, test->name) == 0 ? &foreign_test_outcomes[i] : outcome;
    }
    for (uint32_t k = 0; outcome != 0 && foreign->failure.error == FOREIGN_ERROR_NONE && k < 8 && outcome->names[k].name != 0; k += 1)
    {
        const ForeignTestExpected* expected = &outcome->names[k];
        const uint32_t name = foreign_test_name(foreign, expected->name);
        bool same = name != 0;
        where[0] = 0;
        if (same)
        {
            const uint32_t n = name - 1;
            const uint8_t resolution = foreign->names.resolution[n];
            if (resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_COMMON || resolution == FOREIGN_RESOLUTION_WEAK)
            {
                foreign_test_object_name(foreign, foreign_symbol_object(foreign, foreign->names.symbol[n]), where, sizeof(where));
            }
            else if (resolution == FOREIGN_RESOLUTION_SHARED)
            {
                const ForeignInput* input = &foreign->inputs[foreign->libraries[foreign->names.library[n]].input];
                snprintf(where, sizeof(where), "%.*s", (int)input->path.length, input->path.pointer);
            }
            same = resolution == expected->resolution && foreign_test_ends_with(where, expected->where) && foreign->names.definitions[n] == expected->definitions &&
                   (resolution != FOREIGN_RESOLUTION_COMMON || (foreign->names.common_size[n] == expected->common_size && foreign->names.common_alignment[n] == expected->common_alignment));
            snprintf(detail, sizeof(detail), "%s is %s in %s with %u definitions, common %llu/%u", expected->name, foreign_test_resolutions[resolution], where,
                     foreign->names.definitions[n], (unsigned long long)foreign->names.common_size[n], foreign->names.common_alignment[n]);
        }
        else
        {
            snprintf(detail, sizeof(detail), "%s isn't a name", expected->name);
        }
        foreign_test_expect(tally, same, test->name, detail);
    }
    uint32_t members = 0;
    for (uint32_t id = 1; outcome != 0 && foreign->failure.error == FOREIGN_ERROR_NONE && id < foreign->object_count; id += 1)
    {
        members += foreign->objects[id].member != 0 ? 1 : 0;
    }
    for (uint32_t m = 0; outcome != 0 && foreign->failure.error == FOREIGN_ERROR_NONE && m < 8 && outcome->members[m] != 0; m += 1)
    {
        bool loaded = false;
        for (uint32_t id = 1; id < foreign->object_count; id += 1)
        {
            foreign_test_object_name(foreign, id, where, sizeof(where));
            loaded = loaded || (foreign->objects[id].member != 0 && foreign_test_ends_with(where, outcome->members[m]));
        }
        snprintf(detail, sizeof(detail), "%s isn't loaded", outcome->members[m]);
        foreign_test_expect(tally, loaded, test->name, detail);
    }
    snprintf(detail, sizeof(detail), "%u members loaded, not %d", members, outcome != 0 ? outcome->member_count : 0);
    foreign_test_expect(tally, outcome == 0 || outcome->member_count < 0 || (int32_t)members == outcome->member_count, test->name, detail);
    foreign_test_expect(tally, outcome != 0, test->name, "the case's outcome");
}

static bool foreign_test_compiled(bool cross_check, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    ForeignTestTally tally = {
        .check = "compiled",
    };
    bool c = false;
    bool cplusplus = false;
    foreign_test_compile(directory, &c, &cplusplus, arena);
    if (!c)
    {
        printf("compiled: clang doesn't compile the sources, so the compiled programs aren't checked\n");
    }
    // The archives.
    static const char* const rule[] = { "rule_data.o", "rule_function.o", "rule_weak.o", "rule_common.o" };
    static const char* const weak[] = { "wk_m1.o", "wk_m2.o", "wk_m3.o" };
    static const char* const first_a[] = { "ar_first_a.o" };
    static const char* const first_b[] = { "ar_first_b.o" };
    static const char* const second[] = { "ar_second.o" };
    static const char* const late[] = { "ar_early.o", "ar_late.o" };
    static const char* const forced[] = { "ar_undefined.o" };
    static const char* const shared[] = { "sh_archive.o" };
    static const char* const comdat[] = { "co_b.o", "co_c.o" };
    static const char* const comdat_back[] = { "co_early.o", "co_late.o" };
    static const char* const probe[] = { "pb_strong.o" };
    static const char* const dependency[] = { "dep_foo.o" };
    static const char* const versioned[] = { "ver_member.o" };
    static const char* const clash_head[] = { "clash_head.o" };
    static const char* const clash_tail[] = { "clash_tail.o" };
    bool made = c;
    made = made && foreign_test_archive(directory, "librule.a", rule, 4, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libwk.a", weak, 3, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libfirst_a.a", first_a, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libfirst_b.a", first_b, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libfirst_thin.a", first_a, 1, true, arena) != 0;
    made = made && foreign_test_archive(directory, "libsecond.a", second, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "liblate.a", late, 2, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libforced.a", forced, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libsh.a", shared, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libpb.a", probe, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libdepfoo.a", dependency, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libverfoo.a", versioned, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libclash_head.a", clash_head, 1, false, arena) != 0;
    made = made && foreign_test_archive(directory, "libclash_tail.a", clash_tail, 1, false, arena) != 0;
    if (cplusplus)
    {
        made = made && foreign_test_archive(directory, "libco.a", comdat, 2, false, arena) != 0;
        made = made && foreign_test_archive(directory, "libco_back.a", comdat_back, 2, false, arena) != 0;
    }
    char library[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char library_object[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char errors[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(library, sizeof(library), "%s/libsh.so", directory);
    snprintf(library_object, sizeof(library_object), "%s/sh_library.o", directory);
    snprintf(output, sizeof(output), "%s/library.out", directory);
    snprintf(errors, sizeof(errors), "%s/library.err", directory);
    char* library_arguments[] = {
        (char*)BUSTER_TEST_CC,
        (char*)"-shared",
        (char*)"-o",
        library,
        library_object,
        0,
    };
    made = made && test_run(library_arguments, output, errors) == 0;
    // A library that refers to a name an archive after it defines.
    char dependency_library[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char dependency_object[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(dependency_library, sizeof(dependency_library), "%s/libdep.so", directory);
    snprintf(dependency_object, sizeof(dependency_object), "%s/dep_library.o", directory);
    char* dependency_arguments[] = {
        (char*)BUSTER_TEST_CC,
        (char*)"-shared",
        (char*)"-o",
        dependency_library,
        dependency_object,
        0,
    };
    made = made && test_run(dependency_arguments, output, errors) == 0;
    // libA's strong and libWeak's weak ver_foo references acquire VER_1 from the bootstrap library. The provider
    // on the final line has only the nondefault ver_foo@VER_1; an intervening archive's bare name cannot satisfy it.
    char version_script[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char version_option[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    char version_base[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(version_script, sizeof(version_script), "%s/ver.map", directory);
    snprintf(version_option, sizeof(version_option), "-Wl,--version-script=%s", version_script);
    snprintf(version_base, sizeof(version_base), "%s/libverBase.so", directory);
    static const char version_map[] = "VER_1 { global: ver_foo; local: *; };\n";
    made = made && foreign_test_write(version_script, version_map, sizeof(version_map) - 1);
    static const char* const version_libraries[][3] = {
        { "libverBase.so", "ver_base.o", "-Wl,-soname,libverB.so" },
        { "libverB.so", "ver_b.o", "-Wl,-soname,libverB.so" },
        { "libverA.so", "ver_a.o", "-Wl,-soname,libverA.so" },
        { "libverWeak.so", "ver_weak.o", "-Wl,-soname,libverWeak.so" },
    };
    // Two libraries by one soname, of different exports (#4194), and another that exports the second one's.
    static const char* const clash_libraries[][3] = {
        { "libclash_a.so", "clash_a.o", "-Wl,-soname,libclash.so.1" },
        { "libclash_b.so", "clash_b.o", "-Wl,-soname,libclash.so.1" },
        { "libclash_other.so", "clash_other.o", "-Wl,-soname,libclash_other.so" },
    };
    for (uint32_t k = 0; made && k < BUSTER_ARRAY_LENGTH(clash_libraries); k += 1)
    {
        snprintf(library, sizeof(library), "%s/%s", directory, clash_libraries[k][0]);
        snprintf(library_object, sizeof(library_object), "%s/%s", directory, clash_libraries[k][1]);
        char* clash_arguments[] = {
            (char*)BUSTER_TEST_CC,
            (char*)"-shared",
            (char*)"-nostdlib",
            (char*)clash_libraries[k][2],
            (char*)"-o",
            library,
            library_object,
            0,
        };
        made = test_run(clash_arguments, output, errors) == 0;
    }
    for (uint32_t v = 0; made && v < BUSTER_ARRAY_LENGTH(version_libraries); v += 1)
    {
        snprintf(library, sizeof(library), "%s/%s", directory, version_libraries[v][0]);
        snprintf(library_object, sizeof(library_object), "%s/%s", directory, version_libraries[v][1]);
        char* version_arguments[] = {
            (char*)BUSTER_TEST_CC,
            (char*)"-shared",
            (char*)"-nostdlib",
            (char*)"-Wl,--no-as-needed",
            (char*)version_libraries[v][2],
            (char*)"-o",
            library,
            library_object,
            v < 2 ? version_option : version_base,
            0,
        };
        made = test_run(version_arguments, output, errors) == 0;
    }
    // A thin archive of another archive's member, as GNU ar writes one when given the archive (a member named "/N:M"),
    // the other archive GNU ar's too, so that its member's name is in its header (the test reads it there).
    char nested[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char nested_inner[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char nested_member[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(nested, sizeof(nested), "%s/libnest.a", directory);
    snprintf(nested_inner, sizeof(nested_inner), "%s/libnest_inner.a", directory);
    snprintf(nested_member, sizeof(nested_member), "%s/ar_first_a.o", directory);
    char* inner_arguments[] = {
        (char*)"ar",
        (char*)"crs",
        nested_inner,
        nested_member,
        0,
    };
    char* nested_arguments[] = {
        (char*)"ar",
        (char*)"crsT",
        nested,
        nested_inner,
        0,
    };
    made = made && test_run(inner_arguments, output, errors) == 0 && test_run(nested_arguments, output, errors) == 0;
    foreign_test_expect(&tally, !c || made, "the archives and the libraries", 0);
    ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
    foreign_test_expect(&tally, line != 0, "room for the compiled cases' line", 0);
    for (uint32_t k = 0; made && line != 0 && k < BUSTER_ARRAY_LENGTH(foreign_test_cases); k += 1)
    {
        const ForeignTestCase* test = &foreign_test_cases[k];
        const uint64_t mark = arena->length;
        *line = (ForeignTestLine){ 0 };
        bool pie = false;
        for (uint32_t a = 0; test->arguments[a] != 0; a += 1)
        {
            pie = pie || strcmp(test->arguments[a], "@pie") == 0;
        }
        if (test->cplusplus && !cplusplus)
        {
            continue;
        }
        if (pie && !system->found)
        {
            continue;
        }
        if (pie)
        {
            foreign_test_pie_begin(line, system);
        }
        else
        {
            foreign_test_add(line, (char*)"-e", false, true);
            foreign_test_add(line, (char*)"main", false, true);
        }
        for (uint32_t a = 0; test->arguments[a] != 0; a += 1)
        {
            const char* argument = test->arguments[a];
            if (strcmp(argument, "@pie") != 0)
            {
                char* value = argument[0] == '-' || (a > 0 && strcmp(test->arguments[a - 1], "-u") == 0) ? (char*)argument : foreign_test_path(directory, argument, arena);
                foreign_test_add(line, value, true, true);
            }
        }
        if (pie)
        {
            foreign_test_pie_end(line, system);
        }
        if (test->cplusplus)
        {
            // libstdc++'s names aren't needed: the sources call nothing of it.
        }
        ForeignCommand command;
        Foreign foreign = { 0 };
        const bool commanded = foreign_test_command(&command, line->ours, line->our_count, arena);
        foreign_test_expect(&tally, commanded, test->name, "the arguments read");
        if (commanded)
        {
            foreign_test_resolve(&tally, test->name, &command, &foreign, arena);
            foreign_test_compiled_checks(&tally, test, &foreign);
            if (cross_check)
            {
                foreign_test_against(&tally, test->name, &foreign, line->theirs, line->their_count, test->bfd, test->lld, directory, arena);
            }
            foreign_release(&foreign);
        }
        arena_pop_to(arena, mark);
    }
    return foreign_test_report(&tally);
}

bool foreign_test_edge(ForeignTestEdge* edge, uint64_t capacity)
{
    const uint64_t page = 4096;
    const uint64_t pages = (capacity + page - 1) / page + 1;
    *edge = (ForeignTestEdge){ 0 };
    uint8_t* mapping = mmap(0, (pages + 1) * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const bool result = mapping != MAP_FAILED && mprotect(mapping + pages * page, page, PROT_NONE) == 0;
    if (result)
    {
        edge->mapping = mapping;
        edge->mapping_size = (pages + 1) * page;
        edge->end = mapping + pages * page;
    }
    return result;
}

void foreign_test_edge_release(ForeignTestEdge* edge)
{
    if (edge->mapping != 0)
    {
        munmap(edge->mapping, edge->mapping_size);
    }
    *edge = (ForeignTestEdge){ 0 };
}

// Resolves a command line of given inputs (`count` of them, names, bytes and flags, 0 for none) on one lane, describing the resolution; *failure gets its failure.
static bool foreign_test_given(const char* const* names, const String8* inputs, const uint8_t* flags, uint32_t count, ForeignFailure* failure, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignArgument arguments[8];
    ForeignCommand command = {
        .arguments = arguments,
        .argument_count = count,
    };
    for (uint32_t i = 0; i < count; i += 1)
    {
        arguments[i] = (ForeignArgument){
            .name = foreign_string(names[i]),
            .flags = flags != 0 ? flags[i] : 0,
            .bytes = inputs[i],
        };
    }
    ForeignTestText text = {
        .bytes = arena_push(arena, 1u << 20, 64),
        .capacity = 1u << 20,
    };
    Foreign foreign;
    *failure = foreign_run(&foreign, &command, 1, 0);
    bool result = text.bytes != 0;
    if (result)
    {
        foreign_test_describe(&foreign, &text);
    }
    foreign_release(&foreign);
    arena_pop_to(arena, mark);
    return result;
}

// The place of an object's global symbol named `name`: its index and its entry's offset in the file.
static bool foreign_test_find_symbol(String8 bytes, const char* name, uint32_t* index, uint64_t* offset, ImportSymbols* table)
{
    ImportElf elf;
    bool result = import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, table).error == IMPORT_ERROR_NONE && table->section != 0;
    bool found = false;
    for (uint32_t i = result ? import_section_header(&elf, table->section).sh_info : 0; result && !found && i < table->count; i += 1)
    {
        const Elf64_Sym symbol = import_symbol(table, i);
        String8 text = { 0 };
        found = import_string(table->names, symbol.st_name, &text) && foreign_test_equal(text, name);
        *index = i;
        *offset = (uint64_t)(table->entries.pointer - bytes.pointer) + (uint64_t)i * sizeof(Elf64_Sym);
    }
    return result && found;
}

// The offset of the header of an object's first section of `type`, and its index.
static bool foreign_test_find_section(String8 bytes, uint32_t type, uint32_t* index, uint64_t* offset)
{
    ImportElf elf;
    bool found = false;
    if (import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE)
    {
        for (uint32_t s = 1; !found && s < elf.section_count; s += 1)
        {
            found = import_section_header(&elf, s).sh_type == type;
            *index = s;
            *offset = elf.section_offset + (uint64_t)s * sizeof(Elf64_Shdr);
        }
    }
    return found;
}

// The check the watchdog names if a resolution's lanes wait for each other for good, which is how lanes that decide
// differently show: one waits at a sync that another skipped.
#define BUSTER_FOREIGN_TEST_TIMEOUT_SECONDS 60
static const char* volatile foreign_test_watched;

static void foreign_test_report_hang(int signal_number)
{
    BUSTER_UNUSED(signal_number);
    char message[256];
    const int length = snprintf(message, sizeof(message), "test-foreign: %s didn't finish in %d s\n", foreign_test_watched, BUSTER_FOREIGN_TEST_TIMEOUT_SECONDS);
    if (length > 0 && write(STDOUT_FILENO, message, (size_t)length) < 0)
    {
        _exit(1);
    }
    _exit(1);
}

// Resolves a command on `lanes` lanes with lane `slow` (plus 1) slow at each decision (ForeignCommand.slow_lane), under
// the watchdog: its failure.
static ForeignFailure foreign_test_slow(const ForeignCommand* given, uint32_t lanes, uint32_t slow, const char* what)
{
    ForeignCommand command = *given;
    command.slow_lane = slow;
    foreign_test_watched = what;
    alarm(BUSTER_FOREIGN_TEST_TIMEOUT_SECONDS);
    Foreign foreign;
    const ForeignFailure result = foreign_run(&foreign, &command, lanes, 0);
    alarm(0);
    foreign_release(&foreign);
    return result;
}

static bool foreign_test_same_failure(const ForeignFailure* a, const ForeignFailure* b)
{
    return a->error == b->error && a->input == b->input && a->member == b->member && a->position == b->position && a->system_error == b->system_error &&
           a->import.error == b->import.error && a->import.section == b->import.section && a->import.symbol == b->import.symbol && a->import.offset == b->import.offset;
}

// A failing command on two and three lanes, each lane the slow one in turn, so that the others decide first and go on
// to the next phase, where one fails while the slow one still decides: every lane must decide alike (the watchdog
// catches one that waits for good), and the failure must be the one lane's.
static void foreign_test_decisions(ForeignTestTally* tally, const char* what, const ForeignCommand* command, const ForeignFailure* expected)
{
    for (uint32_t lanes = 2; lanes <= 3; lanes += 1)
    {
        for (uint32_t slow = 1; slow <= lanes; slow += 1)
        {
            const ForeignFailure got = foreign_test_slow(command, lanes, slow, what);
            char detail[160];
            snprintf(detail, sizeof(detail), "on %u lanes with lane %u slow: %s, not %s", lanes, slow - 1, foreign_test_errors[got.error], foreign_test_errors[expected->error]);
            foreign_test_expect(tally, foreign_test_same_failure(&got, expected), what, detail);
        }
    }
}

// One malformed object: a copy of `base` with `width` bytes at `offset` set to `value`, given alone, which must fail as
// `expected` (the failure's error, and the reader's error, section, symbol and offset).
static void foreign_test_malformed(ForeignTestTally* tally, const char* what, String8 base, uint64_t offset, uint32_t width, uint64_t value, ForeignError error, ImportResult expected,
                                   Arena* arena)
{
    const uint64_t mark = arena->length;
    char* copy = arena_push(arena, base.length, 64);
    if (copy != 0 && offset + width <= base.length)
    {
        memcpy(copy, base.pointer, base.length);
        memcpy(copy + offset, &value, width);
        const char* names[] = {
            "malformed.o",
        };
        const String8 inputs[] = {
            { copy, base.length },
        };
        ForeignFailure failure;
        const bool agree = foreign_test_given(names, inputs, 0, 1, &failure, arena);
        char detail[256];
        snprintf(detail, sizeof(detail), "%s (%s), import error %d, section %u, symbol %u, type %u, offset %llu", foreign_test_errors[failure.error], agree ? "the paths agree" : "the paths differ",
                 failure.import.error, failure.import.section, failure.import.symbol, failure.import.type, (unsigned long long)failure.import.offset);
        foreign_test_expect(tally, agree && failure.error == error && failure.import.error == expected.error && failure.import.section == expected.section &&
                                       failure.import.symbol == expected.symbol && failure.import.offset == expected.offset && failure.input == 0 && failure.member == 0 &&
                                       (expected.type == 0 || failure.import.type == expected.type),
                            what, detail);
        ForeignArgument argument = {
            .name = foreign_string(names[0]),
            .bytes = inputs[0],
        };
        const ForeignCommand command = {
            .arguments = &argument,
            .argument_count = 1,
        };
        foreign_test_decisions(tally, what, &command, &failure);
    }
    else
    {
        foreign_test_expect(tally, false, what, "the copy");
    }
    arena_pop_to(arena, mark);
}

static ImportResult foreign_test_place(ImportError error, uint32_t section, uint32_t symbol, uint32_t type, uint64_t offset)
{
    const ImportResult result = {
        .error = error,
        .section = section,
        .symbol = symbol,
        .type = type,
        .offset = offset,
    };
    return result;
}

// A command line's failure, resolved as it is (files on disk): its error. With a tally, the same failure on more
// lanes, each slow in turn (foreign_test_decisions).
static ForeignFailure foreign_test_failure_on(ForeignTestTally* tally, const char* what, char** arguments, uint32_t count, Arena* arena)
{
    ForeignCommand command;
    ForeignFailure result = foreign_arguments(&command, (int)count, arguments, arena);
    if (result.error == FOREIGN_ERROR_NONE)
    {
        Foreign foreign;
        foreign_test_watched = what != 0 ? what : "a refusal";
        alarm(BUSTER_FOREIGN_TEST_TIMEOUT_SECONDS);
        result = foreign_run(&foreign, &command, 1, 0);
        alarm(0);
        foreign_release(&foreign);
        if (tally != 0)
        {
            foreign_test_decisions(tally, what, &command, &result);
        }
    }
    return result;
}

static ForeignFailure foreign_test_failure(char** arguments, uint32_t count, Arena* arena)
{
    return foreign_test_failure_on(0, 0, arguments, count, arena);
}

// A command line's failure with ForeignCommand.static_refuses_libraries as the source driver's mixed links set it, or
// as link-foreign leaves it; and the same failure on more lanes, each slow in turn (foreign_test_decisions).
static ForeignFailure foreign_test_static_failure(ForeignTestTally* tally, const char* what, char** arguments, uint32_t count, bool refuses, Arena* arena)
{
    ForeignCommand command;
    ForeignFailure result = foreign_arguments(&command, (int)count, arguments, arena);
    if (result.error == FOREIGN_ERROR_NONE)
    {
        Foreign foreign;
        command.static_refuses_libraries = refuses;
        foreign_test_watched = what;
        alarm(BUSTER_FOREIGN_TEST_TIMEOUT_SECONDS);
        result = foreign_run(&foreign, &command, 1, 0);
        alarm(0);
        foreign_release(&foreign);
        foreign_test_decisions(tally, what, &command, &result);
    }
    return result;
}

// lane_run starting no lane: a child limited to the processes it has can't start a thread, and the resolution must
// fail as FOREIGN_ERROR_LANES, with CPUs given and without, rather than succeed having done nothing. RLIMIT_NPROC
// doesn't limit root.
static void foreign_test_unstarted(ForeignTestTally* tally, char** arguments, uint32_t count, Arena* arena)
{
    ForeignCommand command;
    const bool parsed = foreign_arguments(&command, (int)count, arguments, arena).error == FOREIGN_ERROR_NONE;
    if (geteuid() == 0)
    {
        printf("  %s: lanes that don't start aren't checked as root, whom RLIMIT_NPROC doesn't limit\n", tally->check);
    }
    else
    {
        fflush(stdout);
        const pid_t child = parsed ? fork() : -1;
        if (child == 0)
        {
#if BUSTER_SANITIZER_RESOURCES
            lane_test_resources.no_threads = true;
            const bool limited = true;
#else
            const struct rlimit limit = {
                .rlim_cur = 0,
                .rlim_max = 0,
            };
            const bool limited = setrlimit(RLIMIT_NPROC, &limit) == 0;
#endif
            const uint32_t cpus[2] = { 0, 1 };
            Foreign foreign;
            const ForeignFailure pinned = foreign_run(&foreign, &command, 2, cpus);
            foreign_release(&foreign);
            const ForeignFailure unpinned = foreign_run(&foreign, &command, 2, 0);
            foreign_release(&foreign);
            _exit(limited && pinned.error == FOREIGN_ERROR_LANES && unpinned.error == FOREIGN_ERROR_LANES ? 0 : 1);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child;
        foreign_test_expect(tally, waited && WIFEXITED(status) && WEXITSTATUS(status) == 0, "lanes that don't start", "FOREIGN_ERROR_LANES with CPUs given and without");
    }
}

// An edit of an object's bytes: `width` bytes at `offset` set to `value`.
typedef struct ForeignTestEdit ForeignTestEdit;
struct ForeignTestEdit
{
    uint64_t offset;
    uint32_t width;
    uint64_t value;
};

static ForeignTestEdit foreign_test_edit(uint64_t offset, uint32_t width, uint64_t value)
{
    const ForeignTestEdit result = {
        .offset = offset,
        .width = width,
        .value = value,
    };
    return result;
}

// One object given alone, on one lane: whether it describes the resolution and fails alike, the
// type an unsupported symbol or section reports included. *failure is that run's.
static bool foreign_test_paths_agree(String8 bytes, ForeignFailure* failure, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignArgument argument = {
        .name = foreign_string("edited.o"),
        .bytes = bytes,
    };
    const ForeignCommand command = {
        .arguments = &argument,
        .argument_count = 1,
    };
    ForeignTestText text = {
        .bytes = arena_push(arena, 1u << 20, 64),
        .capacity = 1u << 20,
    };
    Foreign foreign;
    *failure = foreign_run(&foreign, &command, 1, 0);
    bool result = text.bytes != 0;
    if (result)
    {
        foreign_test_describe(&foreign, &text);
    }
    foreign_release(&foreign);
    arena_pop_to(arena, mark);
    return result;
}

// What a sweep of edits found: how many objects it gave, how many of them a path refused, and how many the paths read
// differently, with the first of those.
typedef struct ForeignTestSweep ForeignTestSweep;
struct ForeignTestSweep
{
    uint32_t cases;
    uint32_t refused;
    uint32_t differ;
    ForeignTestEdit first[2];
    uint32_t first_count;
};

// A copy of `base` with the edits applied, by both paths.
static void foreign_test_sweep_edits(ForeignTestSweep* sweep, String8 base, const ForeignTestEdit* edits, uint32_t count, Arena* arena)
{
    const uint64_t mark = arena->length;
    char* copy = arena_push(arena, base.length, 64);
    bool applied = copy != 0;
    if (applied)
    {
        memcpy(copy, base.pointer, base.length);
    }
    for (uint32_t e = 0; applied && e < count; e += 1)
    {
        applied = edits[e].width <= sizeof(uint64_t) && edits[e].offset <= base.length && edits[e].width <= base.length - edits[e].offset;
        if (applied)
        {
            memcpy(copy + edits[e].offset, &edits[e].value, edits[e].width);
        }
    }
    ForeignFailure failure = { 0 };
    const String8 edited = {
        .pointer = copy,
        .length = base.length,
    };
    const bool agree = applied && foreign_test_paths_agree(edited, &failure, arena);
    sweep->cases += 1;
    sweep->refused += failure.error != FOREIGN_ERROR_NONE ? 1 : 0;
    if (!agree && sweep->differ == 0)
    {
        sweep->first_count = count < 2 ? count : 2;
        memcpy(sweep->first, edits, sweep->first_count * sizeof(ForeignTestEdit));
    }
    sweep->differ += agree ? 0 : 1;
    arena_pop_to(arena, mark);
}

static void foreign_test_sweep_edit(ForeignTestSweep* sweep, String8 base, uint64_t offset, uint32_t width, uint64_t value, Arena* arena)
{
    const ForeignTestEdit edit = foreign_test_edit(offset, width, value);
    foreign_test_sweep_edits(sweep, base, &edit, 1, arena);
}

// A sweep's verdict: no object read differently by the paths, and both kinds of object among them, refused and read.
static void foreign_test_sweep_expect(ForeignTestTally* tally, const char* what, const ForeignTestSweep* sweep)
{
    char detail[256];
    snprintf(detail, sizeof(detail), "%u objects, %u refused, %u read differently by the paths; the first: %u bytes at %llu set to %#llx%s", sweep->cases, sweep->refused, sweep->differ,
             sweep->first[0].width, (unsigned long long)sweep->first[0].offset, (unsigned long long)sweep->first[0].value, sweep->first_count > 1 ? " and a second edit" : "");
    foreign_test_expect(tally, sweep->differ == 0 && sweep->refused != 0 && sweep->refused != sweep->cases, what, detail);
}

// The vector path's own reports (#3453): it reads every object the exact path reads and refuses every other one as the
// exact path does, with no reader behind it. The exact path (link-foreign --scalar) is the check. One object, rule_main.o,
// edited a field at a time: every global symbol's st_info at each of its 256 values, its name and section index at the
// values the checks tell apart, a common symbol's alignment, and pairs of faults on two symbols of one batch, of which
// the first in the table's order is the one reported; every section header's fields; and the file header's. Then
// string tables that don't end with a NUL: the object's own tables moved to the file's end with bytes after their
// last NUL, which names none of its strings and must read as the object does, a symbol named by those bytes, and a
// table with no NUL at all.
static void foreign_test_vector_reports(ForeignTestTally* tally, String8 object, const ImportSymbols* table, Arena* arena)
{
    ImportElf elf;
    const bool read = import_elf(&elf, object, ET_REL, NULL).error == IMPORT_ERROR_NONE && table->section != 0;
    foreign_test_expect(tally, read, "rule_main.o's sections", 0);
    const uint32_t first_global = read ? import_section_header(&elf, table->section).sh_info : 0;
    const uint64_t entries = read ? (uint64_t)(table->entries.pointer - object.pointer) : 0;
    const uint64_t names_length = table->names.length;
    ForeignTestSweep symbols = { 0 };
    for (uint32_t i = first_global; read && i < table->count; i += 1)
    {
        const uint64_t offset = entries + (uint64_t)i * sizeof(Elf64_Sym);
        const Elf64_Sym symbol = import_symbol(table, i);
        String8 name = { 0 };
        const bool named = import_string(table->names, symbol.st_name, &name);
        for (uint32_t info = 0; info < 256; info += 1)
        {
            foreign_test_sweep_edit(&symbols, object, offset + offsetof(Elf64_Sym, st_info), 1, info, arena);
        }
        const uint64_t name_values[] = {
            0, 1, names_length - 1, names_length, names_length + 1, UINT32_MAX, named ? symbol.st_name + name.length : 0, named && name.length > 1 ? symbol.st_name + 1 : 0,
        };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(name_values); v += 1)
        {
            foreign_test_sweep_edit(&symbols, object, offset + offsetof(Elf64_Sym, st_name), 4, name_values[v], arena);
        }
        const uint64_t section_values[] = {
            SHN_UNDEF, 1, elf.section_count - 1, elf.section_count, SHN_LORESERVE, SHN_LOPROC, SHN_ABS, SHN_COMMON, SHN_XINDEX, SHN_XINDEX - 1,
        };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(section_values); v += 1)
        {
            foreign_test_sweep_edit(&symbols, object, offset + offsetof(Elf64_Sym, st_shndx), 2, section_values[v], arena);
        }
        // A common symbol: each binding with an alignment that is a power of two, one that isn't, and none.
        const uint64_t alignments[] = { 0, 1, 3, 16, 1ull << 63, UINT64_MAX };
        const uint8_t bindings[] = { STB_GLOBAL, STB_WEAK, BUSTER_FOREIGN_UNIQUE, STB_LOCAL };
        for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(alignments); a += 1)
        {
            for (uint32_t b = 0; b < BUSTER_ARRAY_LENGTH(bindings); b += 1)
            {
                const ForeignTestEdit common[] = {
                    foreign_test_edit(offset + offsetof(Elf64_Sym, st_shndx), 2, SHN_COMMON),
                    foreign_test_edit(offset + offsetof(Elf64_Sym, st_value), 8, alignments[a]),
                    foreign_test_edit(offset + offsetof(Elf64_Sym, st_info), 1, ELF64_ST_INFO(bindings[b], STT_OBJECT)),
                };
                foreign_test_sweep_edits(&symbols, object, common, BUSTER_ARRAY_LENGTH(common), arena);
            }
        }
    }
    foreign_test_sweep_expect(tally, "every global symbol's fields, by both paths", &symbols);
    // Two faults in one batch: the first symbol's is the one reported, whichever kind each is. A name's NUL is an empty
    // name, which only the names' lengths show.
    ForeignTestSweep pairs = { 0 };
    for (uint32_t i = first_global; read && i + 1 < table->count; i += 1)
    {
        for (uint32_t j = i + 1; j < table->count && j < i + 3; j += 1)
        {
            const uint32_t pair[2] = { i, j };
            ForeignTestEdit faults[2][6];
            for (uint32_t k = 0; k < 2; k += 1)
            {
                const uint64_t offset = entries + (uint64_t)pair[k] * sizeof(Elf64_Sym);
                const Elf64_Sym symbol = import_symbol(table, pair[k]);
                String8 name = { 0 };
                const bool named = import_string(table->names, symbol.st_name, &name);
                faults[k][0] = foreign_test_edit(offset + offsetof(Elf64_Sym, st_name), 4, named ? symbol.st_name + name.length : 0);
                faults[k][1] = foreign_test_edit(offset + offsetof(Elf64_Sym, st_info), 1, ELF64_ST_INFO(STB_LOCAL, STT_OBJECT));
                faults[k][2] = foreign_test_edit(offset + offsetof(Elf64_Sym, st_info), 1, ELF64_ST_INFO(STB_HIPROC, STT_OBJECT));
                faults[k][3] = foreign_test_edit(offset + offsetof(Elf64_Sym, st_info), 1, ELF64_ST_INFO(STB_GLOBAL, STT_SECTION));
                faults[k][4] = foreign_test_edit(offset + offsetof(Elf64_Sym, st_shndx), 2, elf.section_count);
                faults[k][5] = foreign_test_edit(offset + offsetof(Elf64_Sym, st_shndx), 2, SHN_LOPROC);
            }
            for (uint32_t a = 0; a < 6; a += 1)
            {
                for (uint32_t b = 0; b < 6; b += 1)
                {
                    const ForeignTestEdit both[2] = {
                        faults[0][a],
                        faults[1][b],
                    };
                    foreign_test_sweep_edits(&pairs, object, both, 2, arena);
                }
            }
        }
    }
    char detail[256];
    snprintf(detail, sizeof(detail), "%u objects, %u refused, %u read differently by the paths; the first: %u bytes at %llu set to %#llx", pairs.cases, pairs.refused, pairs.differ,
             pairs.first[0].width, (unsigned long long)pairs.first[0].offset, (unsigned long long)pairs.first[0].value);
    foreign_test_expect(tally, pairs.differ == 0 && (pairs.cases == 0 || pairs.refused == pairs.cases), "two faulty symbols in one batch, by both paths", detail);
    // The section headers and the file header.
    ForeignTestSweep sections = { 0 };
    for (uint32_t index = 1; read && index < elf.section_count; index += 1)
    {
        const uint64_t offset = elf.section_offset + (uint64_t)index * sizeof(Elf64_Shdr);
        const uint64_t section_names = elf.section_names.length;
        const uint64_t name_values[] = { 0, section_names - 1, section_names, UINT32_MAX };
        const uint64_t types[] = { SHT_NULL, SHT_PROGBITS, SHT_SYMTAB, SHT_STRTAB, SHT_RELA, SHT_NOBITS, SHT_REL, SHT_GROUP, SHT_SYMTAB_SHNDX };
        const uint64_t flags[] = { 0, SHF_ALLOC, SHF_EXCLUDE, SHF_EXCLUDE | SHF_ALLOC };
        const uint64_t places[] = { 0, 1, object.length, object.length + 1, UINT64_MAX };
        const uint64_t links[] = { 0, index, table->section, elf.section_count - 1, elf.section_count, UINT32_MAX };
        const uint64_t entry_sizes[] = { 0, 1, sizeof(uint32_t), sizeof(Elf64_Sym), sizeof(Elf64_Rela) };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(name_values); v += 1)
        {
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_name), 4, name_values[v], arena);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(types); v += 1)
        {
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_type), 4, types[v], arena);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(flags); v += 1)
        {
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_flags), 8, flags[v], arena);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(places); v += 1)
        {
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_offset), 8, places[v], arena);
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_size), 8, places[v], arena);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(links); v += 1)
        {
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_link), 4, links[v], arena);
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_info), 4, links[v], arena);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(entry_sizes); v += 1)
        {
            foreign_test_sweep_edit(&sections, object, offset + offsetof(Elf64_Shdr, sh_entsize), 8, entry_sizes[v], arena);
        }
    }
    foreign_test_sweep_expect(tally, "every section header's fields, by both paths", &sections);
    ForeignTestSweep header = { 0 };
    if (read)
    {
        const uint64_t counts[] = { 0, 1, elf.section_count - 1, elf.section_count + 1, SHN_LORESERVE, SHN_XINDEX };
        const uint64_t offsets[] = { 0, sizeof(Elf64_Ehdr), elf.section_offset - 1, elf.section_offset + sizeof(Elf64_Shdr), object.length, UINT64_MAX };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(counts); v += 1)
        {
            foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_shnum), 2, counts[v], arena);
            foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_shstrndx), 2, counts[v], arena);
        }
        for (uint32_t index = 1; index < elf.section_count; index += 1)
        {
            foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_shstrndx), 2, index, arena);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(offsets); v += 1)
        {
            foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_shoff), 8, offsets[v], arena);
        }
        foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_type), 2, ET_DYN, arena);
        foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_machine), 2, EM_386, arena);
        foreign_test_sweep_edit(&header, object, offsetof(Elf64_Ehdr, e_shentsize), 2, sizeof(Elf64_Shdr) - 1, arena);
        foreign_test_sweep_edit(&header, object, EI_CLASS, 1, ELFCLASS32, arena);
    }
    foreign_test_sweep_expect(tally, "the file header's fields, by both paths", &header);
    printf("  malformed: %u objects edited at a symbol, %u at two, %u at a section header and %u at the file header, by both paths; %u refused\n", symbols.cases, pairs.cases,
           sections.cases, header.cases, symbols.refused + pairs.refused + sections.refused + header.refused);
    // String tables that don't end with a NUL. Each of the object's string tables (the symbols' and the sections'
    // names', which clang writes as one) goes to the file's end, followed by `tail`.
    static const char tail[] = "tail";
    const uint64_t tail_bytes = sizeof(tail) - 1;
    uint32_t names_section = 0;
    for (uint32_t index = 1; read && index < elf.section_count; index += 1)
    {
        const Elf64_Shdr section = import_section_header(&elf, index);
        names_section = section.sh_type == SHT_STRTAB && object.pointer + section.sh_offset == elf.section_names.pointer ? index : names_section;
    }
    const uint32_t symbol_names_section = read ? import_section_header(&elf, table->section).sh_link : 0;
    const uint32_t moved[2] = {
        symbol_names_section,
        names_section != symbol_names_section ? names_section : 0,
    };
    uint64_t moved_bytes = 0;
    for (uint32_t m = 0; read && m < 2; m += 1)
    {
        moved_bytes += moved[m] != 0 ? import_section_header(&elf, moved[m]).sh_size + tail_bytes : 0;
    }
    const uint64_t mark = arena->length;
    char* copy = read && names_section != 0 ? arena_push(arena, object.length + moved_bytes, 64) : 0;
    foreign_test_expect(tally, copy != 0, "rule_main.o's string tables", 0);
    if (copy != 0)
    {
        memcpy(copy, object.pointer, object.length);
        uint64_t end = object.length;
        uint64_t symbol_names_end = 0;
        for (uint32_t m = 0; m < 2; m += 1)
        {
            if (moved[m] != 0)
            {
                const uint64_t header_offset = elf.section_offset + (uint64_t)moved[m] * sizeof(Elf64_Shdr);
                const Elf64_Shdr section = import_section_header(&elf, moved[m]);
                const uint64_t size = section.sh_size + tail_bytes;
                memcpy(copy + end, object.pointer + section.sh_offset, section.sh_size);
                memcpy(copy + end + section.sh_size, tail, tail_bytes);
                memcpy(copy + header_offset + offsetof(Elf64_Shdr, sh_offset), &end, sizeof(end));
                memcpy(copy + header_offset + offsetof(Elf64_Shdr, sh_size), &size, sizeof(size));
                symbol_names_end = m == 0 ? section.sh_size : symbol_names_end;
                end += size;
            }
        }
        const String8 open = {
            .pointer = copy,
            .length = object.length + moved_bytes,
        };
        ForeignFailure whole = { 0 };
        ForeignFailure failure = { 0 };
        const bool whole_agrees = foreign_test_paths_agree(object, &whole, arena);
        bool agree = foreign_test_paths_agree(open, &failure, arena);
        snprintf(detail, sizeof(detail), "%s, and %s as the object is (%s)", agree ? "the paths agree" : "the paths differ", foreign_test_errors[failure.error], foreign_test_errors[whole.error]);
        foreign_test_expect(tally, whole_agrees && agree && foreign_test_same_failure(&failure, &whole), "string tables with bytes after their last NUL", detail);
        // The first global symbol named by those bytes: no string, so malformed, at its place.
        const uint64_t first_offset = entries + (uint64_t)first_global * sizeof(Elf64_Sym);
        const uint32_t tail_name = (uint32_t)symbol_names_end;
        memcpy(copy + first_offset + offsetof(Elf64_Sym, st_name), &tail_name, sizeof(tail_name));
        agree = foreign_test_paths_agree(open, &failure, arena);
        snprintf(detail, sizeof(detail), "%s: %s, import error %d, symbol %u, offset %llu", agree ? "the paths agree" : "the paths differ", foreign_test_errors[failure.error], failure.import.error,
                 failure.import.symbol, (unsigned long long)failure.import.offset);
        foreign_test_expect(tally, agree && failure.error == FOREIGN_ERROR_MALFORMED && failure.import.error == IMPORT_ERROR_BOUNDS && failure.import.symbol == first_global &&
                                       failure.import.offset == first_offset,
                            "a symbol named by the bytes after a string table's last NUL", detail);
        // No NUL in the symbols' names at all: no name is a string, and the first global symbol is the one reported.
        const uint64_t names_header = elf.section_offset + (uint64_t)symbol_names_section * sizeof(Elf64_Shdr);
        const uint64_t tail_offset = object.length + symbol_names_end;
        memcpy(copy, object.pointer, object.length);
        memcpy(copy + names_header + offsetof(Elf64_Shdr, sh_offset), &tail_offset, sizeof(tail_offset));
        memcpy(copy + names_header + offsetof(Elf64_Shdr, sh_size), &tail_bytes, sizeof(tail_bytes));
        agree = foreign_test_paths_agree(open, &failure, arena);
        snprintf(detail, sizeof(detail), "%s: %s, import error %d, section %u, symbol %u, offset %llu", agree ? "the paths agree" : "the paths differ", foreign_test_errors[failure.error],
                 failure.import.error, failure.import.section, failure.import.symbol, (unsigned long long)failure.import.offset);
        foreign_test_expect(tally, agree && failure.error == FOREIGN_ERROR_MALFORMED, "a string table without a NUL", detail);
    }
    arena_pop_to(arena, mark);
}

static bool foreign_test_refusals(const char* directory, Arena* arena)
{
    ForeignTestTally tally = {
        .check = "malformed",
    };
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/rule_main.o", directory);
    const String8 object = foreign_test_read(arena, path);
    uint32_t index = 0;
    uint64_t offset = 0;
    ImportSymbols table;
    const bool found = object.pointer != 0 && foreign_test_find_symbol(object, "rule_data", &index, &offset, &table);
    foreign_test_expect(&tally, found, "rule_main.o and its symbol rule_data", 0);
    if (found)
    {
        const uint64_t info = offsetof(Elf64_Sym, st_info);
        const uint64_t shndx = offsetof(Elf64_Sym, st_shndx);
        const uint64_t value = offsetof(Elf64_Sym, st_value);
        const uint64_t name = offsetof(Elf64_Sym, st_name);
        foreign_test_malformed(&tally, "a local symbol among the global ones", object, offset + info, 1, ELF64_ST_INFO(STB_LOCAL, STT_OBJECT), FOREIGN_ERROR_MALFORMED,
                               foreign_test_place(IMPORT_ERROR_BOUNDS, 0, index, 0, offset), arena);
        foreign_test_malformed(&tally, "a global SECTION symbol", object, offset + info, 1, ELF64_ST_INFO(STB_GLOBAL, STT_SECTION), FOREIGN_ERROR_UNSUPPORTED,
                               foreign_test_place(IMPORT_ERROR_UNSUPPORTED, 0, index, STT_SECTION, offset), arena);
        foreign_test_malformed(&tally, "a binding no symbol has", object, offset + info, 1, ELF64_ST_INFO(STB_HIPROC, STT_OBJECT), FOREIGN_ERROR_UNSUPPORTED,
                               foreign_test_place(IMPORT_ERROR_UNSUPPORTED, 0, index, STB_HIPROC, offset), arena);
        foreign_test_malformed(&tally, "a section index past the table", object, offset + shndx, 2, 0xfeff, FOREIGN_ERROR_MALFORMED,
                               foreign_test_place(IMPORT_ERROR_BOUNDS, 0, index, 0, offset), arena);
        foreign_test_malformed(&tally, "a reserved section index", object, offset + shndx, 2, SHN_LOPROC, FOREIGN_ERROR_UNSUPPORTED,
                               foreign_test_place(IMPORT_ERROR_UNSUPPORTED, 0, index, STT_OBJECT, offset), arena);
        foreign_test_malformed(&tally, "a common symbol aligned to 3", object, offset + value, 8, 3, FOREIGN_ERROR_MALFORMED,
                               foreign_test_place(IMPORT_ERROR_BOUNDS, 0, index, 0, offset), arena);
        foreign_test_malformed(&tally, "a name past the string table", object, offset + name, 4, table.names.length, FOREIGN_ERROR_MALFORMED,
                               foreign_test_place(IMPORT_ERROR_BOUNDS, 0, index, 0, offset), arena);
        foreign_test_malformed(&tally, "an empty name", object, offset + name, 4, 0, FOREIGN_ERROR_MALFORMED, foreign_test_place(IMPORT_ERROR_BOUNDS, 0, index, 0, offset), arena);
        uint32_t symtab = 0;
        uint64_t symtab_header = 0;
        const bool has_symtab = foreign_test_find_section(object, SHT_SYMTAB, &symtab, &symtab_header);
        foreign_test_expect(&tally, has_symtab, "rule_main.o's symbol table", 0);
        if (has_symtab)
        {
            foreign_test_malformed(&tally, "the first global past the symbol table", object, symtab_header + offsetof(Elf64_Shdr, sh_info), 4, table.count + 1, FOREIGN_ERROR_MALFORMED,
                                   foreign_test_place(IMPORT_ERROR_BOUNDS, symtab, 0, 0, symtab_header), arena);
        }
        uint32_t rela = 0;
        uint64_t rela_header = 0;
        const bool has_rela = foreign_test_find_section(object, SHT_RELA, &rela, &rela_header);
        foreign_test_expect(&tally, has_rela, "rule_main.o's relocation section", 0);
        if (has_rela)
        {
            foreign_test_malformed(&tally, "a relocation section linked to another section", object, rela_header + offsetof(Elf64_Shdr, sh_link), 4, rela, FOREIGN_ERROR_MALFORMED,
                                   foreign_test_place(IMPORT_ERROR_BOUNDS, rela, 0, 0, rela_header), arena);
            foreign_test_malformed(&tally, "a relocation section for no section", object, rela_header + offsetof(Elf64_Shdr, sh_info), 4, 0, FOREIGN_ERROR_MALFORMED,
                                   foreign_test_place(IMPORT_ERROR_BOUNDS, rela, 0, 0, rela_header), arena);
            foreign_test_malformed(&tally, "an SHT_REL section", object, rela_header + offsetof(Elf64_Shdr, sh_type), 4, SHT_REL, FOREIGN_ERROR_UNSUPPORTED,
                                   foreign_test_place(IMPORT_ERROR_UNSUPPORTED, rela, 0, SHT_REL, rela_header), arena);
            foreign_test_malformed(&tally, "an SHT_CREL section", object, rela_header + offsetof(Elf64_Shdr, sh_type), 4, BUSTER_IMPORT_SHT_CREL, FOREIGN_ERROR_UNSUPPORTED,
                                   foreign_test_place(IMPORT_ERROR_UNSUPPORTED, rela, 0, BUSTER_IMPORT_SHT_CREL, rela_header), arena);
        }
        foreign_test_vector_reports(&tally, object, &table, arena);
    }
    // Files and command lines.
    char missing[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char script[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char directory_option[BUSTER_FOREIGN_TEST_PATH_BYTES + 2];
    snprintf(missing, sizeof(missing), "%s/missing.o", directory);
    snprintf(script, sizeof(script), "%s/broken.so", directory);
    snprintf(directory_option, sizeof(directory_option), "-L%s", directory);
    static const char broken[] = "GROUP ( libc.so.6 \n /* unclosed";
    foreign_test_write(script, broken, sizeof(broken) - 1);
    char* missing_file[] = { missing };
    char* no_library[] = { directory_option, (char*)"-lnothing_by_this_name" };
    char* bad_script[] = { script };
    char* bad_option[] = { (char*)"--no-such-option" };
    ForeignFailure failure = foreign_test_failure_on(&tally, "a missing file", missing_file, 1, arena);
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_FILE && failure.system_error == ENOENT && failure.input == 0, "a missing file", foreign_test_errors[failure.error]);
    failure = foreign_test_failure_on(&tally, "a -l name no directory has", no_library, 2, arena);
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_NOT_FOUND && failure.input == 0, "a -l name no directory has", foreign_test_errors[failure.error]);
    // The unclosed comment is the failure's place.
    failure = foreign_test_failure_on(&tally, "a script that doesn't parse", bad_script, 1, arena);
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_MALFORMED && failure.import.error == IMPORT_ERROR_SCRIPT && failure.import.offset == (uint64_t)(strstr(broken, "/*") - broken),
                        "a script that doesn't parse", foreign_test_errors[failure.error]);
    failure = foreign_test_failure(bad_option, 1, arena);
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_ARGUMENTS && failure.argument == 0, "an unknown option", foreign_test_errors[failure.error]);
    // A shared library opened under -Bstatic, needed or not, on the command line or by a script, which GNU ld and lld
    // refuse ("attempted static link of dynamic object"), when the command asks, as the source driver's mixed links do.
    // Its header is enough: the refusal comes when it is opened. link-foreign's own -Bstatic leaves it to the conversion
    // (this one then fails as malformed, its header alone).
    {
        char dynamic[BUSTER_FOREIGN_TEST_PATH_BYTES];
        char dynamic_script[BUSTER_FOREIGN_TEST_PATH_BYTES];
        char dynamic_input[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
        snprintf(dynamic, sizeof(dynamic), "%s/static-dynamic.so", directory);
        snprintf(dynamic_script, sizeof(dynamic_script), "%s/static-script.so", directory);
        const int input_length = snprintf(dynamic_input, sizeof(dynamic_input), "INPUT ( %s )\n", dynamic);
        Elf64_Ehdr header = { 0 };
        memcpy(header.e_ident, ELFMAG, SELFMAG);
        header.e_ident[EI_CLASS] = ELFCLASS64;
        header.e_ident[EI_DATA] = ELFDATA2LSB;
        header.e_ident[EI_VERSION] = EV_CURRENT;
        header.e_type = ET_DYN;
        header.e_machine = EM_X86_64;
        header.e_version = EV_CURRENT;
        header.e_ehsize = sizeof(Elf64_Ehdr);
        const bool written = foreign_test_write(dynamic, &header, sizeof(header)) && input_length > 0 && foreign_test_write(dynamic_script, dynamic_input, (uint64_t)input_length);
        foreign_test_expect(&tally, written, "a shared library under -Bstatic: its files", dynamic);
        char* static_library[] = { (char*)"-Bstatic", dynamic };
        char* static_script[] = { (char*)"-Bstatic", dynamic_script };
        char* dynamic_library[] = { (char*)"-Bstatic", (char*)"-Bdynamic", dynamic };
        const char* const under = "a shared library under -Bstatic";
        const char* const scripted = "a script's shared library under -Bstatic";
        const char* const after = "a shared library after -Bdynamic";
        const char* const left = "link-foreign's -Bstatic leaves a shared library to the conversion";
        failure = foreign_test_static_failure(&tally, under, static_library, BUSTER_ARRAY_LENGTH(static_library), true, arena);
        foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_STATIC && failure.input == 0, under, foreign_test_errors[failure.error]);
        failure = foreign_test_static_failure(&tally, scripted, static_script, BUSTER_ARRAY_LENGTH(static_script), true, arena);
        foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_STATIC && failure.input == 1, scripted, foreign_test_errors[failure.error]);
        failure = foreign_test_static_failure(&tally, after, dynamic_library, BUSTER_ARRAY_LENGTH(dynamic_library), true, arena);
        foreign_test_expect(&tally, failure.error != FOREIGN_ERROR_STATIC, after, foreign_test_errors[failure.error]);
        failure = foreign_test_static_failure(&tally, left, static_library, BUSTER_ARRAY_LENGTH(static_library), false, arena);
        foreign_test_expect(&tally, failure.error != FOREIGN_ERROR_STATIC, left, foreign_test_errors[failure.error]);
    }
    // A thin archive in the root has its members in the root (#4201), not in the working directory, as bfd finds them.
    // A script's directory drops the '/'s that end it, as GNU ld's ldirname does: -L pkg/ finds a script at
    // pkg//libscript.so and its input at pkg/bar.so. A script in the root has its inputs at /name, as lld finds them,
    // and one without a directory has them in the working directory, as has one that begins with exactly two '/'s,
    // which neither GNU ld nor lld takes for the root. A -L directory that ends in '/' takes a second one, as GNU ld
    // joins it, which a script's input found there without a soname gives its DT_NEEDED entry.
    {
        char joined[BUSTER_FOREIGN_PATH_BYTES] = { 0 };
        const bool rooted = foreign_beside(joined, BUSTER_S8("/thin.a"), BUSTER_S8("standalone.o")) && strcmp(joined, "/standalone.o") == 0;
        foreign_test_expect(&tally, rooted, "a thin archive in the root has its members there", joined);
        memset(joined, 0, sizeof(joined));
        const bool beside = foreign_beside(joined, BUSTER_S8("thin.a"), BUSTER_S8("standalone.o")) && strcmp(joined, "standalone.o") == 0;
        foreign_test_expect(&tally, beside, "a thin archive without a directory has its members in the working one", joined);
        memset(joined, 0, sizeof(joined));
        const bool within = foreign_beside(joined, BUSTER_S8("/usr/lib/thin.a"), BUSTER_S8("m.o")) && strcmp(joined, "/usr/lib/m.o") == 0;
        foreign_test_expect(&tally, within, "a thin archive's directory", joined);
        memset(joined, 0, sizeof(joined));
        const bool slashed = foreign_join(joined, BUSTER_S8("lib/"), "", BUSTER_S8("bar.so"), "") && strcmp(joined, "lib//bar.so") == 0;
        foreign_test_expect(&tally, slashed, "a directory that ends in a slash, as GNU ld joins it", joined);
        const String8 script = foreign_directory(BUSTER_S8("pkg//libscript.so"));
        const bool trimmed = script.length == 3 && memcmp(script.pointer, "pkg", 3) == 0;
        foreign_test_expect(&tally, trimmed, "a script's directory without the slashes that end it", "pkg//libscript.so");
        const bool root = foreign_directory(BUSTER_S8("/libscript.so")).length == 0 && foreign_directory(BUSTER_S8("//libscript.so")).length == 0;
        foreign_test_expect(&tally, root, "a script in the root has no directory", "/libscript.so");
        const bool bare = foreign_directory(BUSTER_S8("libscript.so")).length == 0;
        foreign_test_expect(&tally, bare, "a script without a directory has none", "libscript.so");
        // A script's input beside it: in the root at /name, as lld finds it, and none for a script without a directory,
        // whose inputs are in the working one.
        static const char* const scripts[] = { "/libscript.so", "///libscript.so", "pkg//libscript.so", "/usr/lib/libscript.so" };
        static const char* const besides[] = { "/bar.so", "/bar.so", "pkg/bar.so", "/usr/lib/bar.so" };
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(scripts); k += 1)
        {
            memset(joined, 0, sizeof(joined));
            const String8 script_path = {
                .pointer = (char*)scripts[k],
                .length = strlen(scripts[k]),
            };
            const bool placed = foreign_script_join(joined, script_path, BUSTER_S8("bar.so")) && strcmp(joined, besides[k]) == 0;
            foreign_test_expect(&tally, placed, "a script's input beside it", scripts[k]);
        }
        const bool unplaced = !foreign_script_join(joined, BUSTER_S8("libscript.so"), BUSTER_S8("bar.so"));
        foreign_test_expect(&tally, unplaced, "a script without a directory has its inputs in the working one", "libscript.so");
        const bool doubled = !foreign_script_join(joined, BUSTER_S8("//libscript.so"), BUSTER_S8("bar.so"));
        foreign_test_expect(&tally, doubled, "a script after exactly two slashes has its inputs in the working directory", "//libscript.so");
    }
    // Nested states restore all three input controls, including after changing them again inside an inner state.
    char* states[] = { (char*)"--as-needed", (char*)"-Bstatic", (char*)"--whole-archive", (char*)"--push-state", (char*)"--no-as-needed",
                       (char*)"-Bdynamic", (char*)"--no-whole-archive", (char*)"first.o", (char*)"--push-state", (char*)"--as-needed",
                       (char*)"-Bstatic", (char*)"--whole-archive", (char*)"second.o", (char*)"--pop-state", (char*)"third.o", (char*)"--pop-state", (char*)"fourth.o" };
    ForeignCommand state_command;
    failure = foreign_arguments(&state_command, BUSTER_ARRAY_LENGTH(states), states, arena);
    const uint8_t all_flags = BUSTER_FOREIGN_INPUT_AS_NEEDED | BUSTER_FOREIGN_INPUT_STATIC | BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE;
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_NONE && state_command.argument_count == 4 && state_command.arguments[0].flags == 0 &&
                                   state_command.arguments[1].flags == all_flags && state_command.arguments[2].flags == 0 && state_command.arguments[3].flags == all_flags,
                        "nested linker state restores all input controls", 0);
    char* unbalanced[] = { (char*)"--pop-state" };
    failure = foreign_test_failure(unbalanced, BUSTER_ARRAY_LENGTH(unbalanced), arena);
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_ARGUMENTS && failure.argument == 0, "pop without a push is refused", 0);
    // A FIFO: the open mustn't wait for a writer, and the input isn't a regular file.
    char fifo[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(fifo, sizeof(fifo), "%s/input.fifo", directory);
    unlink(fifo);
    char* fifo_line[] = { fifo };
    const bool made_fifo = mkfifo(fifo, 0600) == 0;
    foreign_test_expect(&tally, made_fifo, "the FIFO", 0);
    if (made_fifo)
    {
        failure = foreign_test_failure_on(&tally, "a FIFO", fifo_line, 1, arena);
        foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_FILE && failure.system_error == EINVAL && failure.input == 0, "a FIFO", foreign_test_errors[failure.error]);
    }
    // The review's case: an input of four bytes, the ELF magic alone, which the lane that opens it refuses, and lanes
    // that don't start.
    char truncated[4] = { 0x7f, 'E', 'L', 'F' };
    ForeignArgument truncated_argument = {
        .name = foreign_string("truncated.o"),
        .bytes = {
            .pointer = truncated,
            .length = sizeof(truncated),
        },
    };
    const ForeignCommand truncated_command = {
        .arguments = &truncated_argument,
        .argument_count = 1,
    };
    Foreign truncated_foreign;
    failure = foreign_run(&truncated_foreign, &truncated_command, 1, 0);
    foreign_release(&truncated_foreign);
    foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_FORMAT && failure.input == 0, "a truncated ELF header", foreign_test_errors[failure.error]);
    foreign_test_decisions(&tally, "a truncated ELF header", &truncated_command, &failure);
    char unstarted_object[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(unstarted_object, sizeof(unstarted_object), "%s/rule_main.o", directory);
    char* unstarted_line[] = { unstarted_object };
    foreign_test_unstarted(&tally, unstarted_line, 1, arena);
    // Archives: a broken member refused only when it loads, a thin archive's missing member, a member that isn't one.
    char archive[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char member[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char main_object[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(archive, sizeof(archive), "%s/broken.a", directory);
    snprintf(member, sizeof(member), "%s/ar_first_a.o", directory);
    snprintf(main_object, sizeof(main_object), "%s/ar_main.o", directory);
    char* members[] = { member };
    const bool archived = found && foreign_test_write_archive(archive, members, 1, false, arena);
    foreign_test_expect(&tally, archived, "write the archive to break", archive);
    if (archived)
    {
        String8 bytes = foreign_test_read(arena, archive);
        ImportArchiveIndex index;
        const bool indexed = bytes.pointer != 0 && import_archive_lazy(&index, bytes, arena).error == IMPORT_ERROR_NONE && index.member_count == 1;
        foreign_test_expect(&tally, indexed, "the archive to break", 0);
        if (indexed)
        {
            // The member's size field made letters: the archive reads, the member doesn't.
            memcpy(bytes.pointer + index.member_offsets[0] + 48, "xx", 2);
            foreign_test_write(archive, bytes.pointer, bytes.length);
            char* unused[] = { archive };
            failure = foreign_test_failure(unused, 1, arena);
            foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_NONE, "a broken member nothing loads", foreign_test_errors[failure.error]);
            char* loads[] = { main_object, archive };
            failure = foreign_test_failure_on(&tally, "a broken member that loads", loads, 2, arena);
            foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_MALFORMED && failure.input == 1 && failure.member == 1 && failure.import.offset == index.member_offsets[0],
                                "a broken member that loads", foreign_test_errors[failure.error]);
        }
    }
    char thin[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char moved[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(thin, sizeof(thin), "%s/thin_missing.a", directory);
    snprintf(moved, sizeof(moved), "%s/ar_first_moved.o", directory);
    char* thin_members[] = { moved };
    String8 copied = foreign_test_read(arena, member);
    const bool thinned = found && copied.pointer != 0 && foreign_test_write(moved, copied.pointer, copied.length) && foreign_test_write_archive(thin, thin_members, 1, true, arena) &&
                         unlink(moved) == 0;
    foreign_test_expect(&tally, thinned, "write the thin archive and remove its member", thin);
    if (thinned)
    {
        char* loads[] = { main_object, thin };
        failure = foreign_test_failure_on(&tally, "a thin archive's missing member", loads, 2, arena);
        foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_FILE && failure.system_error == ENOENT && failure.input == 1 && failure.member == 1, "a thin archive's missing member",
                            foreign_test_errors[failure.error]);
    }
    char odd_archive[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(odd_archive, sizeof(odd_archive), "%s/odd.a", directory);
    // An archive whose member is an archive, which the index lists as defining first.
    char inner[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(inner, sizeof(inner), "%s/inner.a", directory);
    char* inner_members[] = { member };
    const bool nested = found && foreign_test_write_archive(inner, inner_members, 1, false, arena);
    foreign_test_expect(&tally, nested, "write the archive that becomes a member", inner);
    if (nested)
    {
        String8 outer = foreign_test_read(arena, inner);
        ImportArchiveIndex index;
        const bool indexed = outer.pointer != 0 && import_archive_lazy(&index, outer, arena).error == IMPORT_ERROR_NONE && index.member_count == 1;
        foreign_test_expect(&tally, indexed, "the archive whose member becomes an archive", inner);
        if (indexed)
        {
            // The member's bytes made an archive's magic.
            memcpy(outer.pointer + index.member_offsets[0] + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, BUSTER_IMPORT_ARCHIVE_MAGIC, 8);
            foreign_test_write(odd_archive, outer.pointer, outer.length);
            char* loads[] = { main_object, odd_archive };
            failure = foreign_test_failure_on(&tally, "a member that isn't an object", loads, 2, arena);
            foreign_test_expect(&tally, failure.error == FOREIGN_ERROR_UNSUPPORTED && failure.input == 1 && failure.member == 1, "a member that isn't an object",
                                foreign_test_errors[failure.error]);
        }
    }
    return foreign_test_report(&tally);
}

// Page edges: each input in memory, ending at a PROT_NONE page.
// What foreign_map says of a file that it can't map: the call's own error, whatever errno has.
static bool foreign_test_map(const char* directory)
{
    ForeignTestTally tally = {
        .check = "files that can't be mapped",
    };
    char fifo[BUSTER_FOREIGN_TEST_PATH_BYTES + 8];
    char none[BUSTER_FOREIGN_TEST_PATH_BYTES + 8];
    snprintf(fifo, sizeof(fifo), "%s/fifo", directory);
    snprintf(none, sizeof(none), "%s/none", directory);
    foreign_test_expect(&tally, mkfifo(fifo, 0600) == 0, "a FIFO", 0);
    // A file of sysfs is an ordinary one that has a size, and no mapping. A system without sysfs doesn't have it.
    const char* const attribute = "/sys/kernel/uevent_seqnum";
    const struct
    {
        const char* path;
        int error;
    } cases[] = {
        { none, ENOENT },
        { directory, EISDIR },
        { fifo, EINVAL },
        { attribute, access(attribute, F_OK) == 0 ? ENODEV : ENOENT },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        struct stat status;
        int error = 0;
        errno = ENOTTY;
        const String8 mapped = foreign_map(cases[i].path, &error, &status);
        const bool untouched = errno == ENOTTY;
        foreign_test_expect(&tally, mapped.length == 0 && error == cases[i].error, "its error", cases[i].path);
        foreign_test_expect(&tally, untouched, "errno isn't touched", cases[i].path);
        foreign_test_expect(&tally, (status.st_ino != 0) == (error != ENOENT), "its status", cases[i].path);
    }
    unlink(fifo);
    return foreign_test_report(&tally);
}

static bool foreign_test_edges(const char* directory, uint64_t seed, Arena* arena)
{
    ForeignTestTally tally = {
        .check = "page edges",
    };
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char archive_path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char member[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/rule_main.o", directory);
    snprintf(archive_path, sizeof(archive_path), "%s/edge.a", directory);
    snprintf(member, sizeof(member), "%s/rule_data.o", directory);
    char* members[] = { member };
    const String8 object = foreign_test_read(arena, path);
    const bool archived = foreign_test_write_archive(archive_path, members, 1, false, arena);
    const String8 archive = archived ? foreign_test_read(arena, archive_path) : (String8){ 0 };
    // Zeroed, so that both release whether or not their mappings were made (&& skips the second after the first fails).
    ForeignTestEdge edge = { 0 };
    ForeignTestEdge second = { 0 };
    const bool mapped = object.pointer != 0 && archive.pointer != 0 && foreign_test_edge(&edge, object.length) && foreign_test_edge(&second, archive.length);
    foreign_test_expect(&tally, mapped, "the inputs and their pages", 0);
    uint64_t state = seed ^ 0x6a09e667f3bcc909ull;
    uint64_t prefixes = 0;
    uint64_t changes = 0;
    for (uint64_t length = 0; mapped && length <= object.length; length += 1)
    {
        // Every prefix of the object, alone and before the whole archive.
        memcpy(edge.end - length, object.pointer, length);
        memcpy(second.end - archive.length, archive.pointer, archive.length);
        const char* names[] = { "edge.o", "edge.a" };
        const String8 inputs[] = {
            { (char*)edge.end - length, length },
            { (char*)second.end - archive.length, archive.length },
        };
        ForeignFailure failure;
        char detail[64];
        snprintf(detail, sizeof(detail), "a prefix of %llu bytes", (unsigned long long)length);
        foreign_test_expect(&tally, foreign_test_given(names, inputs, 0, 2, &failure, arena), "the paths differ", detail);
        prefixes += 1;
    }
    for (uint64_t length = 0; mapped && length <= archive.length; length += 1)
    {
        // Every prefix of the archive, after the whole object, which needs its member.
        memcpy(edge.end - object.length, object.pointer, object.length);
        memcpy(second.end - length, archive.pointer, length);
        const char* names[] = { "edge.o", "edge.a" };
        const String8 inputs[] = {
            { (char*)edge.end - object.length, object.length },
            { (char*)second.end - length, length },
        };
        ForeignFailure failure;
        char detail[64];
        snprintf(detail, sizeof(detail), "an archive's prefix of %llu bytes", (unsigned long long)length);
        foreign_test_expect(&tally, foreign_test_given(names, inputs, 0, 2, &failure, arena), "the paths differ", detail);
        prefixes += 1;
    }
    uint64_t lookaheads = 0;
    for (uint64_t length = 0; mapped && length <= sizeof(Elf64_Ehdr) + sizeof(Elf64_Shdr) && length <= object.length; length += 1)
    {
        // The header pass reads the next object's e_shoff and e_shnum while it reads an object (#4393): a whole object,
        // then under --whole-archive an archive whose one member is a prefix of one that may end within its file
        // header (a member is an object of the parse whatever its bytes, where a file that short isn't an object).
        const uint64_t archive_bytes = 8 + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + length;
        uint8_t* member_archive = edge.end - archive_bytes;
        memcpy(member_archive, BUSTER_IMPORT_ARCHIVE_MAGIC, 8);
        foreign_test_header((char*)member_archive + 8, "edge.o/", length);
        memcpy(edge.end - length, object.pointer, length);
        const char* names[] = { "whole.o", "edge.a" };
        const String8 inputs[] = {
            object,
            { (char*)member_archive, archive_bytes },
        };
        const uint8_t flags[] = { 0, BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE };
        ForeignFailure failure;
        char detail[64];
        snprintf(detail, sizeof(detail), "a member of %llu bytes after an object", (unsigned long long)length);
        foreign_test_expect(&tally, foreign_test_given(names, inputs, flags, 2, &failure, arena), "the paths differ", detail);
        lookaheads += 1;
    }
    // The next object's section table placed where its first batch would cross the file's end, or past it, or with
    // e_shnum 0: the lookahead asks for no lines outside the file, and the object's own pass refuses it alike.
    const uint64_t shoffs[] = { object.length - sizeof(Elf64_Shdr), object.length - 1, object.length, object.length + 1, UINT64_MAX - 63, UINT64_MAX };
    const uint16_t shnums[] = { 0, 1, BUSTER_IMPORT_BATCH, UINT16_MAX };
    for (uint32_t o = 0; mapped && object.length >= sizeof(Elf64_Ehdr) && o < BUSTER_ARRAY_LENGTH(shoffs); o += 1)
    {
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(shnums); c += 1)
        {
            uint8_t* next = edge.end - object.length;
            memcpy(next, object.pointer, object.length);
            memcpy(next + offsetof(Elf64_Ehdr, e_shoff), &shoffs[o], sizeof(shoffs[o]));
            memcpy(next + offsetof(Elf64_Ehdr, e_shnum), &shnums[c], sizeof(shnums[c]));
            const char* names[] = { "whole.o", "edge.o" };
            const String8 inputs[] = {
                object,
                { (char*)next, object.length },
            };
            ForeignFailure failure;
            char detail[96];
            snprintf(detail, sizeof(detail), "e_shoff %llu, e_shnum %u after an object", (unsigned long long)shoffs[o], (unsigned)shnums[c]);
            foreign_test_expect(&tally, foreign_test_given(names, inputs, 0, 2, &failure, arena), "the paths differ", detail);
            lookaheads += 1;
        }
    }
    for (uint64_t at = 0; mapped && at < object.length; at += 1)
    {
        for (uint32_t kind = 0; kind < 3; kind += 1)
        {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            memcpy(edge.end - object.length, object.pointer, object.length);
            edge.end[(int64_t)at - (int64_t)object.length] = kind == 0 ? 0 : kind == 1 ? 0xff : (uint8_t)(state >> 56);
            const char* names[] = { "edge.o" };
            const String8 inputs[] = {
                { (char*)edge.end - object.length, object.length },
            };
            ForeignFailure failure;
            char detail[64];
            snprintf(detail, sizeof(detail), "byte %llu changed", (unsigned long long)at);
            foreign_test_expect(&tally, foreign_test_given(names, inputs, 0, 1, &failure, arena), "the paths differ", detail);
            changes += 1;
        }
    }
    printf("page edges: %llu prefixes, %llu lookaheads, %llu changed bytes\n", (unsigned long long)prefixes, (unsigned long long)lookaheads, (unsigned long long)changes);
    foreign_test_edge_release(&edge);
    foreign_test_edge_release(&second);
    return foreign_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// The command

// ---------------------------------------------------------------------------------------------------------------------
// Extended section indices
//
// An object made by hand of 65,527 sections, past SHN_LORESERVE (so e_shnum and e_shstrndx are in section 0), its
// global symbols in sections 65522 and 65521 through SHN_XINDEX, the values of SHN_COMMON and SHN_ABS, beside an absolute
// symbol and a common one: each must be what its st_shndx says, the first two ordinary definitions. With a second
// object that defines the first strongly too, it is a duplicate.

typedef struct ForeignTestSymbol ForeignTestSymbol;
struct ForeignTestSymbol
{
    const char* name;
    uint8_t info;
    uint16_t shndx;
    uint32_t extended;
    uint64_t value;
    uint64_t size;
};

// Writes a relocatable object of `section_count` sections: empty PROGBITS but for the last four, its symbol table, its
// strings, its extended indices and the section names, with `symbols` after the null symbol, all global.
static bool foreign_test_write_sections(const char* path, uint32_t section_count, const ForeignTestSymbol* symbols, uint32_t symbol_count, Arena* arena)
{
    const uint64_t mark = arena->length;
    static const char section_names[] = "\0.x\0.symtab\0.strtab\0.symtab_shndx\0.shstrtab";
    const uint32_t symtab = section_count - 4;
    const uint32_t strtab = section_count - 3;
    const uint32_t shndx = section_count - 2;
    const uint32_t shstrtab = section_count - 1;
    uint64_t string_bytes = 1;
    for (uint32_t i = 0; i < symbol_count; i += 1)
    {
        string_bytes += strlen(symbols[i].name) + 1;
    }
    const uint64_t names_at = sizeof(Elf64_Ehdr);
    const uint64_t strings_at = names_at + sizeof(section_names);
    const uint64_t symbols_at = (strings_at + string_bytes + 7) & ~7ull;
    const uint64_t shndx_at = symbols_at + (uint64_t)(symbol_count + 1) * sizeof(Elf64_Sym);
    const uint64_t headers_at = (shndx_at + (uint64_t)(symbol_count + 1) * sizeof(uint32_t) + 7) & ~7ull;
    const uint64_t size = headers_at + (uint64_t)section_count * sizeof(Elf64_Shdr);
    uint8_t* bytes = arena_push(arena, size, 64);
    bool result = bytes != 0;
    if (result)
    {
        memset(bytes, 0, size);
        Elf64_Ehdr header = { 0 };
        memcpy(header.e_ident, ELFMAG, SELFMAG);
        header.e_ident[EI_CLASS] = ELFCLASS64;
        header.e_ident[EI_DATA] = ELFDATA2LSB;
        header.e_ident[EI_VERSION] = EV_CURRENT;
        header.e_type = ET_REL;
        header.e_machine = EM_X86_64;
        header.e_version = EV_CURRENT;
        header.e_shoff = headers_at;
        header.e_ehsize = sizeof(Elf64_Ehdr);
        header.e_shentsize = sizeof(Elf64_Shdr);
        header.e_shnum = section_count < SHN_LORESERVE ? (uint16_t)section_count : 0;
        header.e_shstrndx = section_count < SHN_LORESERVE ? (uint16_t)shstrtab : SHN_XINDEX;
        memcpy(bytes, &header, sizeof(header));
        memcpy(bytes + names_at, section_names, sizeof(section_names));
        uint64_t string_at = 1;
        for (uint32_t i = 0; i < symbol_count; i += 1)
        {
            const uint64_t length = strlen(symbols[i].name);
            memcpy(bytes + strings_at + string_at, symbols[i].name, length);
            const Elf64_Sym symbol = {
                .st_name = (uint32_t)string_at,
                .st_info = symbols[i].info,
                .st_other = STV_DEFAULT,
                .st_shndx = symbols[i].shndx,
                .st_value = symbols[i].value,
                .st_size = symbols[i].size,
            };
            memcpy(bytes + symbols_at + (uint64_t)(i + 1) * sizeof(Elf64_Sym), &symbol, sizeof(symbol));
            memcpy(bytes + shndx_at + (uint64_t)(i + 1) * sizeof(uint32_t), &symbols[i].extended, sizeof(uint32_t));
            string_at += length + 1;
        }
        // Section 0 holds the count and the names' index past SHN_LORESERVE; the others are empty PROGBITS, but the tables.
        for (uint32_t i = 0; i < section_count; i += 1)
        {
            Elf64_Shdr section = { 0 };
            if (i == 0)
            {
                section.sh_size = section_count < SHN_LORESERVE ? 0 : section_count;
                section.sh_link = section_count < SHN_LORESERVE ? 0 : shstrtab;
            }
            else if (i < symtab)
            {
                section.sh_name = 1;
                section.sh_type = SHT_PROGBITS;
                section.sh_flags = SHF_ALLOC;
                section.sh_addralign = 1;
            }
            else if (i == symtab)
            {
                section.sh_name = 4;
                section.sh_type = SHT_SYMTAB;
                section.sh_offset = symbols_at;
                section.sh_size = (uint64_t)(symbol_count + 1) * sizeof(Elf64_Sym);
                section.sh_link = strtab;
                section.sh_info = 1;
                section.sh_addralign = 8;
                section.sh_entsize = sizeof(Elf64_Sym);
            }
            else if (i == strtab)
            {
                section.sh_name = 12;
                section.sh_type = SHT_STRTAB;
                section.sh_offset = strings_at;
                section.sh_size = string_bytes;
                section.sh_addralign = 1;
            }
            else if (i == shndx)
            {
                section.sh_name = 20;
                section.sh_type = SHT_SYMTAB_SHNDX;
                section.sh_offset = shndx_at;
                section.sh_size = (uint64_t)(symbol_count + 1) * sizeof(uint32_t);
                section.sh_link = symtab;
                section.sh_addralign = 4;
                section.sh_entsize = sizeof(uint32_t);
            }
            else
            {
                section.sh_name = 34;
                section.sh_type = SHT_STRTAB;
                section.sh_offset = names_at;
                section.sh_size = sizeof(section_names);
                section.sh_addralign = 1;
            }
            memcpy(bytes + headers_at + (uint64_t)i * sizeof(Elf64_Shdr), &section, sizeof(section));
        }
        result = foreign_test_write(path, bytes, size);
    }
    arena_pop_to(arena, mark);
    return result;
}

// A name's resolution and its counts in a resolution, as the test expects them.
static void foreign_test_expect_name(ForeignTestTally* tally, const char* what, const Foreign* foreign, const char* text, uint8_t resolution, uint32_t definitions)
{
    const uint32_t id = foreign_test_name(foreign, text);
    char detail[256];
    snprintf(detail, sizeof(detail), "%s: %s with %u strong definitions", text, id != 0 ? foreign_test_resolutions[foreign->names.resolution[id - 1]] : "none",
             id != 0 ? foreign->names.definitions[id - 1] : 0);
    foreign_test_expect(tally, id != 0 && foreign->names.resolution[id - 1] == resolution && foreign->names.definitions[id - 1] == definitions, what, detail);
}

static bool foreign_test_extended(const char* directory, Arena* arena)
{
    ForeignTestTally tally = {
        .check = "extended sections",
    };
    static const ForeignTestSymbol many[] = {
        { "extended", ELF64_ST_INFO(STB_GLOBAL, STT_OBJECT), SHN_XINDEX, SHN_COMMON, 0, 4 },
        { "extended_abs_number", ELF64_ST_INFO(STB_GLOBAL, STT_OBJECT), SHN_XINDEX, SHN_ABS, 0, 4 },
        { "true_abs", ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE), SHN_ABS, 0, 42, 0 },
        { "true_common", ELF64_ST_INFO(STB_GLOBAL, STT_OBJECT), SHN_COMMON, 0, 8, 4 },
    };
    static const ForeignTestSymbol again[] = {
        { "extended", ELF64_ST_INFO(STB_GLOBAL, STT_OBJECT), 1, 0, 0, 4 },
    };
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char second[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/extended.o", directory);
    snprintf(second, sizeof(second), "%s/extended_again.o", directory);
    const bool written = foreign_test_write_sections(path, SHN_COMMON + 5, many, BUSTER_ARRAY_LENGTH(many), arena) &&
                         foreign_test_write_sections(second, 6, again, BUSTER_ARRAY_LENGTH(again), arena);
    foreign_test_expect(&tally, written, "the objects", 0);
    char* alone[] = { path };
    char* both[] = { path, second };
    ForeignCommand command;
    const bool alone_commanded = written && foreign_test_command(&command, alone, 1, arena);
    foreign_test_expect(&tally, alone_commanded, "the arguments of one object", 0);
    if (alone_commanded)
    {
        Foreign foreign = { 0 };
        foreign_test_resolve(&tally, "an object of 65,527 sections", &command, &foreign, arena);
        foreign_test_expect(&tally, foreign.failure.error == FOREIGN_ERROR_NONE, "an object of 65,527 sections", foreign_test_errors[foreign.failure.error]);
        foreign_test_expect_name(&tally, "an object of 65,527 sections", &foreign, "extended", FOREIGN_RESOLUTION_STRONG, 1);
        foreign_test_expect_name(&tally, "an object of 65,527 sections", &foreign, "extended_abs_number", FOREIGN_RESOLUTION_STRONG, 1);
        foreign_test_expect_name(&tally, "an object of 65,527 sections", &foreign, "true_abs", FOREIGN_RESOLUTION_STRONG, 1);
        foreign_test_expect_name(&tally, "an object of 65,527 sections", &foreign, "true_common", FOREIGN_RESOLUTION_COMMON, 0);
        foreign_release(&foreign);
    }
    const bool both_commanded = written && foreign_test_command(&command, both, 2, arena);
    foreign_test_expect(&tally, both_commanded, "the arguments of two objects", 0);
    if (both_commanded)
    {
        Foreign foreign = { 0 };
        foreign_test_resolve(&tally, "a second definition", &command, &foreign, arena);
        foreign_test_expect_name(&tally, "a second definition", &foreign, "extended", FOREIGN_RESOLUTION_STRONG, 2);
        foreign_release(&foreign);
    }
    return foreign_test_report(&tally);
}

// The raw driver must preserve the extraction decision through conversion and executable output (#2911). Reuse
// the compiled cases' versioned libraries: an unselected member stays out, while an ordinary reference or explicit
// object definition makes its bare ver_foo an executable export that libA's versioned reference can bind at runtime.
static bool foreign_test_versioned_driver(bool cross_check, const char* directory, Arena* arena)
{
    const uint64_t saved = arena->length;
    ForeignTestTally tally = {
        .check = "versioned library archive driver",
    };
    Runtime runtime;
    const bool found = runtime_discover(&runtime, RUNTIME_KIND_DYNAMIC) == RUNTIME_ERROR_NONE && runtime.loader_path.length != 0;
    foreign_test_expect(&tally, found, "find system loader for versioned archive fixtures", 0);
    static const char* const names[] = {
        "ver_start.o",
        "libverA.so",
        "libverfoo.a",
        "libverB.so",
        "ver_member.o",
        "ver_reference.o",
    };
    char* files[BUSTER_ARRAY_LENGTH(names)];
    bool ready = found;
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(names); f += 1)
    {
        files[f] = foreign_test_path(directory, names[f], arena);
        ready = ready && files[f] != 0;
    }
    foreign_test_expect(&tally, ready, "prepare versioned archive fixture paths", 0);
    for (uint32_t fixture = 0; ready && fixture < 3; fixture += 1)
    {
        const int expected_status = fixture == 0 ? 11 : 99;
        String8 reference = { 0 };
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char name[64];
            char lanes[16];
            snprintf(name, sizeof(name), "versioned_archive_%u_%u", fixture, foreign_test_lanes[l]);
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            char* arguments[20];
            uint32_t count = 0;
            arguments[count++] = (char*)"-pie";
            arguments[count++] = (char*)"--dynamic-linker";
            arguments[count++] = runtime.loader_path.pointer;
            arguments[count++] = (char*)"--lanes";
            arguments[count++] = lanes;
            arguments[count++] = files[0];
            if (fixture != 0)
            {
                arguments[count++] = files[fixture + 3];
            }
            arguments[count++] = (char*)"--as-needed";
            arguments[count++] = files[1];
            arguments[count++] = (char*)"--no-as-needed";
            arguments[count++] = files[2];
            arguments[count++] = files[3];
            const String8 bytes = foreign_driver_test_invoke(&tally, directory, name, "-o", arguments, count, true, expected_status, arena);
            const DynamicTestImage image = dynamic_test_image(bytes);
            Elf64_Sym symbol = { 0 };
            const bool exported = image.valid && foreign_dynamic_test_symbol(&image, "ver_foo", &symbol) != 0 && symbol.st_shndx != SHN_UNDEF;
            foreign_test_expect(&tally, image.valid && exported == (fixture != 0), "only selected executable definitions export the library's bare name", name);
            if (l == 0)
            {
                reference = bytes;
            }
            else
            {
                foreign_test_expect(&tally, foreign_driver_test_same(reference, bytes), "versioned archive output agrees across lanes", name);
            }
        }
        static const char* const linkers[] = {
            "ld.bfd",
            "ld.lld",
        };
        // The archive-skipping case agrees with both linkers. The selected-definition controls above preserve
        // Buster's direct path's by-name exports; GNU ld and lld don't export a bare definition for a versioned
        // DSO reference alone, so their runtime binding isn't the contract those controls check.
        for (uint32_t linker = 0; cross_check && fixture == 0 && linker < BUSTER_ARRAY_LENGTH(linkers); linker += 1)
        {
            ForeignTestPath executable;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(executable, sizeof(executable), "%s/versioned_archive_oracle_%u_%u", directory, fixture, linker);
            snprintf(output, sizeof(output), "%s/versioned_archive_oracle.out", directory);
            snprintf(errors, sizeof(errors), "%s/versioned_archive_oracle.err", directory);
            char* arguments[20];
            uint32_t count = 0;
            arguments[count++] = (char*)linkers[linker];
            arguments[count++] = (char*)"-o";
            arguments[count++] = executable;
            arguments[count++] = (char*)"-pie";
            arguments[count++] = (char*)"--dynamic-linker";
            arguments[count++] = runtime.loader_path.pointer;
            arguments[count++] = files[0];
            if (fixture != 0)
            {
                arguments[count++] = files[fixture + 3];
            }
            arguments[count++] = (char*)"--as-needed";
            arguments[count++] = files[1];
            arguments[count++] = (char*)"--no-as-needed";
            arguments[count++] = files[2];
            arguments[count++] = files[3];
            arguments[count] = 0;
            const bool linked = test_run(arguments, output, errors) == 0;
            foreign_test_expect(&tally, linked, "reference linker accepts versioned archive fixture", linkers[linker]);
            if (linked)
            {
                foreign_test_expect(&tally, foreign_driver_test_run(directory, executable, output, errors, arena) == expected_status,
                                    "reference versioned archive fixture returns the expected status", linkers[linker]);
                const String8 bytes = foreign_test_read(arena, executable);
                const DynamicTestImage image = dynamic_test_image(bytes);
                Elf64_Sym symbol = { 0 };
                const bool exported = image.valid && foreign_dynamic_test_symbol(&image, "ver_foo", &symbol) != 0 && symbol.st_shndx != SHN_UNDEF;
                foreign_test_expect(&tally, image.valid && exported == (fixture != 0), "reference executable exports only selected bare definitions", linkers[linker]);
            }
        }
    }
    runtime_release(&runtime);
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// G5 (#5715). resolution-v1:<reference>:<layout>:<first provider>:<second provider>.
//
// Each provider defines g5_pick and a unique global label at the same instruction. The labels present in the
// final image say which objects loaded. Exactly one must coincide with g5_pick, even when both definitions are
// weak. Only compare addresses within one image. Independently, _start exits with the result of the call, or
// zero for a weak reference that found no definition.

typedef struct ResolutionProvider ResolutionProvider;
struct ResolutionProvider
{
    const char* name;
    bool weak;
    int value;
    char* object;
    char* archive;
};

static char* resolution_assemble(const char* directory, const char* name, const char* text, Arena* arena)
{
    char leaf[64];
    snprintf(leaf, sizeof(leaf), "%s.s", name);
    char* source = foreign_test_path(directory, leaf, arena);
    snprintf(leaf, sizeof(leaf), "%s.o", name);
    char* object = foreign_test_path(directory, leaf, arena);
    snprintf(leaf, sizeof(leaf), "%s.err", name);
    char* errors = foreign_test_path(directory, leaf, arena);
    char* arguments[] = {
        (char*)BUSTER_TEST_CC,
        (char*)"-c",
        source,
        (char*)"-o",
        object,
        0,
    };
    const bool made = source && object && errors && foreign_test_write(source, text, strlen(text)) && test_run(arguments, "/dev/null", errors) == 0;
    if (!made)
    {
        const String8 diagnostic = errors ? foreign_test_read(arena, errors) : (String8){ 0 };
        printf("resolution-v1: could not assemble %s with " BUSTER_TEST_CC " %s\n", name, diagnostic.pointer ? diagnostic.pointer : "");
    }
    return made ? object : 0;
}

static bool resolution_provider(const char* directory, ResolutionProvider* provider, Arena* arena)
{
    char source[512];
    snprintf(source, sizeof(source),
             ".text\n.%s g5_pick\n.type g5_pick,@function\n.globl %s\n"
             "%s:\ng5_pick:\nmov $%d,%%eax\nret\n.size g5_pick,.-g5_pick\n"
             ".section .note.GNU-stack,\"\",@progbits\n",
             provider->weak ? "weak" : "globl", provider->name, provider->name, provider->value);
    provider->object = resolution_assemble(directory, provider->name, source, arena);
    char leaf[64];
    snprintf(leaf, sizeof(leaf), "%s.a", provider->name);
    provider->archive = foreign_test_path(directory, leaf, arena);
    return provider->object && provider->archive && foreign_test_write_archive(provider->archive, &provider->object, 1, false, arena);
}

enum
{
    RESOLUTION_FIRST = 1,
    RESOLUTION_SECOND = 2,
    RESOLUTION_BOTH = RESOLUTION_FIRST | RESOLUTION_SECOND,
};

typedef struct ResolutionAnswer ResolutionAnswer;
struct ResolutionAnswer
{
    const char* winner;
    int status;
    uint32_t loaded;
};

// The layouts below specify which providers load. Among those, a strong definition beats a weak one, the
// first weak wins a tie, and two strong definitions require a diagnostic naming g5_pick.
static ResolutionAnswer resolution_expected(const ResolutionProvider* first, const ResolutionProvider* second, uint32_t loaded)
{
    ResolutionAnswer result = {
        .winner = "none",
        .loaded = loaded,
    };
    if (loaded == RESOLUTION_BOTH && !first->weak && !second->weak)
    {
        result.winner = "duplicate";
        result.status = -1;
        result.loaded = 0;
    }
    else if (loaded != 0)
    {
        const bool take_second = loaded == RESOLUTION_SECOND || (loaded == RESOLUTION_BOTH && first->weak && !second->weak);
        const ResolutionProvider* winner = take_second ? second : first;
        result.winner = winner->name;
        result.status = winner->value;
    }
    return result;
}

static ResolutionAnswer resolution_observe(String8 image, const ResolutionProvider* first, const ResolutionProvider* second)
{
    const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(image);
    Elf64_Sym pick = { 0 };
    const uint32_t count = foreign_driver_symbols_find(&table, "g5_pick", &pick);
    const char* winner = 0;
    uint32_t loaded = 0;
    bool valid = table.valid && count <= 1;
    const ResolutionProvider* providers[] = {
        first,
        second,
    };
    for (uint32_t i = 0; valid && i < BUSTER_ARRAY_LENGTH(providers); i += 1)
    {
        const ResolutionProvider* provider = providers[i];
        Elf64_Sym label = { 0 };
        const uint32_t found = foreign_driver_symbols_find(&table, provider->name, &label);
        if (found != 0)
        {
            loaded |= (uint32_t)1 << i;
            valid = found == 1 && label.st_shndx != SHN_UNDEF && label.st_shndx != SHN_ABS && ELF64_ST_BIND(label.st_info) == STB_GLOBAL;
            if (pick.st_shndx == label.st_shndx && pick.st_value == label.st_value)
            {
                const int binding = provider->weak ? STB_WEAK : STB_GLOBAL;
                valid = valid && !winner && ELF64_ST_BIND(pick.st_info) == binding && ELF64_ST_TYPE(pick.st_info) == STT_FUNC;
                winner = provider->name;
            }
        }
    }
    // GNU ld can omit the unresolved weak symbol. lld and Buster retain a weak UND entry.
    if (!loaded && (!count || (pick.st_shndx == SHN_UNDEF && !pick.st_value && ELF64_ST_BIND(pick.st_info) == STB_WEAK)))
    {
        winner = "none";
    }
    return (ResolutionAnswer){
        .winner = valid && winner ? winner : "invalid",
        .loaded = loaded,
    };
}

typedef struct ResolutionLayout ResolutionLayout;
struct ResolutionLayout
{
    const char* name;
    char* inputs[3];
    uint32_t loaded;
    bool back_reference;
};

typedef enum ResolutionLinker
{
    RESOLUTION_BFD,
    RESOLUTION_LLD,
    RESOLUTION_BUSTER,
    RESOLUTION_PLANTED,
} ResolutionLinker;

static ResolutionAnswer resolution_link(const char* directory, const char* token, ResolutionLinker tool, const ResolutionLayout* layout,
                                        const ResolutionProvider* first, const ResolutionProvider* second, Arena* arena)
{
    static const char* const names[] = {
        [RESOLUTION_BFD] = "ld.bfd",
        [RESOLUTION_LLD] = "ld.lld",
        [RESOLUTION_BUSTER] = "buster",
        [RESOLUTION_PLANTED] = "planted",
    };
    const char* linker = names[tool];
    // Each run has a fresh path, including the negative control. A linker that produces nothing cannot reuse
    // another linker's image or an earlier case's.
    char leaf[160];
    snprintf(leaf, sizeof(leaf), "%s.%s", token, linker);
    char* executable = foreign_test_path(directory, leaf, arena);
    snprintf(leaf, sizeof(leaf), "%s.%s.err", token, linker);
    char* errors = foreign_test_path(directory, leaf, arena);
    const bool external = tool == RESOLUTION_BFD || tool == RESOLUTION_LLD;
    // GNU ld translates the duplicate-definition diagnostic below. Pin only the reference links' locale.
    // Start Buster directly so /proc/self/exe still names the test driver.
    char* arguments[] = {
        (char*)"/usr/bin/env",
        (char*)(external ? "LC_ALL=C" : "/proc/self/exe"),
        (char*)(external ? linker : "link-foreign"),
        (char*)"-static",
        (char*)"-o",
        executable,
        layout->inputs[0],
        layout->inputs[tool == RESOLUTION_PLANTED ? 2 : 1],
        layout->inputs[tool == RESOLUTION_PLANTED ? 1 : 2],
        0,
    };
    char** command = external ? arguments : arguments + 1;
    const int linked = executable && errors ? test_run(command, "/dev/null", errors) : -1;
    ResolutionAnswer result = {
        .winner = "link-error",
        .status = -1,
    };
    if (linked == 0)
    {
        result = resolution_observe(foreign_test_read(arena, executable), first, second);
        char* run[] = {
            executable,
            0,
        };
        result.status = test_run(run, "/dev/null", "/dev/null");
        if (result.status < 0)
        {
            printf("%s %s executable did not exit normally\n", token, linker);
        }
    }
    else
    {
        const String8 diagnostic = linked > 0 ? foreign_test_read(arena, errors) : (String8){ 0 };
        const char* duplicate = tool == RESOLUTION_BFD ? "multiple definition of `g5_pick'" :
                                tool == RESOLUTION_LLD ? "duplicate symbol: g5_pick\n" : "multiple definitions: g5_pick\n";
        if (diagnostic.pointer && strstr(diagnostic.pointer, duplicate))
        {
            result.winner = "duplicate";
        }
        else
        {
            printf("%s %s link failed (%d) %s\n", token, linker, linked, diagnostic.pointer ? diagnostic.pointer : "");
        }
    }
    return result;
}

enum
{
    RESOLUTION_WRONG_WINNER = 1,
    RESOLUTION_WRONG_RESULT = 2,
    RESOLUTION_WRONG_LOAD = 4,
    RESOLUTION_WRONG_OUTCOME = 8,
};

static uint32_t resolution_differences(ResolutionAnswer actual, ResolutionAnswer expected)
{
    uint32_t differences = 0;
    if (actual.status < 0 || expected.status < 0)
    {
        if (strcmp(actual.winner, "duplicate") != 0 || strcmp(expected.winner, "duplicate") != 0)
        {
            differences = RESOLUTION_WRONG_OUTCOME;
        }
    }
    else
    {
        differences = strcmp(actual.winner, expected.winner) != 0 ? RESOLUTION_WRONG_WINNER : 0;
        differences |= actual.status != expected.status ? RESOLUTION_WRONG_RESULT : 0;
        differences |= actual.loaded != expected.loaded ? RESOLUTION_WRONG_LOAD : 0;
    }
    return differences;
}

// Reverse only Buster's two weak objects. The same labels are present and the binding is still WEAK. A
// comparison of binding or of extraction alone would miss this substitution.
static const char resolution_plant[] = "resolution-v1:strong:objects:weak_a:weak_b";

static void resolution_print(const char* name, ResolutionAnswer answer)
{
    printf(" %s=%s", name, answer.winner);
    if (answer.status >= 0)
    {
        printf("/%d", answer.status);
    }
}

static bool resolution_check(const char* directory, const char* token, const ResolutionLayout* layout, const ResolutionProvider* first,
                             const ResolutionProvider* second, bool plant, bool self_test, Arena* arena)
{
    const uint64_t saved = arena->length;
    const ResolutionAnswer expected = resolution_expected(first, second, layout->loaded);
    // In a back reference GNU ld has already passed the first archive. Buster follows lld here
    // (linker/resolve.c). Check both outcomes specifically, even when the providers have the same strength.
    const bool split = layout->back_reference && layout->loaded == RESOLUTION_FIRST;
    const ResolutionAnswer gnu = split ? resolution_expected(first, second, RESOLUTION_SECOND) : expected;
    const ResolutionAnswer bfd = resolution_link(directory, token, RESOLUTION_BFD, layout, first, second, arena);
    const ResolutionAnswer lld = resolution_link(directory, token, RESOLUTION_LLD, layout, first, second, arena);
    const ResolutionAnswer buster = resolution_link(directory, token, plant ? RESOLUTION_PLANTED : RESOLUTION_BUSTER, layout, first, second, arena);
    const uint32_t differences = resolution_differences(buster, lld) | (split ? 0 : resolution_differences(buster, bfd)) |
                                 resolution_differences(bfd, gnu) | resolution_differences(lld, expected);
    bool passed = differences == 0;
    printf("%s", token);
    resolution_print("ld.bfd", bfd);
    resolution_print("ld.lld", lld);
    resolution_print("buster", buster);
    printf("%s%s\n", split ? " (GNU ld back reference)" : "", passed ? "" : " FAIL");
    if (!passed)
    {
        printf("  expected");
        resolution_print("ld.bfd", gnu);
        resolution_print("ld.lld/buster", expected);
        printf("%s%s%s%s\n", differences & RESOLUTION_WRONG_OUTCOME ? " link/run-outcome" : "", differences & RESOLUTION_WRONG_WINNER ? " wrong-winner" : "",
               differences & RESOLUTION_WRONG_RESULT ? " wrong-result" : "", differences & RESOLUTION_WRONG_LOAD ? " wrong-extraction" : "");
        if (differences & RESOLUTION_WRONG_LOAD)
        {
            printf("  loaded providers (1=first, 2=second) ld.bfd=%u ld.lld=%u buster=%u, expected %u/%u/%u\n", bfd.loaded, lld.loaded, buster.loaded,
                   gnu.loaded, expected.loaded, expected.loaded);
        }
        printf("  replay: build/compiler test-foreign --resolution-matrix --replay %s%s\n", token, plant ? " --plant-wrong-winner" : "");
    }
    if (passed && self_test)
    {
        const ResolutionAnswer wrong = resolution_link(directory, token, RESOLUTION_PLANTED, layout, first, second, arena);
        passed = resolution_differences(wrong, lld) == (RESOLUTION_WRONG_WINNER | RESOLUTION_WRONG_RESULT) &&
                 strcmp(wrong.winner, second->name) == 0 && wrong.status == second->value;
        printf("  control %s: %s/%d instead of %s/%d\n", passed ? "caught wrong-winner and wrong-result" : "FAILED", wrong.winner, wrong.status, lld.winner, lld.status);
        printf("  replay: build/compiler test-foreign --resolution-matrix --replay %s --plant-wrong-winner\n", token);
    }
    arena_pop_to(arena, saved);
    return passed;
}

static bool resolution_matrix(const char* directory, const char* replay, bool plant, Arena* arena)
{
    const char* strong = ".text\n.globl _start\n_start:\ncall g5_pick\nmov %eax,%edi\nmov $60,%eax\nsyscall\n"
                         ".section .note.GNU-stack,\"\",@progbits\n";
    const char* weak = ".text\n.weak g5_pick\n.globl _start\n_start:\nmov $g5_pick,%eax\ntest %eax,%eax\njz 1f\ncall *%rax\n"
                       "1: mov %eax,%edi\nmov $60,%eax\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n";
    char* callers[] = {
        resolution_assemble(directory, "strong", strong, arena),
        resolution_assemble(directory, "weak", weak, arena),
    };
    ResolutionProvider providers[] = {
        { .name = "weak_a", .weak = true, .value = 37 },
        { .name = "strong_a", .value = 41 },
        { .name = "weak_b", .weak = true, .value = 67 },
        { .name = "strong_b", .value = 71 },
    };
    bool ready = callers[0] && callers[1];
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(providers); i += 1)
    {
        ready = resolution_provider(directory, &providers[i], arena);
    }
    uint32_t cases = 0;
    uint32_t failures = 0;
    uint32_t controls = 0;
    // One provider from A and one from B, both bindings in both orders. Build each archive once, then give
    // all three linkers the same ordered inputs. A weak undefined symbol alone never extracts a member.
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(providers); i += 1)
    {
        for (uint32_t j = 0; ready && j < BUSTER_ARRAY_LENGTH(providers); j += 1)
        {
            if (i / 2 == j / 2)
            {
                continue;
            }
            const ResolutionProvider* first = &providers[i];
            const ResolutionProvider* second = &providers[j];
            char* members[] = {
                first->object,
                second->object,
            };
            char leaf[64];
            snprintf(leaf, sizeof(leaf), "%s_%s.a", first->name, second->name);
            char* pair = foreign_test_path(directory, leaf, arena);
            ready = pair && foreign_test_write_archive(pair, members, 2, false, arena);
            for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(callers); c += 1)
            {
                char* caller = callers[c];
                const uint32_t extracted = c == 0 ? RESOLUTION_FIRST : 0;
                const ResolutionLayout layouts[] = {
                    { "objects", { caller, first->object, second->object }, RESOLUTION_BOTH },
                    { "object-archive", { caller, first->object, second->archive }, RESOLUTION_FIRST },
                    { "archive-object", { caller, first->archive, second->object }, extracted | RESOLUTION_SECOND },
                    { "archives", { caller, first->archive, second->archive }, extracted },
                    { "members", { caller, pair }, extracted },
                    { "backref", { first->archive, caller, second->archive }, extracted, true },
                };
                for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(layouts); k += 1)
                {
                    const ResolutionLayout* layout = &layouts[k];
                    char token[96];
                    snprintf(token, sizeof(token), "resolution-v1:%s:%s:%s:%s", c == 0 ? "strong" : "weak", layout->name, first->name, second->name);
                    if (!replay || strcmp(replay, token) == 0)
                    {
                        const bool self_test = !replay && strcmp(token, resolution_plant) == 0;
                        controls += self_test;
                        cases += 1;
                        failures += !resolution_check(directory, token, layout, first, second, plant, self_test, arena);
                    }
                }
            }
        }
    }
    if (!ready)
    {
        printf("resolution-v1: could not build the inputs\n");
    }
    else if (replay && cases == 0)
    {
        printf("resolution-v1: unknown replay token '%s'\n", replay);
    }
    else if (!replay && (cases != 96 || controls != 1))
    {
        printf("resolution-v1: expected 96 cases and one control, got %u and %u\n", cases, controls);
    }
    else
    {
        printf("resolution-v1: cases=%u failures=%u\n", cases, failures);
    }
    return ready && (replay ? cases == 1 : cases == 96 && controls == 1) && failures == 0;
}

int run_foreign_tests(int argc, char** argv)
{
    uint64_t seed = 1;
    uint32_t functions = 2000;
    bool cross_check = false;
    bool keep = false;
    bool matrix = false;
    bool plant = false;
    bool program_options = false;
    const char* replay = 0;
    const char* base = oracle_temporary_directory();
    bool valid = true;
    for (int i = 0; valid && i < argc; i += 1)
    {
        const bool has_value = i + 1 < argc;
        if (strcmp(argv[i], "--seed") == 0 && has_value)
        {
            program_options = true;
            seed = strtoull(argv[i + 1], 0, 0);
            i += 1;
        }
        else if (strcmp(argv[i], "--functions") == 0 && has_value)
        {
            program_options = true;
            functions = (uint32_t)strtoul(argv[i + 1], 0, 0);
            i += 1;
        }
        else if (strcmp(argv[i], "--directory") == 0 && has_value)
        {
            base = argv[i + 1];
            i += 1;
        }
        else if (strcmp(argv[i], "--cross-check") == 0)
        {
            cross_check = true;
        }
        else if (strcmp(argv[i], "--keep") == 0)
        {
            keep = true;
        }
        else if (strcmp(argv[i], "--resolution-matrix") == 0 && !matrix)
        {
            matrix = true;
        }
        else if (strcmp(argv[i], "--replay") == 0 && has_value && !replay)
        {
            replay = argv[++i];
        }
        else if (strcmp(argv[i], "--plant-wrong-winner") == 0 && !plant)
        {
            plant = true;
        }
        else
        {
            valid = false;
        }
    }
    valid = valid && (matrix ? !program_options : !replay && !plant);
    if (plant)
    {
        valid = valid && (!replay || strcmp(replay, resolution_plant) == 0);
        replay = resolution_plant;
    }
    char directory[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(directory, sizeof(directory), "%s/buster-foreign-XXXXXX", base);
    Arena arena = arena_reserve(BUSTER_FOREIGN_TEST_ARENA_BYTES);
    struct sigaction watchdog = { .sa_handler = foreign_test_report_hang };
    bool passed = valid;
    const bool created = valid && arena.base && mkdtemp(directory);
    if (!valid)
    {
        printf("usage: test-foreign [--seed N] [--functions N] [--directory PATH] [--cross-check] [--keep]\n"
               "       test-foreign --resolution-matrix [--replay TOKEN] [--plant-wrong-winner] [--directory PATH] [--keep]\n");
    }
    else if (!created)
    {
        printf("test-foreign: no room for the test's arena or directory\n");
        passed = false;
    }
    else if (matrix)
    {
        passed = resolution_matrix(directory, replay, plant, &arena);
    }
    else if (sigaction(SIGALRM, &watchdog, 0) != 0)
    {
        printf("test-foreign: the watchdog's signal handler couldn't be installed\n");
        passed = false;
    }
    else
    {
        ForeignTestSystem system;
        foreign_test_system(&system);
        if (!system.found)
        {
            printf("test-foreign: the system's C runtime isn't where GCC's driver finds it, so the programs that call libc aren't resolved\n");
        }
        passed = foreign_test_programs(seed, functions, cross_check, directory, &system, &arena) && passed;
        passed = foreign_test_compiled(cross_check, directory, &system, &arena) && passed;
        passed = foreign_test_refusals(directory, &arena) && passed;
        passed = foreign_test_edges(directory, seed, &arena) && passed;
        passed = foreign_test_map(directory) && passed;
        passed = foreign_test_extended(directory, &arena) && passed;
        passed = foreign_link_test(directory, &arena, cross_check) && passed;
        passed = foreign_link_test_scripts(&arena, seed) && passed;
        passed = foreign_dynamic_test(directory, &arena, cross_check, &system) && passed;
        passed = foreign_order_test(directory, &arena) && passed;
        passed = foreign_versions_test(directory, &arena) && passed;
        passed = foreign_copy_test(directory, &arena, cross_check, &system) && passed;
        passed = foreign_bounds_test(directory, &arena, cross_check) && passed;
        passed = foreign_stack_test(directory, &arena) && passed;
        passed = foreign_section_flags_test(directory, &arena, cross_check) && passed;
        passed = foreign_unwind_test() && passed;
        passed = foreign_unwind_runtime_test(directory, &arena, cross_check, false, &system) && passed;
        // ld.lld makes this one's object.
        passed = (!cross_check || foreign_unwind_runtime_test(directory, &arena, cross_check, true, &system)) && passed;
        passed = foreign_gc_test() && passed;
        passed = foreign_gc_link_test(directory, &arena, cross_check) && passed;
        passed = foreign_icf_test(directory, &arena, cross_check) && passed;
        passed = foreign_driver_test(directory, &arena, cross_check, &system) && passed;
        passed = foreign_link_order_test(directory, &arena, cross_check) && passed;
        passed = foreign_test_versioned_driver(cross_check, directory, &arena) && passed;
        passed = foreign_driver_dedup_test(directory, &arena, &system) && passed;
        passed = foreign_relink_frames_test(directory, &arena, cross_check, &system) && passed;
        passed = foreign_literals_test(directory, &arena) && passed;
        passed = foreign_driver_pipeline_test(directory, &arena) && passed;
        passed = foreign_place_test(directory, &arena, cross_check) && passed;
        passed = foreign_debug_test(directory, &arena, cross_check, &system) && passed;
    }
    if (created)
    {
        if (!keep)
        {
            char* remove[] = {
                (char*)"rm",
                (char*)"-rf",
                directory,
                0,
            };
            char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
            snprintf(output, sizeof(output), "%s.rm", directory);
            test_run(remove, "/dev/null", "/dev/null");
            BUSTER_UNUSED(output);
        }
        else
        {
            printf("test-foreign: kept %s\n", directory);
        }
    }
    arena_release(&arena);
    return passed ? 0 : 1;
}
