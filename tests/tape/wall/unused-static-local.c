// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-variable (#4250): a function's static object never named.
int unused_static_local(int x) { static int calls; return x; }
