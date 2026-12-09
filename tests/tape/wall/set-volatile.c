// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A volatile local's ++ and += read it (#4250): no -Wunused-but-set-variable.
int set_volatile(int x) { volatile int v = 0; v++; v += x; return x; }
