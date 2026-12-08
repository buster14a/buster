// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-but-set-variable (#4250): a local only assigned, incremented and compound-assigned.
int set_only(int x) { int y = 0; y = x; y++; y += 2; return x; }
