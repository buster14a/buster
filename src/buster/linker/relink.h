// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Relocatable output (-r).
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>

// -r --build-id's note (#5200), as the driver's LinkerOptions gives it: the style (0 the own hash, 1 sha1, 2 md5,
// 3 uuid, 4 the given bytes) and the given bytes.
typedef struct ForeignRelinkBuildId ForeignRelinkBuildId;
struct ForeignRelinkBuildId
{
    uint32_t style;
    const uint8_t* bytes;
    uint32_t length;
};

ForeignLinkResult foreign_relink_write(const ForeignLink* converted, const Foreign* foreign, String8 output, const ForeignRelinkBuildId* build_id,
                                                                      Arena* arena);
