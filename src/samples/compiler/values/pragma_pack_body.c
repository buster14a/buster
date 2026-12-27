// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A #pragma pack inside a struct body (#5430): the struct keeps the pack value in effect at its opening brace, as
// clang does; the change applies to structs opened after it, and push/pop still update the stack in source order.
// Sizes, alignments and offsets are compared through constants and through member stores in code.
#include <stddef.h>
#include <string.h>

// Pack set inside the body: A keeps the default packing.
struct PkA
{
    char c;
#pragma pack(push, 1)
    int i;
};
#pragma pack(pop)

// Opened after the pop: the default packing again.
struct PkB
{
    char c;
    int i;
};

// pack(N) without push inside the body: PkC keeps the default, PkD (opened later) takes 2.
struct PkC
{
    char c;
#pragma pack(2)
    int i;
    double d;
};
struct PkD
{
    char c;
    int i;
    double d;
};
#pragma pack()

// Push and pop inside the body of a struct opened under pack(2).
#pragma pack(push, 2)
struct PkE
{
    char c;
#pragma pack(push, 1)
    int i;
#pragma pack(pop)
    char d;
    double e;
};
#pragma pack(pop)

// A pop inside the body: PkF keeps pack(1), PkG (opened after) the default.
#pragma pack(push, 1)
struct PkF
{
    char c;
#pragma pack(pop)
    int i;
};
struct PkG
{
    char c;
    int i;
};

// Nested structs opened before and after the pragma.
struct PkOuter
{
    char c;
    struct PkN1
    {
        char a;
        int b;
    } n1;
#pragma pack(push, 1)
    struct PkN2
    {
        char a;
        int b;
    } n2;
    char d;
    int t;
};
#pragma pack(pop)

// A pragma inside a nested body: the nested struct and the outer one keep their opening packing, a struct nested
// after it takes the new value.
struct PkOuter2
{
    char c;
    struct PkN3
    {
        char a;
#pragma pack(push, 1)
        int b;
    } n3;
    char d;
    struct PkN4
    {
        char a;
        int b;
    } n4;
    int t;
};
#pragma pack(pop)

// Bit-fields after a pragma inside the body.
struct PkBf
{
    char c;
#pragma pack(push, 1)
    int x : 4;
    int y : 30;
    short s;
};
#pragma pack(pop)

// A union.
union PkU
{
    char c[5];
#pragma pack(push, 1)
    int i;
};
#pragma pack(pop)

// An anonymous struct member opened after the pragma.
struct PkAnon
{
    char c;
#pragma pack(push, 1)
    struct
    {
        char a;
        int b;
    };
    int t;
};
#pragma pack(pop)

#define PK_LAYOUT(T, m1, m2) sizeof(T), _Alignof(T), offsetof(T, m1), offsetof(T, m2)

const unsigned long pk_layout[] = {
    PK_LAYOUT(struct PkA, c, i),
    PK_LAYOUT(struct PkB, c, i),
    PK_LAYOUT(struct PkC, i, d),
    PK_LAYOUT(struct PkD, i, d),
    PK_LAYOUT(struct PkE, i, e),
    PK_LAYOUT(struct PkF, c, i),
    PK_LAYOUT(struct PkG, c, i),
    PK_LAYOUT(struct PkN1, a, b),
    PK_LAYOUT(struct PkN2, a, b),
    PK_LAYOUT(struct PkOuter, n2, t),
    PK_LAYOUT(struct PkOuter, n1, d),
    PK_LAYOUT(struct PkN3, a, b),
    PK_LAYOUT(struct PkN4, a, b),
    PK_LAYOUT(struct PkOuter2, n4, t),
    PK_LAYOUT(struct PkOuter2, n3, d),
    PK_LAYOUT(struct PkBf, c, s),
    PK_LAYOUT(union PkU, c, i),
    PK_LAYOUT(struct PkAnon, b, t),
};

unsigned long pk_layout_count(void)
{
    return sizeof(pk_layout) / sizeof(pk_layout[0]);
}

// Member stores in code: the bytes must land where clang puts them.
unsigned long pk_store_a(unsigned char* out)
{
    struct PkA v;
    memset(&v, 0xee, sizeof(v));
    v.c = 1;
    v.i = 0x05040302;
    memcpy(out, &v, sizeof(v));
    return sizeof(v);
}

unsigned long pk_store_outer(unsigned char* out)
{
    struct PkOuter v;
    memset(&v, 0xee, sizeof(v));
    v.c = 1;
    v.n1.a = 2;
    v.n1.b = 0x06050403;
    v.n2.a = 7;
    v.n2.b = 0x0b0a0908;
    v.d = 12;
    v.t = 0x100f0e0d;
    memcpy(out, &v, sizeof(v));
    return sizeof(v);
}

unsigned long pk_store_outer2(unsigned char* out)
{
    struct PkOuter2 v;
    memset(&v, 0xee, sizeof(v));
    v.c = 1;
    v.n3.a = 2;
    v.n3.b = 0x06050403;
    v.d = 7;
    v.n4.a = 8;
    v.n4.b = 0x0c0b0a09;
    v.t = 0x100f0e0d;
    memcpy(out, &v, sizeof(v));
    return sizeof(v);
}

unsigned long pk_store_bf(unsigned char* out)
{
    struct PkBf v;
    memset(&v, 0, sizeof(v));
    v.c = 1;
    v.x = 5;
    v.y = 0x12345678;
    v.s = 0x0a09;
    memcpy(out, &v, sizeof(v));
    return sizeof(v);
}

// A struct in a function body with a pragma inside it.
unsigned long pk_local(unsigned char* out)
{
    struct PkL
    {
        char c;
#pragma pack(push, 1)
        int i;
    };
#pragma pack(pop)
    struct PkL v;
    memset(&v, 0xee, sizeof(v));
    v.c = 1;
    v.i = 0x05040302;
    memcpy(out, &v, sizeof(v));
    return sizeof(v) * 100u + _Alignof(struct PkL) * 10u + offsetof(struct PkL, i);
}
