// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Prunes unwind records.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <elf.h>

typedef enum ForeignUnwindError
{
    FOREIGN_UNWIND_ERROR_NONE,
    FOREIGN_UNWIND_ERROR_INPUT,
    FOREIGN_UNWIND_ERROR_MEMORY,
    FOREIGN_UNWIND_ERROR_MALFORMED,
    FOREIGN_UNWIND_ERROR_UNSUPPORTED,
} ForeignUnwindError;

typedef enum ForeignUnwindKind
{
    FOREIGN_UNWIND_CIE,
    FOREIGN_UNWIND_FDE,
    FOREIGN_UNWIND_TERMINATOR,
} ForeignUnwindKind;

typedef struct ForeignUnwindInput ForeignUnwindInput;
struct ForeignUnwindInput
{
    String8 bytes;
    const Elf64_Rela* relocations;
    uint32_t relocation_count;
    const ImportSymbols* symbols;
    const AtomId* sections;
    uint32_t section_count;
};

typedef struct ForeignUnwindRecord ForeignUnwindRecord;
struct ForeignUnwindRecord
{
    uint64_t old_offset;
    uint64_t new_offset;
    uint64_t length;
    uint64_t cie_offset;
    uint32_t kind;
    uint32_t section;
    AtomId atom;
};

typedef struct ForeignUnwind ForeignUnwind;
struct ForeignUnwind
{
    String8 bytes;
    Elf64_Rela* relocations;
    uint32_t relocation_count;
    ForeignUnwindRecord* records;
    uint32_t record_count;
    uint64_t old_length;
    uint32_t fde_count;
    bool borrowed;
};

typedef struct ForeignUnwindResult ForeignUnwindResult;
struct ForeignUnwindResult
{
    ForeignUnwindError error;
    uint64_t offset;
    // Original relocation index plus one, or zero for a record-level failure.
    uint32_t relocation;
};

bool foreign_unwind_orphans(String8 relocations);

uint32_t foreign_unwind_record_at(const ForeignUnwind* output, uint64_t offset);

bool foreign_unwind_offset(const ForeignUnwind* output, uint64_t old_offset, uint64_t* new_offset);

ForeignUnwindResult foreign_unwind_prune_mode(const ForeignUnwindInput* input, bool borrow_unchanged, Arena* arena, ForeignUnwind* output);

ForeignUnwindResult foreign_unwind_prune(const ForeignUnwindInput* input, Arena* arena, ForeignUnwind* output);
