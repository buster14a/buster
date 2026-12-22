// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Label differences clang refuses in a static initializer and gcc takes (#5857): elements of one and two bytes, a
// constant added or subtracted, and a narrowed difference in a wider element. check.sh builds this with gcc and with
// the wavefront driver and compares what they print, which does not depend on the code's layout.
int printf(const char *, ...);

__attribute__((noinline)) int narrow(int x)
{
    static const short s[] = { &&l1 - &&l0, &&l2 - &&l0, (short)(&&l0 - &&l1) };
    static const signed char b[] = { &&l1 - &&l0, &&l2 - &&l0, 33 };
    static const unsigned char u[] = { &&l1 - &&l0, &&l2 - &&l0, 200 };
    static const unsigned short us[] = { [2] = 60000, [0] = &&l1 - &&l0, &&l2 - &&l0 };
    static const long w[] = { (int)(&&l1 - &&l0), (short)(&&l2 - &&l0) };
    static const struct { signed char k; signed char off; short tail; } m[] = { { 1, &&l1 - &&l0, 3 }, { 4, &&l2 - &&l0, 6 } };
    int c = b[2] + u[2] + us[2] + m[0].k + m[0].tail + m[1].k + m[1].tail + (s[2] == -s[0]);
    switch (x)
    {
        case 0: goto *(&&l0 + s[0]);
        case 1: goto *(&&l0 + s[1]);
        case 2: goto *(&&l0 + b[0]);
        case 3: goto *(&&l0 + b[1]);
        case 4: goto *(&&l0 + u[0]);
        case 5: goto *(&&l0 + u[1]);
        case 6: goto *(&&l0 + us[0]);
        case 7: goto *(&&l0 + us[1]);
        case 8: goto *(&&l0 + w[0]);
        case 9: goto *(&&l0 + w[1]);
        case 10: goto *(&&l0 + m[0].off);
        default: goto *(&&l0 + m[1].off);
    }
l0:
    c += 1;
l1:
    c += 2;
l2:
    c += 4;
    return c;
}

__attribute__((noinline)) int offsets(int x)
{
    static const int t[] = { &&l1 - &&l0 + 3, &&l2 - &&l0 - 5, 7 + (&&l1 - &&l0), (&&l2 - &&l0) + 2 * 4 - 1 };
    static const short s[] = { &&l1 - &&l0 + 300, &&l2 - &&l0 - 300 };
    static const int fix[] = { 3, -5, 7, 7, 300, -300 };
    int c = 0;
    goto *(&&l0 + (x < 4 ? t[x] : s[x - 4]) - fix[x]);
l0:
    c += 1;
l1:
    c += 2;
l2:
    c += 4;
    return c;
}

int main(void)
{
    for (int i = 0; i < 12; i++) printf("narrow %d %d\n", i, narrow(i));
    for (int i = 0; i < 6; i++) printf("offsets %d %d\n", i, offsets(i));
    return 0;
}
