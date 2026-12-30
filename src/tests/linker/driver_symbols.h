// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of driver_symbols.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/driver.h>
#include <elf.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestTally ForeignTestTally;

typedef struct ForeignDriverSymbolsImage ForeignDriverSymbolsImage;
struct ForeignDriverSymbolsImage
{
    String8 bytes;
    Elf64_Ehdr elf;
    Elf64_Shdr section_names;
    bool valid;
};

uint32_t foreign_driver_symbols_section(const ForeignDriverSymbolsImage* image, const char* name, Elf64_Shdr* output);

typedef struct ForeignDriverSymbolsTable ForeignDriverSymbolsTable;
struct ForeignDriverSymbolsTable
{
    ForeignDriverSymbolsImage image;
    Elf64_Shdr table;
    Elf64_Shdr strings;
    uint32_t count;
    bool valid;
};

ForeignDriverSymbolsTable foreign_driver_symbols_table(String8 bytes);

uint32_t foreign_driver_symbols_find(const ForeignDriverSymbolsTable* table, const char* name, Elf64_Sym* output);

void foreign_driver_symbols_test(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter);
