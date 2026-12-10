// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4696, #4697: packed records laid out, passed and returned between a caller and a callee each compiler builds. A
// zero-width bit-field rounds the next member up to its type's alignment in a packed record too; a record that holds
// a packed (or #pragma pack) record whose member then lands off its type's alignment is memory's, as clang classes it,
// and one whose members all land at theirs keeps its registers.

#pragma pack(push, 2)
struct Pack2
{
    unsigned m0;
};
#pragma pack(pop)

struct __attribute__((packed)) PackedInt
{
    int a;
};

struct __attribute__((packed)) ZeroInt
{
    char c;
    unsigned : 0;
    char d;
};

struct __attribute__((packed)) ZeroLong
{
    char c;
    long : 0;
    char d;
};

struct __attribute__((packed)) ZeroMiddle
{
    long m0;
    unsigned m1_0 : 16;
    unsigned : 0;
    unsigned m1_2 : 17;
    int m2;
};

struct __attribute__((packed)) ZeroShort
{
    char c : 3;
    short : 0;
    char d : 2;
};

#pragma pack(push, 1)
struct ZeroPragma
{
    char c;
    int : 0;
    char d;
};
#pragma pack(pop)

struct ShortsPack2
{
    short a, b, c;
    struct Pack2 m1;
};

struct CharPacked
{
    char c;
    struct PackedInt n;
};

struct ShortPacked
{
    short s;
    struct PackedInt n;
    long l;
};

struct IntPacked
{
    int i;
    struct PackedInt n;
};

struct TwoShortsPacked
{
    short s;
    short t;
    struct PackedInt n;
};

struct ShortTwoShorts
{
    short x;
    struct TwoShortsPacked m;
};

struct BitsPackedDouble
{
    unsigned short a : 16, b : 3;
    struct __attribute__((packed))
    {
        double m0;
    } m1;
    char m2[4];
};

struct IntPackedUnion
{
    int i;
    union __attribute__((packed, aligned(4)))
    {
        double m0;
    } u;
};

struct PackedArray
{
    char c;
    struct PackedInt n[2];
    char d;
};

struct ShortsPack2 give_shorts_pack2(long a);
long take_shorts_pack2(struct ShortsPack2 a, long b);
long take_char_packed(struct CharPacked a, long b);
long take_short_packed(struct ShortPacked a, long b);
long take_int_packed(struct IntPacked a, long b);
long take_two_shorts_packed(struct TwoShortsPacked a, long b);
long take_short_two_shorts(struct ShortTwoShorts a, long b);
long take_bits_packed_double(struct BitsPackedDouble a, long b);
long take_int_packed_union(struct IntPackedUnion a, long b);
long take_packed_array(struct PackedArray a, long b);
struct CharPacked give_char_packed(long a);
struct IntPackedUnion give_int_packed_union(long a);

long take_zero_int(struct ZeroInt a, long b);
long take_zero_long(struct ZeroLong a, long b);
long take_zero_middle(struct ZeroMiddle a, long b);
long take_zero_short(struct ZeroShort a, long b);
long take_zero_pragma(struct ZeroPragma a, long b);
struct ZeroLong give_zero_long(long a);
struct ZeroMiddle give_zero_middle(long a);
