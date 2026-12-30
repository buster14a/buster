// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `debug` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/linker/import.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/debug.h>
#include <elf.h>

bool foreign_debug_section(const ForeignObject* input, uint32_t section, uint32_t* kind);

#define BUSTER_FOREIGN_DEBUG_STRINGS_NONE UINT32_MAX

_Static_assert((uint64_t)BUSTER_EXECUTABLE_DEBUG_KINDS * BUSTER_FOREIGN_DEBUG_STRING_SECTIONS <= BUSTER_EXECUTABLE_DEBUG_STRING_OWN >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT,
               "a meaning's bits below BUSTER_EXECUTABLE_DEBUG_STRING_OWN hold any section of merged strings' index");
_Static_assert(sizeof(Elf64_Sym) == 24 && offsetof(Elf64_Sym, st_shndx) == 6, "Elf64_Sym layout for vectorized debug resolve");

void foreign_debug_resolve(const ForeignObject* input, const ImportObject* object, const uint64_t* bases, const uint32_t* strings, uint64_t* meanings);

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

ForeignLinkResult foreign_debug_check(const ForeignDebugSection* section, uint64_t first, uint64_t last, ForeignDebugChecked* checked);

ForeignLinkResult foreign_debug_check_vector(const ForeignDebugSection* section, ForeignDebugChecked* checked);

bool foreign_debug_strings_mergeable(const Elf64_Shdr* header, uint64_t alignment);
