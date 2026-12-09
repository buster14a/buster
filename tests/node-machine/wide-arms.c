// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Operators whose operand T's rules stop before reading (#4605): a conditional with a wide arm (a bit-field's, which
// promotes by its width, not by its declared type), and stores and conversions from one. Each is T's to leave to the
// action, which types `a ? q->narrow : 1` as int; a rule that read the unread operand typed it unsigned int.
struct bits
{
    unsigned narrow : 3;
    unsigned full : 32;
    int sign : 5;
    unsigned long wide : 40;
    _Bool flag : 1;
};

int wide_arms(int a, struct bits* q, struct bits v, long l, double d)
{
    int local = a ? q->narrow : 1;
    local += a ? 1 : q->narrow;
    local += a ? q->narrow : q->sign;
    local += (a ? q->narrow : 1) > -1;
    local += (a ? q->full : 1) > -1;
    local += (a ? q->sign : 2u) > 0;
    long wide = a ? q->wide : l;
    wide += a ? v.narrow : v.wide;
    wide += (a ? q->wide : 1) > -1;
    double real = a ? q->narrow : d;
    real += a ? q->flag : 0.5;
    local += a ? q->flag : q->narrow;
    local = q->narrow;
    wide = q->wide;
    real = q->sign;
    local += (int)q->full;
    wide += (long)q->narrow;
    q->narrow = a ? q->narrow : 7;
    return local + (int)wide + (int)real;
}
