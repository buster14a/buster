// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of link_order.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/link.h>

bool link_test_permute_names(Link* link, uint64_t seed, Arena* arena);
