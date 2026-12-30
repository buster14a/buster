// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of driver_words.c.
#pragma once

#include <buster/string.h>
#include <buster/arena.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestSystem ForeignTestSystem;
typedef struct ForeignTestTally ForeignTestTally;

void foreign_driver_test_words(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object, const ForeignTestSystem* system);
