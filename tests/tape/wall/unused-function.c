// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-function (#4250): a static function nothing names.
static int unused_helper(int x) { return x + 1; }
int unused_function(int x) { return x; }
