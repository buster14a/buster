// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: _BitInt(N) objects, as c_builtin_test.c's overflow oracle has them (`T destination;
// __builtin_add_overflow(a, b, &destination); *value = (uint64_t)destination;` for N from 1 to 128, signed and
// unsigned, of __int128 operands): locals, a static object, arrays, a pointer's object and a record's members of widths
// around each container's size, stored from constants, ints, longs, __int128s and other _BitInts, and read back as
// longs, unsigned longs and __int128s, with their sizes and alignments; the overflow builtins into each, and into
// _BitInts of other widths from operands of mixed widths and signedness (c_builtin_lower_test.c's). run's value is
// clang -O0's.

static _BitInt(70) kept;

#define BITINT_ORACLE(T)                                                                                         \
    do                                                                                                           \
    {                                                                                                            \
        T destination;                                                                                           \
        if (id == 0)                                                                                             \
        {                                                                                                        \
            overflow = __builtin_add_overflow(a, b, &destination);                                               \
        }                                                                                                        \
        else if (id == 1)                                                                                        \
        {                                                                                                        \
            overflow = __builtin_sub_overflow(a, b, &destination);                                               \
        }                                                                                                        \
        else                                                                                                     \
        {                                                                                                        \
            overflow = __builtin_mul_overflow(a, b, &destination);                                               \
        }                                                                                                        \
        *value = (unsigned long)destination;                                                                     \
    } while (0)

#define BITINT_WIDTH(N)                                                                                          \
    case N:                                                                                                      \
        if (is_signed)                                                                                           \
        {                                                                                                        \
            BITINT_ORACLE(_BitInt(N));                                                                           \
        }                                                                                                        \
        else                                                                                                     \
        {                                                                                                        \
            BITINT_ORACLE(unsigned _BitInt(N));                                                                  \
        }                                                                                                        \
        break;

static int overflow_into(int id, __int128 a, __int128 b, int width, int is_signed, unsigned long* value)
{
    int overflow = 0;
    switch (width)
    {
        case 1: BITINT_ORACLE(unsigned _BitInt(1)); break;
        BITINT_WIDTH(2)
        BITINT_WIDTH(7)
        BITINT_WIDTH(8)
        BITINT_WIDTH(9)
        BITINT_WIDTH(15)
        BITINT_WIDTH(16)
        BITINT_WIDTH(17)
        BITINT_WIDTH(31)
        BITINT_WIDTH(32)
        BITINT_WIDTH(33)
        BITINT_WIDTH(37)
        BITINT_WIDTH(63)
        BITINT_WIDTH(64)
        BITINT_WIDTH(65)
        BITINT_WIDTH(100)
        BITINT_WIDTH(127)
        BITINT_WIDTH(128)
        default: break;
    }
    return overflow;
}

static long objects(long x)
{
    _BitInt(5) tiny = (_BitInt(5))21;
    unsigned _BitInt(5) utiny = 21;
    _BitInt(13) small = (int)x * 1000;
    unsigned _BitInt(13) usmall = (int)x * 1000;
    _BitInt(37) mid = x * 0x123456789L;
    unsigned _BitInt(37) umid = -5;
    _BitInt(64) whole = x;
    _BitInt(90) wide = (__int128)x << 70;
    unsigned _BitInt(90) uwide = -(__int128)x;
    _BitInt(128) widest = ((__int128)x << 100) | 77;
    long r = (long)tiny;
    r = r * 3 + (long)utiny;
    r = r * 3 + (long)small;
    r = r * 3 + (long)usmall;
    r = r * 3 + (long)mid;
    r = r * 3 + (long)umid;
    r = r * 3 + (long)whole;
    r = r * 3 + (long)(_BitInt(9))x;
    __int128 w = wide;
    r = r * 3 + (long)(w >> 64) + (long)w;
    w = uwide;
    r = r * 3 + (long)(w >> 64) + (long)w;
    w = widest;
    r = r * 3 + (long)(w >> 64) + (long)w;
    // Between widths, narrower and wider, and of other signedness.
    small = mid;
    mid = small;
    umid = tiny;
    tiny = umid;
    wide = mid;
    mid = wide;
    uwide = widest;
    widest = uwide;
    kept = umid;
    r = r * 3 + (long)small;
    r = r * 3 + (long)mid;
    r = r * 3 + (long)umid;
    r = r * 3 + (long)tiny;
    w = wide;
    r = r * 3 + (long)(w >> 64) + (long)w;
    w = uwide;
    r = r * 3 + (long)(w >> 64) + (long)w;
    w = widest;
    r = r * 3 + (long)(w >> 64) + (long)w;
    w = kept;
    r = r * 3 + (long)(w >> 64) + (long)w;
    unsigned char bytes = small;
    short halves = uwide;
    r = r * 3 + bytes + halves;
    // In arrays, through pointers, in a record, and their sizes and alignments.
    _BitInt(37) list[4] = { 1, -2, (_BitInt(37))x, 3 };
    _BitInt(37)* p = &list[2];
    r = r * 3 + (long)*p;
    *p = mid;
    p[1] = (_BitInt(37))-x;
    r = r * 3 + (long)list[2] + (long)list[3];
    unsigned _BitInt(100) big[2] = { 5, (unsigned _BitInt(100))x };
    w = big[1];
    r = r * 3 + (long)(w >> 64) + (long)w + (long)big[0];
    struct Holder
    {
        char tag;
        _BitInt(37) value;
        unsigned _BitInt(65) wide;
        _BitInt(3) small;
    } holder = { 1, 0, 7, 1 };
    holder.value = mid;
    holder.wide = (unsigned _BitInt(65))-x;
    holder.small = (_BitInt(3))x;
    w = holder.wide;
    r = r * 3 + (long)holder.value + (long)(w >> 64) + (long)w + (long)holder.small + holder.tag;
    r = r * 3 + (long)sizeof(list) + (long)sizeof(big) + (long)sizeof(struct Holder) + (long)_Alignof(struct Holder);
    r = r * 3 + (long)sizeof(_BitInt(8)) + (long)sizeof(_BitInt(9)) + (long)sizeof(unsigned _BitInt(17)) + (long)sizeof(_BitInt(33)) + (long)sizeof(_BitInt(64)) +
        (long)sizeof(_BitInt(65)) + (long)_Alignof(_BitInt(65)) + (long)_Alignof(unsigned _BitInt(128)) + (long)_Alignof(_BitInt(31));
    return r;
}

static long mixed(long x)
{
    long r = 0;
    for (long i = -40; i < 40; i += 1)
    {
        unsigned _BitInt(37) a;
        _BitInt(9) b;
        _BitInt(100) c;
        unsigned _BitInt(127) d;
        _BitInt(2) e;
        unsigned _BitInt(128) f;
        int o = __builtin_add_overflow((int)(i * x * 1000003), (long)(i << 33), &a);
        o = o * 2 + __builtin_mul_overflow((short)(i * 7), (unsigned char)(x + i), &b);
        o = o * 2 + __builtin_sub_overflow((__int128)i << 90, (long)x, &c);
        o = o * 2 + __builtin_mul_overflow((unsigned long)i * 0x9e3779b97f4a7c15ul, (__int128)x << 60, &d);
        o = o * 2 + __builtin_add_overflow(i, x, &e);
        o = o * 2 + __builtin_mul_overflow(~0ul - (unsigned long)(i * i), (unsigned long)(x - i) * 0xfffffffffffful, &f);
        unsigned __int128 wf = f;
        unsigned __int128 wc = (unsigned __int128)c;
        unsigned __int128 wd = d;
        r = r * 31 + o + (long)a + (long)b + (long)wc + (long)(wc >> 64) + (long)wd + (long)(wd >> 64) + (long)e + (long)wf + (long)(wf >> 64);
    }
    return r;
}

// Signed operands' sums, differences and products into an unsigned _BitInt(128), at the edges of each.
static int unsigned_128(int id, __int128 a, __int128 b, unsigned long* low, unsigned long* high)
{
    unsigned _BitInt(128) d;
    int o = id == 0 ? __builtin_add_overflow(a, b, &d) : id == 1 ? __builtin_sub_overflow(a, b, &d) : __builtin_mul_overflow(a, b, &d);
    unsigned __int128 w = d;
    *low = (unsigned long)w;
    *high = (unsigned long)(w >> 64);
    return o;
}
static long edges(long x)
{
    static const __int128 edges[] = { 0, 1, -1, 2, -2, 3, ((__int128)1 << 64), -((__int128)1 << 64), (__int128)(((unsigned __int128)1 << 127) - 1), -(__int128)(((unsigned __int128)1 << 127) - 1) - 1,
                                      (__int128)1 << 126, -((__int128)1 << 126), ((__int128)1 << 63) + 5, 0x7fffffffffffffffl, (__int128)(((unsigned __int128)1 << 127) - 1) / 3 };
    long r = x;
    for (int i = 0; i < 15; i += 1)
    {
        for (int j = 0; j < 15; j += 1)
        {
            for (int id = 0; id < 3; id += 1)
            {
                unsigned long low = 0;
                unsigned long high = 0;
                const int o = unsigned_128(id, edges[i] + (x & 1), edges[j], &low, &high);
                r = r * 31 + o * 1000003 + (long)low + (long)high * 7;
            }
        }
    }
    return r;
}

long run(long x)
{
    static const int widths[] = { 1, 2, 7, 8, 9, 15, 16, 17, 31, 32, 33, 37, 63, 64, 65, 100, 127, 128 };
    long r = objects(x) * 7 + mixed(x) * 3 + edges(x);
    unsigned long state = 0x9e3779b97f4a7c15ul ^ (unsigned long)x;
    for (int i = 0; i < 18; i += 1)
    {
        for (int s = 0; s < 2; s += 1)
        {
            for (int k = 0; k < 24; k += 1)
            {
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
                const int shift = (int)(state & 127);
                __int128 a = (__int128)(long)state >> (shift & 63);
                __int128 b = ((__int128)(long)(state * 0x2545f4914f6cdd1dul)) << (shift >> 1);
                if (k & 1)
                {
                    a = (__int128)(long)(state >> 59) - 16;
                }
                unsigned long value = 0;
                const int overflow = overflow_into(k % 3, a, b, widths[i], s, &value);
                r = r * 31 + overflow * 7 + (long)value;
            }
        }
    }
    return r;
}
