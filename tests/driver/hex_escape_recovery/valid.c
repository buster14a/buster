// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int literal_name __attribute__((section("literal\\x")));
int unicode_name __attribute__((section("unicode\u00e9")));
const char numeric[] = "\x41";
_Static_assert(sizeof(int) == 4, "literal\\x");
int result(void)
{
    return literal_name + unicode_name + numeric[0];
}
