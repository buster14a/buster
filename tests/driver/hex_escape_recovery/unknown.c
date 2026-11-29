// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void unknown_first(void) __attribute__((deprecated("\q" "\x")));
void unknown_last(void) __attribute__((deprecated("\x" "\q")));
void kept(void) __attribute__((deprecated("kept\xg")));
void use(void)
{
    unknown_first();
    unknown_last();
    kept();
}
