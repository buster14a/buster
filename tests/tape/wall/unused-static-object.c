// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-variable (#4250): a file-scope static object nothing names.
static int unused_counter;
int unused_static_object(int x) { return x; }
