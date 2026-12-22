// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A return from a statement expression while other values of the expression around it are live (#6035): in registers, saved
// on the stack, and as a call's other arguments. These functions reach their epilogue with a lower stack pointer, which it
// doesn't read; wf_objcheck's stack-join has a line for that in expected.tsv until #6051. The rest of the returns are in
// stmt_expr_return.c, so that the checker reads those.

typedef struct
{
    int a;
    int b;
} P;

int sl_id(int x);
int sl_add(int x, int y);

#define TRY(e) \
    ({ \
        int r_ = (e); \
        if (r_ < 0) \
            return r_; \
        r_; \
    })
#define RETURN_IF(c, v) ({ if (c) return v; 0; })

int sl_try_twice(int x)
{
    return TRY(sl_id(x)) * 10 + TRY(sl_id(x - 5));
}

// Values around the expression: in registers, on the stack and in a call's arguments.
int sl_live(int x)
{
    unsigned a = x + 1;
    unsigned b = x * 2;
    unsigned c = x ^ 3;
    unsigned d = x - 4;
    unsigned e = a * b;
    unsigned f = c + d;
    for (int k = 0; k < 3; k += 1)
    {
        a += sl_id(a % 1000) + (b + (c + (d + (e + (f + RETURN_IF(k == x, (a + b + c + d + e + f) % 1000))))));
        b = sl_add(a % 1000, sl_add(RETURN_IF(k + 10 == x, (a - b) % 1000), sl_id(c % 1000)) + RETURN_IF(k + 20 == x, a % 1000 * 2));
        c += sl_id(3) * ({ P p = {k, a % 1000}; if (k + 30 == x) return p.b; p; }).b;
    }
    return (a + b * c + d + e + f) % 1000;
}

int sl_realigned(int x)
{
    _Alignas(64) int wide[16];
    wide[x & 15] = x;
    return sl_id(x) * 10 + ({ if (x > 5) return (int)((unsigned long)wide & 63) + wide[x & 15]; 3; }) * sl_id(2);
}
