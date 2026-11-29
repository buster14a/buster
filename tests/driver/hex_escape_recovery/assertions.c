// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

_Static_assert(1, "kept\xg");
_Static_assert(0, "before\x" "suffix");
_Static_assert(sizeof(int) == 1, "\xgmessage");
void inside(void)
{
    _Static_assert(1, "\x");
    _Static_assert(0, "block\xg");
}
int later = missing_after_assertions;
