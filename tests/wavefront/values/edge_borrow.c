// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loops with sixteen doubles and a 16-byte value alive (#6100). At the end of each turn two doubles change places, or one of
// them becomes a constant, in the stack slots that the optimizer spilled them to. It borrows the register that the 16-byte
// value is in, and has to give all of it back. edge_borrow_main.c prints the values; the values suite builds it with clang.
typedef unsigned v4 __attribute__((vector_size(16)));
typedef unsigned __int128 u128;

#define FIRST(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11)
#define EACH(X) FIRST(X) X(12) X(13)
#define LOAD(k) double a##k = p[k];
#define STEP(k) a##k = a##k * 0.5 + 1;
#define ADD(k) +a##k
#define SWAP double t = a14; a14 = a15; a15 = t;
#define CONSTANT a14 = a14 * 0.5 + 1; a15 = 1.5;

// Where the 16-byte value is read among the doubles, which decides whether it gets the register that is borrowed.
#define AT_12(w) w LOAD(12) LOAD(13) LOAD(14) LOAD(15)
#define AT_13(w) LOAD(12) w LOAD(13) LOAD(14) LOAD(15)
#define AT_14(w) LOAD(12) LOAD(13) w LOAD(14) LOAD(15)
#define AT_15(w) LOAD(12) LOAD(13) LOAD(14) w LOAD(15)

#define LOOP(name, at, type, grow, last) \
    static __attribute__((noinline)) double name##at(int n, const double* p, type* q) \
    { \
        FIRST(LOAD) \
        at(type w = *q;) \
        for (int i = 0; i < n; i++) \
        { \
            grow; \
            EACH(STEP) \
            last \
        } \
        *q = w; \
        return 0 EACH(ADD) + a14 + a15 * 3; \
    }

#define LOOPS(name, type, grow, last) \
    LOOP(name, AT_12, type, grow, last) \
    LOOP(name, AT_13, type, grow, last) \
    LOOP(name, AT_14, type, grow, last) \
    LOOP(name, AT_15, type, grow, last) \
    double name(int n, const double* p, type* q, int at) \
    { \
        return at == 12 ? name##AT_12(n, p, q) : at == 13 ? name##AT_13(n, p, q) : at == 14 ? name##AT_14(n, p, q) : name##AT_15(n, p, q); \
    }

LOOPS(eb_vector_swap, v4, w += w, SWAP)
LOOPS(eb_vector_constant, v4, w += w, CONSTANT)
LOOPS(eb_int_swap, u128, w = w ^ n, SWAP)
LOOPS(eb_int_constant, u128, w = w ^ n, CONSTANT)
LOOPS(eb_long_swap, long double, q[0] = w; q[2] = w, SWAP)
LOOPS(eb_long_constant, long double, q[0] = w; q[2] = w, CONSTANT)
