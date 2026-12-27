// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What comes with ordinary functions in their callers (#6090), against clang's output:
// - Bodies use the same objects in the frame one after the other. A structure that one returned may still be read by then.
// - An initializer that stores every byte of its object needs no zeros before, and any other does.
// - A static function's code waits until something refers to it.
#include <emmintrin.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define NOINLINE __attribute__((noinline))
typedef unsigned long L;
typedef struct { L a, b; } P16;
typedef struct { L a, b, c; } P24;
typedef struct { L v[5]; } P40;
typedef struct { char c[3]; } P3;
typedef struct { double d; float f; int i; } Mixed;
typedef struct { __m128i v; L l; } Aligned;
typedef union { L l; double d; char c[12]; } Either;
typedef struct { } Empty;

static P16 mk16(L x) { P16 p = { x, x * 3 }; return p; }
static P24 mk24(L x) { P24 p = { x, x * 5, x - 7 }; return p; }
static P40 mk40(L x) { P40 p = { { x, x + 1, x + 2, x + 3, x + 4 } }; return p; }
static P3 mk3(int x) { P3 p = { { (char)x, (char)(x + 1), (char)(x + 2) } }; return p; }
static Mixed mkmixed(int x) { Mixed m = { x * 0.5, x * 0.25f, x }; return m; }
static Aligned mkaligned(int x) { Aligned a = { _mm_set1_epi32(x), x }; return a; }
static Either mkeither(L x) { Either e; memset(&e, 1, sizeof(e)); e.l = x; return e; }
static Empty mkempty(int* side) { *side += 1; return (Empty){ }; }
static L sum16(P16 p) { return p.a * 7 + p.b; }
static L sum24(P24 p) { return p.a * 7 + p.b * 3 + p.c; }
static L sum40(P40 p) { return p.v[0] * 31 + p.v[1] * 17 + p.v[2] * 11 + p.v[3] * 5 + p.v[4]; }
static L two(P16 a, P16 b) { return sum16(a) * 101 + sum16(b); }
NOINLINE L take2(P16 a, P16 b) { return two(a, b) + 1; }
NOINLINE L take3(P16 a, P24 b, P40 c) { return sum16(a) * 101 + sum24(b) * 13 + sum40(c); }
NOINLINE L takes(P3 a, Mixed b, Aligned c, Either d) { return a.c[0] + a.c[1] * 3 + a.c[2] * 5 + (L)(long)(b.d * 8) + (L)(long)(b.f * 16) + b.i + _mm_cvtsi128_si32(c.v) * 7 + c.l + d.l + d.c[11]; }
NOINLINE L takes_empty(Empty a, int x, Empty b) { (void)a; (void)b; return x * 2; }
// Several blocks, so that what waits for the call's end is read in one block and used in another.
static P16 pick16(int k, L x) { if (k & 1) { return mk16(x); } P16 r = mk16(x + 1); r.b += k; return r; }
static P24 pick24(int k, L x) { for (int i = 0; i < k; i++) { if (x > 90) { return mk24(i); } x += 11; } return mk24(x); }
static L change(P16 p) { p.a += 5; return p.a * p.b; }
static L set(P16 v, P16* p) { p->a = 9; return v.a; }
static P16 same(P16 p) { return p; }
static P40 turn(P40 p) { P40 r = { { p.v[4], p.v[3], p.v[2], p.v[1], p.v[0] } }; return r; }
NOINLINE L add(const L* p, int n) { L s = 0; while (n-- > 0) { s = s * 3 + *p++; } return s; }
static L through(P24 p) { return add(&p.a, 3); }
static L both(P16* out, L x) { P16 t = mk16(x); *out = t; return t.b; }

NOINLINE L pending(int k, L x, L y)
{
    L s = take2(mk16(x), mk16(y));
    s = s * 3 + take3(mk16(x), mk24(y), mk40(x + y));
    s = s * 3 + take2(mk16(two(mk16(x), mk16(y))), mk16(3));
    s = s * 3 + take2(mk16(x), k ? mk16(y) : mk16(y + 5));
    s = s * 3 + take2(pick16(k, x), pick16(k + 1, y));
    s = s * 3 + take3(pick16(k, x), pick24(k + 9, y), turn(mk40(x)));
    s = s * 3 + take2((P16){ mk16(x).b, mk16(y).a }, same(same(mk16(4))));
    s = s * 3 + take2(mk16(x), (mk16(1), mk16(y)));
    s = s * 3 + take2(mk16(x), ({ P16 t = mk16(y); t.a += sum24(mk24(t.b)); t; }));
    s = s * 3 + mk16(x).a + mk16(y).b * mk16(k).a + mk24(x).c * mk40(y).v[3];
    s = s * 3 + takes(mk3(k), mkmixed((int)x), mkaligned((int)y), mkeither(x));
    int side = 0;
    s = s * 3 + takes_empty(mkempty(&side), (int)x, mkempty(&side)) + side;
    s = s * 3 + (k > 2 && sum16(mk16(x)) > sum16(mk16(y)) ? sum24(mk24(x)) : sum40(mk40(y)));
    return s;
}

NOINLINE L variables(int k, L x)
{
    P16 a = mk16(x);
    P16 b = mk16(x + 1);
    L s = two(a, b);
    a = b;
    b = mk16(x + 2);
    s = s * 5 + two(a, b);
    s = s * 5 + change(a) + a.a;
    s = s * 5 + set(b, &b) + b.a;
    s = s * 5 + both(&a, both(&b, x)) + two(a, b);
    a = same(a);
    b = pick16(k, a.b);
    P40 c = mk40(x);
    c = turn(c);
    c = turn(turn(c));
    s = s * 5 + sum40(c) + two(b, a) + through(mk24(c.v[1])) + through((P24){ a.a, b.b, c.v[0] });
    P16 all[3] = { mk16(1), mk16(x), pick16(k, x) };
    for (int i = 0; i < 6; i++)
    {
        const P16 now = mk16(i);
        all[i % 3] = i & 1 ? now : pick16(i, all[(i + 1) % 3].a);
        s = s * 5 + two(all[0], all[(i + k) % 3]) + sum24(pick24(i, now.b));
    }
    return s;
}

// Which object it is depends on the way that was taken.
static L choose(int k, L x) { L a = x, b = x + 1, c[2] = { x + 2, x + 3 }; L* p = k ? &a : &b; if (k > 1) { p = k > 2 ? c + 1 : p; *p += 10; } return *p * 3 + a + b + c[0] + c[1]; }
NOINLINE L chosen_object(int k, L x) { return choose(k, x) * 5 + choose(k + 1, x) * 7 + choose(3 - k, x + 1); }

// More objects than a caller reserves places for: each body has two, too large for the ones before.
#define TEN(X, n) X(n##0) X(n##1) X(n##2) X(n##3) X(n##4) X(n##5) X(n##6) X(n##7) X(n##8) X(n##9)
#define MANY(X) TEN(X, 1) TEN(X, 2) TEN(X, 3) TEN(X, 4) TEN(X, 5) TEN(X, 6) TEN(X, 7) TEN(X, 8) TEN(X, 9) TEN(X, 10) TEN(X, 11) TEN(X, 12) TEN(X, 13) TEN(X, 14) TEN(X, 15)
#define LARGER(n) static inline __attribute__((always_inline)) L larger##n(int k, L x) { L a[n], b[n]; a[0] = x; b[n - 1] = x + n; L* p = k & 1 ? a : b + n - 1; if (k & 2) { *p += 7; } return *p + a[0] + b[n - 1]; }
MANY(LARGER)
NOINLINE L many_objects(int k, L x)
{
    L s = 0;
#define CALL(n) s = s * 3 + larger##n(k, x + s);
    MANY(CALL)
    return s;
}

// A function that is lowered twice. Calls are only followed 64 deep (BUSTER_WF_INL_DEPTH), so for `deepest` this one is refused: it calls a
// function that nothing defines but inline, and which hasn't been lowered. Its own code comes behind `between`, whose objects it must not use.
inline __attribute__((always_inline)) L only_inline(L x) { L a[4] = { x, 1, 2, 3 }; return a[x & 3] * 7 + a[0]; }
__attribute__((always_inline)) L lowered_twice(L x);
#define LINK(n, next) static inline __attribute__((always_inline)) L link##n(L x) { return link##next(x) + n; }
#define LINKS(a, b) LINK(a##9, b##0) LINK(a##8, a##9) LINK(a##7, a##8) LINK(a##6, a##7) LINK(a##5, a##6) LINK(a##4, a##5) LINK(a##3, a##4) LINK(a##2, a##3) LINK(a##1, a##2) LINK(a##0, a##1)
static inline __attribute__((always_inline)) L link80(L x) { return lowered_twice(x) + 80; }
LINK(70, 80)
LINKS(6, 7) LINKS(5, 6) LINKS(4, 5) LINKS(3, 4) LINKS(2, 3) LINKS(1, 2)
NOINLINE L deepest(L x) { return link10(x); }
NOINLINE L between(L x) { L r = only_inline(x) * 2; return r + only_inline(x + 1) * 3 + only_inline(x + 2); }
__attribute__((always_inline)) L lowered_twice(L x) { L b[2] = { x, 5 }; return only_inline(x) + b[x & 1] + only_inline(b[0]) * 5; }
L (*volatile twice)(L) = lowered_twice;

// The frame is full of other bytes before each function with initializers runs.
NOINLINE void dirty(void) { volatile unsigned char b[1024]; for (size_t i = 0; i < sizeof(b); i++) { b[i] = 0xA5; } }
NOINLINE L read(const void* p, size_t n) { L s = 0; for (size_t i = 0; i < n; i++) { s = s * 31 + ((const unsigned char*)p)[i]; } return s; }
typedef struct { int x : 5; int y : 11; unsigned z : 16; } Bits;
typedef struct { P16 p; int v[2]; char c[8]; } Nested;
#define INIT(name, ...) NOINLINE L name(L a, L b, int k) { (void)a; (void)b; (void)k; __VA_ARGS__ return read(&s, sizeof(s)); }
INIT(all_of_two, P16 s = { a, b };)
INIT(first_of_two, P16 s = { a };)
INIT(second_of_two, P16 s = { .b = b };)
INIT(turned, P16 s = { .b = b, .a = a };)
INIT(given_twice, P16 s = { .a = a, .a = b, .b = a };)
INIT(only_one_twice, P16 s = { .a = a, .a = b };)
INIT(all_of_array, int s[4] = { (int)a, 2, (int)b, 4 };)
INIT(three_of_array, int s[4] = { (int)a, 2, (int)b };)
INIT(last_of_array, int s[4] = { [3] = (int)a };)
INIT(range_of_array, int s[4] = { [0 ... 2] = (int)a };)
INIT(eight, L s[8] = { a, b, a, b, a, b, a, b };)
INIT(seven_of_eight, L s[8] = { a, b, a, b, a, b, a };)
INIT(nine, L s[9] = { a, b, a, b, a, b, a, b, a };)
INIT(eight_of_nine, L s[9] = { a, b, a, b, a, b, a, b };)
INIT(nested, Nested s = { { a, b }, { 3, 4 }, { 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h' } };)
INIT(nested_less, Nested s = { { a, b }, { 3 }, { 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h' } };)
INIT(nested_text, Nested s = { { a, b }, { 3, 4 }, "abc" };)
INIT(nested_flat, Nested s = { a, b, 3, 4, "abcdefg" };)
INIT(whole_member, Nested s = { mk16(a), { 3, 4 }, "abcdefg" };)
INIT(bits, Bits s = { (int)a & 15, 3, 4 };)
INIT(bits_less, Bits s = { (int)a & 15 };)
INIT(chosen, P16 s = { k ? a : b, k > 1 && b ? 5 : 6 };)
INIT(chosen_first, P16 s = { k ? a : b };)
INIT(called, P16 s = { sum16(mk16(a)), read(&b, sizeof(b)) };)
INIT(called_first, P16 s = { read(&b, sizeof(b)) };)
INIT(volatile_one, volatile int t[2] = { (int)a, (int)b }; int s = t[0] + t[1];)
INIT(literal, P16 s = *&(P16){ a, b }; s.a += (&(P16){ b })->b;)
INIT(one_of_union, Either s = { .c = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 } }; s.c[k] = 7; memset(s.c + 12, 0, sizeof(s) - 12);)
// Only one way through an initializer stores the second half. The other one is taken here.
NOINLINE L in_a_branch(L a, int k) { P16 s = { ({ if (k) { s.b = a; } a; }) }; return read(&s, sizeof(s)); }
// The object's own address in its initializer.
typedef struct Node Node;
struct Node { Node* next; L value; };
NOINLINE L own_address(L a) { Node s = { &s, a }; return s.next->value + (s.next == &s); }
NOINLINE L own_address_less(L a) { Node s = { &s }; return s.next->value + a; }
NOINLINE L seen(const Node* n, L a) { return n->value + a; }
NOINLINE L seen_before(L a) { struct { Node n; L l, m; } s = { .l = a, .m = a }; return seen(&s.n, s.l + s.m); }

// An object can't take the place of one that is aligned to less. One of 24 bytes or one of 32 is a wrong place, whatever else the frame has.
typedef struct { L v[3]; } A24;
typedef struct { L v[4]; } A32;
static L low24(L x) { A24 a = { { x, x + 1, x + 2 } }; return add(a.v, 3); }
static L low32(L x) { A32 a = { { x, x + 1, x + 2, x + 3 } }; return add(a.v, 4); }
static L high16(L x) { _Alignas(16) L v[2] = { x, x + 1 }; return add(v, 2) + ((L)v % 16) * 1000003; }
static L high32(L x) { _Alignas(32) L v[2] = { x, x + 1 }; return add(v, 2) + ((L)v % 32) * 1000003; }
static L high64(L x) { _Alignas(64) L v[5] = { x, x + 1, x + 2, x + 3, x + 4 }; return add(v, 5) + ((L)v % 64) * 1000003; }
NOINLINE L aligned_after_24(L x) { return low24(x) * 3 + high16(x); }
NOINLINE L aligned_after_32(L x) { return low32(x) * 3 + high16(x); }
NOINLINE L aligned_after_both(L x) { return low32(low24(x) * 3) + high64(x) + high32(high16(x)); }

// Static functions whose calls all take their body, and that something else refers to: a table, a pointer that is returned or compared, an
// alias, and another static function that waits itself.
static L in_table(L x) { return x + 1; }
static L returned(L x) { return x + 2; }
static L compared(L x) { return x + 3; }
static L aliased(L x) { return x + 4; }
L by_alias(L x) __attribute__((alias("aliased")));
static __attribute__((used)) L kept(L x) { return x + 5; }
static L inner(L x) { return x * 3 + 6; }
static L outer(L x) { return inner(x) + 1; }
static L local(L x) { return x * 5; }
typedef L F(L);
F* const table[2] = { in_table, outer };
NOINLINE F* gives(int k) { static F* const list[2] = { local, inner }; return k ? returned : list[0]; }
NOINLINE int is_compared(F* f) { return f == compared; }
NOINLINE L direct(L x) { return in_table(x) + returned(x) * 3 + compared(x) * 5 + aliased(x) * 7 + kept(x) * 11 + inner(x) * 13 + outer(x) * 17 + local(x) * 19; }

int main(void)
{
#define SHOW(call) printf("%s %ld\n", #call, (long)(call))
    for (int k = 0; k < 4; k++) { SHOW(pending(k, 7, 40)); SHOW(variables(k, 12)); SHOW(chosen_object(k, 5)); SHOW(many_objects(k, 5)); SHOW(deepest(k)); SHOW(between(k)); SHOW(twice(k)); }
#define ALL(X) X(all_of_two) X(first_of_two) X(second_of_two) X(turned) X(given_twice) X(only_one_twice) X(all_of_array) X(three_of_array) X(last_of_array) X(range_of_array) \
    X(eight) X(seven_of_eight) X(nine) X(eight_of_nine) X(nested) X(nested_less) X(nested_text) X(nested_flat) X(whole_member) X(bits) X(bits_less) X(chosen) \
    X(chosen_first) X(called) X(called_first) X(volatile_one) X(literal) X(one_of_union)
#define ONE(name) for (int k = 0; k < 3; k++) { dirty(); SHOW(name(0x1122334455667788, -3, k)); }
    ALL(ONE)
    dirty(); SHOW(in_a_branch(5, 0));
    SHOW(aligned_after_24(5)); SHOW(aligned_after_32(5)); SHOW(aligned_after_both(5));
    dirty(); SHOW(own_address(5));
    dirty(); SHOW(own_address_less(5));
    dirty(); SHOW(seen_before(5));
    SHOW(table[0](10)); SHOW(table[1](10)); SHOW(gives(0)(10)); SHOW(gives(1)(10)); SHOW(is_compared(compared)); SHOW(is_compared(returned)); SHOW(by_alias(10)); SHOW(direct(10));
    return 0;
}
