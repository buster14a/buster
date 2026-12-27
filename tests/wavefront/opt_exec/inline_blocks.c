// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls that take a body of several blocks (#6090). What a call's arguments say of the body decides which of its blocks are copied,
// which of its values are constants, and which calls through a pointer are direct. Each body here is called with arguments that say
// much, little and nothing of it. clang's code prints the same.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AI static inline __attribute__((always_inline))
#define CALLED static __attribute__((noinline))

// A size that counts down through a loop and several branches, as in RAD's sort. RAD copies any object with such structures, which
// GNU C's may_alias allows.
#define ANY __attribute__((may_alias))
typedef struct { char c[64]; } ANY C64;
typedef struct { char c[32]; } ANY C32;
typedef struct { char c[16]; } ANY C16;
typedef struct { char c[8]; } ANY C8;
typedef struct { char c[4]; } ANY C4;
typedef struct { char c[2]; } ANY C2;
AI void move(void* a, const void* b, size_t n)
{
#define MOVE(word, type) word (n >= sizeof(type)) { *(type*)a = *(const type*)b; a = (char*)a + sizeof(type); b = (const char*)b + sizeof(type); n -= sizeof(type); }
    MOVE(while, C64) MOVE(if, C32) MOVE(if, C16) MOVE(if, C8) MOVE(if, C4) MOVE(if, C2) MOVE(if, char)
}
// The same in ordinary C.
AI void move_plainly(void* a, const void* b, size_t n)
{
#define COPY(word, size) word (n >= size) { memcpy(a, b, size); a = (char*)a + size; b = (const char*)b + size; n -= size; }
    COPY(while, 64) COPY(if, 32) COPY(if, 16) COPY(if, 8) COPY(if, 4) COPY(if, 2) COPY(if, 1)
}
unsigned moves(int x)
{
    unsigned char from[256], to[256];
    unsigned r = 0;
    for (int i = 0; i < 256; i++) { from[i] = (unsigned char)(i * 7 + x); }
#define WITH(function, n) memset(to, x, sizeof(to)); function(to + (x & 7), from + 3, n); for (int i = 0; i < 256; i++) { r = r * 31u + to[i]; }
#define SIZE(n) WITH(move, n) WITH(move_plainly, n)
    SIZE(0) SIZE(1) SIZE(2) SIZE(3) SIZE(7) SIZE(8) SIZE(12) SIZE(24) SIZE(31) SIZE(64) SIZE(65) SIZE(100) SIZE(127) SIZE(192) SIZE((size_t)(x & 255) % 240)
    return r;
}

// Variables that are known until a loop changes them, at once or after some turns.
AI int counts(int n, int from, int by)
{
    int i = from, turns = 0, last = 0;
    while (i < n)
    {
        last = i;
        i += by;
        turns += 1;
        if (turns == 3) { by = 2; }
    }
    return i * 1000 + turns * 100 + last + by;
}
int loops(int x) { return counts(x, 0, 1) + counts(10, 0, 3) * 3 + counts(0, 5, 1) * 5 + counts(x, x, 1) * 7 + counts(x + 9, x, x & 3 ? 1 : 2) * 11; }
// Forty values that move on by one place a turn: with each turn one more of them isn't known.
AI unsigned moves_on(int turns, unsigned one)
{
    unsigned v[4] = { 0 };
#define TEN(p) unsigned p##0 = 0, p##1 = 0, p##2 = 0, p##3 = 0, p##4 = 0, p##5 = 0, p##6 = 0, p##7 = 0, p##8 = 0, p##9 = 0;
#define ON(p, next) p##0 = p##1; p##1 = p##2; p##2 = p##3; p##3 = p##4; p##4 = p##5; p##5 = p##6; p##6 = p##7; p##7 = p##8; p##8 = p##9; p##9 = next;
#define ALL(p) p##0 + p##1 * 3u + p##2 * 5u + p##3 * 7u + p##4 * 9u + p##5 * 11u + p##6 * 13u + p##7 * 15u + p##8 * 17u + p##9 * 19u
    TEN(a) TEN(b) TEN(c) TEN(d)
    d9 = one;
    for (int i = 0; i < turns; i++)
    {
        const unsigned t = a0;
        ON(a, b0) ON(b, c0) ON(c, d0) ON(d, t + (unsigned)(i & 1))
        v[i & 3] += a3 ^ d7;
    }
    return ALL(a) + (ALL(b)) * 2u + (ALL(c)) * 3u + (ALL(d)) * 4u + v[0] + v[1] * 3u + v[2] * 5u + v[3] * 7u;
}
// What is known on the way into a loop and not when it comes back: in a block that only this value tells of it, and on a way that opens then.
AI int lost(int n, int r) { int i = 3; while (n > 0) { const int d = i * 2; i = 5; if (n & 1) { r += d * 7; } n -= 1; } return r; }
AI int opens(int n, int k, int r) { int i = 1; while (n > 0) { const int was = i; i = 0; r = r * 3 + (was && k); n -= 1; } return r; }
unsigned settles(int x)
{
    const unsigned r = moves_on(x + 3, 1u) + moves_on(97, 5u) * 3u + moves_on(0, 9u) * 5u + moves_on(41, (unsigned)x) * 7u;
    return r + (unsigned)(lost(x + 3, x) + lost(6, x) * 3 + opens(x + 3, 1, x) + opens(5, 1, 2) * 5 + opens(x, x, 0) * 7);
}

// Ways that meet again: with the same value on each, with others, with one way left, and two variables that change places.
AI int meets(int x, int k)
{
    int a, b = 1, c = 2;
    if (x & 1) { a = k; b = 4; } else if (x & 2) { a = 3; b = 4; } else { a = 3; }
    if (k == 9) { const int t = b; b = c; c = t; }
    for (int i = 0; i < 2; i++) { const int t = b; b = c + (k > 5 ? 0 : i); c = t; }
    return a * 1000 + b * 100 + c * 10 + (a == 3 ? 1 : 2) + (k > 2 ? k : x);
}
int joins(int x) { return meets(x, 3) + meets(x, 9) * 3 + meets(1, x) * 5 + meets(4, 1) * 7 + meets(x, x) * 9; }

// `switch` on a constant and on something else: ranges, negative and wide values, a case that falls through, and none that fits.
AI long picks(long k, long x)
{
    switch (k)
    {
    case -1: x += 5; break;
    case 1 ... 3: x *= 3; // falls through
    case 4: x -= k; break;
    case 5000000000: return x ^ 0x55;
    default: x = -x;
    }
    return x * 2 + 1;
}
AI int narrow(unsigned char k, int x) { switch (k) { case 0: return x; case 44: return x + 44; case 255: return x - 255; } return x * k; }
AI int narrower(signed char k, int x) { switch (k) { case -1: return x; case 127: return x + 127; case -128: return x - 128; } return x * k; }
long cases(int x)
{
    long r = picks(-1, x) + picks(2, x) * 3 + picks(4, x) * 5 + picks(5000000000, x) * 7 + picks(77, x) * 9 + picks(x, x) * 11;
    r += narrow((unsigned char)300, x) + narrow(255, x) * 3 + narrow((unsigned char)x, x) * 5 + narrow(7, x) * 7;
    return r + narrower((signed char)255, x) + narrower((signed char)128, x) * 3 + narrower((signed char)x, x) * 5 + narrower(127, x) * 7;
}

// `&&`, `||` and `?:` with one side known, and with a value known on one way into the place where they meet.
AI int sides(int a, int b, int c) { return (a && b) * 2 + (a || c) * 3 + (a ? b : c) * 5 + (b && (c || a) ? 7 : 11) + !(a && !c) * 13 + (a > 2 ? b == 8 : c > a) * 17 + (b == 8 || c > 2) * 19; }
int conditions(int x)
{
    return sides(0, x, 1) + sides(1, x, 0) * 3 + sides(x, 0, x) * 5 + sides(x, 8, 0) * 7 + sides(x, x + 1, 5) * 9 + sides(2, 0, 0) * 11 + sides(3, 8, x) * 13 + sides(x, x - 1, x - 2) * 15;
}

// Returns: one that is left at the body's end or in the middle, several, and in a loop. Structures, too, and an end without a `return`.
AI int returns(int x, int k)
{
    if (k == 1) { return x + 1; }
    if (k == 2) { if (x > 2) { return x * 2; } return -x; }
    while (k == 3) { x += 3; if (x > 20) { return x; } }
    for (int i = 0; i < k; i++) { if (i == x) { return i * 100; } }
    return x ^ k;
}
typedef struct { long a; int b; char c[12]; } Rec;
AI Rec records(int x, int k)
{
    Rec r = { x, k, "abc" };
    if (k == 1) { r.c[1] = 'x'; return r; }
    if (k == 2) { return x > 3 ? r : (Rec){ 1, 2, "none" }; }
    while (r.b < 5) { r.b += 2; if (r.a > 6) { return r; } }
    if (k == 7) { return (Rec){ .b = x }; }
    r.a *= 3;
    return r;
}
AI Rec no_record(int x, int k) { if (k) { Rec r = { x, x, "k" }; return r; } }
AI double real(double x, int k) { if (k) { return x / 2; } return x * 3; }
AI double widens(unsigned long k, int x) { if (x > 2) { k += 2; } return (double)k; }
AI void nothing(int* p, int k) { if (k) { return; } *p += 1; }
unsigned ends(int x)
{
    unsigned r = (unsigned)(returns(x, 1) + returns(x, 2) * 3 + returns(x, 3) * 5 + returns(x, 0) * 7 + returns(x, x) * 9 + returns(7, 9) * 11 + returns(7, 2) * 13);
    const Rec a = records(x, 1), b = records(x, 2), c = records(x, 7), d = records(x, x), e = records(9, 0), f = no_record(x, 1);
    no_record(x, 0);
    int count = 0;
    nothing(&count, 0);
    nothing(&count, 1);
    nothing(&count, x);
    r += (unsigned)(a.a + a.b * 3 + a.c[1] + b.a * 5 + b.b * 7 + b.c[0] + c.a * 9 + c.b * 11 + c.c[0] + d.a * 13 + d.b * 15 + e.a * 17 + e.b * 19 + f.b * 21 + count * 23);
    r += (unsigned)((widens(1ul << 63 | 4097, x) + widens(~0ul, 0)) / 1e15) * 31u + (unsigned)widens(77, x) * 33u + (unsigned)(widens((unsigned long)x, x + 1) / 1e15) * 35u;
    return r + (unsigned)(int)(real(x, 0) * 25 + real(x, 1) * 27 + real(x, x) * 29);
}

// Functions as arguments: inlined, called, from the C library, chosen by a constant and by a value, defined later, and none at all.
typedef int Op(int, int);
AI int add(int a, int b) { return a + b; }
AI int longer(int a, int b) { int r = a; for (int i = 0; i < (b & 7); i++) { if (r > 1000) { return r - b; } r = r * 3 + i; } return r; }
CALLED int less(int a, int b) { return a * 2 - b; }
AI int later(int a, int b);
AI int folds(Op* f, const int* p, int n, int s) { if (f == NULL) { return -1; } for (int i = 0; i < n; i++) { s = f(s, p[i]); } return s; }
typedef int Folds(Op*, const int*, int, int);
AI int twice(Folds* g, Op* f, const int* p, int n) { return g(f, p, n, g(f, p, n - 1, 1)); }
AI int choice(Op* f, Op* g, int k, int x) { Op* const h = k ? f : g; return h(x, k) + (k > 1 ? g : h)(x, 1); }
// A function that gets itself, and two that get each other.
AI int again(void* self, int n) { int (*const f)(void*, int) = self; return n <= 0 ? 0 : n + f(self, n - 1); }
AI int pong(void* f, void* g, int n);
AI int ping(void* f, void* g, int n) { return n <= 0 ? 1 : 3 * ((int (*)(void*, void*, int))g)(f, g, n - 1); }
AI int pong(void* f, void* g, int n) { return n <= 0 ? 2 : 5 + ((int (*)(void*, void*, int))f)(f, g, n - 1); }
// One that uses its argument again behind the other's blocks, when the variable that was passed has another value.
AI int behind(Op* f, int a, int b) { return f(a, b) * 2 + a; }
AI int far_behind(Op* f, int a, int b) { int r = a * b; if (b == 3) { r += f(a, b) + a; r ^= behind(f, r, a & 7) + a; } return r + a; }
// Calls that never run, through pointers to functions of other types and to no function at all.
AI double half(double x) { return x / 2; }
AI int mismatched(int (*f)(int), int (*g)(int), int (*h)(int), int x) { if (x > 99) { return f(x) + g(x) + h(x); } return x; }
// Calls that need more than a value for each parameter: a variable number, none declared, narrow ones, a structure, and a `double`.
AI int prints(int (*out)(char*, size_t, const char*, ...), char* to, int x) { return x > 0 ? out(to, 32, "%d %s %.2f", x, "of", x / 4.0) : out(to, 32, "none"); }
CALLED int old(a, b) int a; int b; { return a * 10 + b; }
AI int unprototyped(int (*f)(), int x) { return x & 1 ? f(x, 2) : f(3, x); }
AI long narrows(long (*f)(signed char, unsigned short, float), int x) { return x > 2 ? f((signed char)(x * 50), (unsigned short)(x * 9999), (float)x / 3) : f(-1, 1, 1); }
AI long narrowed(signed char a, unsigned short b, float c) { return a > 0 ? a * 3 + b + (long)(c * 100) : a - b; }
AI Rec changes(Rec (*f)(Rec, int), Rec r, int x) { return x > 1 ? f(r, x) : f(f(r, 1), 2); }
AI Rec changed(Rec r, int x) { r.a += x; if (r.a & 1) { r.c[2] = 'q'; } return r; }
AI int absolute(int (*f)(int), int x) { return x < 5 ? f(x - 8) : f(8 - x); }
int functions(int x)
{
    const int v[6] = { x, 3, x + 1, 5, 2, x * x };
    int r = folds(add, v, 6, 1) + folds(less, v, 5, x) * 3 + folds(longer, v, 6, 2) * 5 + folds(later, v, 4, 1) * 7 + folds(x & 1 ? add : less, v, 6, 0) * 9 + folds(NULL, v, 6, 0) * 11;
    r += twice(folds, add, v, 5) * 13 + twice(folds, less, v, 4) * 15 + twice(folds, x > 4 ? later : longer, v, 3) * 17;
    r += choice(add, less, 1, x) * 19 + choice(add, less, 0, x) * 21 + choice(longer, later, 2, x) * 23 + choice(later, add, x & 3, x) * 25;
    r += folds(sizeof(x) == 4 ? add : less, v, 3, 0) * 27 + folds(sizeof(x) != 4 ? add : less, v, 3, 0) * 29;
    r += again(again, 6) * 31 + again(again, x) * 33 + ping(ping, pong, 5) * 35 + pong(ping, pong, x) * 37;
    int w = x;
    r += behind(longer, w++, x & 3) * 61;
    r += far_behind(longer, w++, 3) * 63;
    r += far_behind(later, w++, x & 3) * 65 + mismatched((int (*)(int))add, (int (*)(int))half, (int (*)(int))(void*)v, x) * 67;
    char text[32];
    r += prints(snprintf, text, x) * 39;
    r += text[0] * 41 + text[3] * 43;
    r += unprototyped(old, x) * 45 + (int)narrows(narrowed, x) * 47 + absolute(abs, x) * 49;
    const Rec a = changes(changed, (Rec){ x, 1, "rec" }, x), b = changes(changed, a, 1);
    return r + (int)a.a * 51 + a.c[2] * 53 + (int)b.a * 55 + b.b * 57 + b.c[2] * 59;
}
AI int later(int a, int b) { if (b > 3) { a -= b; } return a * 3 + 1; }

// Places in the frame: objects of the caller and of the body, their fields and elements, passed on, walked over and compared.
typedef struct { int x, y; struct { short s[4]; long l; } in; int z[3]; } Big;
AI unsigned sums(const int* p, const int* end) { unsigned s = 0; while (p != end) { s = s * 3u + (unsigned)*p; p += 1; } return s; }
AI unsigned backwards(const int* p, const int* first) { unsigned s = 0; do { p -= 1; s = s * 5u + (unsigned)*p; } while (p > first); return s; }
AI void fills(Big* b, int k)
{
    long* const l = &b->in.l;
    b->x = k;
    b->in.s[k & 3] = (short)(k * 3);
    *l = k > 3 ? k : -k;
    for (int* p = b->z; p < b->z + 3; p++) { *p = (int)(p - b->z) * k + b->x; }
    if (&b->y != NULL) { b->y = b->in.s[0] + (int)*l; }
}
CALLED unsigned reads(const Big* b) { return (unsigned)b->x + (unsigned)b->y * 3u + (unsigned)b->in.s[1] * 5u + (unsigned)b->in.l * 7u + (unsigned)b->z[2] * 9u; }
AI unsigned own(int n)
{
    unsigned r = 0;
    for (int i = 0; i < 3; i++)
    {
        Big b;
        int* const p = b.z;
        memset(&b, i, sizeof(b));
        if (i != 1) { fills(&b, n + i); }
        p[1] += i;
        r = r * 3u + reads(&b) + (unsigned)p[1] + sums(b.z, b.z + 3);
    }
    return r;
}
AI int same(const int* p, const int* q, int k) { if (p == q) { return k; } return p == NULL ? 1 : k * 3 + (q != NULL); }
AI void swaps(int** a, int** b, int k) { if (k) { int* const t = *a; *a = *b; *b = t; } }
// An object's address as an arm of `?:` and for itself, before and behind a body of several blocks.
AI int arms(int* a, int* b, int k, int t)
{
    int* const p = k & 1 ? a : b;
    *p += 3;
    a[0] += returns(t, t & 3) * b[0];
    int* const q = k & 2 ? b : a;
    *q ^= t;
    return p[0] * 3 + q[0] + a[0] * 5 + b[0] * 7;
}
AI int stack(int n)
{
    // The place moves up and down like the stack of RAD's sort.
    struct { int v, w; } items[8] = { { 1, 2 } }, *top = items + 8;
    do { top -= 1; if (top == items) { break; } n = n * 3 / 4; } while (n > 2);
    top[0].v = n;
    top[0].w = (int)(items + 8 - top);
    int r = 0;
    for (; top != items + 8; top++) { r = r * 7 + top[0].v + top[0].w; if (r > 5) { top = items + 7; } }
    return r;
}
unsigned places(int x)
{
    int a[6] = { x, 2, 3, x + 4, 5, 6 };
    Big b = { 0 };
    fills(&b, x);
    fills(&b, 2);
    unsigned r = sums(a, a + 6) + sums(a + 1, a + 1) * 3u + sums(a, a + (x & 3)) * 5u + backwards(a + 5, a) * 7u + backwards(a + 6, a + (x & 1)) * 9u;
    int *p = a + 1, *q = a + 4;
    swaps(&p, &q, 1);
    swaps(&p, &q, x & 1);
    int c = x, d[3] = { 1, x, 2 };
    r += (unsigned)(arms(&c, d + 1, 0, x) + arms(d, &c, 1, x) * 3 + arms(&c, &d[2], 3, x) * 5 + arms(&c, d + 1, x, x) * 7 + arms(d + 2, d, 2, 5) * 9 + c + d[1]);
    r += (unsigned)(same(&c, d, x) + same(&c, &c, x) * 3 + same(d + 1, &d[1], 4) * 5 + same(d + 2, &c, 4) * 7 + same(NULL, &c, x) * 9 + same(d, NULL, x) * 11);
    r += (unsigned)(p - a) * 11u + (unsigned)*q * 13u + own(x) * 15u + (own(2) + own(x + 1)) * 17u + (unsigned)(stack(x) * 19 + stack(400) * 21);
    return r + (unsigned)(b.x + b.y * 23 + b.in.s[2] * 25 + (int)b.in.l * 27 + b.z[2] * 29);
}

// One body in another, where values wait for the whole call, and variables that the same block changes.
AI int straight(int x, int k) { int r = x; if (k > 0) { r += k; } if (k > 1) { r *= k; } while (k > 99) { k /= 2; } return r; }
AI int outer(int x, int k) { const int before = x * 3; x = straight(x, k) + straight(x + 1, 2); if (x > 40) { x -= returns(x, 2); } return before + x; }
int waits(int x)
{
    int r = 1, v = x, w = 2;
    for (int i = 0; i < 5; i++)
    {
        const int old = v;
        const int now = v * 2 + i;
        v = now + 1;
        r = v * (outer(old, 3) + (w ^ straight(now, 0))) + outer(now, i) - (old > 6 && outer(w, 1) > 9 ? straight(old, 4) : r);
        w = old + straight(w, 1);
    }
    return r + v + w;
}

// The only `return` stands behind a label that one way leads to, and the blocks that lead there come after it. It still has to be copied last.
AI int ends_early(int x, int k)
{
    int r = x;
    goto start;
end:
    r = r * 3 + 1;
    goto out;
out:
    return r + x;
start:
    if (x > 3) { r -= k; goto end; }
    r += 5;
    if (k == 2) { r ^= x; goto end; }
    r *= 7;
    goto end;
}
int early(int x) { return ends_early(x, 2) + ends_early(x, x & 3) * 3 + ends_early(5, x) * 5 + ends_early(x, 1) * 7; }

// Casts that keep a part of a pointer.
AI long cuts(const char* p, int k) { const short s = (short)p; const unsigned char c = (unsigned char)p; const int i = (int)p; if (k > 2) { return s * 3L + c; } return i + (k & 1 ? s : c); }
long cut(int x) { return cuts((const char*)0x123456789abcdefL, x) + cuts((const char*)0x123456789abcdefL, 3) * 3 + cuts((const char*)-2L, x & 3) * 5; }

// Values that a look ahead doesn't follow: of 128 bits, and floating ones. A constant of such a type is no known argument.
typedef __int128 Wide;
AI Wide adds_wide(Wide x, int k) { Wide r = x; if (k) { r += k; } return r; }
AI Wide starts_wide(Wide x, int k) { Wide r = 7; if (k) { r += x; } while (k > 5) { k -= 3; r *= 3; } return r; }
AI Wide widens_by(int k, Wide x) { Wide r = (Wide)k * x; if (x > 5) { r += (Wide)k * ((Wide)1 << 90); } return r; }
AI Wide repeats_wide(Wide x, int k) { Wide r = x; for (int i = 0; i < k; i++) { r = r * 2 + x; } return k > 2 ? r : x + r; }
AI unsigned long narrows_too(Wide x, int k) { unsigned long r = (unsigned long)(x >> 64) + (unsigned long)x; if (k > 1) { r ^= (unsigned long)(x >> 3); } return r; }
AI _Bool compares(Wide x, Wide y) { _Bool r = x < y; if (x == 5) { r = !r; } return r; }
AI double floats(double x, int k) { double r = x; if (k) { r += k; } return r; }
AI long double floats_long(long double x, int k) { long double r = x; if (k) { r += k; } return r; }
AI Wide divides(Wide a, Wide b) { return a / b; }
__attribute__((noinline)) Wide only_divides(Wide a, Wide b) { return divides(a, b) + 1; } // no other call here
AI unsigned long folded(Wide v) { return (unsigned long)(v >> 64) * 31u + (unsigned long)v; }
unsigned long wide(int x)
{
    const Wide y = ((Wide)0x1234567 << 64) + 0x89abcdef00112233 + x;
    unsigned long r = folded(adds_wide(5, x)) + folded(adds_wide(-5, x)) * 3u + folded(adds_wide(5, 2)) * 5u + folded(adds_wide(y, 2)) * 7u;
    r = r * 31u + folded(adds_wide(((Wide)1 << 100) + 3, x)) + folded(starts_wide(5, x)) * 3u + folded(starts_wide(5, 9)) * 5u + folded(starts_wide(y, 9)) * 7u;
    r = r * 31u + folded(widens_by(x, 5)) + folded(widens_by(9, 6)) * 3u + folded(widens_by(9, y)) * 5u + folded(widens_by(-9, y)) * 7u;
    r = r * 31u + folded(repeats_wide(5, x & 3)) + folded(repeats_wide(-1, 3)) * 3u + folded(repeats_wide(y, 3)) * 5u + narrows_too(5, x) * 7u + narrows_too(-5, 2) * 9u;
    r = r * 31u + compares(5, y) + compares(y, 5) * 3u + compares(5, 6) * 5u + folded(only_divides(y, (x & 7) + 3)) * 7u + folded(only_divides(-y, 7)) * 9u;
    return r * 31u + (unsigned long)(floats(200.5, x) * 4) + (unsigned long)(floats(200.5, 2) * 8) + (unsigned long)(floats_long(200.5L, x) * 16);
}

// A variable that is passed. The body's blocks read it where it is, unless it changes before they do, or a join needs its value.
AI int parts(int a, int b) { int r = a; if (a > 3) { r += b; } if (b > a) { r ^= a * 5; } while (r > 900) { r -= (b & 7) + 1; } return r + a * 3 + b; }
AI int larger(int a, int b) { return a > b ? a : b; }
AI int rewritten(int a, int b) { if (a > b) { a -= 2; } else { b += a; } if (a & 1) { a = b; } return a * 7 + b; }
AI int nested(int a, int b) { int c = a + 1; if (b > 2) { c = parts(a, b) + parts(b, a); a = c & 15; } return parts(a, c & 7) + parts(c & 31, a) + larger(a, b); }
AI int late(int a, int b, int k) { if (k > 1) { b = returns(b, k); } if (k > 2) { b -= a; } return b + (k > 3 ? a : 1); }
int passed(int x)
{
    int v = x, w = 3, r = parts(v, w);
    r += parts(v++, w) * 3;
    r += parts(++v, w--) * 5;
    r += parts(v, v) * 7;
    v += 2;
    r += parts(v, w) * 9;
    r += parts(v = w + 4, 2) * 11;
    r += larger(v, w) * 13 + larger(v, v) * 15;
    r += larger(w++, v--) * 17;
    for (int i = 0; i < 6; i++)
    {
        r += parts(i, v) + parts(v, i) * 3 + late(v, i, i);
        const int old = v;
        v = (larger(v, i) + rewritten(i, v)) & 63;
        w += nested(v & 7, i) & 31;
        r = (r ^ old) + late(old, v, i + (w & 1)) + late(v, old, x & 7);
    }
    r += rewritten(v & 31, w & 15) * 19 + nested(w & 7, v & 3) * 21;
    return r + v + w;
}

// Loops that run a known number of times (#6293): inline_sort's copy, cross-block raw SSA values, PHI2s, in-loop diamonds and
// continue, nested loops (including small-inside-unknown and large-inside-small), early returns, do-while, switch, variables that
// become known inside a loop, an irreducible goto loop wrapping a reducible inner loop, and advancing places in the frame.
AI void copy_sort(void* to, const void* from, size_t size)
{
    char* t = to;
    const char* f = from;
    while (size >= 16u) { *(C16*)t = *(const C16*)f; t += 16; f += 16; size -= 16u; }
    if (size >= 8u) { *(C8*)t = *(const C8*)f; t += 8; f += 8; size -= 8u; }
    if (size >= 4u) { *(C4*)t = *(const C4*)f; t += 4; f += 4; size -= 4u; }
    while (size != 0u) { *t++ = *f++; size -= 1u; }
}
AI unsigned unroll_cross_ssa(int x, int n)
{
    unsigned r = 0u;
    for (int i = 0; i < n; i++)
    {
        const unsigned d = (unsigned)x * (unsigned)(i + 1) + 7u;
        if ((x + i) & 1) { r += d * 3u; } else { r ^= d + (unsigned)i; }
    }
    return r;
}
AI unsigned unroll_cross_break(int x, int n)
{
    unsigned r = 0u;
    for (int i = 0; i < n; i++)
    {
        const unsigned d = (unsigned)x * (unsigned)(i + 1) + 7u;
        if (((x + i) & 3) == 1) { return r + d; }
        r = r * 3u + d;
    }
    return r;
}
AI unsigned unroll_phi(int x, int n)
{
    unsigned r = 1u;
    for (int i = 0; i < n; i++)
    {
        const int v = (x > i && (x + i) != 5) ? (x + i * 2) : (x - i);
        r = r * 3u + (unsigned)((v > 0 || i == 2) ? v : -v);
    }
    return r;
}
AI unsigned unroll_diamond(int x, int n)
{
    unsigned a = 1u, b = 2u, r = 0u;
    for (int i = 0; i < n; i++)
    {
        if ((x >> (i & 7)) & 1) { r += a * 3u + (unsigned)i; a += 1u; continue; }
        r ^= b * 5u + (unsigned)i;
        b += 2u;
    }
    return r + a * 100u + b * 10u;
}
AI unsigned unroll_nested(int x, int outer_n, int inner_n)
{
    unsigned r = 1u;
    for (int i = 0; i < outer_n; i++)
    {
        for (int j = 0; j < inner_n; j++)
        {
            r = r * 31u + (unsigned)(x + i * 7 + j);
            if ((x + i + j) == 19) { break; }
        }
    }
    for (int i = 0; i < (outer_n < 5 ? outer_n : 4); i++)
    {
        for (int j = 0; j < i; j++) { r ^= (unsigned)((x + i) * (j + 3)); }
    }
    return r;
}
AI Rec unroll_early_ret(int x, int n)
{
    Rec r = { x, n, "unr" };
    for (int i = 0; i < n; i++)
    {
        r.a += i * 3 + 1;
        if (i == 2 && (x & 1)) { r.c[0] = 'e'; return r; }
        if (i == 5) { r.b = 99; return r; }
    }
    return r;
}
AI unsigned unroll_do(int x, int n)
{
    unsigned r = (unsigned)x;
    do
    {
        if (r & 1u) { r += (unsigned)n * 3u; } else { r ^= (unsigned)n * 5u; }
        n -= 1;
    } while (n > 0);
    return r;
}
AI unsigned unroll_switch(int x, int n)
{
    unsigned r = 0u;
    for (int i = 0; i < n; i++)
    {
        switch (i & 3)
        {
        case 0: r += (unsigned)x + 1u; break;
        case 1: r ^= (unsigned)x * 3u; break;
        case 2: r -= (unsigned)i + 2u; break;
        default: r = r * 5u + (unsigned)x; break;
        }
        switch ((x + i) & 3)
        {
        case 0: r += 11u; break;
        case 1: case 2: r ^= 23u; break;
        default: r -= 7u; break;
        }
    }
    return r;
}
AI unsigned unroll_becomes_known(int a, int n)
{
    unsigned r = 0u;
    for (int i = 0; i < n; i++)
    {
        r = r * 7u + (unsigned)a + (unsigned)i;
        if (a == 5) { r += 13u; }
        a = 5;
    }
    return r + (unsigned)a;
}
AI unsigned unroll_irred(int x, int k)
{
    unsigned r = (unsigned)x;
    int trips = 0;
    if (k & 1) { goto mid; }
top:
    for (int i = 0; i < 3; i++) { r = r * 3u + (unsigned)i + (unsigned)trips; }
    trips += 1;
    if (trips < 2) { goto mid; }
    return r;
mid:
    r ^= (unsigned)k + (unsigned)trips * 5u;
    trips += 1;
    if (trips < 3) { goto top; }
    return r + 1u;
}
AI unsigned unroll_place(int x, int n)
{
    unsigned buf[8] = { 0 };
    unsigned* p = buf;
    for (int i = 0; i < n; i++) { *p = (unsigned)(x + i * 11); p += 1; }
    unsigned r = 0u;
    for (int i = 0; i < n; i++) { r = r * 17u + buf[i]; }
    return r;
}
// Independent bytewise reference copy and full-buffer verifier (checks every copied byte and every untouched prefix/suffix sentinel).
CALLED void ref_copy_bytes(unsigned char* to, const unsigned char* from, size_t n)
{
    for (size_t i = 0u; i < n; i++) { to[i] = from[i]; }
}
CALLED unsigned check_copy_buf(const unsigned char* got, const unsigned char* exp, size_t total)
{
    unsigned h = 0u;
    for (size_t i = 0u; i < total; i++)
    {
        if (got[i] != exp[i])
        {
            fprintf(stderr, "copy mismatch at %zu: got %u exp %u\n", i, (unsigned)got[i], (unsigned)exp[i]);
            exit(99);
        }
        h = h * 31u + got[i];
    }
    return h;
}
AI unsigned unroll_for_lim(unsigned x, unsigned n)
{
    unsigned r = x;
    for (unsigned i = 0u; i < n; i++) { r = r * 3u + i; }
    return r;
}
AI unsigned unroll_do_self(unsigned x, unsigned n)
{
    do { x = x * 3u + n; n -= 1u; } while (n != 0u);
    return x;
}
#define UHEAVY1 r = (r * 3u + 1u) ^ (r >> 5); r = (r * 5u + 7u) ^ (r >> 3); r = (r * 11u + 13u) ^ (r >> 7); r = (r * 17u + 19u) ^ (r >> 2); r = (r * 23u + 29u) ^ (r >> 4);
AI unsigned unroll_heavy(unsigned x, unsigned n)
{
    unsigned r = x;
    for (unsigned i = 0u; i < n; i++) { UHEAVY1 r += i; }
    return r;
}
AI unsigned unroll_do_mb(unsigned x, unsigned n)
{
    do { x += n; goto latch; latch: n -= 1u; } while (n != 0u);
    return x;
}
#define URAW1(iv) c = (c + (iv)) ^ (c + c); c = (c ^ (iv)) + (c + c); c = (c + (iv)) ^ (c + c); c = (c ^ (iv)) + (c + c);
AI unsigned unroll_raw_lim(unsigned x, unsigned n)
{
    unsigned r = x;
    for (unsigned i = 0u; i < n; i++) { unsigned c = i; URAW1(i) URAW1(i) URAW1(i) URAW1(i) URAW1(i) URAW1(i) URAW1(i) URAW1(i) r = r * 3u + c; }
    return r;
}
AI unsigned unroll_nest_lim(unsigned x, unsigned on, unsigned in)
{
    unsigned r = x;
    for (unsigned i = 0u; i < on; i++)
    {
        for (unsigned j = 0u; j < in; j++) { r = r * 3u + i + j; }
    }
    return r;
}
unsigned copy_alignments(void)
{
    unsigned char from[128], pat[128], to[128], exp[128];
    for (size_t i = 0u; i < sizeof(from); i++)
    {
        from[i] = (unsigned char)(i * 19u + 0x25u);
        pat[i] = (unsigned char)(i * 37u + 0xa3u);
    }
    unsigned r = 0u;
    for (size_t da = 0u; da < 16u; da++)
    {
        for (size_t sa = 0u; sa < 16u; sa++)
        {
            const size_t doff = 16u + da;
            const size_t soff = 16u + sa;
#define ALN(n) memcpy(to, pat, sizeof(to)); memcpy(exp, pat, sizeof(exp)); copy_sort(to + doff, from + soff, (n)); ref_copy_bytes(exp + doff, from + soff, (n)); r = r * 31u + check_copy_buf(to, exp, sizeof(to));
            ALN(0u) ALN(1u) ALN(3u) ALN(4u) ALN(7u) ALN(8u) ALN(15u) ALN(16u) ALN(23u) ALN(24u) ALN(27u) ALN(31u) ALN(32u) ALN(48u) ALN(64u)
        }
    }
    return r;
}
unsigned unrolls(int x)
{
    unsigned char from[576], pat[576], to[576], exp[576];
    for (size_t i = 0u; i < sizeof(from); i++)
    {
        from[i] = (unsigned char)(i * 13u + (unsigned)x * 7u + 0x33u);
        pat[i] = (unsigned char)(i * 29u + (unsigned)x * 11u + 0x5au);
    }
    const size_t doff = 16u + (size_t)(x & 15);
    const size_t soff = 16u + (size_t)((x * 5 + 3) & 15);
    unsigned r = 0u;
#define CSZ(fn, n) memcpy(to, pat, sizeof(to)); memcpy(exp, pat, sizeof(exp)); fn(to + doff, from + soff, (n)); ref_copy_bytes(exp + doff, from + soff, (n)); r = r * 31u + check_copy_buf(to, exp, sizeof(to));
#define CSZ_BOTH(n) CSZ(copy_sort, n) CSZ(move, n)
    CSZ_BOTH(0u) CSZ_BOTH(1u) CSZ_BOTH(2u) CSZ_BOTH(3u) CSZ_BOTH(4u) CSZ_BOTH(5u) CSZ_BOTH(7u) CSZ_BOTH(8u) CSZ_BOTH(9u)
    CSZ_BOTH(12u) CSZ_BOTH(15u) CSZ_BOTH(16u) CSZ_BOTH(17u) CSZ_BOTH(23u) CSZ_BOTH(24u) CSZ_BOTH(25u) CSZ_BOTH(27u) CSZ_BOTH(31u)
    CSZ_BOTH(32u) CSZ_BOTH(33u) CSZ_BOTH(48u) CSZ_BOTH(55u) CSZ_BOTH(64u) CSZ_BOTH(127u) CSZ_BOTH(152u) CSZ_BOTH(256u) CSZ_BOTH(512u)
    CSZ_BOTH((size_t)((x * 37) & 511))
    r = r * 31u + unroll_cross_ssa(x, 0) + unroll_cross_ssa(x, 4) * 3u + unroll_cross_ssa(x, 30) * 5u + unroll_cross_ssa(x, x & 7) * 7u;
    r = r * 31u + unroll_cross_break(x, 0) + unroll_cross_break(x, 4) * 3u + unroll_cross_break(x, 30) * 5u + unroll_cross_break(x, x & 7) * 7u;
    r = r * 31u + unroll_phi(x, 5) + unroll_phi(x, 25) * 3u + unroll_phi(x, x & 7) * 5u;
    r = r * 31u + unroll_diamond(x, 6) + unroll_diamond(x, 12) * 3u + unroll_diamond(x, 30) * 5u + unroll_diamond(x, x & 7) * 7u;
    r = r * 31u + unroll_nested(x, 3, 4) + unroll_nested(x, (x & 3) + 1, 3) * 3u + unroll_nested(x, 3, 30) * 5u + unroll_nested(x, 20, 2) * 7u;
    const Rec ra = unroll_early_ret(x, 4), rb = unroll_early_ret(x, 8), rc = unroll_early_ret(x, x & 7);
    r = r * 31u + (unsigned)ra.a + (unsigned)ra.b * 3u + (unsigned)ra.c[0] + (unsigned)rb.a * 5u + (unsigned)rb.b * 7u + (unsigned)rc.a * 11u + (unsigned)rc.b * 13u;
    r = r * 31u + unroll_do(x, 3) + unroll_do(x, 16) * 3u + unroll_do(x, 17) * 5u + unroll_do(x, 25) * 7u + unroll_do(x, (x & 7) + 1) * 9u;
    r = r * 31u + unroll_do_self((unsigned)x, 3u) + unroll_do_self((unsigned)x, 16u) * 3u + unroll_do_self((unsigned)x, 17u) * 5u;
    r = r * 31u + unroll_do_mb((unsigned)x, 16u) + unroll_do_mb((unsigned)x, 17u) * 3u;
    r = r * 31u + unroll_for_lim((unsigned)x, 16u) + unroll_for_lim((unsigned)x, 17u) * 3u;
    r = r * 31u + unroll_heavy((unsigned)x, 3u) + unroll_heavy((unsigned)x, 4u) * 3u + unroll_heavy((unsigned)x, (unsigned)(x & 3) + 1u) * 5u;
    r = r * 31u + unroll_raw_lim((unsigned)x, 4u) + unroll_raw_lim((unsigned)x, 5u) * 3u;
    r = r * 31u + unroll_nest_lim((unsigned)x, 2u, 5u) + unroll_nest_lim((unsigned)x, 3u, 5u) * 3u + unroll_nest_lim((unsigned)x, 4u, 17u) * 5u + unroll_nest_lim((unsigned)x, 17u, 3u) * 7u;
    r = r * 31u + unroll_switch(x, 5) + unroll_switch(x, 24) * 3u + unroll_switch(x, x & 7) * 5u;
    r = r * 31u + unroll_becomes_known(x, 4) + unroll_becomes_known(x, 25) * 3u + unroll_becomes_known(x, x & 7) * 5u;
    r = r * 31u + unroll_irred(x, 0) + unroll_irred(x, 1) * 3u + unroll_irred(x, x) * 5u;
    r = r * 31u + unroll_place(x, 6) + unroll_place(x, x & 7) * 3u;
    return r;
}

// A body that doesn't return with these arguments.
AI int stops(int x, int k) { if (k == 3) { printf("stops %d\n", x); exit(0); } while (k == 4) { x += 1; if (x > 99) { exit(4); } } return x + k; }

int main(void)
{
    for (int x = -3; x < 14; x++)
    {
        printf("%d: %u %d %u %d %ld %d ", x, moves(x), loops(x), settles(x), joins(x), cases(x), conditions(x));
        printf("%u %d %u %d %d %d\n", ends(x), functions(x), places(x), waits(x), passed(x), stops(x, 1));
        printf("   %d %ld %lx %u\n", early(x), cut(x), wide(x), unrolls(x));
    }
    printf("%ld %u %u\n", cases(200), moves(250), copy_alignments());
    return stops(5, 3) + 1;
}
