// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of driver_versions.c.
#pragma once

#include <buster/string.h>
#include <buster/arena.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestTally ForeignTestTally;

void foreign_driver_test_versions(ForeignTestTally* tally, const char* directory, String8 interpreter, Arena* arena);
