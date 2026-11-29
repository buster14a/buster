// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// These explicit mappings keep warning severity under -Werror; -w still suppresses them.
#pragma clang diagnostic warning "-Wunused-variable"
#pragma clang diagnostic warning "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wgcc-compat"

int parameter(int p __attribute__((deprecated("parameter\xg"))))
{
    int unused;
    return 0;
}

int declarator(int p) __attribute__((deprecated("declarator\xg")))
{
    int unused;
    return 0;
}

int body(int p)
{
    int local __attribute__((deprecated("body\xg")));
    int unused;
    return 0;
}

int parameter_hard(int p __attribute__((deprecated("parameter\x41"))))
{
    int unused;
    return 0;
}

int declarator_hard(int p) __attribute__((deprecated("declarator\x41")))
{
    int unused;
    return 0;
}

int body_hard(int p)
{
    int local __attribute__((deprecated("body\x41")));
    int unused;
    return 0;
}
