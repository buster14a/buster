// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int nested(int x)
{
    return (x << 40) + ({
        x / 0;
        ({
            x << 41;
            ({ x / 0; x; });
        });
    }) + (x << 42);
}

int siblings(int x)
{
    return ({ x / 0; x; }) + ({ x << 43; x; });
}

int conditions(int x)
{
    return ({
        if (x / 0)
            x << 44;
        for (; x; x << 45)
            x / 0;
        x;
    });
}

int unevaluated(int x)
{
    return (int)sizeof(({ x / 0; x; })) +
           (0 && ({ x << 46; x; })) +
           (1 ? x : ({ x / 0; x; }));
}
