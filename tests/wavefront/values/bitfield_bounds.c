// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bit-fields of packed structs and unions whose bits lie in fewer bytes than their type's unit has (#6006), from one byte
// to seven: every access covers those bytes alone. bitfield_bounds_main.c gives the functions a record that ends where a
// page without access begins, and prints values and bytes; the values suite compares them with clang.

struct __attribute__((packed)) BbOne
{
    unsigned char lead : 3;
    unsigned f : 2;
};

struct __attribute__((packed)) BbTwo
{
    unsigned char lead : 2;
    int f : 11;
};

struct __attribute__((packed)) BbThree
{
    unsigned char lead : 5;
    int f : 18;
};

struct __attribute__((packed)) BbFour
{
    unsigned char lead : 1;
    unsigned long f : 30;
};

struct __attribute__((packed)) BbFive
{
    unsigned char lead : 7;
    long f : 33;
};

struct __attribute__((packed)) BbSix
{
    unsigned char lead : 4;
    unsigned long f : 44;
};

struct __attribute__((packed)) BbSeven
{
    unsigned char lead : 6;
    long f : 50;
};

struct __attribute__((packed)) BbWhole
{
    unsigned char lead;
    unsigned long f : 32;
};

#pragma pack(push, 2)
struct BbPack2
{
    short lead;
    long f : 35;
};
#pragma pack(pop)

// Unions, whose size is their widest member's bytes and not a unit of its type (#6118).
union __attribute__((packed)) BbUnionOne
{
    unsigned char lead : 1;
    int f : 3;
};

union __attribute__((packed)) BbUnionThree
{
    unsigned char lead;
    unsigned f : 22;
};

union __attribute__((packed)) BbUnionSeven
{
    unsigned short lead;
    long f : 50;
};

#pragma pack(push, 2)
union BbUnionPack2
{
    unsigned char lead;
    long f : 35;
};
#pragma pack(pop)

#define BB_FUNCTIONS(KIND, NAME) \
    unsigned long bb_size_##NAME(void) \
    { \
        return sizeof(KIND Bb##NAME); \
    } \
    long bb_get_##NAME(const KIND Bb##NAME* p) \
    { \
        return (long)p->f; \
    } \
    long bb_set_##NAME(KIND Bb##NAME* p, long v) \
    { \
        return (long)(p->f = v); \
    } \
    void bb_set_constant_##NAME(KIND Bb##NAME* p) \
    { \
        p->f = 1; \
    } \
    long bb_update_##NAME(KIND Bb##NAME* p, long v) \
    { \
        p->f += v & 0x3fff; \
        const long before = (long)p->f++; \
        p->f ^= 1; \
        return before; \
    } \
    long bb_local_##NAME(long v) \
    { \
        long guard[2] = { v, ~v }; \
        KIND Bb##NAME s = { 1 }; \
        s.f = v; \
        return (long)s.f ^ s.lead ^ guard[0] ^ guard[1]; \
    }

BB_FUNCTIONS(struct, One)
BB_FUNCTIONS(struct, Two)
BB_FUNCTIONS(struct, Three)
BB_FUNCTIONS(struct, Four)
BB_FUNCTIONS(struct, Five)
BB_FUNCTIONS(struct, Six)
BB_FUNCTIONS(struct, Seven)
BB_FUNCTIONS(struct, Whole)
BB_FUNCTIONS(struct, Pack2)
BB_FUNCTIONS(union, UnionOne)
BB_FUNCTIONS(union, UnionThree)
BB_FUNCTIONS(union, UnionSeven)
BB_FUNCTIONS(union, UnionPack2)
