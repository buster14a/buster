// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `daemon` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/linker/link.h>
#include <buster/linker/write.h>
#include <buster/linker/literals.h>
#include <buster/linker/daemon.h>

// An atom's fixups, by their offsets, as the link has them or an edited object: `count` of them, from `begin`.
typedef struct DaemonFixups DaemonFixups;
struct DaemonFixups
{
    const uint32_t* offsets;
    const SymbolId* targets;
    const int32_t* addends;
    const uint8_t* kinds;
    const int64_t* wide_addends;
    uint32_t begin;
    uint32_t count;
};

bool daemon_references_no_frame(const Link* link, const DaemonFixups* fixups);

bool daemon_frame_keeps_cies(const uint8_t* old_bytes, const uint8_t* new_bytes, uint64_t size, const DaemonFixups* old, const DaemonFixups* new);

// Records of an .eh_frame atom that the output has one after another: `size` bytes of the atom from `from`.
typedef struct DaemonFrameRun DaemonFrameRun;
struct DaemonFrameRun
{
    uint32_t from;
    uint32_t size;
};

uint32_t daemon_frame_runs(const ExecutableCaptureCie* cies, uint32_t cie_count, uint32_t address, uint8_t* bytes, uint64_t size, DaemonFrameRun* runs);

// The most strings that a patch changes: each costs two scans of its pool's.
#define BUSTER_LD_MAX_PATCH_STRINGS 64u

// A string that an edit changes: merged section `section`'s, `length` bytes and a NUL, at `place` of the pool, where `bytes`
// go, whose first other letter is `changed`.
typedef struct DaemonString DaemonString;
struct DaemonString
{
    uint32_t section;
    uint32_t place;
    uint32_t length;
    uint32_t changed;
    const uint8_t* bytes;
};

bool daemon_changed_strings(const ForeignLiterals* literals, uint32_t s, const uint8_t* old_bytes, const uint8_t* new_bytes, DaemonString* strings, uint32_t* count);

bool daemon_strings_stay(const ForeignLiterals* literals, const DaemonString* strings, uint32_t count);

uint64_t daemon_drop_tables(ForeignLiterals* literals);
