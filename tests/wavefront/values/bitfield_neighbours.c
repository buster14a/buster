// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bit-fields beside other members (#6255). A run of bit-fields is one memory location to C17 (3.14), and what stands before
// and behind it others, which a second thread may write meanwhile. So no access of a bit-field leaves its run, though its
// type's unit does. bitfield_neighbours_main.c puts the bytes before or behind the run on a page without access, and prints
// values and bytes; the values suite compares them with clang.

// The run of the field `f` begins and ends where bitfield_neighbours_main.c's list says.
struct BnBoth
{
    unsigned char before;
    unsigned f : 4;
    unsigned char behind;
};

struct BnBehind
{
    unsigned lead : 3;
    int f : 9;
    unsigned char behind;
};

// Three bytes, which a load and a store take in parts of two and one.
struct BnThree
{
    unsigned char before;
    unsigned lead : 5;
    int f : 16;
    unsigned tail : 3;
};

struct BnFirstPart
{
    unsigned char before;
    unsigned lead : 3;
    unsigned f : 9;
    unsigned tail : 12;
};

struct BnLastPart
{
    unsigned char before;
    unsigned long lead : 34;
    long f : 5;
    unsigned char behind;
};

// The byte behind the fields' three is padding, so one access of four does.
struct BnPadding
{
    unsigned char before;
    unsigned long lead : 3;
    unsigned long f : 20;
    long behind;
};

struct BnFive
{
    unsigned char before;
    long f : 37;
    unsigned short behind;
};

struct BnSix
{
    unsigned short before;
    unsigned long f : 44;
    unsigned long tail : 2;
};

struct BnSeven
{
    unsigned char before;
    unsigned long lead : 6;
    long f : 50;
};

struct BnShort
{
    unsigned char before;
    short f : 6;
};

// A field without a width ends the run.
struct BnZeroWidth
{
    unsigned before : 4;
    char : 0;
    unsigned f : 4;
    char : 0;
    unsigned behind : 4;
};

struct BnFlexible
{
    unsigned f : 4;
    unsigned char behind[];
};

struct BnAnonymous
{
    struct
    {
        unsigned char before;
    };
    unsigned f : 6;
    union
    {
        unsigned char behind;
        signed char same;
    };
};

// An anonymous struct's fields are a run of their own.
struct BnInner
{
    unsigned char before;
    struct
    {
        unsigned char inner_before;
        unsigned f : 11;
        unsigned char inner_behind;
    };
    unsigned behind : 3;
};

// Fields without a name are the run's, too.
struct BnUnnamed
{
    unsigned char before;
    unsigned : 3;
    unsigned f : 4;
    unsigned : 9;
    unsigned char behind;
};

// One run of fields of three types, signed and unsigned.
struct BnMixed
{
    unsigned char before;
    signed char lead : 3;
    int f : 9;
    unsigned short tail : 4;
    unsigned char behind;
};

struct BnUnion
{
    unsigned char before;
    union
    {
        int f : 5;
        unsigned wide : 9;
    };
    unsigned char behind;
};

#pragma pack(push, 4)
struct BnPack4
{
    unsigned char before;
    unsigned f : 4;
    unsigned char behind;
};
#pragma pack(pop)

// The unit is all of the run's.
struct BnUnit
{
    int before;
    unsigned lead : 9;
    int f : 7;
    int behind;
};

#define BN_FUNCTIONS(NAME) \
    typedef struct Bn##NAME Bn##NAME##Anywhere __attribute__((aligned(1))); \
    unsigned long bn_size_##NAME(void) \
    { \
        return sizeof(struct Bn##NAME); \
    } \
    long bn_get_##NAME(const Bn##NAME##Anywhere* p) \
    { \
        return (long)p->f; \
    } \
    long bn_set_##NAME(Bn##NAME##Anywhere* p, long v) \
    { \
        return (long)(p->f = v); \
    } \
    void bn_set_constant_##NAME(Bn##NAME##Anywhere* p) \
    { \
        p->f = 5; \
    } \
    long bn_update_##NAME(Bn##NAME##Anywhere* p, long v) \
    { \
        p->f += v & 15; \
        const long before = (long)p->f++; \
        p->f ^= 1; \
        return before; \
    } \
    int bn_is_set_##NAME(const Bn##NAME##Anywhere* p) \
    { \
        if (p->f) \
        { \
            return 1; \
        } \
        return 0; \
    }

BN_FUNCTIONS(Both)
BN_FUNCTIONS(Behind)
BN_FUNCTIONS(Three)
BN_FUNCTIONS(FirstPart)
BN_FUNCTIONS(LastPart)
BN_FUNCTIONS(Padding)
BN_FUNCTIONS(Five)
BN_FUNCTIONS(Six)
BN_FUNCTIONS(Seven)
BN_FUNCTIONS(Short)
BN_FUNCTIONS(ZeroWidth)
BN_FUNCTIONS(Flexible)
BN_FUNCTIONS(Anonymous)
BN_FUNCTIONS(Inner)
BN_FUNCTIONS(Unnamed)
BN_FUNCTIONS(Mixed)
BN_FUNCTIONS(Union)
BN_FUNCTIONS(Pack4)
BN_FUNCTIONS(Unit)

// Static objects. The end of the last field's access, or of its type at its place, isn't the end of the record: the arrays
// had four elements.
struct __attribute__((packed)) BnPacked
{
    unsigned char a;
    unsigned b : 7;
    unsigned c : 9;
};

struct __attribute__((packed)) BnNinth
{
    unsigned char lead : 5;
    long f : 60;
};

struct BnBoth bn_both[] = { { 1, 2, 3 }, { .behind = 6, .f = 5, .before = 4 }, { 7, 8 } };
struct BnShort bn_short[] = { { 1, 2 }, { 3, -4 }, { 5, 6 } };
struct BnSeven bn_seven[] = { { 1, 2, -3 }, { 4, 5, 6 } };
struct BnPacked bn_packed[] = { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 } };
struct BnNinth bn_ninth[] = { { 1, -1 }, { 2, -2 } };

const unsigned long bn_counts[] = {
    sizeof(bn_both) / sizeof(bn_both[0]),   sizeof(bn_short) / sizeof(bn_short[0]), sizeof(bn_seven) / sizeof(bn_seven[0]),
    sizeof(bn_packed) / sizeof(bn_packed[0]), sizeof(bn_ninth) / sizeof(bn_ninth[0]),
};

long bn_local(long v)
{
    struct BnBoth both = { 1, v, 3 };
    struct BnThree three = { .before = v, .lead = v >> 3, .f = v >> 5, .tail = v >> 7 };
    struct BnSeven seven = { v, 2, v };
    both.f += three.f;
    seven.f -= both.f;
    return both.before + both.f * 2 + both.behind * 3 + three.before * 5L + three.lead * 7L + three.f * 11L + three.tail * 13L + seven.before * 17L +
           (long)seven.lead * 19 + seven.f;
}
