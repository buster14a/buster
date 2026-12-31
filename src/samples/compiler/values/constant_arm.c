// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `(a ? k : (int)1) || b || c` in a function that is expanded into its callers: a constant that a cast makes, as the last operand of a
// `?:` that is the first operand of `||` or `&&`. buster-opt's block of that operand kept the constant's row and got the next operand's
// rows too. The callers' code then took the join's value before it was made. constant_arm_main.c prints each answer, and the values
// suite compares them with clang's.

int ca_k, ca_a, ca_b;
char ca_c;

#define EACH(X) \
    X(0, (ca_a ? ca_k : (int)1) || ca_a || ca_a) \
    X(1, (ca_c ? ca_k : (int)1) || ca_c || ca_c) \
    X(2, (ca_a ? ca_k : (int)0) || ca_b || ca_c) \
    X(3, (ca_a ? ca_k : (int)1) && ca_b && ca_c) \
    X(4, ((ca_a ? ca_k : (int)1) && ca_b) || ca_c) \
    X(5, ((ca_a ? ca_k : (int)1) || ca_b) ? 2 : 3) \
    X(6, !((ca_a ? ca_k : (char)2) || ca_b) || i) \
    X(7, (ca_a ? i : (int)0) || (ca_b ? ca_k : (int)1) || ca_c) \
    X(8, (ca_a ? (ca_b ? ca_k : (int)1) : (int)0) || ca_c || i) \
    X(9, ((ca_a ? -(unsigned)i : (int)2) || (ca_c && 2, ca_c)) || (3 - 3, (_Bool)((long)ca_k))) \
    X(10, (ca_a ?: (ca_b ? ca_k : (int)1)) && ca_c && i) \
    X(11, (ca_a ? ca_k : 1) || ca_b || ca_c)

#define VALUE(n, e) static int ca_value_##n(int i) { return (e); }
EACH(VALUE)
#define TEST(n, e) static inline int ca_test_##n(int i) { int x = i; if (e) x += 5; else x -= 7; return x; }
EACH(TEST)
#define ALWAYS(n, e) __attribute__((always_inline)) static inline long ca_always_##n(int i) { int y = 0; while (y < 3 && ((e))) y += 1; return y; }
EACH(ALWAYS)

int constant_arm_values(long* out, int i)
{
    int n = 0;
#define PUT(m, e) out[n] = ca_value_##m(0); out[n + 1] = ca_value_##m(i); out[n + 2] = ca_test_##m(0); out[n + 3] = ca_test_##m(i); out[n + 4] = ca_always_##m(i); n += 5;
    EACH(PUT)
    return n;
}
