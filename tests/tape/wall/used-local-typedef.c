// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A block's typedef a declaration and a cast name (#4250): written.
int used_local_typedef(int x) { typedef long wide; wide w = x; return (int)(wide)w; }
