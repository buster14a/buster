// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The array in fresh lives for just one evaluation of the statement expression (#6585).
// The gate checks the frame too. An extra copy would need a second 4 KiB slot.
int fresh(int x, int indirect)
{
    void* start = &&again;
    int sum = 0;
again:;
    int value = ({
    unused:;
        int a[1024] = { x };
        if (x == 1)
        {
            goto done;
        }
        a[0] += 1;
    done:
        a[0];
    });
    sum += value;
    if (--x > 0)
    {
        if (indirect)
        {
            goto *start;
        }
        goto again;
    }
    return sum;
}

// The last expression can jump back to an earlier declaration in this block.
// Its initializer still needs the old array, even when the reader stops just before the last expression.
static long last_operand(int x)
{
    int* p = 0;
    int n = 0;
    long sum = 0;
    return ({
    again:;
        int a[4] = { p != 0 ? p[3] + x : 1, 0, 0, 7 };
        p = a;
        sum = 100 * sum + p[0];
        ++n < 3 ? ({ goto again; 0L; }) : sum;
    });
}

// The outer jump must not hide a computed jump inside. Both passes give a[3] the
// same value, so the order of its store and the load through p makes no difference.
int both(int x)
{
    int sum = 0;
outer:;
    int value = ({
        int* p = 0;
        int n = 0;
    inner:;
        int a[4] = { p != 0 ? p[3] + x : 1, 0, 0, 7 };
        p = a;
        if (++n < 2)
        {
            goto *&&inner;
        }
        a[0];
    });
    sum += value;
    if (--x > 0)
    {
        goto *&&outer;
    }
    return sum;
}

int main(void)
{
    return fresh(3, 0) != 8 || fresh(3, 1) != 8 || last_operand(1) != 10808 || both(2) != 17;
}
