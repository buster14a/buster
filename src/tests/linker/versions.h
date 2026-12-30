// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of versions.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>

bool foreign_versions_test(const char* directory, Arena* arena);
