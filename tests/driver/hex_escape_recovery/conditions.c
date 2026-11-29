// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void first(void) __attribute__((diagnose_if(1, "diag\xg", "warning")));
void second(void) __attribute__((diagnose_if(1, "diag\xg", "error")));
void third(void) __attribute__((enable_if(0, "disabled\xg")));
void use(void)
{
    first();
    second();
    third();
}
void invalid_type(void) __attribute__((diagnose_if(1, "\x", "\x")));
