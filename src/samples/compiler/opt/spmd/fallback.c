// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// With eight lanes, 1 rounds away against 2^25 before the opposite
// terms meet. The serial order cancels those terms before adding 1.
static float sum(const float* a, int n)
{
    float s = 0.0f;
    _Foreach (int i = 0; i < n; ++i) _Reduce(+ : s)
    {
        s += a[i];
    }
    return s;
}

// A conditional overlap warrants a report. Only iteration zero runs
// this assignment, so the two iterations cannot actually conflict.
static void guarded(int* a, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        if (i == 0)
        {
            a[i] = a[i + 1];
        }
    }
}

static int conditional(int* a, int n)
{
    int s = 0;
    _Foreach (int i = 0; (i) < n; ++(i))
    {
        int x = i, n = x;
        (s) += n;
        a[i] = i == 1 ? a[i + 1] : 42;
    }
    return s;
}

int main(void)
{
    const float a[] = { 0x1p25f, -0x1p25f, 1.0f };
    int b[] = { 1, 2, 3 };
    guarded(b, 2);
    int c[] = { 1, 2, 3 };
    const int s = conditional(c, 2);
    return sum(a, 3) != BUSTER_EXPECT || b[0] != 2 || b[1] != 2 || b[2] != 3 ||
           s != 1 || c[0] != 42 || c[1] != 3 || c[2] != 3;
}
