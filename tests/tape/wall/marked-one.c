// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A declaration's unused attribute marks its own declarators alone (#4673): `plain` is -Wunused-variable's.
int marked_one(int x)
{
    int marked __attribute__((unused)) = x, plain = x;
    return x;
}
