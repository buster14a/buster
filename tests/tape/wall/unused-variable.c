// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-variable (#4250): a local its scope never names; the -Wall variant leaves.
int unused_variable(int x) { int y; return x; }
