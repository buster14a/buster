// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `import` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>

// How many records importing the object can add to each table: what a link the caller makes for it needs room for.
ImportResult import_object_capacity(String8 bytes, LinkCapacity* capacity, Arena* arena);
// Imports a relocatable object into `link` as input `unit`, its defined symbols of `source`; object->section_atoms and
// symbols are pushed from `arena`. One reader, eight records at a time, which reads every form and reports what is
// wrong and where: the first thing wrong in the order of the sections, then of the symbols, then of each relocation
// section's entries by offset. On failure, what was added before it stays in the link, and the tables may hold more
// past their counts.
ImportResult import_object(Link* link, String8 bytes, uint32_t unit, uint8_t source, Arena* arena, ImportObject* object);

extern const uint8_t import_section_pattern_bytes[IMPORT_PATTERNS];

// import_section_pattern_bytes as masks, which test-import checks. The vector passes read these and the patterns where
// they compare, and build no copy of them for each object (docs/object-writer-and-linker.md).
extern const uint8_t import_section_pattern_masks[IMPORT_PATTERNS][BUSTER_IMPORT_PATTERN_BYTES] __attribute__((aligned(64)));

ImportResult import_archive_index_sorted(ImportArchiveIndex* index, const ImportArchiveSpecials* specials, Arena* arena);

bool import_library_index(ImportLibrary* library, Arena* arena);
