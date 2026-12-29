// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// The state of `arena`. It stands apart until Mod 4 (docs/modules.md): of build/compiler's units only the driver's has it (base_unity.c).

#include "arena_internal.h"

_Thread_local uint64_t arena_small_floor;

_Thread_local ArenaPool* arena_pool;

BUSTER_START_DATA bool arena_pages_busy;

BUSTER_START_DATA bool arena_pages_medium;

BUSTER_START_DATA uint32_t arena_medium_splits;

BUSTER_START_DATA bool arena_executable_huge_pages;

BUSTER_START_DATA bool arena_stack_base_pages;

BUSTER_START_DATA bool arena_pages_unadvised;

BUSTER_START_DATA ArenaWarm arena_warm;

_Thread_local bool arena_compact;
_Thread_local bool arena_commit_refused;
_Thread_local ArenaFailure arena_failure;

BUSTER_START_DATA ArenaLimits arena_limits;

ArenaSlots arena_slots;

BUSTER_START_DATA ArenaRegions arena_regions;

#if BUSTER_SANITIZER_RESOURCES
ArenaTestResources arena_test_resources;
#endif
