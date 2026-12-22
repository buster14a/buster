// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The shared library's thread-local objects for thread_local.c: the loader decides where they are.
#include "thread_local.h"

_Thread_local char lib_first[24] = "not at the segment's start";
#define DEFINE(T, name, value) _Thread_local T name = value;
SCALARS(lib, DEFINE)
_Thread_local struct Large lib_large = { 9, { 8, 7, 6, 5, 4, 3 }, 2.75, "library" };
