// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The shared internal base header: freestanding C basics and branch-prediction hints used across Buster.
#pragma once

// Here for all of the base's modules, and in none of their files: it has no include guard, and where glibc has none around its declarations either (2.44 on
// Arch Linux, as the 9700X has it), a second #include inside the pragma of a program's file (src/buster/unity/) would declare them again, which clang refuses.
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BUSTER_EXPECT(condition, truth) __builtin_expect((condition), (truth))
#define BUSTER_LIKELY(condition) BUSTER_EXPECT((condition), true)
#define BUSTER_UNLIKELY(condition) BUSTER_EXPECT((condition), false)

// Marks a declaration that some build configurations may not use.
#define BUSTER_MAYBE_UNUSED __attribute__((unused))
// Evaluates `value` and discards its result, for an otherwise unused value.
#define BUSTER_UNUSED(value) ((void)(value))
// How many elements an array has. Not for a pointer.
#define BUSTER_ARRAY_LENGTH(x) (sizeof(x) / sizeof((x)[0]))
