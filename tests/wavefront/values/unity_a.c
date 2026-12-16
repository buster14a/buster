// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// First part of unity.c: callees come before their callers, as in a unity build's base layer.

static int un_a_leaf(int x)
{
    return x * 3 + 1;
}

static int un_a_mid(int x)
{
    return un_a_leaf(x) + un_a_leaf(x + 1);
}

// --- 1. Named by nothing, and named by such a function alone ---
static int un_a_unused(int x)
{
    return un_never_defined(x) + un_a_leaf(x);
}

static int un_a_only_from_unused(int x)
{
    return un_never_defined(x + 7);
}

static int un_a_unused_caller(int x)
{
    return un_a_only_from_unused(x) * 2;
}

// --- 2. Mutual recursion ---
static int un_a_odd(unsigned n);

static int un_a_even(unsigned n)
{
    return n == 0u ? 1 : un_a_odd(n - 1u);
}

static int un_a_odd(unsigned n)
{
    return n == 0u ? 0 : un_a_even(n - 1u);
}

// --- 3. A static local keeps its state across calls ---
static int un_a_counter(int step)
{
    static int total = 5;
    total += step;
    return total;
}

// --- 4. Signatures the kept parameter list has to carry: records, floating types, a variadic tail ---
typedef struct UnVec UnVec;
struct UnVec
{
    double x;
    double y;
    int tag;
};

static UnVec un_a_vec_add(UnVec a, UnVec b)
{
    UnVec r;
    r.x = a.x + b.x;
    r.y = a.y + b.y;
    r.tag = a.tag ^ b.tag;
    return r;
}

static double un_a_scale(double v, float k)
{
    return v * (double)k;
}

static long un_a_sum_va(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += va_arg(ap, int);
    }
    va_end(ap);
    return s;
}

// --- 5. `#pragma pack` at the definition lays out the body's own record ---
#pragma pack(push, 1)
static unsigned un_a_packed_size(void)
{
    struct UnPacked
    {
        uint8_t a;
        uint32_t b;
        uint16_t c;
    };
    return (unsigned)sizeof(struct UnPacked) * 16u + (unsigned)offsetof(struct UnPacked, c);
}
#pragma pack(pop)

static unsigned un_a_plain_size(void)
{
    struct UnPlain
    {
        uint8_t a;
        uint32_t b;
        uint16_t c;
    };
    return (unsigned)sizeof(struct UnPlain) * 16u + (unsigned)offsetof(struct UnPlain, c);
}
