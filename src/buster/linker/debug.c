// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Foreign objects' DWARF (#395): the debug sections of each selected object, which the importer leaves out of the link
// (they aren't allocated), concatenated by name in input order into the sections the writer writes outside the loaded
// image (ExecutableDebugSections), each contribution at its alignment after the one before, as GNU ld and lld
// concatenate them; but their sections of strings (.debug_str, .debug_line_str), which are merged as those linkers
// merge them, after the kind's other contributions (linker/debug_strings.c; a link's one such section of a name is
// there whole). No other byte of them is copied here (#4273): each contribution is a part of its output section that
// the writer reads where the input has it, its file's mapping, with its relocations,
// which the writer applies to each chunk of the output as it stages it (executable_debug_apply), and what each of its
// object's symbols means to them (foreign_debug_resolve):
//   - a reference into a debug section (DW_FORM_sec_offset's and DW_FORM_strp's R_X86_64_32, R_X86_64_64 in 64-bit
//     DWARF) against a debug section's symbol, or a local in one, is that section's place in its output section, plus
//     the symbol's value and the addend;
//   - one to code or data the link keeps (a low_pc's or a line program's R_X86_64_64, an ABS32 address, a thread-local's
//     R_X86_64_DTPOFF32 or _64) is the link's symbol's, whose address the layout decides;
//   - one to a section that COMDAT selection discarded, or to a symbol the link has none of, gets lld's tombstone
//     (executable_debug_tombstone: all ones in .debug_names, 1 in .debug_ranges and .debug_loc, 0 elsewhere); one
//     without a symbol is its addend.
// A debug section of a discarded group goes with its group (a debug reference into it is redirected to the matching
// member of the kept group if that has the same name and uncompressed size, as GNU ld does for -g3's .debug_macro
// groups, #6447; otherwise it gets the tombstone), and an excluded one (SHF_EXCLUDE) is left out, as GNU ld and
// lld leave it out of a final link: a reference into either gets the tombstone. An empty one keeps its place, which a
// reference into it takes, and is no part. Each output section has its contributions' largest alignment, which the
// writer gives it in the file and as its sh_addralign (ExecutableDebugSections.alignments). A compressed one
// (SHF_COMPRESSED's ELFCOMPRESS_ZLIB, which GNU as writes for -g by default and GCC's and clang's -gz ask for, or
// ELFCOMPRESS_ZSTD, which -gz=zstd asks for) is a part whose bytes are decompressed here (inflate.c,
// linker/zstd.c), at the size and alignment of its compression header, which its relocations' offsets are
// into; one of another compression is refused. The writer's bytes are the ones
// lld writes for the same inputs, but for the merged strings' order (here that of their first occurrences), and so
// the references' values into them.
//
// What is done here is the relocations' check, so that the writer, which has opened the output by then, finds none it
// can't apply but one whose value the layout decides: each relocation section's entries are of the types DWARF uses,
// their fields in their section, their symbols in the object's table, no thread-local offset into a debug section, a
// 4-byte field's value within its range where it is known here (a place in a debug section, or an addend alone), and
// the fields in the order of their offsets without overlapping, as assemblers emit them and as the writer's search for
// a chunk's first relocation needs them. Fields out of order that don't overlap are taken: their relocations, and
// those of a section with an R_X86_64_NONE, go to the writer as a sorted copy without the R_X86_64_NONEs
// (foreign_debug_sorted). Two fields that overlap are refused (foreign_debug_disjoint): GNU ld and lld write them in
// the relocations' order, but here the bytes would depend on which of the writer's chunks they fell in.
//
// A plan, then the passes: the plan (foreign_debug_plan, on the calling thread or lane 0) places each debug section in
// its output section in input order, lists the parts by kind and the sections of strings to merge, and resolves each
// object's symbols. The streams pass decompresses the compressed contributions, each into its part's bytes. The strings'
// passes, last, merge each kind's (foreign_debug_strings_merge). The relocations pass checks each relocation
// section's entries, 8 at a time (foreign_debug_check_vector), a batch with a refused relocation reported one at a
// time (foreign_debug_check), which Foreign's exact path takes for all of them. On the lane path the lanes take each
// pass's items costliest first (a section of a program like SQLite takes milliseconds to decompress, and one object's
// sections are as many streams), with a sync between the passes; the calling thread takes them in order. Either way the
// same parts come out, and the first failure in the items' order. linker/convert.c includes this file.
#include <buster/base.h>

static inline uint32_t foreign_debug_section_begin(const ForeignObject* input)
{
    return input->debug_section_end != 0 ? input->debug_section_begin : 0;
}

static inline uint32_t foreign_debug_section_end(const ForeignObject* input)
{
    return input->debug_section_end != 0 ? input->debug_section_end : input->elf.section_count;
}

// The debug section kind of a section's name (its ExecutableDebugSections index), or BUSTER_EXECUTABLE_DEBUG_KINDS for
// another name.
static uint32_t foreign_debug_kind(const ImportElf* elf, const Elf64_Shdr* header)
{
    uint32_t result = BUSTER_EXECUTABLE_DEBUG_KINDS;
    const bool named = header->sh_name < elf->section_names.length;
    const char* name = named ? elf->section_names.pointer + header->sh_name : "";
    const uint64_t room = named ? elf->section_names.length - header->sh_name : 0;
    if (named && room > 8 && memcmp(name, ".debug_", 7) == 0)
    {
        const char* suffix = name + 7;
        const uint64_t len = room - 7;
        uint32_t sec = EXECUTABLE_SECTION_SYMTAB;
        switch (suffix[0])
        {
            case 'i':
            {
                if (len >= sizeof("info") && memcmp(suffix, "info", sizeof("info")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_INFO;
                }
            }
            break;
            case 'a':
            {
                if (len >= sizeof("abbrev") && memcmp(suffix, "abbrev", sizeof("abbrev")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_ABBREV;
                }
                else if (len >= sizeof("addr") && memcmp(suffix, "addr", sizeof("addr")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_ADDR;
                }
                else if (len >= sizeof("aranges") && memcmp(suffix, "aranges", sizeof("aranges")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_ARANGES;
                }
            }
            break;
            case 'l':
            {
                if (len >= sizeof("line") && memcmp(suffix, "line", sizeof("line")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_LINE;
                }
                else if (len >= sizeof("line_str") && memcmp(suffix, "line_str", sizeof("line_str")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_LINE_STR;
                }
                else if (len >= sizeof("loclists") && memcmp(suffix, "loclists", sizeof("loclists")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_LOCLISTS;
                }
                else if (len >= sizeof("loc") && memcmp(suffix, "loc", sizeof("loc")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_LOC;
                }
            }
            break;
            case 'r':
            {
                if (len >= sizeof("rnglists") && memcmp(suffix, "rnglists", sizeof("rnglists")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_RNGLISTS;
                }
                else if (len >= sizeof("ranges") && memcmp(suffix, "ranges", sizeof("ranges")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_RANGES;
                }
            }
            break;
            case 's':
            {
                if (len >= sizeof("str") && memcmp(suffix, "str", sizeof("str")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_STR;
                }
                else if (len >= sizeof("str_offsets") && memcmp(suffix, "str_offsets", sizeof("str_offsets")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_STR_OFFSETS;
                }
            }
            break;
            case 'f':
            {
                if (len >= sizeof("frame") && memcmp(suffix, "frame", sizeof("frame")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_FRAME;
                }
            }
            break;
            case 'm':
            {
                if (len >= sizeof("macro") && memcmp(suffix, "macro", sizeof("macro")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_MACRO;
                }
                else if (len >= sizeof("macinfo") && memcmp(suffix, "macinfo", sizeof("macinfo")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_MACINFO;
                }
            }
            break;
            case 'n':
            {
                if (len >= sizeof("names") && memcmp(suffix, "names", sizeof("names")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_NAMES;
                }
            }
            break;
            case 't':
            {
                if (len >= sizeof("types") && memcmp(suffix, "types", sizeof("types")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_TYPES;
                }
            }
            break;
            case 'p':
            {
                if (len >= sizeof("pubnames") && memcmp(suffix, "pubnames", sizeof("pubnames")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_PUBNAMES;
                }
                else if (len >= sizeof("pubtypes") && memcmp(suffix, "pubtypes", sizeof("pubtypes")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_PUBTYPES;
                }
            }
            break;
            case 'g':
            {
                if (len >= sizeof("gnu_pubnames") && memcmp(suffix, "gnu_pubnames", sizeof("gnu_pubnames")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_GNU_PUBNAMES;
                }
                else if (len >= sizeof("gnu_pubtypes") && memcmp(suffix, "gnu_pubtypes", sizeof("gnu_pubtypes")) == 0)
                {
                    sec = EXECUTABLE_SECTION_DEBUG_GNU_PUBTYPES;
                }
            }
            break;
            default:
                break;
        }
        result = sec < EXECUTABLE_SECTION_SYMTAB ? sec - EXECUTABLE_SECTION_DEBUG_INFO : BUSTER_EXECUTABLE_DEBUG_KINDS;
    }
    return result;
}

// Whether section `section` of a selected object is one of its debug sections the output keeps: not allocated, not
// excluded (SHF_EXCLUDE, which GNU ld and lld leave out of an executable or a shared library, a reference into it then
// getting lld's tombstone), of contents, of a known name, and not of a discarded group; with its kind.
static bool foreign_debug_section(const ForeignObject* input, uint32_t section, uint32_t* kind)
{
    const Elf64_Shdr header = import_section_header(&input->elf, section);
    const bool candidate = (header.sh_flags & (SHF_ALLOC | SHF_EXCLUDE)) == 0 && header.sh_type == SHT_PROGBITS && (input->discarded == 0 || input->discarded[section] == 0);
    *kind = candidate ? foreign_debug_kind(&input->elf, &header) : BUSTER_EXECUTABLE_DEBUG_KINDS;
    return *kind < BUSTER_EXECUTABLE_DEBUG_KINDS;
}

// A debug section's size and alignment as it contributes them, and its compressed stream when it is compressed:
// after an SHF_COMPRESSED section's Elf64_Chdr, of type ELFCOMPRESS_ZLIB or ELFCOMPRESS_ZSTD.
// IMPORT_ERROR_UNSUPPORTED for another compression, and IMPORT_ERROR_FORMAT for a header the section doesn't hold.
static ImportError foreign_debug_extent(const ForeignObject* input, const Elf64_Shdr* header, uint64_t* size, uint64_t* alignment, String8* stream)
{
    const String8 contents = import_section_bytes(&input->elf, header);
    const bool compressed = (header->sh_flags & SHF_COMPRESSED) != 0;
    Elf64_Chdr compression = { 0 };
    const bool held = !compressed || contents.length >= sizeof(compression);
    if (compressed && held)
    {
        memcpy(&compression, contents.pointer, sizeof(compression));
    }
    const ImportError result = !held ? IMPORT_ERROR_FORMAT : compressed && compression.ch_type != ELFCOMPRESS_ZLIB && compression.ch_type != ELFCOMPRESS_ZSTD ? IMPORT_ERROR_UNSUPPORTED : IMPORT_ERROR_NONE;
    const uint64_t given = compressed ? compression.ch_addralign : header->sh_addralign;
    *size = compressed ? compression.ch_size : header->sh_size;
    *alignment = given > 1 ? given : 1;
    *stream = compressed && result == IMPORT_ERROR_NONE ? (String8){ .pointer = contents.pointer + sizeof(compression), .length = contents.length - sizeof(compression) } :
                                                          (String8){ 0 };
    return result;
}

// A relocation's reference kind (BUSTER_EXECUTABLE_DEBUG_ABS64 and the others) and its field's width, or false for a type
// debug sections don't take.
static bool foreign_debug_type(uint32_t type, uint8_t* kind, uint32_t* width)
{
    const bool known = type == R_X86_64_64 || type == R_X86_64_32 || type == R_X86_64_DTPOFF32 || type == R_X86_64_DTPOFF64;
    *kind = type == R_X86_64_64 ? BUSTER_EXECUTABLE_DEBUG_ABS64 : type == R_X86_64_32 ? BUSTER_EXECUTABLE_DEBUG_ABS32 : type == R_X86_64_DTPOFF32 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF32 :
            BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
    *width = type == R_X86_64_64 || type == R_X86_64_DTPOFF64 ? 8 : 4;
    return known;
}

// What each of an object's symbols means to its debug relocations (ExecutableDebugPart.meanings, the writer's
// classes), which a batch reads by one gather where it would otherwise read the symbol, its section's place and the
// link's symbol; and here, besides, a symbol the check reads itself (foreign_debug_check): one whose section is through
// SHN_XINDEX without the extended table, or whose place doesn't fit the value's bits. No part's relocation that passes
// the check names one, so the writer never meets the class.
#define BUSTER_FOREIGN_DEBUG_LEFT 4ull

// A section's entry in an object's map of its sections of merged strings, until the plan gives it its index: one that
// is to be merged; and one that isn't.
#define BUSTER_FOREIGN_DEBUG_STRINGS_PENDING (UINT32_MAX - 1)
#define BUSTER_FOREIGN_DEBUG_STRINGS_NONE UINT32_MAX

#include <buster/linker/debug_strings.c>

_Static_assert((uint64_t)BUSTER_EXECUTABLE_DEBUG_KINDS * BUSTER_FOREIGN_DEBUG_STRING_SECTIONS <= BUSTER_EXECUTABLE_DEBUG_STRING_OWN >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT,
               "a meaning's bits below BUSTER_EXECUTABLE_DEBUG_STRING_OWN hold any section of merged strings' index");
_Static_assert(sizeof(Elf64_Sym) == 24 && offsetof(Elf64_Sym, st_shndx) == 6, "Elf64_Sym layout for vectorized debug resolve");

static inline uint64_t foreign_debug_resolve_one(const ForeignObject* input, const ImportObject* object, const uint64_t* bases, const uint32_t* strings,
                                                 uint32_t sec_begin, uint32_t sec_end, uint32_t index)
{
    const Elf64_Sym symbol = import_symbol(&input->symbols, index);
    uint32_t section = SHN_UNDEF;
    const bool indexed = import_symbol_section(&input->symbols, index, &symbol, &section);
    const bool real_section = indexed && (section < SHN_LORESERVE || symbol.st_shndx == SHN_XINDEX);
    const bool in_bounds = real_section && section >= sec_begin && section < sec_end;
    const uint32_t slot = in_bounds ? section - sec_begin : 0;
    const bool sectioned = in_bounds && bases[slot] != UINT64_MAX;
    const bool stringed = sectioned && strings != 0 && strings[slot] != BUSTER_FOREIGN_DEBUG_STRINGS_NONE;
    const uint64_t place = sectioned && !stringed ? bases[slot] + symbol.st_value : 0;
    const SymbolId target = index < object->symbol_count ? object->symbols[index] : 0;
    // A place past the value's bits, or past a section of strings' reach: the check's own to refuse.
    const bool wide = sectioned && (stringed ? symbol.st_value > UINT32_MAX : place < symbol.st_value || place > BUSTER_EXECUTABLE_DEBUG_VALUE_MASK);
    const uint64_t class = !indexed || wide ? BUSTER_FOREIGN_DEBUG_LEFT :
                           stringed         ? BUSTER_EXECUTABLE_DEBUG_STRING :
                           sectioned        ? BUSTER_EXECUTABLE_DEBUG_PLACE :
                           target != 0      ? BUSTER_EXECUTABLE_DEBUG_SYMBOL :
                                              BUSTER_EXECUTABLE_DEBUG_NOTHING;
    const uint64_t own = ELF64_ST_TYPE(symbol.st_info) != STT_SECTION ? BUSTER_EXECUTABLE_DEBUG_STRING_OWN : 0;
    const uint64_t value = class == BUSTER_EXECUTABLE_DEBUG_PLACE  ? place :
                           class == BUSTER_EXECUTABLE_DEBUG_STRING ? own | (uint64_t)strings[slot] << BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT | symbol.st_value :
                           class == BUSTER_EXECUTABLE_DEBUG_SYMBOL ? target :
                                                              0;
    return class << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT | value;
}

// Each of `input`'s symbols, as its debug relocations take it, into `meanings`: BUSTER_EXECUTABLE_DEBUG_PLACE with its place
// in its output section (`bases` of its section, plus its value) for a symbol in a kept debug section;
// BUSTER_EXECUTABLE_DEBUG_STRING, with its section's index among the link's sections of merged strings (`strings` of its
// section, or none) and its value, for one in such a section, and BUSTER_EXECUTABLE_DEBUG_STRING_OWN unless it is the
// section's own symbol (STT_SECTION), whose addends are places in the section; BUSTER_EXECUTABLE_DEBUG_SYMBOL with the link's symbol
// (`object`'s map) for another; BUSTER_EXECUTABLE_DEBUG_NOTHING for one the link has none of; and LEFT. Symbol 0 is NOTHING,
// but the relocations of no symbol don't read it.
static void foreign_debug_resolve(const ForeignObject* input, const ImportObject* object, const uint64_t* bases, const uint32_t* strings, uint64_t* meanings)
{
    const uint32_t sec_begin = foreign_debug_section_begin(input);
    const uint32_t sec_end = foreign_debug_section_end(input);
    meanings[0] = BUSTER_EXECUTABLE_DEBUG_NOTHING << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT;
    const __m512i offsets_first = _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0);
    const __m512i offsets_last = _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0);
    const __m512i xindex_vec = _mm512_set1_epi64((long long)SHN_XINDEX);
    const __m512i sec_begin_vec = _mm512_set1_epi64((long long)sec_begin);
    const __m512i sec_end_vec = _mm512_set1_epi64((long long)sec_end);
    const __m512i nothing_vec = _mm512_set1_epi64((long long)(BUSTER_EXECUTABLE_DEBUG_NOTHING << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT));
    const __m512i symbol_class_vec = _mm512_set1_epi64((long long)(BUSTER_EXECUTABLE_DEBUG_SYMBOL << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT));
    uint32_t index = 1;
    for (; index + 8 <= input->symbols.count && index + 8 <= object->symbol_count; index += 8)
    {
        const uint8_t* at = (const uint8_t*)input->symbols.entries.pointer + (uint64_t)index * sizeof(Elf64_Sym);
        const __m512i first = _mm512_loadu_si512(at);
        const __m512i middle = _mm512_loadu_si512(at + 64);
        const __m512i last = _mm512_loadu_si512(at + 128);
        const __m512i q0 = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, offsets_first, middle), offsets_last, last);
        const __m512i shndx = _mm512_srli_epi64(q0, 48);
        const __mmask8 special = _mm512_cmpeq_epi64_mask(shndx, xindex_vec) | (_mm512_cmpge_epu64_mask(shndx, sec_begin_vec) & _mm512_cmplt_epu64_mask(shndx, sec_end_vec));
        if (special == 0)
        {
            const __m512i targets = _mm512_cvtepu32_epi64(_mm256_loadu_si256((const __m256i*)(object->symbols + index)));
            const __mmask8 has_target = _mm512_test_epi64_mask(targets, targets);
            const __m512i out = _mm512_mask_or_epi64(nothing_vec, has_target, targets, symbol_class_vec);
            _mm512_storeu_si512(meanings + index, out);
        }
        else
        {
            for (uint32_t k = 0; k < 8; k += 1)
            {
                meanings[index + k] = foreign_debug_resolve_one(input, object, bases, strings, sec_begin, sec_end, index + k);
            }
        }
    }
    for (; index < input->symbols.count; index += 1)
    {
        meanings[index] = foreign_debug_resolve_one(input, object, bases, strings, sec_begin, sec_end, index);
    }
}

// A relocation section's relocations as the check takes them: object `id`'s relocation section `relocation_section`,
// whose target is `size` bytes of a debug section; `bases` holds each of the object's sections' place in its kind's
// output section (UINT64_MAX for one that isn't a kept debug section), `strings` each one's index among the link's
// sections of merged strings (`string_sections`), or none of them, and `meanings` its symbols as foreign_debug_resolve
// gives them.
typedef struct ForeignDebugSection ForeignDebugSection;
struct ForeignDebugSection
{
    const ForeignObject* input;
    uint32_t id;
    uint32_t relocation_section;
    uint64_t size;
    const uint64_t* bases;
    const uint64_t* meanings;
    const uint32_t* strings;
    const ForeignDebugStringSection* string_sections;
};

// What the check found of a relocation section besides its result: the end of the last field (UINT64_MAX once one
// starts before the end of the one before: fields out of order, which may overlap), and whether an entry is an
// R_X86_64_NONE, which the writer doesn't take.
typedef struct ForeignDebugChecked ForeignDebugChecked;
struct ForeignDebugChecked
{
    uint64_t first_offset;
    uint64_t end;
    bool skips;
};

// A relocation's failure, at relocation `i` of the section.
static ForeignLinkResult foreign_debug_failure(const ForeignDebugSection* section, ForeignLinkError error, ImportError import, uint64_t i, uint32_t type)
{
    const Elf64_Shdr header = import_section_header(&section->input->elf, section->relocation_section);
    ForeignLinkResult result = { .error = error, .object = section->id };
    result.import = import_fail(import, header.sh_offset + i * sizeof(Elf64_Rela));
    result.import.section = section->relocation_section;
    result.import.relocation = (uint32_t)i;
    result.import.type = type;
    return result;
}

// The check of a relocation section's relocations `first` to `last`, one at a time, from the symbols themselves: the
// first that the link refuses (see the file's comment), with `checked` kept up. The report of a batch that the vector
// check refuses, and Foreign's exact path's for all of them.
static ForeignLinkResult foreign_debug_check(const ForeignDebugSection* section, uint64_t first, uint64_t last, ForeignDebugChecked* checked)
{
    ForeignLinkResult result = { 0 };
    const ForeignObject* input = section->input;
    const uint32_t sec_begin = foreign_debug_section_begin(input);
    const uint32_t sec_end = foreign_debug_section_end(input);
    const Elf64_Shdr header = import_section_header(&input->elf, section->relocation_section);
    const String8 entries = import_section_bytes(&input->elf, &header);
    for (uint64_t i = first; result.error == FOREIGN_LINK_ERROR_NONE && i < last; i += 1)
    {
        Elf64_Rela relocation;
        memcpy(&relocation, entries.pointer + i * sizeof(Elf64_Rela), sizeof(relocation));
        const uint32_t type = ELF64_R_TYPE(relocation.r_info);
        const uint32_t index = (uint32_t)ELF64_R_SYM(relocation.r_info);
        uint8_t relocation_kind = 0;
        uint32_t width = 0;
        const bool known = type == R_X86_64_NONE || foreign_debug_type(type, &relocation_kind, &width);
        const bool inside = type == R_X86_64_NONE || (relocation.r_offset <= section->size && width <= section->size - relocation.r_offset);
        const bool symbolized = index < input->symbols.count;
        Elf64_Sym symbol = { 0 };
        uint32_t target_section = SHN_UNDEF;
        bool indexed = symbolized;
        if (symbolized && index != 0)
        {
            symbol = import_symbol(&input->symbols, index);
            indexed = import_symbol_section(&input->symbols, index, &symbol, &target_section);
        }
        if (!known || !inside || !indexed)
        {
            result = foreign_debug_failure(section, !known ? FOREIGN_LINK_ERROR_UNSUPPORTED : FOREIGN_LINK_ERROR_IMPORT, !known ? IMPORT_ERROR_UNSUPPORTED : IMPORT_ERROR_BOUNDS, i,
                                           type);
        }
        else if (type == R_X86_64_NONE)
        {
            checked->skips = true;
        }
        else
        {
            const bool module_offset = relocation_kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 || relocation_kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
            const bool real_section = index != 0 && (target_section < SHN_LORESERVE || symbol.st_shndx == SHN_XINDEX);
            const bool in_bounds = real_section && target_section >= sec_begin && target_section < sec_end;
            const uint32_t target_slot = in_bounds ? target_section - sec_begin : 0;
            const bool sectioned = in_bounds && section->bases[target_slot] != UINT64_MAX;
            // A place in a section of merged strings is in the section or at its end, where a place in another debug
            // section may be anywhere: the section's own symbol's with the addend, which is a place in it (lld refuses
            // one past the end), and another symbol's by itself, whose addend the writer adds to where the output has
            // the symbol, and checks then.
            const bool stringed = sectioned && section->strings != 0 && section->strings[target_slot] != BUSTER_FOREIGN_DEBUG_STRINGS_NONE;
            const uint64_t string_bytes = stringed ? section->string_sections[section->strings[target_slot]].size : 0;
            const uint64_t string_place = symbol.st_value + (ELF64_ST_TYPE(symbol.st_info) == STT_SECTION ? (uint64_t)relocation.r_addend : 0);
            const bool outside = stringed && (symbol.st_value > UINT32_MAX || string_place > string_bytes);
            // A place in a debug section: its section's place in its output section, the symbol's and the addend; one
            // that the writer's meanings can't hold (a symbol's value past any section's bytes) is refused.
            const uint64_t place = sectioned && !stringed ? section->bases[target_slot] + symbol.st_value : 0;
            const bool wide = sectioned && !stringed && (place < symbol.st_value || place > BUSTER_EXECUTABLE_DEBUG_VALUE_MASK);
            const bool valued = index == 0 || (sectioned && !stringed);
            const uint64_t value = place + (uint64_t)relocation.r_addend;
            // A 4-byte field's value: R_X86_64_32's unsigned, R_X86_64_DTPOFF32's signed (lld's checkUInt and checkInt).
            const bool fits = !valued || width == 8 || (type == R_X86_64_DTPOFF32 ? value + UINT64_C(0x80000000) <= UINT32_MAX : value <= UINT32_MAX);
            if (!fits || wide || outside || (sectioned && module_offset))
            {
                result = foreign_debug_failure(section, FOREIGN_LINK_ERROR_UNSUPPORTED, IMPORT_ERROR_UNSUPPORTED, i, type);
            }
            if (checked->first_offset == UINT64_MAX)
            {
                checked->first_offset = relocation.r_offset;
            }
            checked->end = checked->end != UINT64_MAX && relocation.r_offset >= checked->end ? relocation.r_offset + width : UINT64_MAX;
        }
    }
    return result;
}

// The check of a relocation section's relocations (foreign_debug_check's), 8 at a time, the last ones under a mask: the
// records de-interleaved into offsets, infos and addends by permutes; a batch of one relocation's type and symbol eight
// times taken from that symbol's meaning, which a run of such batches keeps; any other (foreign_debug_check_mixed_batch)
// with each symbol's meaning read from the object's table (foreign_debug_resolve), each value that is known here
// computed and compared with its field's range. A batch passes when every relocation in it is one the link takes: an
// R_X86_64_NONE, whose lane has no field, or a type DWARF uses with its field within the section; its symbol in the
// table and not LEFT; a value that fits its field, a place in a section of merged strings within that section's
// bytes, and no thread-local offset into a debug section. Its fields, the R_X86_64_NONEs' lanes compressed out, are
// then one after another without overlapping, as assemblers emit them, or out of order, which `checked` says of the
// section (our own objects' .rela.debug_info lists its variables' addresses after its other fields, #4353), with
// whether it has an R_X86_64_NONE. A batch with a relocation the link refuses, or a symbol the check reads itself
// (LEFT), goes to foreign_debug_check, which reports the batch's first failure in its order and so ends the link
// (#4356). Either way the same `checked` comes out. An empty symbol table makes the first relocation decisive.
static inline uint32_t foreign_debug_read_u32(const uint8_t* p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint64_t foreign_debug_read_u64(const uint8_t* p)
{
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

// The types debug sections take, as tables of bits by type: those foreign_debug_type knows, and R_X86_64_NONE.
#define BUSTER_FOREIGN_DEBUG_TYPES ((UINT64_C(1) << R_X86_64_64) | (UINT64_C(1) << R_X86_64_32) | (UINT64_C(1) << R_X86_64_DTPOFF32) | (UINT64_C(1) << R_X86_64_DTPOFF64))
#define BUSTER_FOREIGN_DEBUG_NONE (UINT64_C(1) << R_X86_64_NONE)

// A batch's places in sections of merged strings past its lowest lane's section (`rest`'s lanes; gcc's first
// .rela.debug_info batch has .debug_line_str's after .debug_str's), each section's lanes at once against its own size,
// the lowest remaining lane's section first: the lanes that are in their sections.
__attribute__((noinline, cold)) static __mmask8 foreign_debug_strings_further(const ForeignDebugSection* section, __mmask8 rest, __m512i maps, __m512i places)
{
    __mmask8 inside = 0;
    while (rest != 0)
    {
        const __m512i map = _mm512_permutexvar_epi64(_mm512_set1_epi64(__builtin_ctz(rest)), maps);
        const __mmask8 same = _mm512_mask_cmpeq_epi64_mask(rest, maps, map);
        const uint64_t index = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(map));
        inside |= _mm512_mask_cmple_epu64_mask(same, places, _mm512_set1_epi64((int64_t)section->string_sections[index].size));
        rest &= (__mmask8)~same;
    }
    return inside;
}

// `checked` after a passed batch with an R_X86_64_NONE: its fields (`fields` of `offsets` and `ends`) compressed out of
// its lanes, whose order and first and last field are then as any batch's (foreign_debug_check_batch). A batch of
// R_X86_64_NONEs alone has no field and leaves the first offset and the end as they were.
__attribute__((noinline, cold)) static void foreign_debug_checked_fields(ForeignDebugChecked* checked, __mmask8 fields, __m512i offsets, __m512i ends)
{
    const __m512i next_lane = _mm512_set_epi64(7, 7, 6, 5, 4, 3, 2, 1);
    const uint32_t field_count = (uint32_t)__builtin_popcount(fields);
    const __m512i field_offsets = _mm512_maskz_compress_epi64(fields, offsets);
    const __m512i field_ends = _mm512_maskz_compress_epi64(fields, ends);
    const __mmask8 followed = (__mmask8)(_bzhi_u32(0xff, field_count) >> 1);
    const __mmask8 ordered = _mm512_mask_cmple_epu64_mask(followed, field_ends, _mm512_permutexvar_epi64(next_lane, field_offsets));
    const uint64_t start = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(field_offsets));
    const __m512i last_end = _mm512_permutexvar_epi64(_mm512_set1_epi64((int64_t)field_count - 1), field_ends);
    const uint64_t stop = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(last_end));
    const uint64_t end = checked->end != UINT64_MAX && ordered == followed && start >= checked->end ? stop : UINT64_MAX;
    checked->first_offset = checked->first_offset == UINT64_MAX && fields != 0 ? start : checked->first_offset;
    checked->end = fields != 0 ? end : checked->end;
    checked->skips = true;
}

// Whether a batch of `count` relocations (`at`, their records de-interleaved into `offsets`, `infos` and `addends`)
// that the repeated relocation's path doesn't take passes, by masks over its lanes (see
// foreign_debug_check_vector_range's comment), with `checked` kept up where it does; the caller reports a failing batch
// one relocation at a time. Made twice: without `skips` for every such batch (foreign_debug_check_mixed_batch), with
// `skips` for one with an R_X86_64_NONE that fails it (foreign_debug_check_skipping_batch). An R_X86_64_NONE's exact
// masks in every batch cost a batch of fewer than 8 relocations 5 to 7 ticks on the 9700X, and a refused one 4 (#4356).
BUSTER_INLINE bool foreign_debug_check_batch(const ForeignDebugSection* section, const uint8_t* at, uint32_t count, __m512i offsets, __m512i infos, __m512i addends,
                                             ForeignDebugChecked* checked, bool skips)
{
    const ForeignObject* input = section->input;
    const __m512i next_lane = _mm512_set_epi64(7, 7, 6, 5, 4, 3, 2, 1);
    const __m512i size = _mm512_set1_epi64((int64_t)section->size);
    const __m512i value_mask = _mm512_set1_epi64((int64_t)BUSTER_EXECUTABLE_DEBUG_VALUE_MASK);
    const __mmask8 present = (__mmask8)_bzhi_u32(0xff, count);
    const __m512i types = _mm512_and_si512(infos, _mm512_set1_epi64(0xffffffff));
    const __m512i indices = _mm512_srli_epi64(infos, 32);
    // Each lane's type as a bit (none past 63: a larger shift count gives 0), tested against the types' tables. An
    // R_X86_64_NONE has no field: it is out of the values' check and the order, and the writer takes a sorted copy
    // without it (`checked->skips`); its symbol is in the table as any relocation's. Without `skips` its lane is
    // otherwise checked as a 4-byte field's, which refuses no R_X86_64_NONE a tool writes (one where a field was) and
    // takes none that the link refuses, and a batch it fails is checked again with `skips`; with `skips` its lane is out
    // of the field's checks as well.
    const __m512i bits = _mm512_sllv_epi64(_mm512_set1_epi64(1), types);
    const __mmask8 known = _mm512_mask_test_epi64_mask(present, bits, _mm512_set1_epi64((int64_t)(BUSTER_FOREIGN_DEBUG_TYPES | BUSTER_FOREIGN_DEBUG_NONE)));
    const __mmask8 skipped = skips ? _mm512_mask_test_epi64_mask(present, bits, _mm512_set1_epi64((int64_t)BUSTER_FOREIGN_DEBUG_NONE)) : 0;
    const __mmask8 wide = _mm512_mask_test_epi64_mask(present, bits, _mm512_set1_epi64((INT64_C(1) << R_X86_64_64) | (INT64_C(1) << R_X86_64_DTPOFF64)));
    const __mmask8 module = _mm512_mask_test_epi64_mask(present, bits, _mm512_set1_epi64((INT64_C(1) << R_X86_64_DTPOFF32) | (INT64_C(1) << R_X86_64_DTPOFF64)));
    const __mmask8 module32 = _mm512_mask_test_epi64_mask(present, bits, _mm512_set1_epi64(INT64_C(1) << R_X86_64_DTPOFF32));
    const __mmask8 fields = present & (__mmask8)~skipped;
    const __m512i widths = _mm512_mask_blend_epi64(wide, _mm512_set1_epi64(4), _mm512_set1_epi64(8));
    const __mmask8 inside = _mm512_mask_cmple_epu64_mask(present, offsets, size) & _mm512_cmple_epu64_mask(widths, _mm512_sub_epi64(size, offsets));
    const __mmask8 symbolized = _mm512_mask_cmplt_epu64_mask(present, indices, _mm512_set1_epi64(input->symbols.count));
    // Each field ends at or before the next one's start; the batch's last has none after it here. (A batch with an
    // R_X86_64_NONE takes its fields' order from foreign_debug_checked_fields.)
    const __m512i ends = _mm512_add_epi64(offsets, widths);
    const __mmask8 followed = (__mmask8)(present >> 1);
    const __mmask8 ordered = _mm512_mask_cmple_epu64_mask(followed, ends, _mm512_permutexvar_epi64(next_lane, offsets));
    const __mmask8 named = _mm512_mask_test_epi64_mask(present, indices, indices);
    bool pass = known == present && (uint8_t)(inside | skipped) == present && symbolized == present;
    __m512i meanings = _mm512_setzero_si512();
    if (pass && named != 0)
    {
        const __m512i first_idx = _mm512_permutexvar_epi64(_mm512_setzero_si512(), indices);
        if (named == 0xff && _mm512_cmpeq_epi64_mask(indices, first_idx) == 0xff)
        {
            const uint64_t idx0 = foreign_debug_read_u32(at + offsetof(Elf64_Rela, r_info) + 4);
            meanings = _mm512_set1_epi64((long long)section->meanings[idx0]);
        }
        else if (named == 0xff)
        {
            const uint64_t* sym_meanings = section->meanings;
            meanings = _mm512_set_epi64((long long)sym_meanings[foreign_debug_read_u32(at + 7 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 6 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 5 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 4 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 3 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 2 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 1 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)],
                                        (long long)sym_meanings[foreign_debug_read_u32(at + 0 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)]);
        }
        else
        {
            const uint64_t* sym_meanings = section->meanings;
            const uint64_t m0 = (named & 0x01u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 0 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m1 = (named & 0x02u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 1 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m2 = (named & 0x04u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 2 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m3 = (named & 0x08u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 3 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m4 = (named & 0x10u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 4 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m5 = (named & 0x20u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 5 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m6 = (named & 0x40u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 6 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            const uint64_t m7 = (named & 0x80u) != 0 ? sym_meanings[foreign_debug_read_u32(at + 7 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            meanings = _mm512_set_epi64((long long)m7, (long long)m6, (long long)m5, (long long)m4, (long long)m3, (long long)m2, (long long)m1, (long long)m0);
        }
    }
    const __mmask8 none = skips ? skipped : _mm512_mask_test_epi64_mask(present, bits, _mm512_set1_epi64((int64_t)BUSTER_FOREIGN_DEBUG_NONE));
    const __m512i classes = _mm512_srli_epi64(meanings, BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT);
    const __m512i values = _mm512_and_si512(meanings, value_mask);
    const __mmask8 sectioned = _mm512_mask_cmpeq_epi64_mask(named & fields, classes, _mm512_set1_epi64((int64_t)BUSTER_EXECUTABLE_DEBUG_PLACE));
    // A place in a section of merged strings is in it or at its end: the section's own symbol's with the addend,
    // another symbol's by itself, each against its own section's size. A relocation section's references are into
    // its own object's sections, so a batch's are into one of them, or two (a gcc object's first .rela.debug_info batch
    // has .debug_str's and .debug_line_str's): each section's lanes are taken at once, the lowest lane's section first.
    const __mmask8 stringed = _mm512_mask_cmpeq_epi64_mask(named & fields, classes, _mm512_set1_epi64((int64_t)BUSTER_EXECUTABLE_DEBUG_STRING));
    if (pass && stringed != 0)
    {
        const __mmask8 own = _mm512_mask_test_epi64_mask(stringed, values, _mm512_set1_epi64((int64_t)BUSTER_EXECUTABLE_DEBUG_STRING_OWN));
        const __m512i maps = _mm512_srli_epi64(_mm512_andnot_si512(_mm512_set1_epi64((int64_t)BUSTER_EXECUTABLE_DEBUG_STRING_OWN), values), BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT);
        const __m512i places = _mm512_mask_add_epi64(_mm512_and_si512(values, _mm512_set1_epi64(0xffffffff)), (__mmask8)~own, _mm512_and_si512(values, _mm512_set1_epi64(0xffffffff)), addends);
        const __m512i first_map = _mm512_permutexvar_epi64(_mm512_set1_epi64(__builtin_ctz(stringed)), maps);
        const __mmask8 first_same = _mm512_mask_cmpeq_epi64_mask(stringed, maps, first_map);
        const uint64_t first_index = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(first_map));
        __mmask8 inside_string = _mm512_mask_cmple_epu64_mask(first_same, places, _mm512_set1_epi64((int64_t)section->string_sections[first_index].size));
        const __mmask8 rest = stringed & (__mmask8)~first_same;
        if (BUSTER_UNLIKELY(rest != 0))
        {
            inside_string |= foreign_debug_strings_further(section, rest, maps, places);
        }
        pass = inside_string == stringed && (stringed & module) == 0;
    }
    // A symbol the check reads itself (LEFT), an R_X86_64_NONE's too, leaves the batch to the check one at a time.
    pass = pass && _mm512_mask_cmpeq_epi64_mask(named, classes, _mm512_set1_epi64((int64_t)BUSTER_FOREIGN_DEBUG_LEFT)) == 0 && (sectioned & module) == 0;
    // The values known here: an addend alone, and a place's with it. A 4-byte field's fits 32 unsigned bits
    // (R_X86_64_32), or 32 signed bits (R_X86_64_DTPOFF32): biased by 2^31.
    const __mmask8 valued = fields & (__mmask8)~none & ((__mmask8)~named | sectioned);
    __m512i written = _mm512_maskz_mov_epi64((__mmask8)~named, addends);
    written = _mm512_mask_add_epi64(written, sectioned, values, addends);
    const __m512i biased = _mm512_mask_add_epi64(written, module32, written, _mm512_set1_epi64(INT64_C(0x80000000)));
    pass = pass && _mm512_mask_cmpgt_epu64_mask(valued & (__mmask8)~wide, biased, _mm512_set1_epi64(0xffffffff)) == 0;
    if (pass && none == 0)
    {
        // Where the batch's fields follow each other (`ordered`) and the first follows the batch before's last, the
        // last one's end, both read from the records; fields out of order are the batch's as any others, and the
        // section's from there on.
        const uint64_t start = foreign_debug_read_u64(at);
        const uint64_t last_offset = foreign_debug_read_u64(at + (count - 1) * sizeof(Elf64_Rela));
        if (checked->first_offset == UINT64_MAX)
        {
            checked->first_offset = start;
        }
        const uint64_t stop = last_offset + (((wide >> (count - 1)) & 1) != 0 ? 8 : 4);
        checked->end = checked->end != UINT64_MAX && ordered == followed && start >= checked->end ? stop : UINT64_MAX;
    }
    else if (pass)
    {
        foreign_debug_checked_fields(checked, present & (__mmask8)~none, offsets, ends);
    }
    return pass;
}

__attribute__((noinline, cold)) static bool foreign_debug_check_skipping_batch(const ForeignDebugSection* section, const uint8_t* at, uint32_t count, __m512i offsets,
                                                                               __m512i infos, __m512i addends, ForeignDebugChecked* checked)
{
    return foreign_debug_check_batch(section, at, count, offsets, infos, addends, checked, true);
}

__attribute__((noinline)) static bool foreign_debug_check_mixed_batch(const ForeignDebugSection* section, const uint8_t* at, uint32_t count, __m512i offsets,
                                                                      __m512i infos, __m512i addends, ForeignDebugChecked* checked)
{
    bool pass = foreign_debug_check_batch(section, at, count, offsets, infos, addends, checked, false);
    if (BUSTER_UNLIKELY(!pass))
    {
        // A failing batch with an R_X86_64_NONE (type 0) is checked again with its lanes out of the field's checks.
        const __mmask8 none = _mm512_mask_testn_epi64_mask((__mmask8)_bzhi_u32(0xff, count), infos, _mm512_set1_epi64(0xffffffff));
        pass = none != 0 && foreign_debug_check_skipping_batch(section, at, count, offsets, infos, addends, checked);
    }
    return pass;
}

static ForeignLinkResult foreign_debug_check_vector_range(const ForeignDebugSection* section, uint64_t first_index, uint64_t last_index, ForeignDebugChecked* checked)
{
    ForeignLinkResult result = { 0 };
    const ForeignObject* input = section->input;
    const Elf64_Shdr header = import_section_header(&input->elf, section->relocation_section);
    const String8 entries = import_section_bytes(&input->elf, &header);
    const uint64_t total = entries.length / sizeof(Elf64_Rela);
    const uint64_t limit = last_index < total ? last_index : total;
    if (first_index < limit && input->symbols.count == 0)
    {
        // No index is in range, including zero. The first relocation decides the diagnostic.
        // Reject an unknown type before testing the symbol index, as for any other object.
        Elf64_Rela first_entry;
        memcpy(&first_entry, entries.pointer + first_index * sizeof(Elf64_Rela), sizeof(first_entry));
        const uint32_t type = ELF64_R_TYPE(first_entry.r_info);
        uint8_t kind;
        uint32_t width;
        const bool known = type == R_X86_64_NONE || foreign_debug_type(type, &kind, &width);
        result = foreign_debug_failure(section, known ? FOREIGN_LINK_ERROR_IMPORT : FOREIGN_LINK_ERROR_UNSUPPORTED,
                                       known ? IMPORT_ERROR_BOUNDS : IMPORT_ERROR_UNSUPPORTED, first_index, type);
    }
    else if (first_index < limit)
    {
        // Lane r of each permute's result is relocation r's offset, info or addend: quadwords 3r, 3r + 1 and 3r + 2 of the
        // three loads.
        const __m512i offsets_first = _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0);
        const __m512i offsets_last = _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0);
        const __m512i infos_first = _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1);
        const __m512i infos_last = _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0);
        const __m512i addends_first = _mm512_set_epi64(0, 0, 0, 14, 11, 8, 5, 2);
        const __m512i addends_last = _mm512_set_epi64(15, 12, 9, 4, 3, 2, 1, 0);
        const __m512i next_lane = _mm512_set_epi64(7, 7, 6, 5, 4, 3, 2, 1);
        // Keep checked bounds in registers across fast batches; flush once on exit or around mixed-batch fallback.
        uint64_t first_offset = checked->first_offset;
        uint64_t end = checked->end;
        uint64_t cached_info = UINT64_MAX;
        uint64_t cached_width = 0;
        uint64_t cached_string_size = 0;
        uint64_t cached_string_base = 0;
        uint64_t cached_place_val = 0;
        bool cached_valid = false;
        bool cached_named = false;
        bool cached_wide = false;
        bool cached_module32 = false;
        bool cached_is_place = false;
        bool cached_is_string = false;
        bool cached_string_own = false;
        for (uint64_t i = first_index; result.error == FOREIGN_LINK_ERROR_NONE && i < limit; i += 8)
        {
            const uint32_t count = limit - i < 8 ? (uint32_t)(limit - i) : 8;
            const uint8_t* at = (const uint8_t*)entries.pointer + i * sizeof(Elf64_Rela);
            __m512i first;
            __m512i middle;
            __m512i last;
            if (count == 8)
            {
                first = _mm512_loadu_si512(at);
                middle = _mm512_loadu_si512(at + 64);
                last = _mm512_loadu_si512(at + 128);
            }
            else
            {
                const uint32_t quads = 3 * count;
                first = _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, quads), at);
                middle = quads > 8 ? _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, quads - 8), at + 64) : _mm512_setzero_si512();
                last = quads > 16 ? _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, quads - 16), at + 128) : _mm512_setzero_si512();
            }
            __m512i offsets = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, offsets_first, middle), offsets_last, last);
            __m512i infos = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, infos_first, middle), infos_last, last);
            bool fast_done = false;
            if (count == 8)
            {
                const uint64_t info0 = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(infos));
                if (_mm512_cmpeq_epi64_mask(infos, _mm512_set1_epi64((long long)info0)) == 0xff)
                {
                    if (info0 != cached_info)
                    {
                        cached_info = info0;
                        const uint32_t type0 = (uint32_t)info0;
                        const uint64_t sym0 = info0 >> 32;
                        const bool is_abs64 = type0 == R_X86_64_64;
                        const bool is_abs32 = type0 == R_X86_64_32;
                        const bool is_mod64 = type0 == R_X86_64_DTPOFF64;
                        const bool is_mod32 = type0 == R_X86_64_DTPOFF32;
                        const bool known_type = is_abs64 || is_abs32 || is_mod64 || is_mod32;
                        const bool is_module = is_mod64 || is_mod32;
                        cached_wide = is_abs64 || is_mod64;
                        cached_module32 = is_mod32;
                        cached_width = cached_wide ? 8 : 4;
                        cached_named = sym0 != 0;
                        const uint64_t meaning0 = sym0 != 0 && sym0 < input->symbols.count ? section->meanings[sym0] : 0;
                        const uint64_t class0 = meaning0 >> BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT;
                        const uint64_t val0 = meaning0 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK;
                        cached_is_place = cached_named && class0 == BUSTER_EXECUTABLE_DEBUG_PLACE;
                        cached_is_string = cached_named && class0 == BUSTER_EXECUTABLE_DEBUG_STRING;
                        const bool is_left = cached_named && class0 == BUSTER_FOREIGN_DEBUG_LEFT;
                        cached_valid = known_type && sym0 < input->symbols.count && !is_left && (!is_module || (!cached_is_place && !cached_is_string));
                        if (cached_valid && cached_is_string)
                        {
                            cached_string_own = (val0 & BUSTER_EXECUTABLE_DEBUG_STRING_OWN) != 0;
                            const uint64_t map0 = (val0 & ~BUSTER_EXECUTABLE_DEBUG_STRING_OWN) >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT;
                            cached_string_base = val0 & 0xffffffffu;
                            cached_string_size = section->string_sections[map0].size;
                        }
                        else if (cached_valid && cached_is_place)
                        {
                            cached_place_val = val0;
                        }
                    }
                    if (cached_valid)
                    {
                        if (cached_is_string && !cached_string_own && section->size >= cached_width)
                        {
                            const __m512i info_vec = _mm512_set1_epi64((long long)info0);
                            const __m512i max_off_vec = _mm512_set1_epi64((int64_t)(section->size - cached_width));
                            const __m512i width_vec = _mm512_set1_epi64((int64_t)cached_width);
                            const __m512i str_size_vec = _mm512_set1_epi64((int64_t)cached_string_size);
                            const bool zero_base = cached_string_base == 0;
                            bool still_ordered = end != UINT64_MAX;
                            uint64_t prev_end = end;
                            if (zero_base)
                            {
                                for (;;)
                                {
                                    const __m512i ends = _mm512_add_epi64(offsets, width_vec);
                                    const __m512i places = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, addends_first, middle), addends_last, last);
                                    const __mmask8 ok = _mm512_cmple_epu64_mask(offsets, max_off_vec) & _mm512_cmple_epu64_mask(places, str_size_vec);
                                    if (ok != 0xff)
                                    {
                                        break;
                                    }
                                    const __mmask8 ordered = _mm512_mask_cmple_epu64_mask(0x7f, ends, _mm512_alignr_epi64(offsets, offsets, 1));
                                    const uint64_t start = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(first));
                                    const uint64_t last_offset = foreign_debug_read_u64(at + 7 * sizeof(Elf64_Rela));
                                    if (BUSTER_UNLIKELY(first_offset == UINT64_MAX))
                                    {
                                        first_offset = start;
                                    }
                                    still_ordered = still_ordered & (ordered == 0x7f) & (start >= prev_end);
                                    prev_end = last_offset + cached_width;
                                    fast_done = true;
                                    if (i + 16 > limit)
                                    {
                                        break;
                                    }
                                    const uint8_t* next_at = at + 8 * sizeof(Elf64_Rela);
                                    if (i + 48 <= limit)
                                    {
                                        _mm_prefetch((const char*)(next_at + 4 * 8 * sizeof(Elf64_Rela)), _MM_HINT_T0);
                                    }
                                    const __m512i nf = _mm512_loadu_si512(next_at);
                                    const __m512i nm = _mm512_loadu_si512(next_at + 64);
                                    const __m512i nl = _mm512_loadu_si512(next_at + 128);
                                    const __m512i ni = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(nf, infos_first, nm), infos_last, nl);
                                    if (_mm512_cmpeq_epi64_mask(ni, info_vec) != 0xff)
                                    {
                                        break;
                                    }
                                    i += 8;
                                    at = next_at;
                                    first = nf;
                                    middle = nm;
                                    last = nl;
                                    offsets = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(nf, offsets_first, nm), offsets_last, nl);
                                    infos = ni;
                                    fast_done = false;
                                }
                            }
                            else
                            {
                                const __m512i str_base_vec = _mm512_set1_epi64((int64_t)cached_string_base);
                                for (;;)
                                {
                                    const __m512i ends = _mm512_add_epi64(offsets, width_vec);
                                    const __m512i addends = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, addends_first, middle), addends_last, last);
                                    const __m512i places = _mm512_add_epi64(str_base_vec, addends);
                                    const __mmask8 ok = _mm512_cmple_epu64_mask(offsets, max_off_vec) & _mm512_cmple_epu64_mask(places, str_size_vec);
                                    if (ok != 0xff)
                                    {
                                        break;
                                    }
                                    const __mmask8 ordered = _mm512_mask_cmple_epu64_mask(0x7f, ends, _mm512_alignr_epi64(offsets, offsets, 1));
                                    const uint64_t start = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(first));
                                    const uint64_t last_offset = foreign_debug_read_u64(at + 7 * sizeof(Elf64_Rela));
                                    if (BUSTER_UNLIKELY(first_offset == UINT64_MAX))
                                    {
                                        first_offset = start;
                                    }
                                    still_ordered = still_ordered & (ordered == 0x7f) & (start >= prev_end);
                                    prev_end = last_offset + cached_width;
                                    fast_done = true;
                                    if (i + 16 > limit)
                                    {
                                        break;
                                    }
                                    const uint8_t* next_at = at + 8 * sizeof(Elf64_Rela);
                                    if (i + 48 <= limit)
                                    {
                                        _mm_prefetch((const char*)(next_at + 4 * 8 * sizeof(Elf64_Rela)), _MM_HINT_T0);
                                    }
                                    const __m512i nf = _mm512_loadu_si512(next_at);
                                    const __m512i nm = _mm512_loadu_si512(next_at + 64);
                                    const __m512i nl = _mm512_loadu_si512(next_at + 128);
                                    const __m512i ni = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(nf, infos_first, nm), infos_last, nl);
                                    if (_mm512_cmpeq_epi64_mask(ni, info_vec) != 0xff)
                                    {
                                        break;
                                    }
                                    i += 8;
                                    at = next_at;
                                    first = nf;
                                    middle = nm;
                                    last = nl;
                                    offsets = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(nf, offsets_first, nm), offsets_last, nl);
                                    infos = ni;
                                    fast_done = false;
                                }
                            }
                            end = still_ordered ? prev_end : UINT64_MAX;
                        }
                        else
                        {
                            const __m512i widths = _mm512_set1_epi64((int64_t)cached_width);
                            const __m512i ends = _mm512_add_epi64(offsets, widths);
                            const __mmask8 inside =
                                section->size >= cached_width ? _mm512_cmple_epu64_mask(offsets, _mm512_set1_epi64((int64_t)(section->size - cached_width))) : 0;
                            bool fast_ok = inside == 0xff;
                            if (fast_ok && cached_is_string)
                            {
                                const __m512i base_vec = _mm512_set1_epi64((int64_t)cached_string_base);
                                __m512i places = base_vec;
                                if (!cached_string_own)
                                {
                                    const __m512i addends = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, addends_first, middle), addends_last, last);
                                    places = _mm512_add_epi64(base_vec, addends);
                                }
                                fast_ok = _mm512_cmple_epu64_mask(places, _mm512_set1_epi64((int64_t)cached_string_size)) == 0xff;
                            }
                            else if (fast_ok && !cached_wide && (!cached_named || cached_is_place))
                            {
                                const __m512i addends = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, addends_first, middle), addends_last, last);
                                const __m512i written = cached_is_place ? _mm512_add_epi64(_mm512_set1_epi64((int64_t)cached_place_val), addends) : addends;
                                const __m512i biased = cached_module32 ? _mm512_add_epi64(written, _mm512_set1_epi64(INT64_C(0x80000000))) : written;
                                fast_ok = _mm512_cmpgt_epu64_mask(biased, _mm512_set1_epi64(0xffffffff)) == 0;
                            }
                            if (fast_ok)
                            {
                                const __mmask8 ordered = _mm512_mask_cmple_epu64_mask(0x7f, ends, _mm512_permutexvar_epi64(next_lane, offsets));
                                const uint64_t start = foreign_debug_read_u64(at);
                                const uint64_t last_offset = foreign_debug_read_u64(at + 7 * sizeof(Elf64_Rela));
                                if (first_offset == UINT64_MAX)
                                {
                                    first_offset = start;
                                }
                                const uint64_t stop = last_offset + cached_width;
                                end = end != UINT64_MAX && ordered == 0x7f && start >= end ? stop : UINT64_MAX;
                                fast_done = true;
                            }
                        }
                    }
                }
            }
            if (!fast_done)
            {
                checked->first_offset = first_offset;
                checked->end = end;
                const __m512i addends = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, addends_first, middle), addends_last, last);
                if (BUSTER_UNLIKELY(!foreign_debug_check_mixed_batch(section, at, count, offsets, infos, addends, checked)))
                {
                    result = foreign_debug_check(section, i, i + count, checked);
                }
                first_offset = checked->first_offset;
                end = checked->end;
            }
        }
        checked->first_offset = first_offset;
        checked->end = end;
    }
    return result;
}

static BUSTER_MAYBE_UNUSED ForeignLinkResult foreign_debug_check_vector(const ForeignDebugSection* section, ForeignDebugChecked* checked)
{
    return foreign_debug_check_vector_range(section, 0, UINT64_MAX, checked);
}

// A relocation's field, for foreign_debug_disjoint's and foreign_debug_sorted's sort: its offset, its end and the
// relocation's index.
typedef struct ForeignDebugField ForeignDebugField;
struct ForeignDebugField
{
    uint64_t offset;
    uint64_t end;
    uint64_t index;
};

static int foreign_debug_compare_fields(const void* a, const void* b)
{
    const ForeignDebugField* left = a;
    const ForeignDebugField* right = b;
    return left->offset != right->offset ? (left->offset < right->offset ? -1 : 1) : (left->index > right->index) - (left->index < right->index);
}

// A checked relocation section's fields but its R_X86_64_NONEs', sorted by offset (then by relocation), into `fields`,
// which has room for an entry a relocation. Returns how many.
static uint64_t foreign_debug_fields(const ForeignObject* input, uint32_t relocation_section, ForeignDebugField* fields)
{
    const Elf64_Shdr header = import_section_header(&input->elf, relocation_section);
    const String8 entries = import_section_bytes(&input->elf, &header);
    const uint64_t total = entries.length / sizeof(Elf64_Rela);
    uint64_t count = 0;
    for (uint64_t i = 0; i < total; i += 1)
    {
        Elf64_Rela relocation;
        memcpy(&relocation, entries.pointer + i * sizeof(Elf64_Rela), sizeof(relocation));
        uint8_t kind = 0;
        uint32_t width = 0;
        // Every relocation is known and inside its section by now; R_X86_64_NONE writes nothing.
        if (foreign_debug_type(ELF64_R_TYPE(relocation.r_info), &kind, &width))
        {
            fields[count] = (ForeignDebugField){ .offset = relocation.r_offset, .end = relocation.r_offset + width, .index = i };
            count += 1;
        }
    }
    qsort(fields, count, sizeof(ForeignDebugField), foreign_debug_compare_fields);
    return count;
}

// Whether a relocation section whose fields came out of order (ForeignDebugChecked.end) has two that overlap, which the
// link refuses: their bytes would depend on the chunks of the output they fell in. GNU ld and lld write such fields in
// the relocations' order; compilers emit none. The failure names the later relocation of the first pair, by place, that
// overlaps: the same whatever the lanes.
static ForeignLinkResult foreign_debug_disjoint(const ForeignDebugSection* section)
{
    ForeignLinkResult result = { 0 };
    const ForeignObject* input = section->input;
    const Elf64_Shdr header = import_section_header(&input->elf, section->relocation_section);
    const String8 entries = import_section_bytes(&input->elf, &header);
    const uint64_t total = entries.length / sizeof(Elf64_Rela);
    Scratch scratch = scratch_begin(0);
    ForeignDebugField* fields = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ForeignDebugField, total + 1);
    result.error = fields != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    const uint64_t count = fields != 0 ? foreign_debug_fields(input, section->relocation_section, fields) : 0;
    for (uint64_t f = 1; fields != 0 && result.error == FOREIGN_LINK_ERROR_NONE && f < count; f += 1)
    {
        if (fields[f].offset < fields[f - 1].end)
        {
            const uint64_t later = fields[f].index > fields[f - 1].index ? fields[f].index : fields[f - 1].index;
            Elf64_Rela relocation;
            memcpy(&relocation, entries.pointer + later * sizeof(Elf64_Rela), sizeof(relocation));
            result = foreign_debug_failure(section, FOREIGN_LINK_ERROR_UNSUPPORTED, IMPORT_ERROR_UNSUPPORTED, later, ELF64_R_TYPE(relocation.r_info));
        }
    }
    scratch_end(scratch);
    return result;
}

// The plan of the debug sections' build: the parts (ExecutableDebugSections'), by kind and in input order; each
// compressed contribution, which the streams pass decompresses into its part's bytes; and each relocation section that
// relocates a kept debug section, which the relocations pass checks; with each item's cost (its bytes, or its
// entries), by which the lanes take the items, costliest first.
typedef struct ForeignDebugStream ForeignDebugStream;
struct ForeignDebugStream
{
    uint32_t object;
    uint32_t section;
    // Where it decompresses to: its part's bytes, or nothing for one of no bytes, whose stream is checked all the same.
    uint8_t* bytes;
    uint64_t size;
};

typedef struct ForeignDebugRelocations ForeignDebugRelocations;
struct ForeignDebugRelocations
{
    uint32_t object;
    uint32_t section;
    // Its target's part, or UINT32_MAX for a target of no bytes, which has none.
    uint32_t part;
    uint64_t size;
    // Relocation entry range [first, last) checked by this item, and slice group metadata for parallel checks.
    uint64_t first;
    uint64_t last;
    uint32_t group_head;
    uint32_t group_count;
    bool skips;
    uint64_t checked_first_offset;
    uint64_t checked_end;
    // Whether the writer takes a sorted copy of its entries: fields out of order, or an R_X86_64_NONE among them.
    bool sorted;
};

typedef struct ForeignDebugPlan ForeignDebugPlan;
struct ForeignDebugPlan
{
    ForeignDebugStream* streams;
    uint32_t stream_count;
    ForeignDebugRelocations* relocations;
    uint32_t relocation_count;
    // Lane plans also store the items of each pass, costliest first.
    uint32_t* stream_order;
    uint32_t* relocation_order;
    // Each object's sections' places in their kinds' output sections (UINT64_MAX for one that isn't a kept debug
    // section), and its symbols as its debug relocations take them (foreign_debug_resolve), for the objects with debug
    // sections and with relocations of them.
    uint64_t** bases;
    uint64_t** meanings;
    // Each such object's sections' parts, by section (UINT32_MAX for a section without one: not a kept debug section,
    // or one of no bytes).
    uint32_t** section_parts;
    // Each such object's sections' indices among the sections of merged strings (BUSTER_FOREIGN_DEBUG_STRINGS_NONE for
    // another section); those sections by kind, kind k's from string_begin[k] to string_begin[k + 1], in input order;
    // each kind's pool of them, which the strings' passes merge into a block of the output section at merged_base[k],
    // after the kind's other contributions; and the sections' maps, as the writer takes them.
    uint32_t** string_maps;
    ForeignDebugStringSection* string_sections;
    uint32_t string_begin[BUSTER_EXECUTABLE_DEBUG_KINDS + 1];
    ForeignDebugStringPool* pools[BUSTER_EXECUTABLE_DEBUG_KINDS];
    ExecutableDebugStrings* strings;
    ExecutableDebugPart* parts;
    uint32_t part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS + 1];
    uint64_t sizes[BUSTER_EXECUTABLE_DEBUG_KINDS];
    // Each output section's alignment: its contributions' largest, as GNU ld and lld align it.
    uint64_t alignments[BUSTER_EXECUTABLE_DEBUG_KINDS];
    // Each item's failure, which the first in the items' order is reported of.
    ForeignLinkResult* stream_results;
    ForeignLinkResult* relocation_results;
};

// An item and its cost, which the passes' orders are sorted by: costliest first, then by the item.
typedef struct ForeignDebugCost ForeignDebugCost;
struct ForeignDebugCost
{
    uint64_t cost;
    uint32_t item;
};

static int foreign_debug_compare_costs(const void* a, const void* b)
{
    const ForeignDebugCost* left = a;
    const ForeignDebugCost* right = b;
    return left->cost != right->cost ? (left->cost < right->cost ? 1 : -1) : (left->item > right->item) - (left->item < right->item);
}

// An order of `count` items, costliest first, from their costs.
static void foreign_debug_order(uint32_t* order, ForeignDebugCost* costs, uint32_t count)
{
    qsort(costs, count, sizeof(ForeignDebugCost), foreign_debug_compare_costs);
    for (uint32_t i = 0; i < count; i += 1)
    {
        order[i] = costs[i].item;
    }
}

// Whether a kept debug section of contents is one whose strings are merged with its kind's: strings of one-byte
// characters to merge (SHF_MERGE | SHF_STRINGS with sh_entsize 1), unaligned, as compilers emit .debug_str and
// .debug_line_str. Another section of the name is concatenated, as lld takes it.
static bool foreign_debug_strings_mergeable(const Elf64_Shdr* header, uint64_t alignment)
{
    return (header->sh_flags & (SHF_MERGE | SHF_STRINGS)) == (SHF_MERGE | SHF_STRINGS) && header->sh_entsize == 1 && alignment == 1;
}

#define BUSTER_FOREIGN_DEBUG_RELOC_SLICE 16384u
#define BUSTER_FOREIGN_DEBUG_RELOC_SLICE_STEP 8192u
#define BUSTER_FOREIGN_DEBUG_RELOC_MAX_SLICES 64u

static uint32_t foreign_debug_reloc_slices(uint64_t entries, bool for_lanes, bool has_symbols)
{
    uint32_t slices = 1;
    if (for_lanes && has_symbols && entries >= BUSTER_FOREIGN_DEBUG_RELOC_SLICE)
    {
        const uint64_t n = (entries + BUSTER_FOREIGN_DEBUG_RELOC_SLICE_STEP - 1) / BUSTER_FOREIGN_DEBUG_RELOC_SLICE_STEP;
        slices = n > BUSTER_FOREIGN_DEBUG_RELOC_MAX_SLICES ? BUSTER_FOREIGN_DEBUG_RELOC_MAX_SLICES : (uint32_t)n;
    }
    return slices;
}

// The plan of the selected objects' debug sections (ForeignDebugPlan), in the order of `order` (input order), from
// `arena`: the sizing pass, then the parts, the sections of strings to merge (with `merge`; without it they are parts
// as the others), the streams and the relocation sections. Returns the first failure.
// Global group id of the winning COMDAT group for `(hash, signature, length)` from resolution's tables, or UINT32_MAX.
static uint32_t foreign_debug_kept_group(const Foreign* foreign, uint64_t hash, const uint8_t* signature, uint32_t length)
{
    uint32_t result = UINT32_MAX;
    if (foreign->tables != 0)
    {
        const uint32_t partition = foreign->partition_bits == 0 ? 0 : (uint32_t)(hash >> (64 - foreign->partition_bits));
        const ForeignTable* table = &foreign->tables[partition];
        if (table->group_slots != 0)
        {
            uint32_t slot = (uint32_t)hash & table->group_slot_mask;
            bool searching = true;
            while (searching && table->group_slots[slot] != 0)
            {
                const uint32_t e = table->group_slots[slot] - 1;
                const ForeignGroupEntry* entry = &table->groups[e];
                if (entry->hash == hash && entry->length == length && import_same_bytes(entry->signature, signature, length))
                {
                    result = entry->group;
                    searching = false;
                }
                else
                {
                    slot = (slot + 1) & table->group_slot_mask;
                }
            }
        }
    }
    return result;
}

// Redirects discarded COMDAT group debug-section slots in `plan->bases` to the matching member of the kept group
// when that member has the same section name and uncompressed size, matching GNU ld for -g3's .debug_macro (#6447).
static void foreign_debug_redirect_groups(ForeignDebugPlan* plan, const Foreign* foreign)
{
    for (uint32_t id = 1; id < foreign->object_count; id += 1)
    {
        const ForeignObject* input = &foreign->objects[id];
        if (plan->bases[id] == 0 || input->discarded == 0 || input->group_count == 0)
        {
            continue;
        }
        const uint32_t sec_begin = foreign_debug_section_begin(input);
        const uint32_t sec_end = foreign_debug_section_end(input);
        const ForeignRound* round = foreign_group_round(foreign, input->group_begin);
        const uint32_t first_at = input->group_begin - round->first_group;
        for (uint32_t g = 0; g < input->group_count; g += 1)
        {
            const uint32_t at = first_at + g;
            if (round->groups.kept[at] != 0)
            {
                continue;
            }
            const ImportGroup* group = &input->group_list[g];
            bool has_debug_member = false;
            for (uint32_t k = 0; !has_debug_member && k < group->count; k += 1)
            {
                const uint32_t sec = input->group_sections[group->first + k];
                has_debug_member = sec >= sec_begin && sec < sec_end && plan->bases[id][sec - sec_begin] == UINT64_MAX;
            }
            if (!has_debug_member)
            {
                continue;
            }
            const uint64_t hash = round->groups.hash[at] ^ BUSTER_FOREIGN_GROUP_SALT;
            const uint32_t win_global = foreign_debug_kept_group(foreign, hash, round->groups.signature[at], round->groups.length[at]);
            if (win_global == UINT32_MAX)
            {
                continue;
            }
            const ForeignRound* win_round = foreign_group_round(foreign, win_global);
            const uint32_t win_id = win_round->groups.object[win_global - win_round->first_group];
            const ForeignObject* win_input = &foreign->objects[win_id];
            if (plan->bases[win_id] == 0 || win_global < win_input->group_begin || win_global - win_input->group_begin >= win_input->group_count)
            {
                continue;
            }
            const ImportGroup* win_group = &win_input->group_list[win_global - win_input->group_begin];
            const uint32_t win_begin = foreign_debug_section_begin(win_input);
            const uint32_t win_end = foreign_debug_section_end(win_input);
            for (uint32_t k = 0; k < group->count; k += 1)
            {
                const uint32_t sec = input->group_sections[group->first + k];
                if (sec < sec_begin || sec >= sec_end || plan->bases[id][sec - sec_begin] != UINT64_MAX)
                {
                    continue;
                }
                const Elf64_Shdr header = import_section_header(&input->elf, sec);
                if ((header.sh_flags & (SHF_ALLOC | SHF_EXCLUDE)) != 0 || header.sh_type != SHT_PROGBITS ||
                    foreign_debug_kind(&input->elf, &header) >= BUSTER_EXECUTABLE_DEBUG_KINDS)
                {
                    continue;
                }
                uint64_t size = 0;
                uint64_t align = 0;
                String8 stream = { 0 };
                String8 name = { 0 };
                if (foreign_debug_extent(input, &header, &size, &align, &stream) != IMPORT_ERROR_NONE ||
                    !import_section_name(&input->elf, &header, &name))
                {
                    continue;
                }
                uint32_t ordinal = 0;
                for (uint32_t p = 0; p < k; p += 1)
                {
                    const Elf64_Shdr prev_header = import_section_header(&input->elf, input->group_sections[group->first + p]);
                    String8 prev_name = { 0 };
                    if (import_section_name(&input->elf, &prev_header, &prev_name) && prev_name.length == name.length &&
                        import_same_bytes((const uint8_t*)prev_name.pointer, (const uint8_t*)name.pointer, name.length))
                    {
                        ordinal += 1;
                    }
                }
                uint32_t seen = 0;
                for (uint32_t m = 0; m < win_group->count; m += 1)
                {
                    const uint32_t win_sec = win_input->group_sections[win_group->first + m];
                    const Elf64_Shdr win_header = import_section_header(&win_input->elf, win_sec);
                    String8 win_name = { 0 };
                    if (!import_section_name(&win_input->elf, &win_header, &win_name) || win_name.length != name.length ||
                        !import_same_bytes((const uint8_t*)win_name.pointer, (const uint8_t*)name.pointer, name.length))
                    {
                        continue;
                    }
                    if (seen == ordinal)
                    {
                        uint64_t win_size = 0;
                        uint64_t win_align = 0;
                        String8 win_stream = { 0 };
                        if (win_sec >= win_begin && win_sec < win_end && plan->bases[win_id][win_sec - win_begin] != UINT64_MAX &&
                            foreign_debug_extent(win_input, &win_header, &win_size, &win_align, &win_stream) == IMPORT_ERROR_NONE &&
                            win_size == size)
                        {
                            plan->bases[id][sec - sec_begin] = plan->bases[win_id][win_sec - win_begin];
                            plan->string_maps[id][sec - sec_begin] = plan->string_maps[win_id][win_sec - win_begin];
                        }
                        break;
                    }
                    seen += 1;
                }
            }
        }
    }
}

static ForeignLinkResult foreign_debug_plan(ForeignDebugPlan* plan, const ForeignLink* output, const Foreign* foreign, const uint32_t* order, bool for_lanes, bool merge, Arena* arena)
{
    ForeignLinkResult result = { 0 };
    *plan = (ForeignDebugPlan){ 0 };
    uint32_t part_counts[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    uint32_t string_counts[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    // The last such section's bytes, a kind's: those of its one section where it has one, which has no other's strings
    // to merge with and is the kind's last part as it is (`lone`, at `lone_base`).
    uint64_t string_bytes[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    bool lone[BUSTER_EXECUTABLE_DEBUG_KINDS] = { false };
    uint64_t lone_base[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    uint64_t string_words = 0;
    uint32_t stream_capacity = 0;
    uint32_t relocation_capacity = 0;
    plan->bases = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t*, foreign->object_count);
    plan->meanings = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t*, foreign->object_count);
    plan->section_parts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t*, foreign->object_count);
    plan->string_maps = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t*, foreign->object_count);
    const bool held = plan->bases != 0 && plan->meanings != 0 && plan->section_parts != 0 && plan->string_maps != 0;
    result.error = held ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    for (uint32_t at = 0; result.error == FOREIGN_LINK_ERROR_NONE && at < foreign->object_count; at += 1)
    {
        const uint32_t id = order[at];
        const ForeignObject* input = &foreign->objects[id];
        plan->bases[id] = 0;
        plan->meanings[id] = 0;
        plan->section_parts[id] = 0;
        plan->string_maps[id] = 0;
        const bool linked = id != 0 && input->library == 0 && !input->no_debug;
        if (!linked)
        {
            continue;
        }
        Scratch scratch = scratch_begin(arena);
        uint32_t* relocated = 0;
        const uint32_t prior_relocations = relocation_capacity;
        const uint32_t sec_begin = foreign_debug_section_begin(input);
        const uint32_t sec_end = foreign_debug_section_end(input);
        const uint32_t span = sec_end > sec_begin ? sec_end - sec_begin : 0;
        const uint32_t first_section = sec_begin > 1 ? sec_begin : 1;
        for (uint32_t section = first_section; result.error == FOREIGN_LINK_ERROR_NONE && section < sec_end; section += 1)
        {
            uint32_t kind = 0;
            if (foreign_debug_section(input, section, &kind))
            {
                const Elf64_Shdr header = import_section_header(&input->elf, section);
                if (plan->bases[id] == 0)
                {
                    plan->bases[id] = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, span);
                    plan->section_parts[id] = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, span);
                    plan->string_maps[id] = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, span);
                    // The relocation slice items targeting each section, for an object with debug sections: a debug
                    // section among them has items of the relocations pass, and its strings aren't merged.
                    relocated = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)span + 1);
                    const bool pushed = plan->bases[id] != 0 && plan->section_parts[id] != 0 && plan->string_maps[id] != 0 && relocated != 0;
                    result.error = pushed ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
                    plan->bases[id] = pushed ? plan->bases[id] : 0;
                    for (uint32_t s = 0; pushed && s < span; s += 1)
                    {
                        plan->bases[id][s] = UINT64_MAX;
                        plan->section_parts[id][s] = UINT32_MAX;
                        plan->string_maps[id][s] = BUSTER_FOREIGN_DEBUG_STRINGS_NONE;
                        relocated[s] = 0;
                    }
                    const uint32_t* reloc_list = input->debug_relocations_known ? input->debug_relocations : input->relocations;
                    const uint32_t reloc_total = input->debug_relocations_known ? input->debug_relocation_count : input->relocation_count;
                    for (uint32_t r = 0; pushed && r < reloc_total; r += 1)
                    {
                        const Elf64_Shdr relocations = import_section_header(&input->elf, reloc_list[r]);
                        if (relocations.sh_size >= sizeof(Elf64_Rela) && relocations.sh_info >= sec_begin && relocations.sh_info < sec_end)
                        {
                            const uint64_t entries = relocations.sh_size / sizeof(Elf64_Rela);
                            relocated[relocations.sh_info - sec_begin] += foreign_debug_reloc_slices(entries, for_lanes, input->symbols.count != 0);
                        }
                    }
                }
                const uint32_t slot = section - sec_begin;
                uint64_t size = 0;
                uint64_t alignment = 0;
                String8 stream = { 0 };
                const ImportError readable = foreign_debug_extent(input, &header, &size, &alignment, &stream);
                const bool aligned = (alignment & (alignment - 1)) == 0 && alignment <= 4096;
                if (result.error == FOREIGN_LINK_ERROR_NONE && (readable != IMPORT_ERROR_NONE || !aligned))
                {
                    result.error = readable != IMPORT_ERROR_NONE ? FOREIGN_LINK_ERROR_COMPRESSION : FOREIGN_LINK_ERROR_UNSUPPORTED;
                    result.object = id;
                    result.import = import_fail(readable != IMPORT_ERROR_NONE ? readable : IMPORT_ERROR_UNSUPPORTED, input->elf.section_offset + (uint64_t)section * sizeof(Elf64_Shdr));
                    result.import.section = section;
                    result.import.type = header.sh_type;
                }
                else if (result.error == FOREIGN_LINK_ERROR_NONE && merge && size != 0 && size < 0xfffffff0u && relocated[slot] == 0 &&
                         string_counts[kind] < BUSTER_FOREIGN_DEBUG_STRING_SECTIONS && foreign_debug_strings_mergeable(&header, alignment))
                {
                    // A section of strings to merge: it has no place of its own, and a reference into it goes through
                    // its map. An empty one has no string, and keeps a place as another section.
                    plan->bases[id][slot] = 0;
                    plan->section_parts[id][slot] = kind;
                    plan->string_maps[id][slot] = BUSTER_FOREIGN_DEBUG_STRINGS_PENDING;
                    plan->alignments[kind] = plan->alignments[kind] != 0 ? plan->alignments[kind] : 1;
                    string_counts[kind] += 1;
                    string_bytes[kind] = size;
                    string_words += (size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1;
                    stream_capacity += (header.sh_flags & SHF_COMPRESSED) != 0 ? 1 : 0;
                }
                else if (result.error == FOREIGN_LINK_ERROR_NONE)
                {
                    // Past DWARF32's reach, the output section's size check below refuses it.
                    const uint64_t place = (plan->sizes[kind] + alignment - 1) & ~(alignment - 1);
                    plan->bases[id][slot] = place;
                    plan->section_parts[id][slot] = kind;
                    plan->sizes[kind] = size < 0xfffffff0u ? place + size : 0xfffffff0u;
                    plan->alignments[kind] = alignment > plan->alignments[kind] ? alignment : plan->alignments[kind];
                    part_counts[kind] += size != 0 ? 1 : 0;
                    stream_capacity += (header.sh_flags & SHF_COMPRESSED) != 0 ? 1 : 0;
                    relocation_capacity += relocated[slot];
                }
            }
        }
        scratch_end(scratch);
        // The table of the object's symbols, which the vector check and the writer read; filled once the sections of
        // strings have their indices.
        if (relocation_capacity != prior_relocations && result.error == FOREIGN_LINK_ERROR_NONE && input->symbols.count != 0)
        {
            plan->meanings[id] = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, input->symbols.count);
            result.error = plan->meanings[id] != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        }
    }
    uint32_t part_capacity = 0;
    uint32_t string_capacity = 0;
    uint32_t string_filled[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    for (uint32_t kind = 0; kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        if (string_counts[kind] == 1)
        {
            // A compiler has each of a section's strings once, so one section alone is its strings merged already:
            // it goes after the kind's other contributions whole, a part as they are, and nothing reads its strings.
            lone[kind] = true;
            lone_base[kind] = plan->sizes[kind];
            plan->sizes[kind] = lone_base[kind] + string_bytes[kind] < 0xfffffff0u ? lone_base[kind] + string_bytes[kind] : 0xfffffff0u;
            string_counts[kind] = 0;
        }
        // DWARF32's offsets reach the first 4 GB of a section.
        result.error = result.error == FOREIGN_LINK_ERROR_NONE && plan->sizes[kind] >= 0xfffffff0u ? FOREIGN_LINK_ERROR_CAPACITY : result.error;
        plan->part_begin[kind] = part_capacity;
        // The merged strings, or the one section of them, are the kind's last part.
        part_capacity += part_counts[kind] + (string_counts[kind] != 0 || lone[kind] ? 1 : 0);
        part_counts[kind] = 0;
        plan->string_begin[kind] = string_capacity;
        string_capacity += string_counts[kind];
    }
    plan->part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS] = part_capacity;
    plan->string_begin[BUSTER_EXECUTABLE_DEBUG_KINDS] = string_capacity;
    const bool planned = result.error == FOREIGN_LINK_ERROR_NONE;
    plan->parts = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableDebugPart, (uint64_t)part_capacity + 1) : 0;
    plan->streams = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugStream, (uint64_t)stream_capacity + 1) : 0;
    plan->relocations = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugRelocations, (uint64_t)relocation_capacity + 1) : 0;
    plan->string_sections = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugStringSection, (uint64_t)string_capacity + 1) : 0;
    plan->strings = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableDebugStrings, (uint64_t)string_capacity + 1) : 0;
    // The maps' indices, an entry a bucket of a section and one more, which the strings' passes fill.
    uint32_t* string_index = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, string_words + 1) : 0;
    uint64_t* string_costs = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)string_capacity + 1) : 0;
    ForeignDebugCost* costs = 0;
    if (for_lanes && planned)
    {
        plan->stream_order = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)stream_capacity + 1);
        plan->relocation_order = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)relocation_capacity + 1);
        costs = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugCost, (uint64_t)stream_capacity + relocation_capacity + 1);
    }
    plan->stream_results = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkResult, (uint64_t)stream_capacity + 1) : 0;
    plan->relocation_results = planned ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLinkResult, (uint64_t)relocation_capacity + 1) : 0;
    const bool ordered = !for_lanes || (plan->stream_order != 0 && plan->relocation_order != 0 && costs != 0);
    const bool allocated = plan->parts != 0 && plan->streams != 0 && plan->relocations != 0 && plan->stream_results != 0 && plan->relocation_results != 0 && ordered &&
                           plan->string_sections != 0 && plan->strings != 0 && string_index != 0 && string_costs != 0;
    result.error = planned && !allocated ? FOREIGN_LINK_ERROR_MEMORY : result.error;
    // The items, in the objects' order: the parts, the sections of strings, the compressed contributions (one of no
    // bytes too, whose stream is checked all the same), and the relocation sections with relocations.
    for (uint32_t at = 0; result.error == FOREIGN_LINK_ERROR_NONE && at < foreign->object_count; at += 1)
    {
        const uint32_t id = order[at];
        const ForeignObject* input = &foreign->objects[id];
        const uint32_t sec_begin = foreign_debug_section_begin(input);
        const uint32_t sec_end = foreign_debug_section_end(input);
        const uint32_t first_section = sec_begin > 1 ? sec_begin : 1;
        for (uint32_t section = first_section; plan->bases[id] != 0 && result.error == FOREIGN_LINK_ERROR_NONE && section < sec_end; section += 1)
        {
            const uint32_t slot = section - sec_begin;
            if (plan->bases[id][slot] != UINT64_MAX)
            {
                const uint32_t kind = plan->section_parts[id][slot];
                plan->section_parts[id][slot] = UINT32_MAX;
                const Elf64_Shdr header = import_section_header(&input->elf, section);
                const bool compressed = (header.sh_flags & SHF_COMPRESSED) != 0;
                const bool stringed = plan->string_maps[id][slot] == BUSTER_FOREIGN_DEBUG_STRINGS_PENDING;
                uint64_t size = 0;
                uint64_t alignment = 0;
                String8 stream = { 0 };
                foreign_debug_extent(input, &header, &size, &alignment, &stream);
                uint8_t* inflated = compressed && size != 0 ? arena_push(arena, size, 8) : 0;
                result.error = compressed && size != 0 && inflated == 0 ? FOREIGN_LINK_ERROR_MEMORY : result.error;
                const uint8_t* bytes = compressed ? inflated : (const uint8_t*)import_section_bytes(&input->elf, &header).pointer;
                if (stringed && lone[kind])
                {
                    const uint32_t part = plan->part_begin[kind + 1] - 1;
                    plan->bases[id][slot] = lone_base[kind];
                    plan->string_maps[id][slot] = BUSTER_FOREIGN_DEBUG_STRINGS_NONE;
                    plan->section_parts[id][slot] = part;
                    plan->parts[part] = (ExecutableDebugPart){ .offset = lone_base[kind], .size = size, .bytes = bytes, .owner = id };
                }
                else if (stringed)
                {
                    const uint32_t index = plan->string_begin[kind] + string_filled[kind];
                    plan->string_maps[id][slot] = index;
                    plan->string_sections[index] = (ForeignDebugStringSection){ .object = id, .section = section, .bytes = bytes, .size = size, .index = string_index };
                    string_costs[index] = (string_filled[kind] != 0 ? string_costs[index - 1] : 0) + size;
                    string_index += (size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1;
                    string_filled[kind] += 1;
                }
                else if (size != 0)
                {
                    plan->section_parts[id][slot] = plan->part_begin[kind] + part_counts[kind];
                    plan->parts[plan->part_begin[kind] + part_counts[kind]] = (ExecutableDebugPart){
                        .offset = plan->bases[id][slot],
                        .size = size,
                        .bytes = bytes,
                        .meanings = plan->meanings[id],
                        .meaning_count = plan->meanings[id] != 0 ? input->symbols.count : 0,
                        .owner = id,
                    };
                    part_counts[kind] += 1;
                }
                if (compressed)
                {
                    const uint32_t item = plan->stream_count;
                    plan->streams[item] = (ForeignDebugStream){ .object = id, .section = section, .bytes = inflated, .size = size };
                    if (for_lanes)
                    {
                        costs[item] = (ForeignDebugCost){ .cost = size, .item = item };
                    }
                    plan->stream_results[item] = (ForeignLinkResult){ 0 };
                    plan->stream_count += 1;
                }
            }
        }
        const uint32_t* reloc_list = input->debug_relocations_known ? input->debug_relocations : input->relocations;
        const uint32_t reloc_total = input->debug_relocations_known ? input->debug_relocation_count : input->relocation_count;
        for (uint32_t r = 0; plan->bases[id] != 0 && result.error == FOREIGN_LINK_ERROR_NONE && r < reloc_total; r += 1)
        {
            const Elf64_Shdr header = import_section_header(&input->elf, reloc_list[r]);
            if (header.sh_size >= sizeof(Elf64_Rela) && header.sh_info >= sec_begin && header.sh_info < sec_end &&
                plan->bases[id][header.sh_info - sec_begin] != UINT64_MAX)
            {
                const Elf64_Shdr target = import_section_header(&input->elf, header.sh_info);
                uint64_t size = 0;
                uint64_t alignment = 0;
                String8 stream = { 0 };
                foreign_debug_extent(input, &target, &size, &alignment, &stream);
                const uint32_t part = plan->section_parts[id][header.sh_info - sec_begin];
                const uint64_t entries = header.sh_size / sizeof(Elf64_Rela);
                const uint32_t slices = foreign_debug_reloc_slices(entries, for_lanes, input->symbols.count != 0);
                const uint32_t item_base = plan->relocation_count;
                if (part != UINT32_MAX)
                {
                    plan->parts[part].relocations = (const uint8_t*)import_section_bytes(&input->elf, &header).pointer;
                    plan->parts[part].relocation_count = entries;
                }
                for (uint32_t s = 0; s < slices; s += 1)
                {
                    const uint64_t raw_first = (entries * s) / slices;
                    const uint64_t first = s == 0 ? 0 : (raw_first & ~UINT64_C(7));
                    const uint64_t raw_last = (entries * (s + 1)) / slices;
                    const uint64_t last = s + 1 == slices ? entries : (raw_last & ~UINT64_C(7));
                    const uint32_t item = plan->relocation_count;
                    plan->relocations[item] = (ForeignDebugRelocations){
                        .object = id,
                        .section = reloc_list[r],
                        .part = part,
                        .size = size,
                        .first = first,
                        .last = last,
                        .group_head = item_base,
                        .group_count = slices,
                    };
                    if (for_lanes)
                    {
                        costs[stream_capacity + item] = (ForeignDebugCost){ .cost = last - first, .item = item };
                    }
                    plan->relocation_results[item] = (ForeignLinkResult){ 0 };
                    plan->relocation_count += 1;
                }
            }
        }
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        foreign_debug_redirect_groups(plan, foreign);
    }
    if (!for_lanes && result.error == FOREIGN_LINK_ERROR_NONE)
    {
        for (uint32_t at = 0; at < foreign->object_count; at += 1)
        {
            const uint32_t id = order[at];
            if (plan->meanings[id] != 0)
            {
                foreign_debug_resolve(&foreign->objects[id], &output->objects[id], plan->bases[id], merge ? plan->string_maps[id] : 0, plan->meanings[id]);
            }
        }
    }
    // Each kind's pool: its sections, and its block's place after the kind's other contributions, which are within
    // DWARF32's reach, as the block must end.
    for (uint32_t kind = 0; result.error == FOREIGN_LINK_ERROR_NONE && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        if (string_counts[kind] != 0)
        {
            plan->pools[kind] = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugStringPool, 1);
            result.error = plan->pools[kind] != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        }
        if (plan->pools[kind] != 0)
        {
            *plan->pools[kind] = (ForeignDebugStringPool){
                .sections = plan->string_sections + plan->string_begin[kind],
                .count = string_counts[kind],
                .costs = string_costs + plan->string_begin[kind],
                .base = plan->sizes[kind],
                .limit = 0xffffffefu - plan->sizes[kind],
                .arena = arena,
                .allow_compact = true,
            };
        }
    }
    if (for_lanes && result.error == FOREIGN_LINK_ERROR_NONE)
    {
        foreign_debug_order(plan->stream_order, costs, plan->stream_count);
        foreign_debug_order(plan->relocation_order, costs + stream_capacity, plan->relocation_count);
    }
    return result;
}

// Stream `item`'s bytes, decompressed into its part's, by the compression its header names (zlib's inflate or
// zstd's decoder, linker/zstd.c).
static void foreign_debug_inflate(ForeignDebugPlan* plan, const Foreign* foreign, uint32_t item)
{
    const ForeignDebugStream* stream = &plan->streams[item];
    const ForeignObject* input = &foreign->objects[stream->object];
    const Elf64_Shdr header = import_section_header(&input->elf, stream->section);
    uint64_t size = 0;
    uint64_t alignment = 0;
    String8 compressed = { 0 };
    foreign_debug_extent(input, &header, &size, &alignment, &compressed);
    const String8 contents = import_section_bytes(&input->elf, &header);
    Elf64_Chdr compression = { 0 };
    if ((header.sh_flags & SHF_COMPRESSED) != 0 && contents.length >= sizeof(compression))
    {
        memcpy(&compression, contents.pointer, sizeof(compression));
    }
    // A compressed section of no bytes decompresses into nothing: its stream must still be one of no bytes.
    uint8_t nothing = 0;
    uint8_t* place = stream->size != 0 ? stream->bytes : &nothing;
    const bool inflated = compression.ch_type == ELFCOMPRESS_ZSTD ? zstd_decompress((const uint8_t*)compressed.pointer, compressed.length, place, stream->size) == ZSTD_ERROR_NONE :
                                                                  inflate_zlib((const uint8_t*)compressed.pointer, compressed.length, place, stream->size) == INFLATE_ERROR_NONE;
    if (!inflated)
    {
        ForeignLinkResult* result = &plan->stream_results[item];
        result->error = FOREIGN_LINK_ERROR_COMPRESSION;
        result->object = stream->object;
        result->import = import_fail(IMPORT_ERROR_FORMAT, header.sh_offset);
        result->import.section = stream->section;
        result->import.type = header.sh_type;
    }
}

// Relocation section `item`'s check: by the vector check, its leftover batches one at a time;
// then, for unsplit sections whose fields are out of order, check that none overlap. Split sections delay the
// cross-slice ordering and overlap check to foreign_debug_check_reduce.
static void foreign_debug_relocation_section(ForeignDebugPlan* plan, const Foreign* foreign, uint32_t item)
{
    ForeignDebugRelocations* relocations = &plan->relocations[item];
    const ForeignObject* input = &foreign->objects[relocations->object];
    const ForeignDebugSection section = {
        .input = input,
        .id = relocations->object,
        .relocation_section = relocations->section,
        .size = relocations->size,
        .bases = plan->bases[relocations->object],
        .meanings = plan->meanings[relocations->object],
        .strings = plan->string_maps[relocations->object],
        .string_sections = plan->string_sections,
    };
    ForeignDebugChecked checked = { .first_offset = UINT64_MAX };
    const ForeignLinkResult result = foreign_debug_check_vector_range(&section, relocations->first, relocations->last, &checked);
    relocations->checked_first_offset = checked.first_offset;
    relocations->checked_end = checked.end;
    relocations->skips = checked.skips;
    if (relocations->group_count <= 1)
    {
        // Fields one after another can't overlap; others are sorted and checked.
        plan->relocation_results[item] = result.error == FOREIGN_LINK_ERROR_NONE && checked.end == UINT64_MAX ? foreign_debug_disjoint(&section) : result;
        relocations->sorted = checked.end == UINT64_MAX || checked.skips;
    }
    else
    {
        plan->relocation_results[item] = result;
        relocations->sorted = false;
    }
}

// The first of a pass's failures, in its items' order.
static ForeignLinkResult foreign_debug_first_failure(const ForeignLinkResult* results, uint32_t count)
{
    ForeignLinkResult result = { 0 };
    for (uint32_t i = 0; result.error == FOREIGN_LINK_ERROR_NONE && i < count; i += 1)
    {
        result = results[i];
    }
    return result;
}

// The first failure across checked debug relocation sections and slices, in item order; for sections split into
// slices that all succeeded, reduces per-slice field ordering across slices, runs foreign_debug_disjoint if out of
// order, and sets sorted on the canonical group head item.
static ForeignLinkResult foreign_debug_check_reduce(ForeignDebugPlan* plan, const Foreign* foreign)
{
    ForeignLinkResult result = { 0 };
    for (uint32_t item = 0; result.error == FOREIGN_LINK_ERROR_NONE && item < plan->relocation_count; item += 1)
    {
        ForeignDebugRelocations* head = &plan->relocations[item];
        if (head->group_count <= 1)
        {
            result = plan->relocation_results[item];
        }
        else
        {
            const uint32_t group_count = head->group_count;
            uint64_t end = 0;
            bool skips = false;
            for (uint32_t s = 0; result.error == FOREIGN_LINK_ERROR_NONE && s < group_count; s += 1)
            {
                result = plan->relocation_results[item + s];
                if (result.error == FOREIGN_LINK_ERROR_NONE)
                {
                    const ForeignDebugRelocations* slice = &plan->relocations[item + s];
                    skips = skips || slice->skips;
                    if (slice->checked_end == UINT64_MAX)
                    {
                        end = UINT64_MAX;
                    }
                    else if (slice->checked_first_offset != UINT64_MAX)
                    {
                        end = end != UINT64_MAX && slice->checked_first_offset >= end ? slice->checked_end : UINT64_MAX;
                    }
                }
            }
            if (result.error == FOREIGN_LINK_ERROR_NONE)
            {
                if (end == UINT64_MAX)
                {
                    const ForeignObject* input = &foreign->objects[head->object];
                    const ForeignDebugSection section = {
                        .input = input,
                        .id = head->object,
                        .relocation_section = head->section,
                        .size = head->size,
                        .bases = plan->bases[head->object],
                        .meanings = plan->meanings[head->object],
                        .strings = plan->string_maps[head->object],
                        .string_sections = plan->string_sections,
                    };
                    result = foreign_debug_disjoint(&section);
                }
                head->sorted = end == UINT64_MAX || skips;
            }
            item += group_count - 1;
        }
    }
    return result;
}

// A checked relocation section's entries as the writer takes them, for one whose own it doesn't (fields out of order,
// or an R_X86_64_NONE among them): a copy from `arena` without the R_X86_64_NONEs, sorted by offset, which its part
// then has. Returns false if the arena can't hold it.
static bool foreign_debug_sorted(ForeignDebugPlan* plan, const Foreign* foreign, uint32_t item, Arena* arena)
{
    const ForeignDebugRelocations* relocations = &plan->relocations[item];
    const ForeignObject* input = &foreign->objects[relocations->object];
    const Elf64_Shdr header = import_section_header(&input->elf, relocations->section);
    const String8 entries = import_section_bytes(&input->elf, &header);
    const uint64_t total = entries.length / sizeof(Elf64_Rela);
    uint8_t* sorted = arena_push_array(arena, total + 1, sizeof(Elf64_Rela), _Alignof(Elf64_Rela));
    Scratch scratch = scratch_begin(arena);
    ForeignDebugField* fields = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ForeignDebugField, total + 1);
    const bool result = sorted != 0 && fields != 0;
    const uint64_t count = result ? foreign_debug_fields(input, relocations->section, fields) : 0;
    for (uint64_t f = 0; f < count; f += 1)
    {
        memcpy(sorted + f * sizeof(Elf64_Rela), entries.pointer + fields[f].index * sizeof(Elf64_Rela), sizeof(Elf64_Rela));
    }
    scratch_end(scratch);
    if (result && relocations->part != UINT32_MAX)
    {
        plan->parts[relocations->part].relocations = sorted;
        plan->parts[relocations->part].relocation_count = count;
    }
    return result;
}

// The strings' passes, by every lane of the calling thread's group: each kind's sections of strings merged
// (foreign_debug_strings_merge), a kind after another.
static void foreign_debug_strings_lanes(ForeignDebugPlan* plan)
{
    for (uint32_t kind = 0; kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        if (plan->pools[kind] != 0)
        {
            foreign_debug_strings_merge(plan->pools[kind]);
        }
    }
}

// The strings' passes' first failure, by kind.
static ForeignLinkResult foreign_debug_strings_result(const ForeignDebugPlan* plan)
{
    ForeignLinkResult result = { 0 };
    for (uint32_t kind = 0; result.error == FOREIGN_LINK_ERROR_NONE && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        result = plan->pools[kind] != 0 ? plan->pools[kind]->result : result;
    }
    return result;
}

// The build's output: the sections and their parts, with a sorted copy of the relocations of each part whose own the
// writer doesn't take, from `arena`, each kind's merged strings as its last part, and the maps of the sections they
// came from. Returns FOREIGN_LINK_ERROR_MEMORY if the arena can't hold the copies.
static ForeignLinkError foreign_debug_finish(ForeignDebugPlan* plan, const Foreign* foreign, ForeignLink* output, Arena* arena)
{
    ForeignLinkError result = FOREIGN_LINK_ERROR_NONE;
    for (uint32_t item = 0; result == FOREIGN_LINK_ERROR_NONE && item < plan->relocation_count; item += 1)
    {
        result = plan->relocations[item].sorted && !foreign_debug_sorted(plan, foreign, item, arena) ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_NONE;
    }
    for (uint32_t kind = 0; result == FOREIGN_LINK_ERROR_NONE && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        const ForeignDebugStringPool* pool = plan->pools[kind];
        if (pool != 0)
        {
            plan->parts[plan->part_begin[kind + 1] - 1] = (ExecutableDebugPart){ .offset = pool->base, .size = pool->merged_bytes, .bytes = pool->merged };
            plan->sizes[kind] = pool->base + pool->merged_bytes;
        }
    }
    const uint32_t string_count = plan->string_begin[BUSTER_EXECUTABLE_DEBUG_KINDS];
    for (uint32_t s = 0; result == FOREIGN_LINK_ERROR_NONE && s < string_count; s += 1)
    {
        const ForeignDebugStringSection* section = &plan->string_sections[s];
        plan->strings[s] = (ExecutableDebugStrings){ .index = section->index, .strings = section->strings, .compact_strings = section->compact_strings, .size = section->size };
    }
    if (result == FOREIGN_LINK_ERROR_NONE)
    {
        output->debug.strings = plan->strings;
        output->debug.string_count = string_count;
        memcpy(output->debug.sizes, plan->sizes, sizeof(plan->sizes));
        memcpy(output->debug.alignments, plan->alignments, sizeof(plan->alignments));
        memcpy(output->debug.part_begin, plan->part_begin, sizeof(plan->part_begin));
        output->debug.parts = plan->parts;
    }
    return result;
}

// The selected objects' debug sections into output->debug (see the file's comment), in the order of `order` (input
// order), from `arena`, on the calling thread. Returns the first failure.
static ForeignLinkResult foreign_debug_build(ForeignLink* output, const Foreign* foreign, const uint32_t* order, bool merge, Arena* arena)
{
    ForeignDebugPlan plan;
    output->debug = (ExecutableDebugSections){ 0 };
    ForeignLinkResult result = foreign_debug_plan(&plan, output, foreign, order, false, merge, arena);
    for (uint32_t item = 0; result.error == FOREIGN_LINK_ERROR_NONE && item < plan.stream_count; item += 1)
    {
        foreign_debug_inflate(&plan, foreign, item);
        result = plan.stream_results[item];
    }
    for (uint32_t item = 0; result.error == FOREIGN_LINK_ERROR_NONE && item < plan.relocation_count; item += 1)
    {
        foreign_debug_relocation_section(&plan, foreign, item);
        result = plan.relocation_results[item];
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        // The calling thread is a group of one lane.
        foreign_debug_strings_lanes(&plan);
        result = foreign_debug_strings_result(&plan);
    }
    if (result.error == FOREIGN_LINK_ERROR_NONE)
    {
        result.error = foreign_debug_finish(&plan, foreign, output, arena);
    }
    return result;
}

// A lane's part of the streams pass: the compressed contributions it takes, costliest first.
static void foreign_debug_inflate_lanes(ForeignDebugPlan* plan, const Foreign* foreign)
{
    for (uint64_t taken = lane_take(plan->stream_count); taken < plan->stream_count; taken = lane_take(plan->stream_count))
    {
        foreign_debug_inflate(plan, foreign, plan->stream_order[taken]);
    }
}

// Each lane resolves symbol meanings for objects that carry debug relocations before check_lanes runs.
static void foreign_debug_resolve_lanes(ForeignDebugPlan* plan, const ForeignLink* output, const Foreign* foreign, bool merge)
{
    const uint32_t object_count = foreign->object_count;
    for (uint64_t id = lane_take(object_count); id < object_count; id = lane_take(object_count))
    {
        if (plan->meanings[id] != 0)
        {
            foreign_debug_resolve(&foreign->objects[id], &output->objects[id], plan->bases[id], merge ? plan->string_maps[id] : 0, plan->meanings[id]);
        }
    }
}

// A lane's part of the relocations pass.
static void foreign_debug_check_lanes(ForeignDebugPlan* plan, const Foreign* foreign)
{
    for (uint64_t taken = lane_take(plan->relocation_count); taken < plan->relocation_count; taken = lane_take(plan->relocation_count))
    {
        foreign_debug_relocation_section(plan, foreign, plan->relocation_order[taken]);
    }
}
