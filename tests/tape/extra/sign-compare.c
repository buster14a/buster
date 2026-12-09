// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wsign-compare (#4250, -Wextra's): an int compared with an unsigned, whose common type is unsigned.
int sign_compare(int a, unsigned b) { return a < b; }
