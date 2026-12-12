// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bit-fields of __int128 and unsigned __int128 (#4246): containers of 16 bytes that
// pack, cross into a second container, straddle the 64-bit boundary and share a run
// with narrower fields, read back sign- and zero-extended, assigned from narrower
// and wider integers, updated in place, initialized statically and locally, in
// packed records and in a union. Every expected byte is clang's layout: the byte
// patterns are read and written through unsigned char copies, so a layout that
// only agrees with itself still fails here. run's result is clang 23.1's at -O0
// and at -O2.
typedef unsigned __int128 u128;
typedef __int128 i128;

static void copyraw(void* to, const void* from, unsigned long n)
{
    unsigned char* d = to;
    const unsigned char* s = from;
    for (unsigned long i = 0; i < n; i += 1)
        d[i] = s[i];
}

static unsigned long mix(u128 v)
{
    return (unsigned long)v * 3u + (unsigned long)(v >> 64) * 7u + (unsigned long)(v >> 32) * 5u;
}

static u128 pat(long x)
{
    return ((u128)(unsigned long)x << 100) | ((u128)(unsigned long)(x * 2654435761L) << 37) | (u128)(unsigned long)(x + 11);
}

struct A { unsigned __int128 a : 100; unsigned __int128 b : 28; };
struct B { unsigned __int128 a : 100; unsigned __int128 b : 40; };
struct C { char c; unsigned __int128 a : 100; unsigned char d; };
struct D { unsigned __int128 a : 5; unsigned b : 3; __int128 s : 9; };
struct E { unsigned b : 3; unsigned __int128 a : 100; };
struct F { __int128 a : 128; };
struct G { unsigned __int128 a : 128; char c; unsigned __int128 b : 1; };
struct H { unsigned long long a : 60; unsigned __int128 b : 100; };
struct I { unsigned __int128 a : 65; char c; };
struct J { unsigned __int128 a : 65; unsigned __int128 b : 65; };
struct M { unsigned __int128 a : 100; unsigned : 20; unsigned __int128 b : 40; };
struct N { __int128 a : 100; __int128 b : 28; };
struct Z { unsigned __int128 a : 70; unsigned __int128 : 0; unsigned __int128 b : 70; };
struct __attribute__((packed)) P { char c; unsigned __int128 a : 100; unsigned __int128 b : 28; };
struct __attribute__((packed)) Q { unsigned __int128 a : 100; char c; };
struct __attribute__((packed)) R { char c; unsigned : 7; unsigned __int128 a : 128; };
union U { unsigned __int128 a : 100; unsigned long long b; char bytes[16]; };

static struct A ga = { (u128)5, (u128)9 };
static struct B gb = { (u128)0, (u128)0 };

static unsigned long bytesum(const void* p, unsigned long n)
{
    const unsigned char* b = (const unsigned char*)p;
    unsigned long s = 0;
    for (unsigned long i = 0; i < n; i += 1)
        s += b[i] * (i + 1);
    return s;
}

static unsigned long take_a(struct A v)
{
    return mix(v.a) + mix(v.b) * 3u;
}

long run(long x)
{
    unsigned long total = 0;
    u128 p = pat(x);
    // Adjacent fields sharing one 16-byte container, and a pair crossing into a second.
    struct A a = {0};
    a.a = p;
    a.b = p >> 40;
    total += mix(a.a) + mix(a.b) * 3u + bytesum(&a, sizeof a);
    struct B b = {0};
    b.a = p;
    b.b = p >> 13;
    total += mix(b.a) * 5u + mix(b.b) * 11u + bytesum(&b, sizeof b);
    // A field after a char, straddling the 64-bit boundary, with a char behind it kept.
    struct C c = {0};
    c.c = (char)x;
    c.a = p;
    c.d = (unsigned char)(x >> 3);
    total += mix(c.a) * 7u + bytesum(&c, sizeof c);
    // Narrow __int128 fields promoting like narrower fields, beside unsigned and signed.
    struct D d;
    d.a = (u128)(x + 40);
    d.b = (unsigned)(x >> 2);
    d.s = -5 - (x & 3);
    total += (unsigned long)d.a + (unsigned long)d.b * 31u + (unsigned long)(long)d.s * 17u;
    // A wide field after a narrow one in the same container.
    struct E e = {0};
    e.b = (unsigned)(x & 7);
    e.a = p;
    total += mix(e.a) * 13u + (unsigned long)e.b * 101u + bytesum(&e, sizeof e);
    // Full-width, signed and unsigned, with a char and a following field.
    struct F f = {0};
    f.a = (i128)p;
    total += mix((u128)f.a) * 3u + (f.a < 0 ? 1000u : 0u);
    struct G g = {0};
    g.a = p;
    g.c = (char)(x * 3);
    g.b = 1;
    total += mix(g.a) * 3u + bytesum(&g, sizeof g) + (unsigned long)g.b * 100000u;
    // A wide field after a 60-bit long long: the container rule moves it to byte 16.
    struct H h = {0};
    h.a = (unsigned long long)p;
    h.b = p >> 7;
    total += mix(h.b) * 7u + (unsigned long)h.a + bytesum(&h, sizeof h);
    // A 65-bit field with a char behind it, kept; two 65-bit fields in two containers.
    struct I i = {0};
    i.a = p;
    i.c = (char)(x + 90);
    total += mix(i.a) + bytesum(&i, sizeof i);
    struct J j = {0};
    j.a = p;
    j.b = p >> 29;
    total += mix(j.a) * 3u + mix(j.b) * 5u + bytesum(&j, sizeof j);
    // An unnamed field, and a zero-width separator, both pushing the next field over.
    struct M m = {0};
    m.a = p;
    m.b = p >> 3;
    total += mix(m.a) + mix(m.b) * 7u + bytesum(&m, sizeof m);
    struct Z z = {0};
    z.a = p;
    z.b = p >> 11;
    total += mix(z.a) * 3u + mix(z.b) * 13u + bytesum(&z, sizeof z);
    // Signed fields: sign extension at 100 bits and below, in a comparison and a cast.
    struct N n = {0};
    n.a = -((i128)p >> 40) - 1;
    n.b = (i128)(x - 20);
    total += mix((u128)n.a) + mix((u128)n.b) * 3u + (n.a < 0 ? 7000u : 0u) + (unsigned long)(long)n.b * 19u;
    // Packed records: no containers, fields at the next bit.
    struct P pk = {0};
    pk.c = (char)x;
    pk.a = p;
    pk.b = p >> 50;
    total += mix(pk.a) + mix(pk.b) * 3u + bytesum(&pk, sizeof pk);
    struct Q q = {0};
    q.a = p;
    q.c = (char)(x * 7);
    total += mix(q.a) * 5u + bytesum(&q, sizeof q);
    // A packed field at bit 15 spanning seventeen bytes, its last byte shared with no other field.
    struct R r = {0};
    r.c = (char)(x + 3);
    r.a = p;
    total += mix(r.a) * 3u + bytesum(&r, sizeof r);
    // A union's wide field over the same bytes as an unsigned long long.
    union U u = {0};
    u.a = p;
    total += (unsigned long)u.b * 3u + bytesum(&u, sizeof u);
    u.b = (unsigned long)(x + 1000);
    total += mix(u.a);
    // Assignments from narrower integers, and updates in place.
    struct A w = {0};
    w.a = (unsigned long)(x + 12345);
    w.b = 7u;
    w.a += (u128)(x + 5);
    w.a += 3;
    w.b += 1;
    ++w.a;
    --w.b;
    w.a <<= 1;
    total += mix(w.a) + mix(w.b) * 3u;
    struct N s = {0};
    s.a = -100 - x;
    s.a++;
    s.b += 2;
    total += mix((u128)s.a) * 3u + (unsigned long)(long)s.b * 23u;
    // Statics initialized in braces, read back; locals initialized in braces.
    ga.b = (u128)(x + 1);
    total += mix(ga.a) * 3u + mix(ga.b) * 5u;
    gb.a = p;
    gb.b = p >> 17;
    total += mix(gb.a) + mix(gb.b) * 7u + bytesum(&gb, sizeof gb);
    struct B local = { p, p >> 9 };
    total += mix(local.a) * 11u + mix(local.b) * 13u;
    struct I ilocal = { p, (char)(x + 33) };
    total += mix(ilocal.a) + bytesum(&ilocal, sizeof ilocal);
    // Bytes written wholesale, fields read back: the layout from the other side.
    unsigned char raw[32];
    for (unsigned long k = 0; k < sizeof raw; k += 1)
        raw[k] = (unsigned char)(x + (long)k * 37);
    struct B rb;
    copyraw(&rb, raw, sizeof rb);
    total += mix(rb.a) * 3u + mix(rb.b) * 7u;
    struct H rh;
    copyraw(&rh, raw, sizeof rh);
    total += mix(rh.b) + (unsigned long)rh.a * 3u;
    // Through a pointer, and by value.
    struct A* pa = &a;
    pa->b = p >> 61;
    total += take_a(*pa) + mix(pa->a);
    total += (long)(sizeof(struct A) + sizeof(struct B) + sizeof(struct G) + sizeof(struct P) + sizeof(struct Q));
    return (long)(total % 1000000007u);
}
