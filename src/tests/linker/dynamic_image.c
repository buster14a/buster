// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A dynamic executable's or shared library's file read back for the tests (the linker's, test-foreign's and the
// driver's): its headers, its sections by name, its .dynamic tags, its DT_NEEDED names, its version needs and its
// relocations of a type. They were dynamic_test.c's, whose direct path's tests went with the direct path (#5001).

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <elf.h>

typedef struct DynamicTestImage DynamicTestImage;
struct DynamicTestImage
{
    String8 file;
    const Elf64_Ehdr* header;
    const Elf64_Phdr* program_headers;
    const Elf64_Shdr* section_headers;
    const char* names;
    bool valid;
};

static DynamicTestImage dynamic_test_image_of(String8 file, uint16_t type)
{
    DynamicTestImage result = {
        .file = file,
    };
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)file.pointer;
    result.valid = file.length >= sizeof(Elf64_Ehdr) && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_ident[EI_CLASS] == ELFCLASS64 &&
                   header->e_type == type && header->e_machine == EM_X86_64 && header->e_phoff + header->e_phnum * sizeof(Elf64_Phdr) <= file.length &&
                   header->e_shoff + header->e_shnum * sizeof(Elf64_Shdr) <= file.length && header->e_shstrndx < header->e_shnum;
    if (result.valid)
    {
        result.header = header;
        result.program_headers = (const Elf64_Phdr*)(file.pointer + header->e_phoff);
        result.section_headers = (const Elf64_Shdr*)(file.pointer + header->e_shoff);
        const Elf64_Shdr* names = &result.section_headers[header->e_shstrndx];
        result.valid = names->sh_offset + names->sh_size <= file.length;
        result.names = file.pointer + names->sh_offset;
    }
    return result;
}

static DynamicTestImage dynamic_test_image(String8 file)
{
    return dynamic_test_image_of(file, ET_DYN);
}

// A section by name with its bytes in the file (NOBITS sections have none), or null.
static const Elf64_Shdr* dynamic_test_section(const DynamicTestImage* image, const char* name)
{
    const Elf64_Shdr* result = 0;
    for (uint32_t i = 1; image->valid && i < image->header->e_shnum; i += 1)
    {
        const Elf64_Shdr* section = &image->section_headers[i];
        const bool inside = section->sh_type == SHT_NOBITS || section->sh_offset + section->sh_size <= image->file.length;
        result = inside && strcmp(image->names + section->sh_name, name) == 0 ? section : result;
    }
    return result;
}

static const uint8_t* dynamic_test_bytes(const DynamicTestImage* image, const Elf64_Shdr* section)
{
    return section != 0 ? (const uint8_t*)image->file.pointer + section->sh_offset : 0;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
static const Elf64_Phdr* dynamic_test_segment(const DynamicTestImage* image, uint32_t type)
{
    const Elf64_Phdr* result = 0;
    for (uint32_t i = 0; image->valid && i < image->header->e_phnum; i += 1)
    {
        result = result == 0 && image->program_headers[i].p_type == type ? &image->program_headers[i] : result;
    }
    return result;
}
#endif
// The value of a .dynamic tag, and whether it is there.
static bool dynamic_test_tag(const DynamicTestImage* image, int64_t tag, uint64_t* value)
{
    const Elf64_Shdr* section = dynamic_test_section(image, ".dynamic");
    const Elf64_Dyn* entries = (const Elf64_Dyn*)dynamic_test_bytes(image, section);
    const uint64_t count = section != 0 ? section->sh_size / sizeof(Elf64_Dyn) : 0;
    bool found = false;
    for (uint64_t i = 0; i < count && entries[i].d_tag != DT_NULL; i += 1)
    {
        *value = !found && entries[i].d_tag == tag ? entries[i].d_un.d_val : *value;
        found = found || entries[i].d_tag == tag;
    }
    return found;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// The names of .dynamic's DT_NEEDED entries, in order, up to `capacity` of them: how many there are.
static uint32_t dynamic_test_needed(const DynamicTestImage* image, const char** names, uint32_t capacity)
{
    const Elf64_Shdr* section = dynamic_test_section(image, ".dynamic");
    const Elf64_Shdr* dynstr = dynamic_test_section(image, ".dynstr");
    const Elf64_Dyn* entries = (const Elf64_Dyn*)dynamic_test_bytes(image, section);
    const char* strings = (const char*)dynamic_test_bytes(image, dynstr);
    const uint64_t count = section != 0 ? section->sh_size / sizeof(Elf64_Dyn) : 0;
    uint32_t result = 0;
    for (uint64_t i = 0; strings != 0 && i < count && entries[i].d_tag != DT_NULL; i += 1)
    {
        const bool needed = entries[i].d_tag == DT_NEEDED && entries[i].d_un.d_val < dynstr->sh_size;
        if (needed && result < capacity)
        {
            names[result] = strings + entries[i].d_un.d_val;
        }
        result += needed ? 1 : 0;
    }
    return result;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// .gnu.version_r as text, to compare two files': each entry's library and its needed versions' names, sorted (GNU ld
// and lld order them differently), as "library:version,version;", into `text` of `capacity` bytes. False if it doesn't
// fit or the section is malformed.
static bool dynamic_test_version_needs(const DynamicTestImage* image, char* text, uint64_t capacity)
{
    const Elf64_Shdr* section = dynamic_test_section(image, ".gnu.version_r");
    const Elf64_Shdr* dynstr = dynamic_test_section(image, ".dynstr");
    const uint8_t* bytes = dynamic_test_bytes(image, section);
    const char* strings = (const char*)dynamic_test_bytes(image, dynstr);
    const uint64_t size = section != 0 ? section->sh_size : 0;
    uint64_t length = 0;
    bool result = capacity != 0;
    text[0] = 0;
    uint64_t record = 0;
    bool more = bytes != 0 && strings != 0 && size >= sizeof(Elf64_Verneed);
    while (result && more)
    {
        Elf64_Verneed needed;
        memcpy(&needed, bytes + record, sizeof(needed));
        // More than libc.so.6 defines.
        const char* names[128];
        uint32_t count = 0;
        uint64_t at = record + needed.vn_aux;
        for (uint32_t a = 0; result && a < needed.vn_cnt; a += 1)
        {
            Elf64_Vernaux auxiliary;
            result = at + sizeof(auxiliary) <= size && count < BUSTER_ARRAY_LENGTH(names);
            if (result)
            {
                memcpy(&auxiliary, bytes + at, sizeof(auxiliary));
                result = auxiliary.vna_name < dynstr->sh_size;
                names[count] = result ? strings + auxiliary.vna_name : "";
                count += 1;
                at += auxiliary.vna_next;
            }
        }
        // An insertion sort of a library's few names.
        for (uint32_t i = 1; i < count; i += 1)
        {
            const char* name = names[i];
            uint32_t j = i;
            while (j > 0 && strcmp(names[j - 1], name) > 0)
            {
                names[j] = names[j - 1];
                j -= 1;
            }
            names[j] = name;
        }
        result = result && needed.vn_file < dynstr->sh_size;
        const int written = result ? snprintf(text + length, capacity - length, "%s:", strings + needed.vn_file) : -1;
        result = written >= 0 && length + (uint64_t)written < capacity;
        length += result ? (uint64_t)written : 0;
        for (uint32_t i = 0; result && i < count; i += 1)
        {
            const int name_written = snprintf(text + length, capacity - length, "%s%s", names[i], i + 1 < count ? "," : ";");
            result = name_written >= 0 && length + (uint64_t)name_written < capacity;
            length += result ? (uint64_t)name_written : 0;
        }
        more = needed.vn_next != 0 && record + needed.vn_next + sizeof(Elf64_Verneed) <= size;
        record += needed.vn_next;
    }
    return result;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
// How many of a file's .rela.dyn and .rela.plt relocations are of `type`.
static uint64_t dynamic_test_count_relocations(const DynamicTestImage* image, uint32_t type)
{
    static const char* const sections[] = {
        ".rela.dyn",
        ".rela.plt",
    };
    uint64_t result = 0;
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(sections); s += 1)
    {
        const Elf64_Shdr* section = dynamic_test_section(image, sections[s]);
        const Elf64_Rela* rela = (const Elf64_Rela*)dynamic_test_bytes(image, section);
        const uint64_t count = section != 0 ? section->sh_size / sizeof(Elf64_Rela) : 0;
        for (uint64_t i = 0; rela != 0 && i < count; i += 1)
        {
            result += ELF64_R_TYPE(rela[i].r_info) == type ? 1 : 0;
        }
    }
    return result;
}
#endif
