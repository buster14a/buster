// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types of record_layout.c and record_layout_main.c, which must lay them out alike (#6117, #6118, #6119).

#pragma once

// A struct defined inside a packed one: its members keep their places, the member itself loses its alignment.
struct __attribute__((packed)) RlNest
{
    struct
    {
        int x;
    } m;
    char c;
};

// The attribute between `struct` and `{` of an anonymous member.
struct RlAnon
{
    int a;
    struct __attribute__((packed))
    {
        int z;
    };
    int b;
};

struct __attribute__((packed)) RlDeep
{
    char first;
    struct
    {
        char inner;
        union
        {
            int x;
            long y;
        };
    };
    short s;
    struct
    {
        char o;
        int p;
    } arr[2];
    char last;
};

// Packed after the body: unnamed bit-fields, an aligned member and an anonymous struct of two members.
struct RlPost
{
    unsigned a : 3;
    int b : 30;
    struct
    {
        char c;
        int d;
    };
    int : 5;
    short e;
    _Alignas(4) char f;
    struct
    {
        char g;
        short h;
    };
} __attribute__((packed));

union RlUnnamed
{
    char c;
    long : 1;
};

union __attribute__((packed)) RlUnionBit
{
    int m : 1;
};

union RlUnionPost
{
    int b : 10;
    char c;
} __attribute__((__packed__));

struct RlQualified
{
    char c;
    const __attribute__((aligned(8))) struct
    {
        int z;
    };
    int d;
};

// Under `#pragma pack` bit-fields cross their units, and a packed one keeps its type's alignment up to the pragma's.
#pragma pack(push, 2)
struct RlPack2
{
    int a : 4;
    int b : 30;
    long c : 61;
    char d;
};
struct __attribute__((aligned(8))) RlPackAligned
{
    long x;
    char c;
};
#pragma pack(pop)

#pragma pack(push, 8)
union __attribute__((packed)) RlPack8
{
    int m : 3;
};
#pragma pack(pop)

struct RlInt
{
    int i;
};

// Attributes of one member: after the tag of a type defined before, after the declarator and after a bit-field.
struct RlMember
{
    char a;
    struct RlInt __attribute__((packed)) m;
    int b __attribute__((packed));
    char c : 3;
    int d : 7 __attribute__((aligned(4)));
    int e : 30 __attribute__((packed));
};

// `struct RlOther { ... };` inside a struct declares a type and no member.
struct RlTagged
{
    char c;
    struct RlInner
    {
        int z;
    } m;
    struct RlOther
    {
        int q;
    };
    char d;
};

typedef int RlInt16 __attribute__((aligned(16)));

struct __attribute__((packed)) RlTypedef
{
    char c;
    RlInt16 i;
};

// An attribute in front of a declarator or behind its `*` asks for that member alone.
struct RlDeclarator
{
    char a;
    int* __attribute__((unused)) b;
    int c, __attribute__((aligned(16))) d, e, *__attribute__((aligned(32))) f, g;
    char h, (__attribute__((aligned(8))) i), j;
    int (*__attribute__((aligned(16))) k)[3], l[2], __attribute__((vector_size(16))) m;
    struct
    {
        char n;
    } o, __attribute__((aligned(4))) p, *__attribute__((aligned(16))) q[2];
    char r;
};

struct __attribute__((packed)) RlDeclaratorPacked
{
    char a;
    int* __attribute__((aligned(4))) b;
    char c, __attribute__((aligned(2))) d[3];
    int e;
};
