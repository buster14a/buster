// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of dynamic.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <elf.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;
typedef struct ForeignTestLine ForeignTestLine;
typedef struct ForeignTestSystem ForeignTestSystem;
typedef struct ForeignTestTally ForeignTestTally;

uint32_t foreign_dynamic_test_symbol(const DynamicTestImage* image, const char* wanted, Elf64_Sym* value);

bool foreign_dynamic_test_relocation(const DynamicTestImage* image, const char* name, uint32_t type);

bool foreign_dynamic_test_run(const char* directory, char* executable, uint32_t fixture, Arena* arena);

void foreign_dynamic_test_oracles(ForeignTestTally* tally, const char* directory, const ForeignTestLine* line, uint32_t fixture, Arena* arena);

bool foreign_dynamic_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system);
