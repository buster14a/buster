// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// clang has no __builtin_ spelling of exit (#4721): "use of unknown builtin", an error.
int run(int x)
{
    __builtin_exit(x);
}
