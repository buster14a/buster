// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-but-set-parameter (#4250, -Wextra's): a parameter the body only sets.
int set_parameter(int x, int scratch) { scratch = x * 2; return x; }
