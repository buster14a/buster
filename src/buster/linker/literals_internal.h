// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `literals` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/debug.h>
#include <buster/linker/literals.h>

uint64_t foreign_constants_count(const uint8_t* bytes, uint64_t size, uint32_t size_log2);

bool foreign_constants_ends(const uint8_t* bytes, uint64_t at, uint64_t end, uint32_t size_log2);

// Which of the passes over the sections foreign_constants_section does.
typedef enum ForeignConstantsPass
{
    FOREIGN_CONSTANTS_FIND,
    FOREIGN_CONSTANTS_COUNT,
    FOREIGN_CONSTANTS_COPY,
    FOREIGN_CONSTANTS_PLACES,
} ForeignConstantsPass;

bool foreign_constants_section(ForeignDebugStringPool* pool, uint32_t index, uint32_t size_log2, bool strings, ForeignConstantsPass pass, Arena* arena);
