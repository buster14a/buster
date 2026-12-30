// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Inline definitions that a later declaration gives an external definition (C17 6.7.4p7), among functions that wait to be read. A body doesn't see the names behind it (#6172), and
// what such a definition needs doesn't depend on which body was read before it: one of them was missing in the object. inline_waiting_main.c prints the values.
inline int iw_first(int a)
{
    return a % 1009;
}
extern inline int iw_first(int a);
extern inline int iw_never(int a)
{
    return a % 1009 + 1;
}
inline int iw_second(int a)
{
    return a % 1009 + 2;
}
extern int iw_second(int);
__attribute__((noinline)) static int iw_unused(int a)
{
    return iw_second(a + 2) % 1009 + 3;
}
inline int iw_both(int a)
{
    return (iw_first(a + 3) + iw_second(a + 1)) % 1009 + 4;
}
int iw_plain(int a)
{
    return a % 1009 + 5;
}
extern inline int iw_both(int a);
int iw_last(int a)
{
    return a % 1009 + 6;
}
inline int iw_not_external(int a)
{
    return iw_both(a + 3) % 1009 + 7;
}
int iw_all(void)
{
    return iw_plain(6) * 1000 + iw_both(8) * 100 + iw_second(0) * 10 + iw_first(5);
}
