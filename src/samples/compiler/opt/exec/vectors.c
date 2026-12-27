// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C's vectors in the optimizing path (#5994): wf_gates compiles this with --opt-strict --opt-verify and compares what it
// prints with clang's code. src/samples/compiler/values/vector_*.c have every operator on values in range; here are the values at the
// ends of a lane's range, for which GNU C's vectors wrap, and what is around the operators: lists, subscripts, casts, choices,
// calls, and more vectors at once than there are registers.

int printf(const char* format, ...);
void* memcpy(void* to, const void* from, unsigned long size);

typedef unsigned char U8;
typedef unsigned short U16;
typedef unsigned int U32;
typedef unsigned long long U64;
typedef long long I64;

static U64 hash;

static void mix(const void* p, int size)
{
    const U8* const bytes = p;
    for (int i = 0; i < size; i++)
    {
        hash = (hash ^ bytes[i]) * 1099511628211u;
    }
}

static void line(const char* what)
{
    printf("%s %llx\n", what, hash);
    hash = 1469598103934665603u;
}

// NAME, the lane's type, the vector's bytes, and the type of a comparison's lanes.
#define EACH_INT(X)                                                                                                          \
    X(sb1, signed char, 1, signed char) X(sb2, signed char, 2, signed char) X(sh2, short, 2, short)                            \
    X(sb4, signed char, 4, signed char) X(sb8, signed char, 8, signed char) X(sb16, signed char, 16, signed char)              \
    X(sb32, signed char, 32, signed char) X(ub8, U8, 8, signed char) X(ub16, U8, 16, signed char) X(ub64, U8, 64, signed char) \
    X(sh4, short, 4, short) X(sh8, short, 8, short) X(sh16, short, 16, short) X(sh32, short, 32, short)                        \
    X(uh8, U16, 8, short) X(uh16, U16, 16, short) X(uh64, U16, 64, short)                                                      \
    X(si4, int, 4, int) X(si8, int, 8, int) X(si16, int, 16, int) X(si32, int, 32, int)                                        \
    X(ui8, U32, 8, int) X(ui16, U32, 16, int) X(ui64, U32, 64, int)                                                            \
    X(sl8, I64, 8, I64) X(sl16, I64, 16, I64) X(sl32, I64, 32, I64) X(ul8, U64, 8, I64) X(ul16, U64, 16, I64) X(ul64, U64, 64, I64)
#define EACH_REAL(X)                                                                                                         \
    X(f4, float, 4, int) X(f8, float, 8, int) X(f16, float, 16, int) X(f32, float, 32, int)                                    \
    X(d8, double, 8, I64) X(d16, double, 16, I64) X(d64, double, 64, I64)

#define DECLARE(name, lane, size, mask)                                                                                      \
    typedef lane name __attribute__((vector_size(size)));                                                                    \
    typedef mask name##_mask __attribute__((vector_size(size)));
EACH_INT(DECLARE)
EACH_REAL(DECLARE)
#define LANES(name) ((int)(sizeof(name) / sizeof(((name*)0)[0][0])))

static const U64 edges[] = { 0, 1, 2, 3, 0x7f, 0x80, 0x81, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff,
                             0x7fffffffffffffff, 0x8000000000000000, 0xffffffffffffffff, 0x123456789abcdef0, 0xfedcba9876543210,
                             0x00000001ffffffff, 0xffffffff00000001, 0x8000000180000000, 0x5555aaaa0f0ff0f0 };
#define EDGES ((int)(sizeof(edges) / sizeof(edges[0])))

// Every operator on lanes at the ends of their range, with counts from 0 to one below the width.
#define WRAP(name, lane, size, mask)                                                                                         \
    static name name##_make(int from, int step)                                                                              \
    {                                                                                                                        \
        name v;                                                                                                              \
        for (int i = 0; i < LANES(name); i++)                                                                                \
        {                                                                                                                    \
            v[i] = (lane)edges[(from + i * step) % EDGES];                                                                   \
        }                                                                                                                    \
        return v;                                                                                                            \
    }                                                                                                                        \
    static name name##_arith(const name* p, const name* q, int count)                                                        \
    {                                                                                                                        \
        const name a = *p;                                                                                                   \
        const name b = *q;                                                                                                   \
        const name masked = b & (lane)(sizeof(lane) * 8 - 1);                                                                \
        const name divisor = (b & (lane)0x7f) | (lane)1;                                                                     \
        name r = a + b;                                                                                                      \
        r = (r ^ (a - b)) + (a * b);                                                                                         \
        r = (r << 1) ^ -a ^ (~b & a);                                                                                        \
        r += (a << count) ^ (a >> count);                                                                                    \
        r -= (a << masked) ^ (b >> masked);                                                                                  \
        r ^= a / divisor;                                                                                                    \
        r |= a % divisor;                                                                                                    \
        r *= 5;                                                                                                              \
        return 7 - r;                                                                                                        \
    }                                                                                                                        \
    static name##_mask name##_compare(const name* p, const name* q, name##_mask r)                                           \
    {                                                                                                                        \
        const name a = *p;                                                                                                   \
        const name b = *q;                                                                                                   \
        r = (r + r) ^ (a == b);                                                                                              \
        r = (r + r) ^ (a != b);                                                                                              \
        r = (r + r) ^ (a < b);                                                                                               \
        r = (r + r) ^ (a <= b);                                                                                              \
        r = (r + r) ^ (a > b);                                                                                               \
        r = (r + r) ^ (a >= b);                                                                                              \
        return (r + r) ^ (a > (lane)0x7f) ^ ((lane)1 <= b);                                                                  \
    }                                                                                                                        \
    static void name##_wrap(void)                                                                                            \
    {                                                                                                                        \
        name##_mask r = {};                                                                                                  \
        for (int i = 0; i < EDGES * EDGES; i++)                                                                              \
        {                                                                                                                    \
            const name a = name##_make(i % EDGES, 1 + i % 5);                                                                \
            const name b = name##_make(i / EDGES, 1 + i % 3);                                                                \
            const name c = name##_arith(&a, &b, i % (int)(sizeof(lane) * 8));                                                \
            r = name##_compare(&a, &b, r);                                                                                   \
            mix(&c, sizeof(c));                                                                                              \
            mix(&r, sizeof(r));                                                                                              \
        }                                                                                                                    \
        line(#name " wraps");                                                                                                \
    }
EACH_INT(WRAP)

// Floating point: infinities, both zeros, a denormal and a NaN. A NaN's bits are not C's to say, so that one is only counted.
static double reals[] = { 0.0, -0.0, 1.0, -1.5, 3.25, 1e30, -1e-30, 1e-42, 0, 0, 0, 7.0, 0.1 };
#define REALS ((int)(sizeof(reals) / sizeof(reals[0])))
#define REAL(name, lane, size, mask)                                                                                         \
    static name name##_make(int from)                                                                                        \
    {                                                                                                                        \
        name v = {};                                                                                                         \
        for (int i = 0; i < LANES(name); i++)                                                                                \
        {                                                                                                                    \
            v[i] = (lane)reals[(from + i) % REALS];                                                                          \
        }                                                                                                                    \
        return v;                                                                                                            \
    }                                                                                                                        \
    static void name##_mix(name v)                                                                                           \
    {                                                                                                                        \
        for (int i = 0; i < LANES(name); i++)                                                                                \
        {                                                                                                                    \
            const lane x = v[i] == v[i] ? v[i] : 77;                                                                         \
            mix(&x, sizeof(x));                                                                                              \
        }                                                                                                                    \
    }                                                                                                                        \
    static name##_mask name##_compare(const name* p, const name* q)                                                          \
    {                                                                                                                        \
        const name a = *p;                                                                                                   \
        const name b = *q;                                                                                                   \
        return (a == b) + 2 * (a != b) + 4 * (a < b) + 8 * (a <= b) + 16 * (a > b) + 32 * (a >= b) + 64 * (a < (lane)1);     \
    }                                                                                                                        \
    static void name##_real(void)                                                                                            \
    {                                                                                                                        \
        for (int i = 0; i < REALS * REALS; i++)                                                                              \
        {                                                                                                                    \
            const name a = name##_make(i % REALS);                                                                           \
            const name b = name##_make(i / REALS);                                                                           \
            const name##_mask c = name##_compare(&a, &b);                                                                    \
            name##_mix(a + b);                                                                                               \
            name##_mix(a - b);                                                                                               \
            name##_mix(a * b);                                                                                               \
            name##_mix(a / b);                                                                                               \
            name##_mix(-a);                                                                                                  \
            name##_mix((lane)2 / a + (lane)3 * b - (lane)1);                                                                 \
            mix(&c, sizeof(c));                                                                                              \
        }                                                                                                                    \
        line(#name " is real");                                                                                              \
    }
EACH_REAL(REAL)

// Lists: all constants, one value everywhere, some of each, fewer than there are lanes; and the lanes one by one.
#define LISTS(name, lane, size, mask)                                                                                        \
    static name name##_repeat(lane x) { return (name){ REPEAT_##size(x)       }; }                                           \
    static name name##_first(lane x) { return (name){ x }; }                                                                 \
    static name name##_change(name v, int i, lane x)                                                                         \
    {                                                                                                                        \
        v[i & (LANES(name) - 1)] = x;                                                                                        \
        v[0] += 3;                                                                                                           \
        v[LANES(name) - 1] = v[i & (LANES(name) - 1)] + v[0];                                                                \
        lane* const all = (lane*)&v;                                                                                         \
        all[LANES(name) - 1] += 1;                                                                                           \
        return v;                                                                                                            \
    }                                                                                                                        \
    /* The same through parentheses, in functions that take no address: a parameter's lanes and then a variable's. */        \
    static name name##_grouped(name v, int i, lane x)                                                                        \
    {                                                                                                                        \
        name w = v + v;                                                                                                      \
        (v)[i & (LANES(name) - 1)] = x;                                                                                      \
        ((v))[0] += 3;                                                                                                       \
        (w)[LANES(name) - 1] = (v)[i & (LANES(name) - 1)];                                                                   \
        ((w)[i & (LANES(name) - 1)]) -= x;                                                                                   \
        ++(w)[(i + 1) & (LANES(name) - 1)];                                                                                  \
        _Generic(0, int: (w), default: 0)[0]--;                                                                              \
        return v + w * 3;                                                                                                    \
    }                                                                                                                        \
    /* Each form of a write on a variable of its own: only that form says that the variable needs an object. */              \
    static name name##_written(name v, lane x)                                                                               \
    {                                                                                                                        \
        name a = v, b = v, c = v, d = v, e = v, f = v;                                                                       \
        (v)[0] = x;                                                                                                          \
        ((a)[0]) -= x;                                                                                                       \
        ++(b)[0];                                                                                                            \
        (c)[0]--;                                                                                                            \
        --_Generic(0, int: d)[0];                                                                                            \
        (_Generic(0, int: (e), default: 0)[0]) *= x;                                                                         \
        f[0]++;                                                                                                              \
        return v + a * 3 + b * 5 + c * 7 + d * 9 + e * 11 + f * 13;                                                          \
    }                                                                                                                        \
    static void name##_lists(void)                                                                                           \
    {                                                                                                                        \
        name v = name##_repeat((lane)-7);                                                                                    \
        mix(&v, sizeof(v));                                                                                                  \
        v = v + name##_first((lane)100) + (name){ 1 } + (name){};                                                            \
        mix(&v, sizeof(v));                                                                                                  \
        for (int i = 0; i < 9; i++)                                                                                          \
        {                                                                                                                    \
            v = name##_change(v, i, (lane)(i * 31));                                                                         \
            const name grouped = name##_grouped(v, i, (lane)(i * 5)) + name##_written(v, (lane)i);                           \
            mix(&grouped, sizeof(grouped));                                                                                  \
            const lane x = v[i % LANES(name)];                                                                               \
            const lane y = name##_change(v, i, 1)[0];                                                                        \
            const lane z = (v + v)[LANES(name) - 1];                                                                         \
            mix(&v, sizeof(v));                                                                                              \
            mix(&x, sizeof(x));                                                                                              \
            mix(&y, sizeof(y));                                                                                              \
            mix(&z, sizeof(z));                                                                                              \
        }                                                                                                                    \
        line(#name " lists");                                                                                                \
    }
#define REPEAT_1(x) x
#define REPEAT_2(x) x
#define REPEAT_4(x) x
#define REPEAT_8(x) x
#define REPEAT_16(x) x, x
#define REPEAT_32(x) x, x, x, x
#define REPEAT_64(x) x, x, x, x, x, x, x, x
EACH_INT(LISTS)
EACH_REAL(LISTS)

static si16 int_lists(int a, int b, int c, int d)
{
    const si16 all = { a, b, c, d };
    const si16 ends = { a, 5, 6, d };
    const si16 low = { a, b };
    const si16 same = { c, c, c, c };
    const si16 fixed = { 1, -2, 0x7fffffff, 4 };
    return all * 3 + ends * 5 + low * 7 + same * 11 + fixed;
}

static ub16 byte_list(int a, U8 b)
{
    return (ub16){ (U8)a, 1, b, 0xff, (U8)(a >> 8), 0, 0, b, b, b, (U8)a, 0x80, 7, 6, 5, (U8)(a + b) };
}

static f16 real_lists(float a, float b, float c, double d)
{
    const f16 all = { a, b, c, (float)d };
    const f16 some = { 1.5f, 2.5f, c, 0 };
    const f16 one = { a };
    const d16 wide = { d, a };
    return all * some + one + (f16)(wide + (d16){ 1, d });
}

// A vector in an aggregate: with its own braces, without them, and as one value.
struct Pair
{
    char tag;
    si16 v;
    int after;
};
struct Large
{
    si32 v;
    sh8 small;
    si16 rows[2];
};

static struct Pair global_pair = { 'a', { 1, 2, 3, 4 }, 5 };
static si16 table[3] = { { 1 }, { 2, 3 }, { 4, 5, 6, 7 } };
static si32 global_wide = { 9, 8, 7, 6, 5, 4, 3, 2 };
static volatile si16 seen = { 3, 1, 4, 1 };

static struct Pair pair(si16 v, int k)
{
    struct Pair p = { 1, { k, k + 1, k + 2 }, 9 };
    const struct Pair q = { 2, v, k };
    const struct Pair r = { 3, 10, k, 12, 13, 14 };
    p.v += q.v * r.v + r.after;
    p.after += q.after;
    p.v[2] ^= q.tag;
    return p;
}

static void large(struct Large* to, const struct Large* in, int k)
{
    struct Large out = { .v = in->v + k, .small = { 1, 2, (short)k }, .rows = { { k }, in->rows[0] } };
    out.rows[k & 1] -= in->rows[1];
    out.small *= in->small;
    *to = out;
}

// More names written by subscript than the compiler lists, and the vector's after them.
static int crowded(int x)
{
    int a[2], b[2], c[2], d[2], e[2], f[2], g[2], h[2], i[2], j[2], k[2], l[2], m[2], n[2], o[2], p[2], q[2];
    si16 v = { 1, 2, 3, 4 };
    a[x & 1] = x + 0;
    b[x & 1] = x + 1;
    c[x & 1] = x + 2;
    d[x & 1] = x + 3;
    e[x & 1] = x + 4;
    f[x & 1] = x + 5;
    g[x & 1] = x + 6;
    h[x & 1] = x + 7;
    i[x & 1] = x + 8;
    j[x & 1] = x + 9;
    k[x & 1] = x + 10;
    l[x & 1] = x + 11;
    m[x & 1] = x + 12;
    n[x & 1] = x + 13;
    o[x & 1] = x + 14;
    p[x & 1] = x + 15;
    q[x & 1] = x + 16;
    (v)[x & 3] = x;
    return a[x & 1] + b[x & 1] + c[x & 1] + d[x & 1] + e[x & 1] + f[x & 1] + g[x & 1] + h[x & 1] + i[x & 1] + j[x & 1] + k[x & 1] + l[x & 1] + m[x & 1] + n[x & 1] + o[x & 1] + p[x & 1] + q[x & 1] + v[0] * 100 + v[1] * 1000;
}

// Casts keep the bits: between lanes of other types, and between a vector and a scalar of its size.
static U64 casts(ub16 v, int k)
{
    const ul16 wide = (ul16)v;
    const sh16 half = (sh16)(wide + 1);
    const d16 real = (d16)(wide & 0x3fffffffffffffff);
    const __int128 whole = (__int128)half;
    const si16 back = (si16)(whole + k);
    const I64 eight = (I64)(si8){ k, 2 };
    const si8 parts = (si8)(eight * 3);
    const int four = (int)(sb4){ 1, 2, 3, (signed char)k };
    const sh4 two = (sh4)(four ^ 0x55);
    const f8 floats = (f8)(si8){ 0x3f800000, 0x40000000 + k };
    const I64 doubled = (I64)(floats + floats);
    mix(&real, sizeof(real));
    mix(&back, sizeof(back));
    mix(&parts, sizeof(parts));
    mix(&two, sizeof(two));
    mix(&doubled, sizeof(doubled));
    return (U64)eight + (U64)(whole >> 64) + (U64)four;
}

// Lanes of 128 bits, across whose halves a carry goes.
typedef __int128 Whole __attribute__((vector_size(16)));
typedef unsigned __int128 Wholes __attribute__((vector_size(32)));

static Wholes whole_lanes(Whole a, Whole b, int k)
{
    const Whole c = ((a + b) ^ -(a - k)) | (~b & a);
    Wholes d = { (unsigned __int128)c[0], (unsigned __int128)a[0] };
    d += d;
    d[k & 1] -= 1;
    return d - 5;
}

// Choices, commas, statement expressions and a loop that carries two vectors and changes their places.
static si16 choose(int k, si16 a, si16 b)
{
    const si16 r = k > 2 ? a : k > 1 ? b : a + b;
    return (k++, ({ si16 t = r; t += k; t * t; }));
}

static si32 choose_wide(int k, si32 a, si32 b) { return k & 1 ? a : k & 2 ? b : (a ^ b) + k; }

static ul16 turns(ul16 a, ul16 b, int n)
{
    for (int i = 0; i < n; i++)
    {
        const ul16 t = a;
        a = b + (a << 7 ^ a >> 9);
        b = t;
        if ((i & 3) == 3)
        {
            a ^= (ul16){ i, b[0] };
        }
    }
    return a - b;
}

// More vectors than there are registers, live across calls.
static __attribute__((noinline)) si16 step(si16 v, int k) { return (v << 1) + k; }

static si16 crowd(si16 a, si16 b, const si16* in)
{
    si16 v[4] = { a, b, a - b, a * b };
    const si16 c0 = in[0] + a, c1 = in[1] - a, c2 = in[2] * a, c3 = in[0] ^ b, c4 = in[1] + b, c5 = in[2] - b, c6 = in[0] * b, c7 = in[1] ^ a;
    const si16 d0 = c0 + c1, d1 = c1 + c2, d2 = c2 + c3, d3 = c3 + c4, d4 = c4 + c5, d5 = c5 + c6, d6 = c6 + c7, d7 = c7 + c0;
    v[1] += step(d0, 3);
    v[2] ^= step(d7 + c0, d1[2]);
    si16 r = c0 * 3 - c1 * 5 + c2 * 7 - c3 * 11 + c4 * 13 - c5 * 17 + c6 * 19 - c7 * 23;
    r ^= d0 * 2 - d1 * 4 + d2 * 6 - d3 * 8 + d4 * 10 - d5 * 12 + d6 * 14 - d7 * 16;
    return r + v[0] + v[1] * 3 + v[2] * 5 + v[3];
}

// Through memory that isn't aligned, as <immintrin.h> does it.
typedef int Loose __attribute__((vector_size(16), aligned(1), may_alias));
struct Packed
{
    char c;
    Loose v;
} __attribute__((packed));

static void unaligned(U8* p, int k)
{
    const si16 v = *(const Loose*)(p + k);
    ((struct Packed*)(p + 2))->v = v + 1;
    *(Loose*)(p + 20 + k) = (si16)((struct Packed*)(p + 1))->v;
}

// Calls: past the eighth register, through a pointer, with constants, with variable arguments, and of wider vectors.
static si16 many(si16 a, double d, sh8 b, si16 c, f16 e, si16 f, int k, ub16 g, si16 h, int m, int n, int o, int p, int q, int r, si16 i, d16 l)
{
    const si16 sum = a + c * 2 + f * 3 + h * 4 + i * 5 + (si16)g + (si16)e + (si16)l;
    return sum + k + (int)d + b[3] + m - n + o - p + q * r;
}

// Nothing but registers and one odd slot on the stack before the ninth vector.
static si16 stacked(int a, int b, int c, int d, int e, int f, int g, si16 v0, si16 v1, si16 v2, si16 v3, si16 v4, si16 v5, si16 v6, si16 v7, si16 v8, si16 v9)
{
    return v0 - v1 * 2 + v2 * 3 - v3 * 4 + v4 * 5 - v5 * 6 + v6 * 7 - v7 * 8 + v8 * 9 - v9 * 10 + a - b + c - d + e - f + g * 3;
}

static si32 wide(int k, si32 a, sb4 b, si32 c) { return a * c - k + b[2]; }

static U32 variable(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    U32 r = 0;
    for (int i = 0; i < n; i++)
    {
        const si16 v = __builtin_va_arg(ap, si16);
        const f8 w = __builtin_va_arg(ap, f8);
        r = r * 3 + (U32)v[1] + (U32)w[1] + (U32)__builtin_va_arg(ap, int);
    }
    __builtin_va_end(ap);
    return r;
}

static void calls(void)
{
    si16 (*volatile through)(si16, double, sh8, si16, f16, si16, int, ub16, si16, int, int, int, int, int, int, si16, d16) = many;
    const si16 a = { 1, 2, 3, 4 };
    const sh8 b = { 5, 6, 7, 8 };
    si16 r = many(a, 2.5, b, a * 2, (f16){ 1, 2 }, a, 9, (ub16){ 1, 2, 3 }, (si16){ 7, 7, 7, 7 }, 1, 2, 3, 4, 5, 6, (si16){}, (d16){ 1, 2 });
    mix(&r, sizeof(r));
    r = through(r, -1.5, b + b, a, (f16){ 3 }, r + 1, 11, byte_list(3, 4), a, 6, 5, 4, 3, 2, 1, r, (d16){ 0.5 });
    mix(&r, sizeof(r));
    r = stacked(1, 2, 3, 4, 5, 6, 7, a, r, a + 1, a, r - 1, a, r, a, r + 2, a * 3);
    mix(&r, sizeof(r));
    const si32 w = wide(5, global_wide, (sb4){ 1, 2, -3 }, wide(1, global_wide * 2, (sb4){ 9 }, global_wide));
    mix(&w, sizeof(w));
    const U32 n = variable(6, a, (f8){ 1, 2 }, 3, r, (f8){ 4, 5 }, 6, a, (f8){ 7, 8 }, 9, r, (f8){ 1, 1 }, 1, a, (f8){ 2, 2 }, 2, r, (f8){ 3, 3 }, 3);
    mix(&n, sizeof(n));
    line("calls");
}

int main(void)
{
    hash = 1469598103934665603u;
    reals[8] = 1 / reals[0];
    reals[9] = -reals[8];
    reals[10] = reals[8] + reals[9];
#define RUN_INT(name, lane, size, mask) name##_wrap(); name##_lists();
#define RUN_REAL(name, lane, size, mask) name##_real(); name##_lists();
    EACH_INT(RUN_INT)
    EACH_REAL(RUN_REAL)
    for (int i = -3; i < 6; i++)
    {
        const si16 a = int_lists(i, i * 7, i ^ 0x1234, i - 100);
        const ub16 b = byte_list(i * 300, (U8)(i + 200));
        const f16 c = real_lists((float)i, 2.5f, (float)i / 3, 0.1 * i);
        const U64 d = casts(b, i);
        const si16 e = choose(i, a, table[(i + 3) % 3]);
        const Wholes w = whole_lanes((Whole){ (__int128)i * 0x7fffffffffffffff * 2 - 3 }, (Whole)a, i);
        const si32 f = choose_wide(i, global_wide, global_wide * i);
        const ul16 g = turns((ul16)a, (ul16)b, i + 9);
        const si16 h = crowd(a, e, table);
        const int many = crowded(i);
        mix(&many, sizeof(many));
        mix(&a, sizeof(a));
        mix(&b, sizeof(b));
        mix(&c, sizeof(c));
        mix(&d, sizeof(d));
        mix(&w, sizeof(w));
        mix(&e, sizeof(e));
        mix(&f, sizeof(f));
        mix(&g, sizeof(g));
        mix(&h, sizeof(h));
        global_pair = pair(global_pair.v + e, i);
        mix(&global_pair.v, sizeof(global_pair.v));
        mix(&global_pair.after, sizeof(global_pair.after));
        struct Large l;
        large(&l, &(struct Large){ f, (sh8){ 1, 2, 3, 4 }, { a, h } }, i);
        mix(&l.v, sizeof(l.v));
        mix(&l.small, sizeof(l.small));
        mix(l.rows, sizeof(l.rows));
        seen = seen + e;
        const si16 now = seen;
        mix(&now, sizeof(now));
        global_wide -= f;
        U8 bytes[64];
        for (int k = 0; k < 64; k++)
        {
            bytes[k] = (U8)(k * 11 + i);
        }
        unaligned(bytes, i + 3);
        mix(bytes, sizeof(bytes));
        line("values");
    }
    calls();
    return 0;
}
