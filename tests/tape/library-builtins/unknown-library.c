// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// clang has no __builtin_ spelling of isalpha, toupper or strtol, though each is a library builtin (#4721):
// "use of unknown builtin", an error.
int run(int c)
{
    return __builtin_isalpha(c) + __builtin_toupper(c);
}
