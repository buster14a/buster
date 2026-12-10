// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An assignment in a case's value (#4714): clang says "expression is not an integer constant expression".
int y;
int run(int c)
{
    switch (c)
    {
        case (y = 1):
            return 1;
    }
    return 0;
}
