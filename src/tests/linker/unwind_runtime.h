// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of unwind_runtime.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <tests/linker/resolve.h>

extern const char* const foreign_unwind_runtime_sources[2];

bool foreign_unwind_runtime_test(const char* directory, Arena* arena, bool cross_check, bool merged, ForeignTestSystem* system);
