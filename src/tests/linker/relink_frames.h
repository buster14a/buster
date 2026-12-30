// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of relink_frames.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestSystem ForeignTestSystem;

// `hop` is a function that calls `next`: its CIE is 24 bytes and its FDE 24 and `nops` more, so that 4 of them end the
// section 4 bytes past a multiple of 8. `grouped` is a function of a COMDAT group, with its records, and `member` a section
// of one that has the same name in every group, as .debug_types has. `terminator` ends the section's records, and `label`
// is an empty section with a symbol, as crtbeginT.o's is.
extern const char foreign_relink_frames_macros[1361];

// What a reader finds in an object's .eh_frame sections, each read to its first terminator or its end.
typedef struct ForeignRelinkFramesShape ForeignRelinkFramesShape;
struct ForeignRelinkFramesShape
{
    uint32_t sections;
    uint32_t fdes;
    uint32_t terminators;
    // Whether every record read is whole, and every FDE points back to a CIE and has a PC32 at its function's field.
    bool valid;
};

uint32_t foreign_relink_frames_labels(String8 file, uint16_t type);

bool foreign_relink_frames_locals_first(String8 file);

ForeignRelinkFramesShape foreign_relink_frames_shape(String8 file);

bool foreign_relink_frames_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system);
