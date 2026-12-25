// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Second part of unity.c.

// --- 6. Named before its definition: lowered in place ---
static int un_b_late(int x);

static int un_b_early(int x)
{
    return un_b_late(x) + 2;
}

static int un_b_late(int x)
{
    return x * x - 1;
}

// --- 7. Named only by a table of function pointers, and one more that no table holds ---
static int un_b_op_add(int a, int b)
{
    return a + b;
}

static int un_b_op_mul(int a, int b)
{
    return a * b;
}

static int un_b_op_sub(int a, int b)
{
    return a - b;
}

static int un_b_op_unused(int a, int b)
{
    return un_never_defined(a) + b;
}

typedef int (*UnOp)(int, int);
static const UnOp un_b_ops[3] = { un_b_op_add, un_b_op_mul, un_b_op_sub };

// --- 8. Address taken inside another static function ---
static int un_b_twice(int x)
{
    return 2 * x;
}

typedef int (*UnFn)(int);

static UnFn un_b_pick(int which)
{
    return which != 0 ? un_b_twice : un_a_leaf;
}

// --- 9. `used`: on the definition, and on a declaration apart from it. Both are emitted though nothing names them ---
static int __attribute__((used)) un_b_kept(int x)
{
    return x + 41;
}

static int un_b_kept_decl(int x) __attribute__((used));

static int un_b_kept_decl(int x)
{
    return x + 43;
}

// --- 10. Static inline and plain static functions name each other ---
static inline int un_b_inl(int x)
{
    return un_a_mid(x) - 1;
}

static int un_b_uses_inl(int x)
{
    return un_b_inl(x) + un_b_inl(x + 2);
}

// --- 11. Old-style definition ---
static int un_b_knr(a, b)
int a;
int b;
{
    return a * 10 + b;
}

// --- 12. Only its type is asked for ---
static long un_b_sized(void)
{
    return 123456789012L;
}

// --- 13. Prior static prototype with non-static / extern definition (C17 6.2.2p4-5, #5394) ---
static int un_b_inh_live(int x);
static int un_b_inh_ext_live(int x);
static int un_b_inh_dead(int x);
static int un_b_inh_ext_dead(int x);

int un_b_inh_live(int x)
{
    return x * 3 + 7;
}

extern int un_b_inh_ext_live(int x)
{
    return x * 5 - 3;
}

int un_b_inh_dead(int x)
{
    return un_never_defined(x + 11);
}

extern int un_b_inh_ext_dead(int x)
{
    return un_never_defined(x + 13);
}

// Old-style definitions kept back until un_check_kr names them still convert their promoted float parameters at
// entry, from SSE registers and from the stack past the eighth floating argument (#5882).
static float un_b_kr_half(x) float x; { return x / 2; }

static float un_b_kr_many(a, n, b, c, d, e, f, g, h, i, j)
float a, b, c, d, e, f, g, h, i, j;
int n;
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + n;
}

static float un_b_kr_unnamed(x) float x; { return un_never_defined((int)x); }

// Pragmas in the bodies of functions that nothing names, which hold for what follows them, and in one that is kept back until
// un_check_body_pragmas names it (#6139).
static int un_b_pack_opens(int x)
{
#pragma pack(push, 1)
    return un_never_defined(x);
}
struct UnBOpened
{
    char c;
    double d;
};
static unsigned un_b_pack_live(void)
{
    struct Before
    {
        char c;
        double d;
    };
#pragma pack(push, 2)
    struct After
    {
        char c;
        double d;
    };
    return (unsigned)(sizeof(struct Before) * 100u + sizeof(struct After));
}
struct UnBTwo
{
    char c;
    double d;
};
static int un_b_pack_shuts(int x)
{
#pragma pack(pop)
#pragma pack(pop)
    return un_never_defined(x);
}
struct UnBShut
{
    char c;
    double d;
};
