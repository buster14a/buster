// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A generic selection's operand and arms with braces and brackets in them (#6288): what follows a compound literal is part of the arm,
// and a comma or a colon inside of a group ends none. generic_arms_main.c prints every value; the values suite compares them with clang.

typedef struct Pair Pair;
struct Pair
{
    int a;
    int b;
};

typedef struct Three Three;
struct Three
{
    int a[3];
};

static int count(int n, ...)
{
    return n;
}

int ga_arms(int* out, int x, long l, double d)
{
    int v[4] = { 10, 20, 30, 40 };
    int n = 0;
    out[n++] = _Generic(x, int: (int[]){ 8, 9 }[1]);
    out[n++] = _Generic(x, int: (int[]){ 8, 9 }[1] + 1);
    out[n++] = _Generic(x, int: *(int[]){ 8, 9 } + 5);
    out[n++] = _Generic(x, int: (Pair){ 3, 4 }.b);
    out[n++] = _Generic(x, int: ((int[]){ 8, 9 }[1]));
    out[n++] = _Generic(x, long: 1, default: (int[]){ 8, 9 }[1]);
    out[n++] = _Generic(x, long: (int[]){ 1, 2 }[1], int: (int[]){ 8, 9 }[1], default: 5);
    out[n++] = _Generic(l, int: (int[]){ 1, 2 }[1], long: (Pair){ 3, 4 }.b, default: 5);
    out[n++] = _Generic(d, int: (int[]){ 1, 2 }[1], long: (Pair){ 3, 4 }.b, default: ((Three){ { 5, 6, 7 } }).a[2]);
    out[n++] = _Generic(x, int: ({ int a = 1, b = 2; a + b; }));
    out[n++] = _Generic(x, int: ({ int q[2] = { 4, 5 }; q[1]; }) + 1, default: 0);
    out[n++] = _Generic(x, int: v[(0, 2)]);
    out[n++] = _Generic(x, int: x ? (int[]){ 1, 2 }[0] : (int[]){ 3, 4 }[1], default: 9);
    out[n++] = _Generic(x, int: _Generic(l, long: (int[]){ 1, 2 }[1], default: 3), default: 4);
    out[n++] = count(_Generic(x, int: (int[]){ 8, 9 }[1], default: 0), 2);
    _Generic(x, int: v)[1] = 77;
    out[n++] = v[1];
    const Pair s = _Generic(x, int: (Pair){ 5, 6 }, default: (Pair){ 7, 8 });
    out[n++] = s.b;
    const int* const p = _Generic(x, int: (int[]){ 1, 2, 3 }, default: v);
    out[n++] = p[2];
    return n;
}

int ga_operands(int* out, int x)
{
    int n = 0;
    out[n++] = _Generic((int[]){ 1, 2 }[0], int: 7, default: 8);
    out[n++] = _Generic((Pair){ 1, 2 }.b, long: 7, int: 9, default: 8);
    out[n++] = _Generic((long[]){ 1, 2 }[0], int: 7, long: 6, default: 8);
    out[n++] = _Generic((int[]){ 1, 2 }, int*: 7, default: 8);
    out[n++] = _Generic((int){ 1 }, int: 7, default: 8);
    out[n++] = _Generic(x, struct { int a : 3; int b; }: 1, int: 2);
    out[n++] = _Generic(x, int (*)[sizeof(struct { int a, b; })]: 1, int: (int[]){ 6, 7 }[1]);
    return n;
}

int ga_types(int* out, int x)
{
    static int fixed = _Generic(1, int: 5 + 6, default: 0);
    enum
    {
        SIZE = _Generic(1, int: sizeof(struct { int a, b; }), default: 0)
    };
    int three[_Generic(1, int: 3, default: 4)];
    __typeof__(_Generic(x, int: (long[]){ 1, 2 }[1], default: 0)) wide = 1;
    int n = 0;
    out[n++] = (int)sizeof(_Generic(x, int: (int[]){ 8, 9, 10 }, default: 0));
    out[n++] = (int)sizeof(_Generic(x, int: (Three){ { 1, 2, 3 } }.a, default: 0));
    out[n++] = (int)sizeof(_Generic(x, int: (long[]){ 8, 9 }[0], default: 0));
    out[n++] = fixed;
    out[n++] = SIZE;
    out[n++] = (int)sizeof three;
    out[n++] = (int)sizeof wide;
    return n;
}
