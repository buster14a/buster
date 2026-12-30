// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// The state of `lane`. It stands apart until Mod 4 (docs/modules.md): of build/compiler's units only the driver's has it (base_unity.c).

#include "lane_internal.h"

_Thread_local ThreadContext thread_context = {
    .lane = {
        .index = 0,
        .count = 1,
        .group = 0,
    },
};

#if BUSTER_SANITIZER_RESOURCES
LaneTestResources lane_test_resources;
#endif

LaneProcess lane_process = { .fail_at = UINT32_MAX };
