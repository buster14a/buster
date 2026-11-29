// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int blocked(void) __attribute__((diagnose_if(1, "blocked\xg", "error")));
void restricted(void) __attribute__((enable_if(0, "disabled\xg")));

void use(void)
{
    // An invalid callee suppresses its containing member/operator constraints.
    blocked().member;
    missing;
    blocked() * (void*)0;
    // Independent operands and later calls still receive their diagnostics.
    blocked() + (1 / 0);
    restricted();
}
