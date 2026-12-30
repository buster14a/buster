// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of section_flags.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>

bool foreign_section_flags_test(const char* directory, Arena* arena, bool cross_check);
