// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int sum(int);
int outside(void);
volatile int ready = 12;

int unknown(int i)
{
    return i + 1;
}

int square(int i)
{
    return i * i;
}

int main(void)
{
    int expected = 0;
    for (int i = 0; i < 80; ++i)
    {
        if (sum(i) != expected)
        {
            return 1;
        }
        expected += 2 * (i * i + 1);
    }
    return outside() != 13;
}
