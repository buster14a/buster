// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unused parameters the -Wall variant that reports says (#4647, -Wextra's -Wunused-parameter): each at its function's
// end, in the parameters' order, after the body's -Wshift-op-parentheses; quiet for one with the unused attribute and
// for one a later parameter's type names.
long shifted(long value, long count, long spare)
{
    return value + 1 << count;
}

int attributed(int __attribute__((unused)) quiet, int said)
{
    return 0;
}

int sized(int n, int values[n], int last)
{
    return values[0];
}
