// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

const char *evaluated = "\x123";
__attribute__((deprecated("\e"))) int obsolete;
_Static_assert(1, "\q");
const char *concatenated = "\x" "\777";
int character = '\x123';
