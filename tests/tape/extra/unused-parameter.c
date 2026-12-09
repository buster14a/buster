// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-parameter (#4250, -Wextra's): a definition's named parameter its body never names.
int unused_parameter(int used, int unused) { return used; }
