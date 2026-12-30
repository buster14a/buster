// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `inflate` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/linker/inflate.h>

// The output a block must still have room for before its step table is built: below it the symbol fast loop is
// cheaper than the table (measured on the 9700X's compressed debug inputs, buster#5730).
#define BUSTER_INFLATE_STEP_FROM 3584

uint32_t inflate_adler32_vector(const uint8_t* bytes, uint64_t length);
