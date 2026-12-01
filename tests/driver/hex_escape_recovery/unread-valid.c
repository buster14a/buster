// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

const char *unknown = "\q";
const char *standard = "\x41" "\101";
int letter = '\x42';
__attribute__((deprecated("old"))) int old;
_Static_assert(1, "valid");
