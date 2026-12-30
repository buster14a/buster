// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What an entry of the fuzzer defines (docs/commands/ci.md): fuzz.c, or the file that BUSTER_FUZZ_ENTRY names in its place.
#pragma once

#include <stddef.h>
#include <stdint.h>

int buster_fuzz_test_input(const uint8_t* data, size_t size);
