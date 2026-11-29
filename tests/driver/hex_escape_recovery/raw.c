// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

_Static_assert(1, R"(untouched\x)");
void marked(void) __attribute__((deprecated(R"(raw\xg)" "\x")));
void use(void)
{
    marked();
}
_Static_assert(0, R"(raw\xg)" "\x");
