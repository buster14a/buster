// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Requested alignment (#5571): `_Alignas` and `aligned` on members (leading, inside the specifiers, after the
// declarator, on a nested struct member, under `#pragma pack` and in a packed struct), on typedefs (and the typedefs
// and pointers made from them), on globals, static locals, thread-local objects and locals, and the natural alignment
// of over-aligned struct types. Each function reports through emit; the values suite compares the values with clang's. An
// object's report is its address modulo its alignment, 0 when it is placed right.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef void (*RaEmit)(const char* name, unsigned long value);

typedef int ra_i32a __attribute__((aligned(32)));
typedef ra_i32a ra_i32b;
typedef ra_i32a* ra_pi32;

struct RaLead
{
    char c;
    _Alignas(32) int x;
    char d;
};

struct RaArr
{
    char c;
    _Alignas(16) char v[16];
};

struct RaTd
{
    char c;
    ra_i32b y;
    ra_pi32 p;
    char tail;
};

struct RaAfter
{
    char c;
    int x __attribute__((aligned(16)));
};

struct RaSpec
{
    char c;
    const _Alignas(16) char v[3];
};

struct RaType
{
    char c;
    _Alignas(double) char d;
    char e;
};

struct RaZero
{
    char c;
    _Alignas(0) int z;
};

struct RaNested
{
    char c;
    _Alignas(32) struct
    {
        int a;
    } in;
};

struct RaBare
{
    char c;
    __attribute__((aligned)) char k;
};

union RaUnion
{
    char c;
    _Alignas(64) char d;
};

#pragma pack(push, 1)
struct RaPack
{
    char c;
    int x __attribute__((aligned(4)));
};
#pragma pack(pop)

struct __attribute__((packed)) RaPacked
{
    char c;
    _Alignas(8) int x;
};

struct __attribute__((aligned(64))) RaLine
{
    int v;
};

static _Alignas(64) char ra_g_small[3];
static _Alignas(4096) int ra_g_page = 5;
static char ra_g_pad = 1;
static struct RaLine ra_g_line;
static int ra_g_attr __attribute__((aligned(256))) = 1;
static ra_i32a ra_g_td = 9;
static _Alignas(32) const float ra_g_ro[3] = { 1.0f, 2.0f, 3.0f };
static struct RaLine ra_g_lines[3];
static _Thread_local _Alignas(128) char ra_t_bss[3];
static _Thread_local _Alignas(64) int ra_t_data = 7;

#define RA_OFF(e, T, m) e(#T "." #m, (unsigned long)offsetof(T, m))
#define RA_TYPE(e, T)                                       \
    do                                                      \
    {                                                       \
        e("sizeof " #T, (unsigned long)sizeof(T));          \
        e("alignof " #T, (unsigned long)_Alignof(T));       \
    } while (0)
#define RA_MOD(e, p, a) e("mod " #p, (unsigned long)((uintptr_t)(p) % (a)))

void ra_layout(RaEmit e)
{
    RA_OFF(e, struct RaLead, x);
    RA_OFF(e, struct RaLead, d);
    RA_TYPE(e, struct RaLead);
    RA_OFF(e, struct RaArr, v);
    RA_TYPE(e, struct RaArr);
    RA_OFF(e, struct RaTd, y);
    RA_OFF(e, struct RaTd, p);
    RA_OFF(e, struct RaTd, tail);
    RA_TYPE(e, struct RaTd);
    RA_OFF(e, struct RaAfter, x);
    RA_TYPE(e, struct RaAfter);
    RA_OFF(e, struct RaSpec, v);
    RA_TYPE(e, struct RaSpec);
    RA_OFF(e, struct RaType, d);
    RA_OFF(e, struct RaType, e);
    RA_TYPE(e, struct RaType);
    RA_OFF(e, struct RaZero, z);
    RA_TYPE(e, struct RaZero);
    RA_OFF(e, struct RaNested, in);
    RA_TYPE(e, struct RaNested);
    RA_OFF(e, struct RaBare, k);
    RA_TYPE(e, struct RaBare);
    RA_TYPE(e, union RaUnion);
    RA_OFF(e, struct RaPack, x);
    RA_TYPE(e, struct RaPack);
    RA_OFF(e, struct RaPacked, x);
    RA_TYPE(e, struct RaPacked);
    RA_TYPE(e, ra_i32a);
    RA_TYPE(e, ra_i32b);
    RA_TYPE(e, ra_pi32);
}

void ra_globals(RaEmit e)
{
    static _Alignas(256) char s_bss[5];
    static char s_pad = 2;
    static _Alignas(128) int s_data = 3;
    RA_MOD(e, ra_g_small, 64);
    RA_MOD(e, &ra_g_page, 4096);
    RA_MOD(e, &ra_g_line, 64);
    RA_MOD(e, &ra_g_attr, 256);
    RA_MOD(e, &ra_g_td, 32);
    RA_MOD(e, ra_g_ro, 32);
    RA_MOD(e, ra_g_lines, 64);
    RA_MOD(e, ra_t_bss, 128);
    RA_MOD(e, &ra_t_data, 64);
    RA_MOD(e, s_bss, 256);
    RA_MOD(e, &s_data, 128);
    e("values", (unsigned long)(ra_g_page + ra_g_pad + ra_g_attr + ra_g_td + (int)ra_g_ro[2] + ra_t_data + s_pad + s_data));
}

// Locals: each frame is realigned to its largest local alignment, also when the function recurses, takes stack
// arguments (copied beside the realigned frame record) or returns a large aggregate.
typedef struct RaBig RaBig;
struct RaBig
{
    long a, b, c, d;
};

static int ra_recurse(RaEmit e, int n)
{
    char pad = (char)n;
    struct RaLine line = { n };
    ra_i32a td = n;
    _Alignas(32) double d = n;
    if (n == 0)
    {
        RA_MOD(e, &line, 64);
        RA_MOD(e, &td, 32);
        RA_MOD(e, &d, 32);
    }
    return n > 0 ? ra_recurse(e, n - 1) + line.v + td + (int)d + pad : 0;
}

static long ra_stack_args(RaEmit e, long a, long b, long c, long d, long f, long g, long h, RaBig big, long i)
{
    _Alignas(128) unsigned char buf[40];
    memset(buf, 3, sizeof(buf));
    RA_MOD(e, buf, 128);
    return a + b + c + d + f + g + h + big.a + big.d + i + buf[39];
}

static RaBig ra_big_return(RaEmit e, long x)
{
    _Alignas(512) char z[9];
    memset(z, 1, sizeof(z));
    RA_MOD(e, z, 512);
    RaBig out = { x, x + z[8], x + 2, x + 3 };
    return out;
}

void ra_locals(RaEmit e)
{
    char pad1 = 1;
    _Alignas(64) char small[5];
    char pad2 = 2;
    struct RaLine lines[2];
    small[0] = (char)(pad1 + pad2);
    RA_MOD(e, small, 64);
    RA_MOD(e, lines, 64);
    // Smaller than the 16 bytes that they ask for, between objects of 8 bytes.
    _Alignas(16) char tiny = 3;
    long eight = 4;
    int four __attribute__((aligned(16))) = 5;
    _Alignas(16) short two[1] = { 6 };
    RA_MOD(e, &tiny, 16);
    RA_MOD(e, &eight, 8);
    RA_MOD(e, &four, 16);
    RA_MOD(e, two, 16);
    e("tiny", (unsigned long)(tiny + eight + four + two[0]));
    e("recurse", (unsigned long)ra_recurse(e, 4));
    RaBig big = { 10, 20, 30, 40 };
    e("stack args", (unsigned long)ra_stack_args(e, 1, 2, 3, 4, 5, 6, 7, big, 8));
    RaBig r = ra_big_return(e, 100);
    e("big return", (unsigned long)(r.a + r.b + r.c + r.d + small[0]));
}
