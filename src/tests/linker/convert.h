// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of convert.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>

typedef struct ForeignLinkTestSource ForeignLinkTestSource;
struct ForeignLinkTestSource
{
    const char* name;
    const char* text;
};

SymbolId foreign_link_test_symbol(const Foreign* foreign, const ForeignLink* converted, const char* text);

bool foreign_link_test_scripts(Arena* arena, uint64_t seed);

bool foreign_link_test(const char* directory, Arena* arena, bool cross_check);
