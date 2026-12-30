// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of driver_dedup.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestSystem ForeignTestSystem;
typedef struct ForeignTestTally ForeignTestTally;

char* foreign_driver_dedup_compile(ForeignTestTally* tally, const char* directory, const char* name, const char* prelude, const char* text, const char* extension, const char* compiler, Arena* arena);

bool foreign_driver_dedup_test(const char* directory, Arena* arena, ForeignTestSystem* system);
