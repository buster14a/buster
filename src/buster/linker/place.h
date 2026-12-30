// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Where INSERT and an order file put sections.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/script.h>
#include <buster/linker/write.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>

// What an option asks to be placed: the INSERT scripts, in the order given, and the ordering file's names.
#define BUSTER_FOREIGN_PLACE_SCRIPTS 8

typedef struct ForeignPlaceRequest ForeignPlaceRequest;
struct ForeignPlaceRequest
{
    const LinkerScript* scripts[BUSTER_FOREIGN_PLACE_SCRIPTS];
    const char* paths[BUSTER_FOREIGN_PLACE_SCRIPTS];
    uint32_t script_count;
    // --symbol-ordering-file's names, in its order, and whether to warn of one the link can't order.
    String8* order;
    uint32_t order_count;
    bool ordered;
    bool quiet_order;
};

bool foreign_place_script_valid(const LinkerScript* script, const char* path);

bool foreign_place_keeps(const LinkerScript* script);

__attribute__((noinline)) bool foreign_place(const ForeignPlaceRequest* request, const Foreign* foreign, ForeignLink* converted, Arena* arena, ExecutablePlacement* placement);
