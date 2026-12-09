// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A static function only its own body calls (#4250): the full pipeline counts the call as its use: written.
static int recursive_helper(int x) { return x ? recursive_helper(x - 1) : 0; }
int recursive_function(int x) { return x; }
