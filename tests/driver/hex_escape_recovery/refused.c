// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void discarded(void) __attribute__((deprecated("\x" "\x41")));
void use(void)
{
    discarded();
}

[[deprecated("\x"), nodiscard("\x41")]] int previous(void);
void use_previous(void)
{
    previous();
}
