// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void missing(void) __attribute__((unavailable("unavailable\xg")));
void use(void)
{
    missing();
}
