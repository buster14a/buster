// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lists beside #4707, #4708 and #4709's that clang takes quietly and the tape path keeps.
struct S
{
    int a;
    struct
    {
        int b;
    };
    int : 3;
    int c : 2, d : 3;
};
int x __attribute__((, unused, , ));
int a[3] = { 1, 2, };
int m[2][2] = { { 1, }, { 2 }, };
char s[2][4] = { "ab" "c", "ef" };
int add(int p, int q)
{
    return p + q;
}
int sum(int (*f)(int, int), int v[static 3], int n, ...)
{
    _Static_assert(1, "holds");
    return f(v[0], n) + _Generic(n, int: 1, default: 2) + (int[]){ 1, 2, }[1];
}
int g(struct S *t)
{
    return t->a + t->b + t->c + sum(add, a, 1);
}
