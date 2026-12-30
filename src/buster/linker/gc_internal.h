// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `gc` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/gc.h>

ForeignGcError foreign_gc_mark(const Link* link, const ForeignGcRoots* roots, Arena* arena, ForeignGc* output);

void foreign_gc_set(uint64_t* bits, uint32_t id);

void foreign_gc_root_classes(const Link* link, uint64_t* live);

uint32_t foreign_gc_queue(const uint64_t* live, uint32_t count, AtomId* queue);

uint32_t foreign_gc_map(const uint64_t* live, uint32_t count, uint32_t* map);

bool foreign_gc_link_dead_frame(const ForeignGcFrame* frame, const ForeignGc* marked);
