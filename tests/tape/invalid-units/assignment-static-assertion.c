// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An assignment in a static assertion (#4714): clang says "static assertion expression is not an integral constant expression".
int y;
_Static_assert((y = 1), "x");
