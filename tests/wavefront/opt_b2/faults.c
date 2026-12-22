// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// B2's operation shapes for wf_opt_b2_test --every-fault (#5834): every fault class of tools/wavefront/wf_opt_b2_faults.c has a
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
