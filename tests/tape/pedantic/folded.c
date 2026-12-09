// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wpedantic (#4648): GNU folding of a constant expression whose unevaluated operand calls a function.
int folded_call(void);
_Static_assert(1 || folded_call(), "folded");
