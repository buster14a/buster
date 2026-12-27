// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Folded complex arithmetic (#6274) as clang does it: each step is rounded to the operands' own type, a quotient's divisor
// is scaled so that its square neither overflows nor vanishes, and a product or quotient with an infinite part is C17
// G.5.1's. It was computed in long double by the textbook formulas. gcc rounds the exact result once and differs in the last
// place. complex_fold_main.c prints every value's bytes; the values suite compares them with clang's.

// T is the type and S its suffix; BIG and SMALL are values whose squares leave its range, and I is its infinity.
#define FOLDS(S, BIG, SMALL, I)                                                                                                        \
    (1.1##S + 2.2##S##i) * (3.3##S + 4.4##S##i), (0.1##S - 0.7##S##i) * (0.3##S + 0.9##S##i), (1.1##S + 2.2##S##i) / (3.3##S + 4.4##S##i), \
        (0.1##S - 0.7##S##i) / (0.3##S + 0.9##S##i), (5.0##S + 7.0##S##i) / (3.0##S - 11.0##S##i), (-1.5##S + 0.1##S##i) / (0.1##S + 1e3##S##i), \
        1.0##S / (3.0##S + 7.0##S##i), -0.7##S / (0.1##S - 0.2##S##i), (0.1##S + 0.2##S##i) / 0.3##S, 0.3##S * (0.1##S + 0.2##S##i), \
        (0.1##S + 0.2##S##i) * -0.3##S, (0.1##S + 0.2##S##i) + (0.2##S + 0.1##S##i), (0.1##S + 0.2##S##i) - (0.3##S + 0.3##S##i), \
        0.1##S + 0.2##S##i, 0.1##S - 0.2##S##i, 0.7##S - (0.1##S + 0.2##S##i), (BIG + 1.0##S##i * BIG) / (BIG + 1.0##S##i * BIG), \
        (SMALL + 1.0##S##i * SMALL) / (SMALL - 1.0##S##i * SMALL), (1.0##S + 1.0##S##i) / (BIG + 1.0##S##i), (1.0##S + 1.0##S##i) / (SMALL + 1.0##S##i * SMALL), \
        (BIG + 1.0##S##i * BIG) * (SMALL + 1.0##S##i * SMALL), (BIG + 1.0##S##i * BIG) * (BIG + 1.0##S##i * BIG), (SMALL + 1.0##S##i) * (SMALL - 1.0##S##i), \
        (1.0##S + 2.0##S##i) / (0.0##S + 0.0##S##i), (-1.0##S - 2.0##S##i) / (-0.0##S + 0.0##S##i), (I + 1.0##S##i) * (2.0##S + 3.0##S##i), \
        (I + 1.0##S##i * I) * (2.0##S - 3.0##S##i), (I + 1.0##S##i) * (0.0##S + 0.0##S##i), (I + 1.0##S##i) / (2.0##S + 3.0##S##i), \
        (I - 1.0##S##i * I) / (2.0##S + 3.0##S##i), (1.0##S + 1.0##S##i) / (I + 1.0##S##i), (1.0##S - 1.0##S##i) / (I + 1.0##S##i * I), \
        (I + 1.0##S##i) / (I + 1.0##S##i), (0.0##S + 0.0##S##i) / (0.0##S + 0.0##S##i), ((1.1##S + 2.2##S##i) * (3.3##S + 4.4##S##i)) / (5.5##S + 6.6##S##i), \
        -((1.1##S + 2.2##S##i) / (3.3##S + 4.4##S##i)), ~((0.1##S - 0.7##S##i) / (0.3##S + 0.9##S##i))

_Complex float cx_f[] = {
    FOLDS(f, 3e38f, 1e-44f, (1e38f * 10.0f)),
    (1.1 + 2.2i) * (3.3 + 4.4i),
    (0.1f + 0.2fi) * 0.3,
    (0.1f + 0.2fi) / (0.3 + 0.7i),
    1 / (3.0f + 7.0fi),
    (1.1f + 2.2fi) / 3,
};

_Complex double cx_d[] = {
    FOLDS(, 1.5e308, 1e-320, (1e308 * 10.0)),
    (1.1f + 2.2fi) * (3.3f + 4.4fi),
    (0.1f + 0.2fi) * (0.3 + 0.7i),
    (0.1L + 0.2Li) / (0.3 + 0.7i),
    7 / (3.0 + 7.0i),
};

_Complex long double cx_l[] = {
    FOLDS(L, 1e4932L, 1e-4945L, (1e4932L * 10.0L)),
    (1.1 + 2.2i) / (3.3 + 4.4i),
    (0.1f + 0.2fi) * (0.3L + 0.7Li),
};

const unsigned cx_counts[] = { sizeof(cx_f) / sizeof(cx_f[0]), sizeof(cx_d) / sizeof(cx_d[0]), sizeof(cx_l) / sizeof(cx_l[0]) };

// Real parts and comparisons of folded values.
double cx_real = __real__((0.1 - 0.7i) / (0.3 + 0.9i));
double cx_imag = __imag__((0.1f - 0.7fi) * (0.3f + 0.9fi));
int cx_equal = (0.1f + 0.2fi) * (0.3f + 0.7fi) == (0.3f + 0.7fi) * (0.1f + 0.2fi);
