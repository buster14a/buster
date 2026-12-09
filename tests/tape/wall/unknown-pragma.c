// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunknown-pragmas (#4250): a pragma no handler knows.
#pragma frobnicate on
int unknown_pragma(int x) { return x; }
