// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// always_inline functions that are C17 inline definitions without an external one, so that every call is expanded, whose
// bodies close blocks and return early. Called in the scope of cleanup variables, whose functions run when their own scopes
// end, and with arrays of variable length of their own, which are given back at each call's end (#5560). Called also in blocks
// that have tags of their own, which stay when a block of the body ends (#6199).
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

// Each caller's block has a ScTag, a ScUnion and a ScEnum of its own, and the file has others. A read through a tag shows which one it
// stands for, and so do the sizes, and whether an enum has a sign: only one with a negative constant has one in clang and GCC.
struct ScTag
{
    char c[5];
};
union ScUnion
{
    char c[7];
};
enum ScEnum
{
    SC_E = 11,
};

#define SC_TAGS(v) printf(" %d,%d,%d,%d", (int)((struct ScTag*)&(v))->last, (int)sizeof(struct ScTag), (int)sizeof(union ScUnion), ((enum ScEnum)-1 < 0) * 1000 + SC_E)

inline __attribute__((always_inline)) int sc_length(const char* s)
{
    int n = 0;
    while (s[n] != 0)
    {
        n++;
    }
    return n;
}

// It has no tag, and its calls are in blocks of its own.
inline __attribute__((always_inline)) int sc_calls_in_blocks(int n)
{
    int r = 0;
    for (int i = 0; i < 2; i++)
    {
        r += sc_blocks(n + i);
        {
            r += sc_length("ab");
        }
    }
    return r;
}

// It has the callers' tags, in two blocks, around its own calls, and the file's outside them.
inline __attribute__((always_inline)) int sc_own_tags(int n)
{
    int r = (int)(sizeof(struct ScTag) + sizeof(union ScUnion)) + SC_E;
    {
        struct ScTag
        {
            long a[2];
            int last;
        } v = { { 1, 2 }, 3 };
        enum ScEnum
        {
            SC_E = 100,
        };
        r += sc_calls_in_blocks(n);
        {
            union ScUnion
            {
                long a[4];
            };
            struct ScTag
            {
                char a, last;
            } w = { 4, 5 };
            r += sc_blocks(n) + ((struct ScTag*)&w)->last + (int)sizeof(union ScUnion);
        }
        r += ((struct ScTag*)&v)->last * 1000 + (int)sizeof(union ScUnion) + SC_E;
    }
    return r * 10 + (int)(sizeof(struct ScTag) + sizeof(union ScUnion)) + SC_E;
}

int sc_tags(int n)
{
    struct ScTag
    {
        long a;
        int last;
    } v = { 1, 20 };
    int r = sc_length("abcd");
    SC_TAGS(v);
    if (sc_blocks(n) > 0)
    {
        struct ScTag
        {
            long a[3];
            int last;
        } w = { { 1, 2, 3 }, 30 };
        union ScUnion
        {
            long a[5];
        };
        enum ScEnum
        {
            SC_E = -9,
            SC_F = 7,
        };
        r += sc_length("abc");
        SC_TAGS(w);
        r += sc_calls_in_blocks(n);
        SC_TAGS(w);
        r += sc_own_tags(n);
        SC_TAGS(w);
        printf(" %d", sc_blocks(sc_length("abcde")) + sc_own_tags((int)sizeof(struct ScTag)) + (int)sizeof(union ScUnion));
        SC_TAGS(w);
        while (sc_length("a") + r % 2 > 1)
        {
            SC_TAGS(w);
            r++;
        }
        for (int i = sc_blocks(1); i < sc_blocks(3) + sc_length("a"); i += sc_length("ab"))
        {
            struct ScTag
            {
                short a, last;
            } x = { 1, 40 };
            r += ({ const int k = sc_early(i); SC_TAGS(x); k + (int)sizeof(struct ScTag); });
            SC_TAGS(x);
        }
        r += ({ struct ScTag { char a[9], last; } y = { "", 50 }; const int k = sc_calls_in_blocks(n); SC_TAGS(y); k; });
        SC_TAGS(w);
    }
    SC_TAGS(v);
    printf("\n");
    return r;
}
