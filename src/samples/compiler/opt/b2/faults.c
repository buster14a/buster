// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// B2's operation shapes for wf_opt_b2_test --every-fault (#5834): every fault class of src/tests/compiler/opt/b2_faults.c has a
// site here, and the functions with a comment about K-Match or K-RA are wrong outputs that the checker found.
int global_count;
long global_sum;
int* pick(int which);
int consume(int a, int b, int c, int d, int e, int f, int g, int h);
long mix(long a, long b);

// K-Match wrote the immediate over the symbol of a read-modify-write of a global, whose one aux word both need.
void rmw_global(int by)
{
    global_count += 5;
    global_count &= 63;
    global_sum -= 7;
    global_sum += by;
}

int read_globals(void)
{
    const int old = global_count;
    global_count = (int)global_sum;
    return old;
}

// K-RA left the address, which the call returned in rax, there for cmpxchg.
int cas_address_in_rax(int expected, int desired)
{
    int* const p = pick(expected);
    __atomic_compare_exchange_n(p, &expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

// Loop-carried phis that swap, an indexed load and store, and a spilled accumulator across a call.
long loops(long* restrict to, const long* from, long n, long step)
{
    long a = 1;
    long b = 2;
    long sum = 0;
    for (long i = 0; i < n; i += 1)
    {
        const long t = a - b;
        a = b + from[i];
        b = t;
        to[i] = a * step - from[n - i];
        sum += mix(a, b) / (step + 3) + sum % (n + 1);
    }
    return sum + a - b;
}

// Loop-carried parallel swap directly on the back-edge block (Homes IR back-edge move site).
long swap_back(long a, long b, long n)
{
    while (n > 0)
    {
        const long t = a;
        a = b;
        b = t;
        n -= 1;
    }
    return a - b;
}

// More live values than registers: reloads, spill stores, folded spills and register-saved moves.
long pressure(long a, long b, long c, long d, long e, long f, long g, long h)
{
    long s = 0;
    for (long i = 0; i < a; i += 1)
    {
        const long p = a + b * i;
        const long q = c - d * i;
        const long r = e ^ (f + i);
        const long t = g - h;
        const long u = a * c + i;
        const long v = b * d - i;
        const long w = e * g ^ i;
        const long x = f * h + p;
        s += (p ^ q) + (r - t) * (u & v) - (w | x);
        s ^= a - s;
        s = s < p ? s - q : s + r * w;
        s += mix(s, p) + q + r + t + u + v + w + x;
    }
    return s + a + b + c + d + e + f + g + h;
}

int choose(int kind, int a, int b, double x, double y)
{
    int r = a;
    char local[24];
    local[kind & 7] = (char)b;
    local[8] = 3;
    switch (kind)
    {
        case 0: r = a + b; break;
        case 1: r = a - b; break;
        case 2: r = consume(a, b, kind, a - b, b - a, a + 1, b + 2, kind - 1); break;
        case 3: r = x < y ? a : b; break;
        case 4: r = (int)(x * y - x); break;
        default: r = local[a & 7] + local[8]; break;
    }
    return r > b ? r - 1 : r + b;
}

// What B2 says of an operation beside its registers (#5829): a variadic call's vector registers and its narrow arguments'
// signs, an aggregate's classes, frame objects and copies, the order of a comparison that a NaN decides, __int128 and
// long double.
struct pair
{
    double low;
    long high;
};
struct block
{
    long word[6];
};
int print(const char* format, ...);
struct pair swap(struct pair p, signed char bias, unsigned short scale);
struct block fill(int with);

long aggregates(struct pair p, const struct block* from, struct block* to, signed char bias, unsigned short scale)
{
    struct block zero = { { 0 } };
    const struct pair q = swap(p, bias, scale);
    *to = *from;
    zero = fill((int)q.high);
    return print("%g %d", q.low, bias) + zero.word[1];
}

int ordered(double a, double b, float c)
{
    return (a < b) + 2 * (a >= b) + 4 * (a == b) + 8 * (c != 1.5f);
}

long wide(__int128 a, __int128 b, long double c)
{
    return (long)((a + b) >> 3) + (long)(c * 2);
}

// Every register is live at an operation that needs three more, and at a switch, after which nothing can give one back
// (#5946): K-RA lost a live value in both.
#define LIVE                                                                                              \
    long a = q[0], b = q[1], c = q[2], d = q[3], e = q[4], f = q[5], g = q[6], h = q[7];                 \
    long j = q[8], k = q[9], l = q[10], m = q[11], o = q[12], r = q[13], s = q[14], t = q[15];           \
    for (; n > 0; n--)                                                                                    \
    {                                                                                                     \
        a += b, b ^= c, c += d, d ^= e, e += f, f ^= g, g += h, h ^= j;                                 \
        j += k, k ^= l, l += m, m ^= o, o += r, r ^= s, s += t, t ^= a;                                 \
    }

void pressed_store(long* p, long i, long v, long n, long* q)
{
    LIVE
    p[i] = v;
    q[0] = a, q[1] = b, q[2] = c, q[3] = d, q[4] = e, q[5] = f, q[6] = g, q[7] = h;
    q[8] = j, q[9] = k, q[10] = l, q[11] = m, q[12] = o, q[13] = r, q[14] = s, q[15] = t;
}

long pressed_switch(long n, long* q, int w)
{
    LIVE
    switch (w)
    {
        case 1: a += 5; break;
        case 2: b -= 7; break;
        case 3: c *= 3; break;
        case 4: d ^= 9; break;
        case 5: e += 11; break;
    }
    return a + 3 * b + 5 * c + 7 * d + 9 * e + 11 * f + 13 * g + 15 * h + 17 * j + 19 * k + 21 * l + 23 * m + 25 * o + 27 * r + 29 * s + 31 * t;
}

unsigned long rotates(unsigned int x, unsigned long y, unsigned int n)
{
    const unsigned int a = (x << 7) | (x >> 25);
    const unsigned int b = (a >> 11) ^ (a << 21);
    const unsigned int c = __builtin_rotateleft32(b, n);
    const unsigned long d = (y << 13) + (y >> 51);
    return (unsigned long)c ^ __builtin_rotateright64(d, n);
}

typedef int v4si __attribute__((vector_size(16)));
typedef unsigned long long v2du __attribute__((vector_size(16)));

v4si vec_shifts(v4si a, v2du b)
{
    v4si l = a << 3;
    v4si r = a >> 5;
    v2du q = b >> 7;
    return l + r + (v4si)q;
}

// Ranked frame with multiple live static locals (> 80 bytes), keeping two dynamically indexed
// arrays in the frame alongside promoted aggregates (#6314, #6315).
long ranked_frame(long x, long y)
{
    char cold[160];
    long hot[4];
    struct pair a = { (double)x, y };
    struct pair b = { (double)y, x };
    long h0 = x + 1;
    long h1 = y + 2;
    long h2 = x ^ y;
    long h3 = x - y;
    cold[x & 127] = (char)y;
    hot[x & 3] = h0 + h1;
    hot[(x + 1) & 3] = h2 ^ h3;
    b = a;
    int* const p = pick((int)x);
    *p = (int)(h0 + h1 + h2 + h3 + b.high + cold[y & 127] + hot[y & 3]);
    return h0 + h1 + h2 + h3 + a.high + b.high + (long)cold[0] + (long)cold[159] + hot[0] + hot[3];
}

// Functions returning an aggregate that can reach their end without return (#6215): both in-memory and in-register results
// keep their ABI class on the fallthrough undef return.
struct block fallthrough_block(int x)
{
    if (x)
    {
        return fill(x);
    }
    global_count += 1;
}

struct pair fallthrough_pair(int x)
{
    if (x)
    {
        return (struct pair){ (double)x, (long)x };
    }
    global_sum += 1;
}

// Constant-operand MUL+ADD folded to LEA after a dead branch (#7260): exercises B2_FAULT_MATCH_LEA_SCALE and
// B2_FAULT_MATCH_LEA_DISP on a two-constant product.
int dead_branch_lea_const(void)
{
    int base = 3;
    if (0)
    {
        (void)(base + 1);
    }
    return base * 3 + 2;
}
