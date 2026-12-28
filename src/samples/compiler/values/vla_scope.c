// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The storage of arrays of variable length (#5560): each has its own bytes, and they are given back on every way out of its
// scope, which the functions here take 20,000 times. vs_far is how far below the first array the lowest one was.
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

int sprintf(char* out, const char* format, ...);

struct VsFive
{
    long x[5];
};
struct VsOne
{
    int n;
};

long vs_far;
static uintptr_t vs_first;
static int vs_calls;

static void vs_mark(void* array)
{
    const uintptr_t p = (uintptr_t)array;
    vs_first = vs_first ? vs_first : p;
    vs_far = (long)(vs_first - p) > vs_far ? (long)(vs_first - p) : vs_far;
}

static __attribute__((noinline)) int vs_one(int x)
{
    vs_calls++;
    return x;
}

// The guard, the callee-saved registers and the return address are above the array.
long vs_fill(int n)
{
    long guard = 0x1111111111111111L;
    char a[n];
    memset(a, 0xab, n);
    long s = 0;
    for (int i = 0; i < n; i++)
    {
        s += (unsigned char)a[i];
    }
    return s + guard + (long)sizeof a;
}

int vs_loops(int n)
{
    int r = 0;
    for (int i = 0; i < 20000; i++)
    {
        char a[n + i % 7];
        a[0] = i;
        a[n - 1] = 1;
        vs_mark(a);
        if (i % 3 == 0)
        {
            continue;
        }
        char b[n];
        b[0] = 2;
        if (i % 5 == 0)
        {
            int c[n];
            c[n - 1] = i;
            r += c[n - 1];
            continue;
        }
        if (i == 19990)
        {
            break;
        }
        r += a[0] + b[0];
    }
    int i = 0;
    while (i < 20000)
    {
        long a[n];
        a[1] = i++;
        vs_mark(a);
        if (i & 1)
        {
            continue;
        }
        {
            short q[i % 9 + 1];
            q[0] = 3;
            if (i & 2)
            {
                continue;
            }
            r += q[0];
        }
    }
    do
    {
        int a[n];
        a[0] = i--;
        vs_mark(a);
        switch (a[0] & 3)
        {
            case 0:
            {
                char z[n];
                z[0] = 4;
                r += z[0];
                break;
            }
            case 1:
            {
                char z[n * 2];
                z[1] = 1;
                if (a[0] & 8)
                {
                    break;
                }
                r += z[1];
            }
            default:
                r++;
        }
    } while (i > 0);
    return r;
}

int vs_gotos(int n)
{
    int r = 0;
    int k = 0;
again:
{
    char a[n * 100];
    vs_mark(a);
    a[n * 100 - 1] = 1;
    if (k++ < 20000)
    {
        goto again;
    }
    r += a[n * 100 - 1];
}
    k = 0;
    {
        int m = 3;
back:;
        int b[n * 50];
        vs_mark(b);
        b[0] = k;
        r += b[0] & 1;
        if (k++ < 20000)
        {
            goto back;
        }
        if (k < 30000)
        {
            long c[n];
            c[0] = k;
            k++;
            if (k == 25000)
            {
                goto out;
            }
            goto back;
        }
        r += m;
    }
out:
    return r + k;
}

// Both arrays start again at each jump.
int vs_pair(void)
{
    int n = 0;
    int r = 0;
again:;
    int x[n % 1000 + 1];
    x[0] = 1;
    x[n % 1000] = 2;
    vs_mark(x);
    n++;
    int y[n % 1000 + 1];
    y[0] = 1;
    y[n % 1000] = 2;
    vs_mark(y);
    r += x[0] + y[0];
    if (n < 20000)
    {
        goto again;
    }
    return r;
}

// Every label is in the array's scope.
int vs_computed(int n)
{
    static void* const to[] = { &&x, &&y, &&z };
    int s[n * 40];
    int r = 0;
    int i = 0;
    s[0] = 5;
    vs_mark(s);
    goto* to[0];
x:
    r += s[0];
    if (i++ < 20000)
    {
        goto* to[1];
    }
    goto* to[2];
y:
    r ^= i;
    goto* to[0];
z:
    return r;
}

int vs_return(int n)
{
    for (;;)
    {
        int a[n];
        a[0] = n;
        {
            char b[n];
            b[0] = 1;
            if (n > 3)
            {
                return a[0] * 2 + b[0];
            }
        }
        n++;
    }
}
double vs_double(int n)
{
    double a[n];
    for (int i = 0; i < n; i++)
    {
        a[i] = i;
    }
    if (n > 4)
    {
        return a[4];
    }
    return a[0] - 1;
}
struct VsFive vs_struct(int n)
{
    struct VsFive a[n];
    memset(a, 1, sizeof a);
    a[n - 1].x[2] = 77;
    return a[n - 1];
}
int vs_depth(int n, int k)
{
    char a[n + k];
    a[n + k - 1] = k;
    int r = k > 0 ? vs_depth(n, k - 1) : 0;
    return r + a[n + k - 1];
}

// In statement expressions, whose value may be in the array.
int vs_values(int n)
{
    int r = 0;
    for (int i = 0; i < 20000; i++)
    {
        r += ({
            int a[n];
            vs_mark(a);
            a[0] = i;
            a[n - 1] = 1;
            a[0] + a[n - 1];
        }) * 2 +
             i;
        r -= ({
            struct VsFive b[n];
            vs_mark(b);
            b[1].x[1] = i;
            b[1];
        }).x[1];
        r += i + ({
            char a[n];
            a[1] = 3;
            vs_mark(a);
            if (i == 19999)
            {
                goto out;
            }
            ({
                short z[a[1]];
                z[2] = 1;
                z[2] + a[1];
            });
        });
        r ^= ({
            double d[n];
            d[1] = 2.5;
            vs_mark(d);
            d[1];
        }) > 2;
    }
out:
    return r;
}

// Beside arguments on the stack.
int vs_arguments(char* out, int n)
{
    long a[n];
    for (int i = 0; i < n; i++)
    {
        a[i] = i;
    }
    return sprintf(out, "%ld %ld %ld %ld %ld %ld %ld %ld %d", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], ({
        char q[n];
        vs_mark(q);
        sprintf(q, "%d", 1234);
        (int)strlen(q);
    }));
}

int vs_conditions(int n)
{
    int i = 0;
    int r = 0;
    while (({
        int a[n];
        a[0] = i;
        a[0];
    }) < 5)
    {
        int b[i + 1];
        b[i] = i;
        r += b[i];
        i++;
    }
    do
    {
        char x[i];
        x[i - 1] = 1;
        r += x[i - 1];
    } while (({
        short y[2 * i];
        y[1] = --i;
        y[1] > 0;
    }));
    for (; ({
             char z[n];
             z[n - 1] = i++;
             z[n - 1] < 4;
         });)
    {
        r++;
    }
    r += r > 3 ? ({
        int a[n];
        a[1] = 8;
        a[1];
    })
               : ({
                     char b[n];
                     b[2] = 9;
                     b[2];
                 });
    return r;
}

// In a for statement's first clause, whose scope ends with the statement.
int vs_clause(int n)
{
    int r = 0;
    for (int k = 0; k < 20000; k++)
    {
        for (int a[n], i = 0; i < 3; i++)
        {
            a[i] = i + k % 5;
            vs_mark(a);
            if (i == 1)
            {
                continue;
            }
            r += a[i];
            char b[n];
            b[0] = 1;
            r += b[0];
            if (k % 7 == 3)
            {
                break;
            }
        }
        // Both statements end at the same token.
        for (int a[n], i = 0; i < 2; i++)
            for (int b[n], j = 0; j < 2; j++)
                if (j)
                {
                    a[i] = b[0] + i;
                    r += a[i] + a[0];
                }
                else
                {
                    b[0] = j + 7;
                    vs_mark(b);
                }
        for (int a[n], i = 0; i < 2; i++)
            for (int j = 0; j < 2; j++)
                if (i)
                    r += a[j];
                else
                    a[j] = j + 3;
        if (k & 1)
            for (int a[n], i = 0;; i++)
            {
                a[0] = i;
                if (i > 2)
                {
                    goto out;
                }
                r += a[0];
            }
        else
            for (long a[n], i = 0; i < 1; i++)
                do
                {
                    a[1] = i;
                    r += a[1];
                } while (i > 5);
    out:
        r += k & 3;
    }
    return r;
}

// No block around these ends the arrays' scopes.
int vs_unbraced(int n)
{
    int r = 0;
    int k = 0;
    while (k++ < 20000)
        for (int a[n], i = 0; i < 2; i++)
        {
            a[i] = i;
            vs_mark(a);
            r += a[i];
            if (k % 3 == i)
            {
                break;
            }
        }
    do
        if (k & 1)
            for (long a[n], i = 0; i < 2; i++)
                for (char b[n], j = 0; j < 2; j++)
                    r += (a[i] = b[j] = j) + i;
        else
            for (short a[n], i = 0; i < 2; i++)
            {
                vs_mark(a);
                a[1] = i;
                r += a[1];
            }
    while (k-- > 0);
    return r;
}

int vs_switch(int n)
{
    int r = 0;
    for (int i = 0; i < 9; i++)
    {
        switch (i)
        {
            case 0:
            case 3:
            {
                int a[n];
                a[0] = i;
                r += a[0];
                if (i)
                {
                    break;
                }
            }
            case 1:
            {
                int b[i + 1];
                b[i] = 2;
                r += b[i];
                continue;
            }
            default:
            {
                long c[n], *d = c;
                d[1] = i;
                if (i == 7)
                {
                    goto end;
                }
                r += c[1];
            }
        }
    }
end:
    return r;
}

// Called in a loop, with arrays of its own.
static inline __attribute__((always_inline)) int vs_inline(int n)
{
    long v[n];
    {
        int w[n];
        w[0] = n;
        v[0] = w[0];
        vs_mark(w);
        if (n == 5)
        {
            return v[0] * 2;
        }
    }
    return v[0];
}

int vs_inlined(int n)
{
    int r = 0;
    for (int i = 0; i < 20000; i++)
    {
        char a[n];
        a[0] = 1;
        r += vs_inline(5) + vs_inline(6) + a[0];
    }
    return r;
}

static void vs_clean(int* p) { vs_calls += *p; }

// A cleanup variable's calls run between the releases.
int vs_cleanup(int n)
{
    vs_calls = 0;
    for (int i = 0; i < 20000; i++)
    {
        __attribute__((cleanup(vs_clean))) int c = i & 7;
        int a[n];
        a[0] = i;
        vs_mark(a);
        __attribute__((cleanup(vs_clean))) int d = 10;
        char b[n];
        b[0] = 1;
        if (i % 3 == 1)
        {
            continue;
        }
        if (i == 19998)
        {
            return a[0] + b[0];
        }
    }
    return 0;
}

int vs_call_count(void) { return vs_calls; }

static int vs_order;

static void vs_record(int* p)
{
    vs_order = vs_order * 10 + *p;
}

// A jump to a sibling at the same depth ends only the inner scopes. Another jump leaves
// all of them. The releases between calls must keep a and b live until the second jump.
int vs_siblings(int n)
{
    vs_order = 0;
    int sum = 0;
    {
        __attribute__((cleanup(vs_record))) int first = 1;
        int a[n], b[n];
        a[0] = 4;
        b[n - 1] = 5;
        __attribute__((cleanup(vs_record))) int second = 2;
        {
            int c[n], d[n];
            __attribute__((cleanup(vs_record))) int third = 3;
            int e[n], f[n];
            c[0] = d[0] = e[0] = f[0] = n;
            sum = c[0] + d[0] + e[0] + f[0];
            if (n > 1)
            {
                goto sibling;
            }
            goto out;
        }
        {
        sibling:;
            int g[n];
            g[n - 1] = 9;
            sum += a[0] + b[n - 1] + g[n - 1] + vs_order;
            goto out;
        }
    }
out:
    return vs_order * 100 + sum;
}

// Twenty in one scope and eleven more inside it.
int vs_many(int n)
{
    int r = 0;
    char a0[n], a1[n], a2[n], a3[n], a4[n], a5[n], a6[n], a7[n], a8[n], a9[n];
    char b0[n], b1[n], b2[n], b3[n], b4[n], b5[n], b6[n], b7[n], b8[n], b9[n];
    {
        char c0[n], c1[n], c2[n], c3[n], c4[n], c5[n], c6[n], c7[n], c8[n], c9[n], d0[n];
        c0[0] = d0[1] = 4;
        r += c0[0] + d0[1];
    }
    a0[0] = b9[n - 1] = 3;
    return r + a0[0] + b9[n - 1];
}

// Sizes read while other values are live.
int vs_live(int n, void* v)
{
    int r = 1;
    long k = 3;
    r = r + k * (*(int(*)[vs_one(n)])v)[1] + k * sizeof(int[vs_one(n)][vs_one(2)]) +
        ((int(*)[n])v)[2][1] * (k + n * sizeof(char[vs_one(n) + 1]));
    r += vs_one(3) * (int)sizeof(char[vs_one(n)]) - vs_one(4) * ((char(*)[vs_one(n)])v + k - (char(*)[n])v);
    int(*p)[n] = v, (*q)[n] = p + 2;
    r += (q - p) * k + (p < q) + p[1][vs_one(1)] * (q[-1][0] + *p[2]);
    p += k - 1;
    r += p == q;
    p -= vs_one(1);
    r += (*p)[2];
    r = r * 2 + (n > 3 ? p : q)[0][1];
    r += (vs_one(1), p)[0][0];
    r += sizeof *(vs_one(0) ? p : q);
    return r;
}
