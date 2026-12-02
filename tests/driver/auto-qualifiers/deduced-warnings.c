// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: an __auto_type declaration whose declarators deduce different types keeps its initializers'
// warnings, which clang gives as it parses them, before its error, which clang's FinalizeDeclaratorGroup gives at the
// declaration's end. This covers the mismatched declarator, a later declarator, uses of the mismatched declaration,
// and an independent error in a later function.
int used(char c)
{
    __auto_type d = c + "b", e = 2;
    return e;
}

int later(char c)
{
    __auto_type d = c + "b", e = 2, f = c + "x";
    return e + (f != 0);
}

int mismatched(char c)
{
    __auto_type e = 2, d = c + "b";
    return e;
}

int other(void)
{
    return undeclared;
}
