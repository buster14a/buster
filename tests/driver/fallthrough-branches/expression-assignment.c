// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void die(void) __attribute__((noreturn));

int expression_assignment(int x, int c, int* p)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    return p[(die(), c)] = ({ break; 0; });
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
