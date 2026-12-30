// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of debug.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestSystem ForeignTestSystem;

bool foreign_debug_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system);
