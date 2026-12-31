// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The debug sections of an output for test-foreign-corpus: a part of tests/linker/corpus_contents.c, which includes this file.
//
// Each linker has the inputs' parts of a debug section in an order of its own, but the output says where they are:
//   - an object's .debug_info is where the output has a unit of the same size, and the same bytes outside the relocated fields.
//     So is .debug_frame, by its first record, to which others in it refer;
//   - its fields, which are offsets into the object's other debug sections, say where those are, and so on from there;
//   - .debug_aranges and the sections with the names for a debugger refer to .debug_info: they are found by that offset;
//   - a file of data alone may have a .debug_line and no .debug_info, as clang makes it of an assembler file: that is found as
//     .debug_info is.
// Then every byte of every part and every field are checked:
//   - an address reaches its symbol, where that has a sure place;
//   - an offset into another debug section reaches the same object's part of it, or an equal one where the linker keeps one
//     copy of a COMDAT group's, or is 0 then;
//   - an offset into merged strings reaches the same string.
// Fields to symbols without a sure place, which may be discarded ones too, and thread-local ones are counted as skipped.
// In the end the parts have to cover the output's sections, so that nothing is there that no input has. An object that has
// code or data in the output has to have its debug information there; one that hasn't may have been left out. Which sections an
// object has says the object alone: one that the output doesn't have at all is missing, but for a COMDAT group's, and for what the
// link's options leave out. In a section of merged strings only those that a field refers to are looked at.
//
// An input's sections may be compressed (GNU as does that by default where binutils is configured so, -gz elsewhere), while the
// outputs' aren't. foreign_corpus_unpack decompresses them first, and all of the above goes for them too. One that can't be
// decompressed is wrong. The decoders are the linker's own, so foreign_corpus_unpacked_file compares what they make with objcopy's.

#define BUSTER_FOREIGN_CORPUS_DEBUG_SECTIONS 64
#define BUSTER_FOREIGN_CORPUS_DEBUG_NONE UINT64_MAX
// Between two parts at most this many bytes of zeros, for the second one's alignment.
#define BUSTER_FOREIGN_CORPUS_DEBUG_PADDING 64
// The most units of the same bytes that are tried for one object.
#define BUSTER_FOREIGN_CORPUS_DEBUG_CHOICES 64

// A unit or a set of an output's section: by its size, or by the unit that it refers to.
typedef struct ForeignCorpusDebugUnit ForeignCorpusDebugUnit;
struct ForeignCorpusDebugUnit
{
    uint64_t key;
    uint64_t place;
};

typedef struct ForeignCorpusDebugSpan ForeignCorpusDebugSpan;
struct ForeignCorpusDebugSpan
{
    uint64_t begin;
    uint64_t end;
};

typedef struct ForeignCorpusDebugSection ForeignCorpusDebugSection;
struct ForeignCorpusDebugSection
{
    const char* name;
    const uint8_t* bytes;
    uint64_t size;
    ForeignCorpusDebugUnit* units;
    uint64_t unit_count;
    uint8_t* taken; // the units that are an object's already, where they are looked for by their sizes
    bool leads;     // whether those of every object are, or only those of objects without a .debug_info
    bool merged;    // of strings that the inputs have in a section to be merged
    ForeignCorpusDebugSpan* spans; // of the parts that are found
    uint64_t span_count;
    uint64_t span_capacity;
};

typedef struct ForeignCorpusDebugFile ForeignCorpusDebugFile;
struct ForeignCorpusDebugFile
{
    char* path;
    bool there;
};

typedef struct ForeignCorpusDebug ForeignCorpusDebug;
struct ForeignCorpusDebug
{
    ForeignCorpusDebugSection sections[BUSTER_FOREIGN_CORPUS_DEBUG_SECTIONS];
    uint32_t section_count;
    // Whether the output has more debug sections than that.
    bool full;
    // The files whose debug information isn't there, none of which has anything else in the output.
    uint64_t absent;
    // Which sections of the object that is looked at were compressed, by their numbers, or 0 for none.
    const uint8_t* packed;
    // The files whose debug information is or should be there: --trace doesn't say which of an archive's members of one name is
    // loaded, so that one of them is there is enough.
    ForeignCorpusDebugFile* files;
    uint64_t file_count;
    uint64_t file_capacity;
    // The lists, which grow while the arena of the checks is popped.
    Arena arena;
};

// An object's file with its compressed sections decompressed.
typedef struct ForeignCorpusUnpacked ForeignCorpusUnpacked;
struct ForeignCorpusUnpacked
{
    // The file itself if it has none that can be. Those that can't keep SHF_COMPRESSED.
    String8 file;
    // Which sections were, by their numbers, or 0 for none.
    const uint8_t* packed;
};

// The header of a section that may be decompressed, or one of type 0.
static Elf64_Chdr foreign_corpus_compression(String8 file, const ForeignCorpusSection* section)
{
    Elf64_Chdr result = { 0 };
    // No section is a terabyte: a size like that is damage.
    const uint64_t limit = 1ull << 40;
    if ((section->sh_flags & (SHF_COMPRESSED | SHF_ALLOC)) == SHF_COMPRESSED && foreign_corpus_inside(file, section) && section->sh_size >= sizeof(result))
    {
        memcpy(&result, file.pointer + section->sh_offset, sizeof(result));
    }
    return result.ch_size <= limit && (result.ch_type == ELFCOMPRESS_ZLIB || result.ch_type == ELFCOMPRESS_ZSTD) ? result : (Elf64_Chdr){ 0 };
}

// A copy of the file in the arena with the decompressed sections behind it, to which their headers point. So the rest of the checks
// reads them as if the compiler had written them plain. If the arena has no room for all of them, none is decompressed.
static ForeignCorpusUnpacked foreign_corpus_unpack(String8 file, Arena* arena)
{
    ForeignCorpusUnpacked result = { .file = file };
    const ForeignCorpusObject object = foreign_corpus_object(file);
    uint64_t length = (file.length + 7) & ~7ull;
    uint64_t count = 0;
    bool fits = true;
    for (uint64_t s = 1; s < object.section_count; s += 1)
    {
        const Elf64_Chdr compression = foreign_corpus_compression(file, &object.sections[s]);
        fits = fits && !__builtin_add_overflow(length, (compression.ch_size + 7) & ~7ull, &length);
        count += compression.ch_type != 0 ? 1 : 0;
    }
    uint8_t* packed = fits && count != 0 ? arena_push(arena, object.section_count, 1) : 0;
    char* copy = packed != 0 ? arena_push(arena, length, 64) : 0;
    if (copy != 0)
    {
        memset(packed, 0, object.section_count);
        memcpy(copy, file.pointer, file.length);
        ForeignCorpusSection* sections = (ForeignCorpusSection*)(void*)(copy + ((const char*)object.sections - file.pointer));
        uint64_t end = (file.length + 7) & ~7ull;
        for (uint64_t s = 1; s < object.section_count; s += 1)
        {
            const Elf64_Chdr compression = foreign_corpus_compression(file, &object.sections[s]);
            // Only a section that lies in the file has bytes to point at.
            if (compression.ch_type != 0)
            {
                const uint8_t* stream = (const uint8_t*)file.pointer + object.sections[s].sh_offset + sizeof(compression);
                const uint64_t size = object.sections[s].sh_size - sizeof(compression);
                uint8_t* output = (uint8_t*)copy + end;
                const bool done = compression.ch_type == ELFCOMPRESS_ZLIB ? inflate_zlib(stream, size, output, compression.ch_size) == INFLATE_ERROR_NONE :
                                                                            zstd_decompress(stream, size, output, compression.ch_size) == ZSTD_ERROR_NONE;
                if (done)
                {
                    sections[s].sh_flags &= ~(uint64_t)SHF_COMPRESSED;
                    sections[s].sh_offset = end;
                    sections[s].sh_size = compression.ch_size;
                    sections[s].sh_addralign = compression.ch_addralign;
                    packed[s] = 1;
                }
                end += (compression.ch_size + 7) & ~7ull;
            }
        }
        result = (ForeignCorpusUnpacked){ .file = { .pointer = copy, .length = length }, .packed = packed };
    }
    return result;
}

static int foreign_corpus_debug_compare_units(const void* a, const void* b)
{
    const ForeignCorpusDebugUnit* first = a;
    const ForeignCorpusDebugUnit* second = b;
    return first->key != second->key ? (first->key > second->key) - (first->key < second->key) : (first->place > second->place) - (first->place < second->place);
}

static int foreign_corpus_debug_compare_spans(const void* a, const void* b)
{
    const ForeignCorpusDebugSpan* first = a;
    const ForeignCorpusDebugSpan* second = b;
    return first->begin != second->begin ? (first->begin > second->begin) - (first->begin < second->begin) : (first->end > second->end) - (first->end < second->end);
}

// The size of the unit or set at `place`, with its own length field, or 0 if none fits there.
static uint64_t foreign_corpus_debug_unit_size(const uint8_t* bytes, uint64_t size, uint64_t place)
{
    uint32_t narrow = 0;
    uint64_t wide = 0;
    if (place <= size && size - place >= 12)
    {
        memcpy(&narrow, bytes + place, sizeof(narrow));
        memcpy(&wide, bytes + place + 4, sizeof(wide));
    }
    const uint64_t length = narrow == UINT32_MAX ? wide : narrow;
    const uint64_t field = narrow == UINT32_MAX ? 12 : 4;
    return length != 0 && place <= size && size - place >= field && length <= size - place - field ? length + field : 0;
}

// The first of a section's units with `key`, or as many as there are.
static uint64_t foreign_corpus_debug_find(const ForeignCorpusDebugSection* section, uint64_t key)
{
    uint64_t low = 0;
    uint64_t high = section->unit_count;
    while (low < high)
    {
        const uint64_t middle = low + (high - low) / 2;
        if (section->units[middle].key < key)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

static ForeignCorpusDebugSection* foreign_corpus_debug_section(ForeignCorpusDebug* debug, const char* name)
{
    ForeignCorpusDebugSection* result = 0;
    for (uint32_t s = 0; result == 0 && s < debug->section_count; s += 1)
    {
        result = strcmp(debug->sections[s].name, name) == 0 ? &debug->sections[s] : 0;
    }
    return result;
}

// Whether a section's sets begin as .debug_aranges' do: the length, a version of two bytes and the unit's place.
static bool foreign_corpus_debug_refers(const char* name)
{
    return strcmp(name, ".debug_aranges") == 0 || strstr(name, "pubnames") != 0 || strstr(name, "pubtypes") != 0;
}

static ForeignCorpusDebug foreign_corpus_debug(const DynamicTestImage* image)
{
    ForeignCorpusDebug result = { .arena = arena_reserve(1ull << 36) };
    for (uint32_t s = 1; result.arena.base != 0 && s < image->header->e_shnum; s += 1)
    {
        const Elf64_Shdr* header = &image->section_headers[s];
        const char* name = image->names + header->sh_name;
        const bool room = result.section_count < BUSTER_FOREIGN_CORPUS_DEBUG_SECTIONS;
        const uint8_t* bytes = strncmp(name, ".debug_", 7) == 0 && room ? dynamic_test_bytes(image, header) : 0;
        result.full = result.full || (!room && strncmp(name, ".debug_", 7) == 0);
        if (bytes != 0)
        {
            ForeignCorpusDebugSection* section = &result.sections[result.section_count];
            *section = (ForeignCorpusDebugSection){
                .name = name,
                .bytes = bytes,
                .size = header->sh_size,
            };
            result.section_count += 1;
            const bool info = strcmp(name, ".debug_info") == 0 || strcmp(name, ".debug_frame") == 0;
            const bool sized = info || strcmp(name, ".debug_line") == 0;
            const bool refers = foreign_corpus_debug_refers(name);
            section->leads = info;
            // Counted first, then kept.
            for (uint32_t turn = 0; (sized || refers) && turn < 2 && (turn == 0 || section->units != 0); turn += 1)
            {
                uint64_t count = 0;
                for (uint64_t at = 0; at < section->size;)
                {
                    const uint64_t size = foreign_corpus_debug_unit_size(bytes, section->size, at);
                    if (size != 0 && turn == 1)
                    {
                        uint32_t unit = 0;
                        memcpy(&unit, bytes + at + 6, size >= 10 ? sizeof(unit) : 0);
                        section->units[count] = (ForeignCorpusDebugUnit){ .key = sized ? size : unit, .place = at };
                    }
                    count += size != 0 ? 1 : 0;
                    at += size != 0 ? size : 1;
                }
                section->units = turn == 0 ? BUSTER_ARENA_PUSH_ARRAY(&result.arena, ForeignCorpusDebugUnit, count + 1) : section->units;
                section->unit_count = section->units != 0 && turn == 1 ? count : 0;
            }
            if (section->unit_count != 0)
            {
                qsort(section->units, section->unit_count, sizeof(ForeignCorpusDebugUnit), foreign_corpus_debug_compare_units);
            }
            if (sized)
            {
                section->taken = BUSTER_ARENA_PUSH_ARRAY(&result.arena, uint8_t, section->unit_count + 1);
                if (section->taken != 0)
                {
                    memset(section->taken, 0, section->unit_count + 1);
                }
            }
        }
    }
    return result;
}

static void foreign_corpus_debug_span(ForeignCorpusDebug* debug, ForeignCorpusDebugSection* section, uint64_t begin, uint64_t end)
{
    if (section->span_count == section->span_capacity)
    {
        const uint64_t capacity = section->span_capacity == 0 ? 256 : 2 * section->span_capacity;
        ForeignCorpusDebugSpan* spans = BUSTER_ARENA_PUSH_ARRAY(&debug->arena, ForeignCorpusDebugSpan, capacity);
        if (spans != 0)
        {
            if (section->span_count != 0)
            {
                memcpy(spans, section->spans, section->span_count * sizeof(ForeignCorpusDebugSpan));
            }
            section->spans = spans;
            section->span_capacity = capacity;
        }
    }
    if (section->span_count < section->span_capacity)
    {
        section->spans[section->span_count] = (ForeignCorpusDebugSpan){ .begin = begin, .end = end };
        section->span_count += 1;
    }
}

// An object's debug section while it is looked for: whether it is one; where its relocations are, or 0; the output's section, or
// null; and its place there, once it is known.
typedef struct ForeignCorpusDebugPart ForeignCorpusDebugPart;
struct ForeignCorpusDebugPart
{
    ForeignCorpusDebugSection* section;
    bool wanted;
    uint64_t relocated;
    uint64_t place;
    bool leads; // found by its units' sizes, not by another part's fields
};

static uint32_t foreign_corpus_debug_width(uint32_t type)
{
    return type == R_X86_64_32 || type == R_X86_64_PC32 || type == R_X86_64_DTPOFF32 ? 4 : 8;
}

// Whether the output's section has room for a part of `size` bytes at `place`. A part has a place only then, so that its fields can be
// read there.
static bool foreign_corpus_debug_fits(const ForeignCorpusDebugPart* part, uint64_t size, uint64_t place)
{
    return place <= part->section->size && size <= part->section->size - place;
}

// Whether the part's bytes at `place` of the output are the input's outside of the relocated fields, and its offsets into
// itself lead there.
static bool foreign_corpus_debug_same(const ForeignCorpusObject* object, uint64_t input, const ForeignCorpusDebugPart* part, uint64_t place, Arena* arena)
{
    const ForeignCorpusSection* section = &object->sections[input];
    const ForeignCorpusSection* relocations = &object->sections[part->relocated];
    const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(object->file.pointer + relocations->sh_offset);
    const bool there = foreign_corpus_debug_fits(part, section->sh_size, place);
    const uint8_t* actual = there ? part->section->bytes + place : 0;
    const uint64_t mark = arena->length;
    uint8_t* expected = there ? arena_push(arena, section->sh_size, 1) : 0;
    if (expected != 0)
    {
        memcpy(expected, object->file.pointer + section->sh_offset, section->sh_size);
    }
    bool result = expected != 0;
    for (uint64_t i = 0; result && part->relocated != 0 && i < relocations->sh_size / sizeof(Elf64_Rela); i += 1)
    {
        const uint32_t width = foreign_corpus_debug_width(ELF64_R_TYPE(entries[i].r_info));
        const uint64_t symbol = ELF64_R_SYM(entries[i].r_info);
        const uint64_t offset = entries[i].r_offset;
        if (ELF64_R_TYPE(entries[i].r_info) != R_X86_64_NONE && offset < section->sh_size && width <= section->sh_size - offset)
        {
            uint64_t value = 0;
            memcpy(&value, actual + offset, width);
            memcpy(expected + offset, actual + offset, width);
            const bool own = ELF64_R_TYPE(entries[i].r_info) == R_X86_64_32 && symbol < object->symbol_count && foreign_corpus_object_section(object, symbol) == input;
            result = !own || value == ((place + object->symbols[symbol].st_value + (uint64_t)entries[i].r_addend) & UINT32_MAX);
        }
    }
    result = result && memcmp(expected, actual, section->sh_size) == 0;
    arena_pop_to(arena, mark);
    return result;
}

static uint64_t foreign_corpus_debug_value(const ForeignCorpusDebugPart* part, uint64_t offset, uint32_t width)
{
    uint64_t result = 0;
    memcpy(&result, part->section->bytes + part->place + offset, width);
    return result;
}

// From the places of an object's parts that are known, those of its others: first by their fields, and by the fields of what is
// found, and then of those that refer to a unit.
static void foreign_corpus_debug_follow(const ForeignCorpusObject* object, ForeignCorpusDebugPart* parts, Arena* arena)
{
    for (bool more = true; more;)
    {
        more = false;
        for (uint64_t s = 1; s < object->section_count; s += 1)
        {
            const ForeignCorpusSection* relocations = &object->sections[parts[s].relocated];
            const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(object->file.pointer + relocations->sh_offset);
            const uint64_t count = parts[s].place != BUSTER_FOREIGN_CORPUS_DEBUG_NONE && parts[s].relocated != 0 ? relocations->sh_size / sizeof(Elf64_Rela) : 0;
            for (uint64_t i = 0; i < count; i += 1)
            {
                const uint64_t symbol = ELF64_R_SYM(entries[i].r_info);
                const uint64_t target = symbol < object->symbol_count ? foreign_corpus_object_section(object, symbol) : 0;
                ForeignCorpusDebugPart* part = &parts[target];
                if (target != 0 && part->section != 0 && part->place == BUSTER_FOREIGN_CORPUS_DEBUG_NONE && ELF64_R_TYPE(entries[i].r_info) == R_X86_64_32 && entries[i].r_offset + 4 <= object->sections[s].sh_size)
                {
                    const uint64_t place = foreign_corpus_debug_value(&parts[s], entries[i].r_offset, 4) - object->symbols[symbol].st_value - (uint64_t)entries[i].r_addend;
                    if (foreign_corpus_debug_same(object, target, part, place, arena))
                    {
                        part->place = place;
                        more = true;
                    }
                }
            }
        }
    }
    for (uint64_t s = 1; s < object->section_count; s += 1)
    {
        const ForeignCorpusSection* relocations = &object->sections[parts[s].relocated];
        const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(object->file.pointer + relocations->sh_offset);
        const bool refers = parts[s].section != 0 && parts[s].place == BUSTER_FOREIGN_CORPUS_DEBUG_NONE && parts[s].relocated != 0 && foreign_corpus_debug_refers(parts[s].section->name);
        for (uint64_t i = 0; refers && parts[s].place == BUSTER_FOREIGN_CORPUS_DEBUG_NONE && i < relocations->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            const uint64_t symbol = ELF64_R_SYM(entries[i].r_info);
            const uint64_t target = symbol < object->symbol_count ? foreign_corpus_object_section(object, symbol) : 0;
            if (entries[i].r_offset == 6 && target != 0 && parts[target].place != BUSTER_FOREIGN_CORPUS_DEBUG_NONE)
            {
                const uint64_t unit = parts[target].place + object->symbols[symbol].st_value + (uint64_t)entries[i].r_addend;
                const uint64_t u = foreign_corpus_debug_find(parts[s].section, unit);
                const bool found = u < parts[s].section->unit_count && parts[s].section->units[u].key == unit &&
                                   foreign_corpus_debug_fits(&parts[s], object->sections[s].sh_size, parts[s].section->units[u].place);
                parts[s].place = found ? parts[s].section->units[u].place : BUSTER_FOREIGN_CORPUS_DEBUG_NONE;
            }
        }
    }
}

// One field of a debug section: whether the value there is the one that the input asks for, and how it was checked.
static ForeignCorpusField foreign_corpus_debug_field(ForeignCorpusDebug* debug, const ForeignCorpusObject* object, const ForeignCorpusDebugPart* parts, const ForeignCorpusTarget* targets, const ForeignCorpusRela* entry, uint64_t value,
                                                     bool* right)
{
    ForeignCorpusField result = FOREIGN_CORPUS_FIELD_DEBUG_SKIPPED;
    const uint32_t type = ELF64_R_TYPE(entry->r_info);
    const uint64_t symbol = ELF64_R_SYM(entry->r_info);
    const uint64_t section = foreign_corpus_object_section(object, symbol);
    const uint64_t mask = type == R_X86_64_64 ? UINT64_MAX : UINT32_MAX;
    const uint64_t offset = object->symbols[symbol].st_value + (uint64_t)entry->r_addend;
    const ForeignCorpusSection* target = &object->sections[section];
    const bool absolute = type == R_X86_64_64 || type == R_X86_64_32;
    if (absolute && section != 0 && (target->sh_flags & (SHF_ALLOC | SHF_MERGE)) == SHF_MERGE)
    {
        const ForeignCorpusDebugSection* strings = foreign_corpus_debug_section(debug, foreign_corpus_section_name(object, section));
        const char* wanted = object->file.pointer + target->sh_offset + offset;
        const uint64_t length = foreign_corpus_inside(object->file, target) && offset < target->sh_size ? strnlen(wanted, target->sh_size - offset) + 1 : 0;
        *right = strings != 0 && length != 0 && value <= strings->size && length <= strings->size - value && memcmp(strings->bytes + value, wanted, length) == 0;
        result = FOREIGN_CORPUS_FIELD_DEBUG_STRING;
    }
    else if (absolute && section != 0 && (target->sh_flags & SHF_ALLOC) == 0)
    {
        const bool found = parts[section].place != BUSTER_FOREIGN_CORPUS_DEBUG_NONE;
        // lld, the linkers made from it but bald, and link-foreign write 0 for a group's copy that they leave out.
        const bool left = !found && (target->sh_flags & SHF_GROUP) != 0 && value == 0;
        *right = left || (found && value == ((parts[section].place + offset) & mask));
        result = left ? result : FOREIGN_CORPUS_FIELD_DEBUG_PLACE;
    }
    else if (absolute && targets[symbol].known && targets[symbol].skipped == FOREIGN_CORPUS_FIELDS)
    {
        *right = value == ((targets[symbol].address + (uint64_t)entry->r_addend) & mask);
        result = FOREIGN_CORPUS_FIELD_DEBUG_ADDRESS;
    }
    return result;
}

// The fields of one part, whose place is known.
static void foreign_corpus_check_debug_part(const DynamicTestImage* image, ForeignCorpusDebug* debug, const ForeignCorpusObject* object, const ForeignCorpusDebugPart* parts, uint64_t input, const char* path,
                                            const ForeignCorpusTarget* targets, ForeignCorpusCoverage* coverage, bool quiet)
{
    const ForeignCorpusDebugPart* part = &parts[input];
    const ForeignCorpusSection* relocations = &object->sections[part->relocated];
    const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(object->file.pointer + relocations->sh_offset);
    const uint64_t size = object->sections[input].sh_size;
    for (uint64_t i = 0; part->relocated != 0 && i < relocations->sh_size / sizeof(Elf64_Rela); i += 1)
    {
        const uint32_t type = ELF64_R_TYPE(entries[i].r_info);
        const uint32_t width = foreign_corpus_debug_width(type);
        const uint64_t offset = entries[i].r_offset;
        if (type != R_X86_64_NONE && offset < size && width <= size - offset && ELF64_R_SYM(entries[i].r_info) < object->symbol_count)
        {
            const uint64_t value = foreign_corpus_debug_value(part, offset, width);
            bool right = true;
            const ForeignCorpusField kind = foreign_corpus_debug_field(debug, object, parts, targets, &entries[i], value, &right);
            coverage->kinds[kind] += 1;
            coverage->debug_fields += 1;
            if (kind < FOREIGN_CORPUS_FIELDS && coverage->first[kind] == 0)
            {
                coverage->first[kind] = (uint64_t)((const char*)part->section->bytes + part->place + offset - image->file.pointer);
            }
            if (kind < FOREIGN_CORPUS_FIELDS && debug->packed != 0 && debug->packed[input] != 0 && coverage->unpacked_first[kind] == 0)
            {
                coverage->unpacked_first[kind] = (uint64_t)((const char*)part->section->bytes + part->place + offset - image->file.pointer);
            }
            coverage->wrong += right ? 0 : 1;
            if (!right && !quiet && coverage->wrong <= 8)
            {
                printf("    %s: %s+%#" PRIx64 " has %#" PRIx64 ", which isn't what it should reach (relocation type %u, %s)\n", path, part->section->name, offset, value, type, foreign_corpus_field_names[kind]);
            }
        }
    }
}

// How many fields of an object's parts are wrong with the places that they have, and how many parts have none, but for those that
// are looked for by their sizes.
static uint64_t foreign_corpus_debug_wrong(const DynamicTestImage* image, ForeignCorpusDebug* debug, const ForeignCorpusObject* object, const ForeignCorpusDebugPart* parts, const ForeignCorpusTarget* targets)
{
    ForeignCorpusCoverage coverage = { 0 };
    for (uint64_t s = 1; s < object->section_count; s += 1)
    {
        if (parts[s].section != 0 && parts[s].place != BUSTER_FOREIGN_CORPUS_DEBUG_NONE)
        {
            foreign_corpus_check_debug_part(image, debug, object, parts, s, "", targets, &coverage, true);
        }
        else if (parts[s].section != 0 && !parts[s].leads && (object->sections[s].sh_flags & SHF_GROUP) == 0)
        {
            coverage.wrong += 1;
        }
    }
    return coverage.wrong;
}

// Where the object's .debug_info and .debug_frame are, and from those its other debug sections. More than one unit may have the
// object's bytes, as another object may but for the fields: only one with which no field is wrong is taken then, and for an
// object of which the output has nothing else (not `live`).
static void foreign_corpus_debug_places(const DynamicTestImage* image, ForeignCorpusDebug* debug, const ForeignCorpusObject* object, ForeignCorpusDebugPart* parts, bool live, const ForeignCorpusTarget* targets, Arena* arena)
{
    for (uint64_t s = 1; s < object->section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object->sections[s];
        const ForeignCorpusDebugSection* info = parts[s].section;
        const uint64_t size = info != 0 && parts[s].leads && info->taken != 0 ? foreign_corpus_debug_unit_size((const uint8_t*)object->file.pointer + section->sh_offset, section->sh_size, 0) : 0;
        const uint64_t first = size != 0 ? foreign_corpus_debug_find(info, size) : 0;
        uint64_t found[BUSTER_FOREIGN_CORPUS_DEBUG_CHOICES];
        uint32_t count = 0;
        for (uint64_t u = first; size != 0 && count < BUSTER_FOREIGN_CORPUS_DEBUG_CHOICES && u < info->unit_count && info->units[u].key == size; u += 1)
        {
            if (info->taken[u] == 0 && foreign_corpus_debug_same(object, s, &parts[s], info->units[u].place, arena))
            {
                found[count] = u;
                count += 1;
            }
        }
        uint64_t taken = count == 1 && live ? found[0] : UINT64_MAX;
        for (uint32_t c = 0; taken == UINT64_MAX && c < count; c += 1)
        {
            const uint64_t mark = arena->length;
            ForeignCorpusDebugPart* tried = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusDebugPart, object->section_count + 1);
            if (tried != 0)
            {
                memcpy(tried, parts, object->section_count * sizeof(ForeignCorpusDebugPart));
                tried[s].place = info->units[found[c]].place;
                foreign_corpus_debug_follow(object, tried, arena);
                taken = foreign_corpus_debug_wrong(image, debug, object, tried, targets) == 0 ? found[c] : taken;
            }
            arena_pop_to(arena, mark);
        }
        if (taken != UINT64_MAX)
        {
            info->taken[taken] = 1;
            parts[s].place = info->units[taken].place;
        }
    }
    foreign_corpus_debug_follow(object, parts, arena);
}

static void foreign_corpus_debug_file(ForeignCorpusDebug* debug, const char* path, bool there)
{
    if (debug->file_count == debug->file_capacity)
    {
        const uint64_t capacity = debug->file_capacity == 0 ? 256 : 2 * debug->file_capacity;
        ForeignCorpusDebugFile* files = BUSTER_ARENA_PUSH_ARRAY(&debug->arena, ForeignCorpusDebugFile, capacity);
        if (files != 0 && debug->file_count != 0)
        {
            memcpy(files, debug->files, debug->file_count * sizeof(ForeignCorpusDebugFile));
        }
        debug->files = files != 0 ? files : debug->files;
        debug->file_capacity = files != 0 ? capacity : debug->file_capacity;
    }
    char* copy = debug->file_count < debug->file_capacity ? arena_push(&debug->arena, strlen(path) + 1, 1) : 0;
    if (copy != 0)
    {
        memcpy(copy, path, strlen(path) + 1);
        debug->files[debug->file_count] = (ForeignCorpusDebugFile){ .path = copy, .there = there };
        debug->file_count += 1;
    }
}

// By name, those that are there first.
static int foreign_corpus_debug_compare_files(const void* a, const void* b)
{
    const ForeignCorpusDebugFile* first = a;
    const ForeignCorpusDebugFile* second = b;
    const int names = strcmp(first->path, second->path);
    return names != 0 ? names : (int)second->there - (int)first->there;
}

// The debug sections of one file, against the output's. `live` says that something else of the file has a sure place there.
static void foreign_corpus_check_debug(const ForeignCorpusOutput* output, ForeignCorpusDebug* debug, const ForeignCorpusObject* object, const char* path, bool live, const ForeignCorpusTarget* targets,
                                       ForeignCorpusCoverage* coverage, bool quiet, Arena* arena)
{
    const DynamicTestImage* image = output->image;
    const uint64_t mark = arena->length;
    const bool looked = debug->section_count != 0 || !output->drops_debug;
    ForeignCorpusDebugPart* parts = looked ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusDebugPart, object->section_count + 1) : 0;
    // How many debug sections it has, but for a group's: one alone has to be there too. And whether .debug_info is among them.
    uint64_t wanted = 0;
    bool info = false;
    uint64_t packed = 0;
    // Its .debug_line, which counts where there is no .debug_info.
    uint64_t lines = 0;
    for (uint64_t s = 0; parts != 0 && s < object->section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object->sections[s];
        const char* name = foreign_corpus_section_name(object, s);
        const bool part = strncmp(name, ".debug_", 7) == 0 && section->sh_type == SHT_PROGBITS && (section->sh_flags & (SHF_ALLOC | SHF_MERGE | SHF_COMPRESSED)) == 0 && section->sh_size != 0 &&
                          foreign_corpus_inside(object->file, section);
        ForeignCorpusDebugSection* there = strncmp(name, ".debug_", 7) == 0 ? foreign_corpus_debug_section(debug, name) : 0;
        parts[s] = (ForeignCorpusDebugPart){
            .section = part ? there : 0,
            .wanted = part,
            .place = BUSTER_FOREIGN_CORPUS_DEBUG_NONE,
        };
        parts[s].leads = parts[s].section != 0 && parts[s].section->leads;
        packed += strncmp(name, ".debug_", 7) == 0 && (section->sh_flags & SHF_COMPRESSED) != 0 ? 1 : 0;
        wanted += part && (section->sh_flags & SHF_GROUP) == 0 ? 1 : 0;
        info = info || (part && strcmp(name, ".debug_info") == 0);
        lines = part && strcmp(name, ".debug_line") == 0 ? s : lines;
        if (there != 0 && section->sh_type == SHT_PROGBITS && (section->sh_flags & SHF_MERGE) != 0)
        {
            there->merged = true;
        }
    }
    const bool alone = !info && lines != 0;
    if (alone)
    {
        parts[lines].leads = true;
    }
    for (uint64_t r = 1; parts != 0 && r < object->section_count; r += 1)
    {
        const ForeignCorpusSection* section = &object->sections[r];
        if (section->sh_type == SHT_RELA && section->sh_info < object->section_count && foreign_corpus_inside(object->file, section))
        {
            parts[section->sh_info].relocated = r;
        }
    }
    if (wanted != 0)
    {
        foreign_corpus_debug_places(image, debug, object, parts, live, targets, arena);
    }
    // What foreign_corpus_unpack left.
    coverage->wrong += packed != 0 ? 1 : 0;
    coverage->packed += packed;
    if (packed != 0 && !quiet && coverage->wrong <= 8)
    {
        printf("    %s: %" PRIu64 " of its compressed debug sections can't be decompressed\n", path, packed);
    }
    bool there = false;
    for (uint64_t s = 1; wanted != 0 && s < object->section_count; s += 1)
    {
        there = there || (parts[s].section != 0 && parts[s].place != BUSTER_FOREIGN_CORPUS_DEBUG_NONE);
    }
    if (there || (wanted != 0 && live))
    {
        foreign_corpus_debug_file(debug, path, there);
    }
    debug->absent += wanted != 0 && !there && !live ? 1 : 0;
    for (uint64_t s = 1; there && s < object->section_count; s += 1)
    {
        const bool placed = parts[s].section != 0 && parts[s].place != BUSTER_FOREIGN_CORPUS_DEBUG_NONE;
        if (placed)
        {
            // What is found by an offset alone has other bytes if the offset is wrong.
            const bool same = foreign_corpus_debug_same(object, s, &parts[s], parts[s].place, arena);
            coverage->debug_parts += 1;
            coverage->unpacked_parts += debug->packed != 0 && debug->packed[s] != 0 ? 1 : 0;
            coverage->table = alone && coverage->table == 0 ? (uint64_t)(parts[s].section->bytes - (const uint8_t*)image->file.pointer) + parts[s].place : coverage->table;
            coverage->wrong += same ? 0 : 1;
            if (!same && !quiet && coverage->wrong <= 8)
            {
                printf("    %s: its %s isn't at %#" PRIx64 " of the output's\n", path, parts[s].section->name, parts[s].place);
            }
            if (same)
            {
                foreign_corpus_debug_span(debug, parts[s].section, parts[s].place, parts[s].place + object->sections[s].sh_size);
                foreign_corpus_check_debug_part(image, debug, object, parts, s, path, targets, coverage, quiet);
            }
        }
        else if (parts[s].wanted)
        {
            // The first group's copy stands for the others, which nothing in their objects may refer to then. And an index has what
            // the sections with the names have.
            const char* name = foreign_corpus_section_name(object, s);
            const bool left = (object->sections[s].sh_flags & SHF_GROUP) != 0 || (output->indexes_debug && strncmp(name, ".debug_gnu_pub", 14) == 0);
            coverage->wrong += left ? 0 : 1;
            if (!left && !quiet && coverage->wrong <= 8)
            {
                printf("    %s: its %s isn't in the output\n", path, name);
            }
        }
    }
    arena_pop_to(arena, mark);
}

// What the parts leave of the output's sections: only zeros between them, for their alignment.
static void foreign_corpus_check_debug_rest(ForeignCorpusDebug* debug, ForeignCorpusCoverage* coverage, bool quiet)
{
    if (debug->file_count != 0)
    {
        qsort(debug->files, debug->file_count, sizeof(ForeignCorpusDebugFile), foreign_corpus_debug_compare_files);
    }
    for (uint64_t f = 0; f < debug->file_count; f += 1)
    {
        const bool again = f != 0 && strcmp(debug->files[f - 1].path, debug->files[f].path) == 0;
        const bool lost = !debug->files[f].there && !again;
        coverage->wrong += lost ? 1 : 0;
        if (lost && !quiet && coverage->wrong <= 8)
        {
            printf("    %s: its debug information isn't in the output\n", debug->files[f].path);
        }
    }
    for (uint32_t s = 0; s < debug->section_count; s += 1)
    {
        ForeignCorpusDebugSection* section = &debug->sections[s];
        // One without a part of an object is no input's as a whole, unless it has strings that were merged.
        if (section->span_count != 0 || !section->merged)
        {
            if (section->span_count != 0)
            {
                qsort(section->spans, section->span_count, sizeof(ForeignCorpusDebugSpan), foreign_corpus_debug_compare_spans);
            }
            uint64_t end = 0;
            uint64_t foreign = 0;
            uint64_t first = 0;
            for (uint64_t i = 0; i <= section->span_count; i += 1)
            {
                const uint64_t begin = i < section->span_count ? section->spans[i].begin : section->size;
                bool zeros = begin <= end || begin - end < BUSTER_FOREIGN_CORPUS_DEBUG_PADDING;
                for (uint64_t at = end; zeros && at < begin; at += 1)
                {
                    zeros = section->bytes[at] == 0;
                }
                first = !zeros && foreign == 0 ? end : first;
                foreign += zeros ? 0 : begin - end;
                end = i < section->span_count && section->spans[i].end > end ? section->spans[i].end : end;
            }
            coverage->wrong += foreign != 0 ? 1 : 0;
            if (foreign != 0 && !quiet)
            {
                printf("    %" PRIu64 " bytes of the output's %s are no input's, the first at %#" PRIx64 "\n", foreign, section->name, first);
            }
        }
    }
    coverage->wrong += debug->full ? 1 : 0;
    if (debug->full && !quiet)
    {
        printf("    the output has more than %u debug sections\n", BUSTER_FOREIGN_CORPUS_DEBUG_SECTIONS);
    }
    if (debug->absent != 0 && !quiet)
    {
        printf("    the debug information of %" PRIu64 " files of which the output has nothing else isn't there\n", debug->absent);
    }
    arena_release(&debug->arena);
}
