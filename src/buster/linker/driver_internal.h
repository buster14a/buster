// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `driver` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/write.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/driver.h>

typedef struct ForeignDriverWrite ForeignDriverWrite;
struct ForeignDriverWrite
{
    Link* link;
    Arena* arena;
    ExecutableOptions options;
    ExecutableSymbols symbols;
    SymbolId* selected;
    uint32_t counts[BUSTER_LANE_MAX_COUNT];
    uint32_t offsets[BUSTER_LANE_MAX_COUNT];
    ExecutableResult result;
    bool strip_all;
    // -x/-X/--discard-none's mode (LinkerOptions.discard_locals): which locals the symbol selection keeps.
    uint32_t discard_locals;
    bool symbols_ready;
    bool succeeded;
};

// A .gnu.warning.SYMBOL section of a loaded object and its text, or a plain .gnu.warning (symbol length 0).
typedef struct ForeignDriverWarning ForeignDriverWarning;
struct ForeignDriverWarning
{
    const uint8_t* symbol;
    uint32_t symbol_length;
    String8 text;
    uint32_t object;
    // Whether the link has a symbol of a tied warning's name, which a reference may still print it for.
    bool found;
    bool printed;
};

bool foreign_driver_warnings(const Foreign* foreign, const ForeignLink* converted, Arena* arena, uint32_t* printed);

uint32_t foreign_driver_symbols_vector(const Link* link, Range64 range, SymbolId* ids, uint32_t discard_locals);

void foreign_driver_symbols(ForeignDriverWrite* write);

// The objects' bytes that pay for a lane past the first (foreign_driver_lanes), from the 9700X's sweep of
// benchmark-link's programs on 1 to 8 lanes (docs/foreign-driver.md, "The default lanes").
#define BUSTER_FOREIGN_DRIVER_LANE_BYTES (3ull << 20)

uint32_t foreign_driver_lanes(uint64_t bytes, uint32_t most);
