// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `link` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/linker/link.h>
#include <buster/linker/link_x86.h>

#define BUSTER_LINK_SOURCE_PROGRAM 1

#define BUSTER_LINK_SOURCE_RUNTIME_ARCHIVE 3

// A symbolic field of a marked instruction, for link_add_code_fixups.
typedef struct LinkReference LinkReference;
struct LinkReference
{
    // The instruction's index among the code generator's, and which of its fields this is (an X86FixupField).
    uint32_t instruction;
    uint8_t field;
    // BUSTER_LINK_FIXUP_*, without BUSTER_LINK_FIXUP_WIDE.
    uint8_t kind;
    SymbolId target;
    // What the field refers to is target + addend, as the source has it: for a PC-relative kind, before the distance to
    // the instruction's end is taken off.
    int64_t addend;
};

// At most how many bytes link_initialize pushes for `capacity`: what to reserve for the tables' arena.
uint64_t link_capacity_bytes(LinkCapacity capacity);

// Gives `atom`, an init or fini array atom after every atom that has one, a numeric priority. Returns false if the
// table is full, or the atom or the priority breaks those rules.
bool link_add_priority(Link* link, AtomId atom, uint64_t priority);
// Adds the fixups of `atom`, whose bytes are `instructions` encoded from the atom's start: one fixup per reference.
// fixup_ends are the ends of the instructions marked with BUSTER_X86_FORM_FIXUP in those bytes, of
// which there are `marked`. References are sorted by instruction, and an instruction's displacement comes before its
// immediate; every marked instruction has at least one, and every reference's instruction is marked. Returns false if
// they don't match, or if a field isn't one its kind can patch (link_instruction_field and LinkFixupKind.fields; and
// CALL_GOT only on call and jmp, LOAD_GOT only on mov r64 and GOTTPOFF only on mov and add r64, without a segment
// override, since linkers rewrite those instructions); the fixups added before the failure stay.
bool link_add_code_fixups(Link* link, AtomId atom, const X86Instruction* instructions, uint64_t instruction_count, const uint32_t* fixup_ends,
                                                         uint64_t marked, const LinkReference* references, uint64_t reference_count);
