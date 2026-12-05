// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void die(void) __attribute__((noreturn));

int reach_break(int i, int x)
{
    switch (i)
    {
        case 0:
            die();
            switch (i)
            {
                case 1:
                    return _Generic(x, int: ({ if (x) break; 0; }), default: 0);
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            die();
            switch (i)
            {
                case 3:
                    return __builtin_choose_expr(1, ({ if (x) break; 0; }), 0);
            }
            __attribute__((fallthrough));
            x++;
        case 4:
            die();
            switch (i)
            {
                case 5:
                    return ((x && (die(), 0)), ({ if (i) break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 6:
            die();
            switch (i)
            {
                case 7:
                    return ((x ? (die(), 0) : 0), ({ if (i) break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 8:
            return x;
    }
    return 0;
}

int unreachable_break(int i, int x)
{
    switch (i)
    {
        case 0:
            die();
            switch (i)
            {
                case 1:
                    return _Generic(x, int: 0, default: ({ if (x) break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            die();
            switch (i)
            {
                case 3:
                    return __builtin_choose_expr(0, ({ if (x) break; 0; }), 0);
            }
            __attribute__((fallthrough));
            x++;
        case 4:
            die();
            switch (i)
            {
                case 5:
                    return ((die(), 0), ({ if (i) break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 6:
            die();
            switch (i)
            {
                case 7:
                    return ((x ? (die(), 0) : (die(), 1)), ({ if (i) break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 8:
            return x;
    }
    return 0;
}
