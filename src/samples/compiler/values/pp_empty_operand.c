// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `##` with an empty argument leaves the other operand as it is, also a name that isn't replaced any more. research/wf0c-next/macros/tiny/5.691_p4.c

int PP_E_VALUE = 10;
int PP_E_CALLED(int x)
{
    return x * 100;
}
#define PP_E_JOIN_(a, b) a##b
#define PP_E_JOIN(a, b) PP_E_JOIN_(a, b)
#define PP_E_VALUE PP_E_VALUE + 1
#define PP_E_CALLED PP_E_CALLED(1) + PP_E_CALLED

// The argument is replaced first, which leaves the macro's own name: once more would be another value.
#define PP_E_BEFORE(x) PP_E_JOIN(x, PP_E_VALUE)
#define PP_E_BEHIND(x) PP_E_JOIN(2 * PP_E_VALUE - 1 + PP_E_CALLED, x)(2)
#define PP_E_BOTH(x, y) PP_E_JOIN(x, PP_E_VALUE) + PP_E_JOIN(PP_E_CALLED, y)(3)
int pp_empty_operand(int which)
{
    return which == 0 ? PP_E_BEFORE() : which == 1 ? PP_E_BEHIND() : which == 2 ? PP_E_BOTH(, ) : PP_E_JOIN(, PP_E_VALUE);
}
