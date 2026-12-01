// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

const char *broken = "\x123";
int function(void)
{
    const char *local = "\777";
    int character = '\x';
    _Static_assert(1, "\q");
    return character + local[0];
}
const char *after = "\x";
