// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// always_inline functions that are C17 inline definitions without an external one, so that every call is expanded, whose
// bodies close blocks and return early. Called in the scope of cleanup variables, whose functions run when their own scopes
// end, and with arrays of variable length of their own, which are given back at each call's end (#5560).
int printf(const char* format, ...);
void sc_prototype(int n, int a[n][n], int b[n++]); // which has nothing to do with the bodies below

static void sc_done(int* p) { printf("[%d]", *p); }

inline __attribute__((always_inline)) int sc_block(int n)
{
    {
        n++;
    }
    return n;
}
inline __attribute__((always_inline)) int sc_blocks(int n)
{
    if (n)
    {
        int q = n;
        {
            int z = q;
            n = z + 1;
        }
    }
    return n;
}
inline __attribute__((always_inline)) int sc_early(int n)
{
    if (n > 4)
    {
        {
            int z = n;
            if (z == 6)
            {
                return 1;
            }
        }
        return 2;
    }
    return 3;
}

int sc_nested(int n)
{
    int r = 0;
    {
        __attribute__((cleanup(sc_done))) int a = 1;
        {
            __attribute__((cleanup(sc_done))) int b = 2;
            {
                __attribute__((cleanup(sc_done))) int c = 3;
                r += sc_block(n) + sc_blocks(n);
                printf("%d ", r);
            }
            r += sc_early(n) * 10 + sc_early(n + 1) * 100;
            printf("%d ", r);
        }
        printf("out ");
    }
    printf("\n");
    return r;
}

int sc_loop(int n)
{
    int r = 0;
    for (int i = 0; i < n; i++)
    {
        __attribute__((cleanup(sc_done))) int c = i;
        r += sc_blocks(i);
        if (sc_early(i) == 2)
        {
            break;
        }
        if (sc_block(i) == 3)
        {
            continue;
        }
        printf("%d", r);
    }
    printf("\n");
    return r;
}

long sc_far;
__UINTPTR_TYPE__ sc_first;

void sc_mark(void* array)
{
    const __UINTPTR_TYPE__ p = (__UINTPTR_TYPE__)array;
    sc_first = sc_first ? sc_first : p;
    sc_far = (long)(sc_first - p) > sc_far ? (long)(sc_first - p) : sc_far;
}

struct ScFive
{
    long x[5];
};

inline __attribute__((always_inline)) int sc_array(int n)
{
    long v[n];
    v[0] = n;
    sc_mark(v);
    {
        int w[n];
        w[0] = n;
        v[0] += w[0];
    }
    return v[0];
}

inline __attribute__((always_inline)) double sc_arrays(int n)
{
    double v[n];
    v[n - 1] = n * 0.5;
    sc_mark(v);
    for (int i = 1; i < n; i++)
    {
        char w[i * 8];
        w[0] = i;
        if (w[0] == 4)
        {
            return v[n - 1];
        }
    }
    return v[n - 1] + 1;
}

inline __attribute__((always_inline)) struct ScFive sc_struct(int n)
{
    struct ScFive v[n];
    sc_mark(v);
    v[n - 1].x[2] = n;
    if (n == 3)
    {
        return v[2];
    }
    v[0].x[2] = -n;
    return v[0];
}

inline __attribute__((always_inline)) void sc_void(int n, long* out)
{
    long v[n];
    sc_mark(v);
    v[1] = n;
    *out += v[1];
    if (n == 4)
    {
        return;
    }
    *out += 1;
}

long sc_calls(int n)
{
    long r = 0;
    for (int i = 0; i < 20000; i++)
    {
        char a[n];
        a[0] = 1;
        r += sc_array(5) * 3 + sc_array(i % 7 + 1) * a[0] + (long)(sc_arrays(3) * 2) + (long)sc_arrays(6);
        r += sc_struct(3).x[2] * 10 + sc_struct(i % 5 + 4).x[2] + a[0];
        sc_void(i % 3 + 3, &r);
    }
    return r;
}

int sc_released(void) { return sc_far < 100000; }
