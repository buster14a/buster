// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4243: transparent unions (c_tape_transparent.c), the attribute before a union's body, after it, and on a typedef of
// a union of other members than pointers. Each side of a call is checked against the plain convention of the union's
// first member, which the path already makes as clang does: a plain function, whose parameters are the first members'
// types, called through a pointer to a function of the unions' parameters (the path's transparent arguments, a union's
// and a member's), and a function of the unions' parameters called through a pointer to one of the first members' types
// (its transparent parameters); in registers and past them on the stack; and va_arg of each union of the plain
// arguments, and the unions passed to a plain variadic function. First members: an int, a short (sign-extended), a
// pointer, a record of one INTEGER eightbyte, one of one SSE eightbyte, one of INTEGER and SSE, an __int128, a record
// in memory. run's value is clang -O0's.

#include <stdarg.h>

struct ip { int a, b; };
struct fp { float x, y; };
struct mix { long a; double d; };
struct big { long a, b, c; };
struct pair { long x, y; };

typedef union __attribute__((transparent_union)) { int i; unsigned u; } TI;
typedef union { short s; unsigned short u; } TS __attribute__((transparent_union));
typedef union __attribute__((transparent_union)) { long* p; long l; } TP;
typedef union __attribute__((transparent_union)) { struct ip q; struct fp p; } TQ;
typedef union __attribute__((transparent_union)) { struct fp p; struct ip q; } TF;
typedef union TM { struct mix m; struct pair y; } __attribute__((transparent_union)) TM;
union __attribute__((transparent_union)) TW { __int128 w; struct pair s; };
typedef union __attribute__((transparent_union)) { struct big b; long c[3]; } TB;
// (A double initializes the second member, the first that takes it: no pointer does.)
typedef union __attribute__((transparent_union)) { long* p; double d; } TD;

static long fold(long h, long v)
{
    return (h ^ v) * 1000003 + 7;
}

static long second(TD u)
{
    return (long)(u.d * 1000);
}

static long plain(int n, int ti, short ts, long* tp, struct ip tq, struct fp tf, struct mix tm, __int128 tw, struct big tb)
{
    long h = fold(n, ti);
    h = fold(h, ts);
    h = fold(h, *tp);
    h = fold(h, tq.a * 3 + tq.b);
    h = fold(h, (long)(tf.x * 4) + (long)(tf.y * 8));
    h = fold(h, tm.a + (long)(tm.d * 16));
    h = fold(h, (long)(tw >> 64) * 5 + (long)tw);
    return fold(h, tb.a + tb.b * 3 + tb.c * 5);
}

static long transparent(int n, TI ti, TS ts, TP tp, TQ tq, TF tf, TM tm, union TW tw, TB tb)
{
    long h = fold(n, ti.i);
    h = fold(h, ts.s);
    h = fold(h, *tp.p);
    h = fold(h, tq.q.a * 3 + tq.q.b);
    h = fold(h, (long)(tf.p.x * 4) + (long)(tf.p.y * 8));
    h = fold(h, tm.m.a + (long)(tm.m.d * 16));
    h = fold(h, (long)(tw.w >> 64) * 5 + (long)tw.w);
    return fold(h, tb.b.a + tb.b.b * 3 + tb.b.c * 5);
}

static long stacked_plain(long a, long b, long c, long d, long e, long f, int ti, short ts, long* tp, __int128 tw, struct ip tq)
{
    return fold(fold(fold(a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6, ti), ts), *tp + (long)(tw >> 3) + tq.a * 7 + tq.b);
}

static long stacked_transparent(long a, long b, long c, long d, long e, long f, TI ti, TS ts, TP tp, union TW tw, TQ tq)
{
    TS copy = ts;
    copy.s += 0;
    return fold(fold(fold(a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6, ti.i), copy.s), *tp.p + (long)(tw.w >> 3) + tq.q.a * 7 + tq.q.b);
}

static long fetched(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    const TI ti = va_arg(ap, TI);
    const TS ts = va_arg(ap, TS);
    const TQ tq = va_arg(ap, TQ);
    const TF tf = va_arg(ap, TF);
    const union TW tw = va_arg(ap, union TW);
    const TB tb = va_arg(ap, TB);
    va_end(ap);
    long h = fold(n, ti.i);
    h = fold(h, ts.s);
    h = fold(h, tq.q.a + tq.q.b * 9);
    h = fold(h, (long)(tf.p.x * 2) + (long)(tf.p.y * 3));
    h = fold(h, (long)tw.w + tw.s.y * 11);
    return fold(h, tb.c[0] + tb.c[2] * 13);
}

static long fetched_plain(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    const int ti = va_arg(ap, int);
    const int ts = va_arg(ap, int);
    const struct ip tq = va_arg(ap, struct ip);
    const struct fp tf = va_arg(ap, struct fp);
    const __int128 tw = va_arg(ap, __int128);
    const struct big tb = va_arg(ap, struct big);
    va_end(ap);
    long h = fold(n, ti);
    h = fold(h, (short)ts);
    h = fold(h, tq.a + tq.b * 9);
    h = fold(h, (long)(tf.x * 2) + (long)(tf.y * 3));
    h = fold(h, (long)tw + (long)(tw >> 64) * 11);
    return fold(h, tb.a + tb.c * 13);
}

typedef long (*Transparent)(int, TI, TS, TP, TQ, TF, TM, union TW, TB);
typedef long (*Plain)(int, int, short, long*, struct ip, struct fp, struct mix, __int128, struct big);
typedef long (*StackedTransparent)(long, long, long, long, long, long, TI, TS, TP, union TW, TQ);
typedef long (*StackedPlain)(long, long, long, long, long, long, int, short, long*, __int128, struct ip);

static Transparent volatile through_transparent;
static Plain volatile through_plain;
static StackedTransparent volatile stacked_through_transparent;
static StackedPlain volatile stacked_through_plain;

long run(long x)
{
    const int n = (int)x;
    long target = x * 100 + 3;
    const struct ip q = { n, n * 2 + 1 };
    const struct fp p = { 1.5f * (float)n, -2.25f };
    const struct mix m = { n - 4, 0.125 * n };
    const struct big b = { n, n * 3, -n };
    const __int128 w = ((__int128)n << 70) | 9;
    const TI ti = { .i = n * 5 };
    const TS ts = { .s = (short)(-n * 7) };
    const TQ tq = { .q = q };
    const TF tf = { .p = p };
    const TM tm = { .m = m };
    const union TW tw = { .w = w };
    const TB tb = { .b = b };
    through_transparent = (Transparent)(void*)plain;
    through_plain = (Plain)(void*)transparent;
    stacked_through_transparent = (StackedTransparent)(void*)stacked_plain;
    stacked_through_plain = (StackedPlain)(void*)stacked_transparent;
    long h = through_transparent(n, n * 5, (short)(-n * 7), &target, q, p, m, w, b);
    h = fold(h, through_transparent(n, ti, ts, &target, tq, tf, tm, tw, tb));
    h = fold(h, through_transparent(n, 70000 - n, n - 40000, &target, q, p, m, (__int128)n * 7, tb));
    h = fold(h, through_plain(n, n * 5, (short)(-n * 7), &target, q, p, m, w, b));
    h = fold(h, transparent(n, ti, ts, &target, tq, tf, tm, tw, tb));
    h = fold(h, stacked_through_transparent(1, 2, 3, 4, 5, 6, ti, n - 9, &target, tw, q));
    h = fold(h, stacked_through_plain(1, 2, 3, 4, 5, 6, n * 5, (short)(n - 9), &target, w, q));
    h = fold(h, fetched(n, n * 5, (short)(-n * 7), q, p, w, b));
    h = fold(h, fetched_plain(n, ti, ts, tq, tf, tw, tb));
    h = fold(h, second(x * 0.375));
    h = fold(h, second(&target) != 0);
    return h;
}
