// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void die(void) __attribute__((noreturn));

int expression_initializer(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                {
                    int values[2] = { 1, ({ if (x) break; 0; }) };
                    return values[0];
                }
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
