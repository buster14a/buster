// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Where the values of an initializer go (#6113, #6114, #6115, #6120, #6205). Each case initializes a static object and an
// automatic one alike; the harness prints the bytes of both. clang and gcc agree on every one. IW_CASE's objects have no
// padding that a member's value leaves unspecified, since both are zero but for what the initializer names.

#include <stdint.h>
#include <string.h>

typedef struct
{
    int id;
    char name[4];
} IwNamed;
typedef struct
{
    struct
    {
        int x;
    } m;
    int y;
} IwNested;
typedef struct
{
    int a, b;
} IwPair;
typedef IwPair IwPairs1[1];
typedef IwPair IwPairs4[4];
typedef struct
{
    union
    {
        unsigned f : 4;
        unsigned u;
    } k;
    int next;
} IwBitUnion;
typedef struct
{
    union
    {
        unsigned f : 4;
        unsigned u;
    };
    int next;
} IwBitAnon;
typedef struct
{
    union
    {
        unsigned u;
        unsigned f : 4;
    } k;
    int next;
} IwUnionBit;
typedef struct
{
    union
    {
        unsigned u;
        unsigned f : 4;
    };
    int next;
} IwAnonBit;
typedef struct
{
    struct
    {
        char s[4];
        int n;
    };
} IwText;
typedef struct
{
    struct
    {
        char s[4];
        int n;
    };
    int z;
} IwTextAfter;
typedef struct
{
    int h;
    union
    {
        char s[8];
        int n;
    };
    int z;
} IwTextUnion;
typedef struct
{
    unsigned a : 3, b : 5, c : 8;
    int d;
    unsigned char e;
    unsigned g : 4;
} IwBits;
typedef struct
{
    struct
    {
        struct
        {
            short a[2];
        } i;
        int k;
    } o[2];
    char t[12];
} IwDeep;
typedef struct
{
    unsigned a : 3, b : 5;
} IwBitPair;
typedef IwBitPair IwBitPairs[4];
typedef struct
{
    union
    {
        struct
        {
            unsigned f : 4, g : 4;
        };
        unsigned u;
    };
    int next;
} IwBitGroups;
typedef char IwWords[2][8];
typedef struct
{
    int k;
    union
    {
        struct
        {
            int a, b;
        };
        struct
        {
            int c, d;
        };
        long u;
        char s[8];
    };
    int z;
} IwTagged;
typedef union
{
    struct
    {
        int a, b;
    } p;
    int x;
    char s[8];
    int f : 3;
} IwUnion;
typedef struct
{
    int k;
    IwUnion u;
    int z;
} IwHolder;
typedef IwHolder IwHolders[3];
typedef struct
{
    union
    {
        int i;
        struct
        {
            union
            {
                int x;
                short y[2];
            };
            int b;
        };
    };
} IwInner;
typedef struct
{
    union
    {
        int a;
        struct
        {
            int b, c, d;
        };
    } u;
    int e, f;
} IwElided;
typedef struct
{
    union
    {
        int a;
        struct
        {
            int b, c, d;
        };
    };
    int e, f;
} IwElidedAnon;
typedef struct
{
    union
    {
        struct
        {
            int a, b;
        };
        struct
        {
            int c, d;
            long g;
        };
    };
    int e, f;
} IwTwoGroups;
typedef struct
{
    union
    {
        struct
        {
            union
            {
                int a;
                char s[8];
            };
            int b;
        };
        int c[4];
    };
    int e;
} IwThreeDeep;
typedef struct
{
    char m[3];
    union
    {
        int a, b;
        char c;
        int d;
    } u;
} IwCharUnion;
typedef struct
{
    union
    {
        int a, b;
        int f : 1;
    } u;
    int x;
} IwSmallBit;
typedef struct
{
    struct
    {
        _Bool z : 1;
        int m4;
        struct
        {
            int m7;
            struct
            {
                int m8, m9;
            };
        };
        int q;
    };
    int r;
} IwAnonInAnon;
typedef struct
{
    IwPair x[3];
    int c;
} IwRow;
typedef IwPair IwPairs3[3];
typedef IwRow IwRows[2];
typedef int IwInts23[2][3];
typedef int IwInts222[2][2][2];
typedef struct
{
    char s[4];
    int n;
} IwTextNumber;
typedef IwTextNumber IwTextNumbers[3];

#define IW_CASE(number, type, ...)                         \
    static type iw_static_##number = __VA_ARGS__;          \
    static uint32_t iw_case_##number(uint8_t* out)         \
    {                                                      \
        type object = __VA_ARGS__;                         \
        memcpy(out, &iw_static_##number, sizeof(type));    \
        memcpy(out + sizeof(type), &object, sizeof(type)); \
        return (uint32_t)sizeof(type);                     \
    }

// clang-format off
// Values that replace earlier ones (#6114), unions that start with a bit-field (#6115), braces of anonymous members (#6120), and ranges.
IW_CASE(1, IwNamed, { 1, "abc", .name="" })
IW_CASE(2, IwNested, { { 5 }, 6, .m={ } })
IW_CASE(3, IwPairs1, { { 1, 1 }, [0]={ .b=1 } })
IW_CASE(4, IwBitUnion, { 1, 7 })
IW_CASE(5, IwBitAnon, { 1, 7 })
IW_CASE(6, IwUnionBit, { 1, 7 })
IW_CASE(7, IwAnonBit, { 1, 7 })
IW_CASE(8, IwText, { { "", 1 } })
IW_CASE(9, IwTextAfter, { { "ab" }, 5 })
IW_CASE(10, IwTextAfter, { { "abc", 1 }, 2 })
IW_CASE(11, IwTextUnion, { 1, { "abcd" }, 2 })
IW_CASE(12, IwBits, { 1, 2, 3, 4, 5, 6 })
IW_CASE(13, IwDeep, { { { { { 1, 2 } }, 3 }, { { { 4, 5 } }, 6 } }, "hello", .o[1].i={ { 9 } } })
IW_CASE(14, IwDeep, { .t="hello", .o={ { { { 1, 2 } }, 3 } }, .o[0].k=7, .t="x" })
IW_CASE(15, IwDeep, { .o[0].i.a[1]=5, .o[0].i={ .a[0]=6 } })
IW_CASE(16, IwBitPairs, { [0 ... 3].b=9, [1].a=2 })
IW_CASE(17, IwBitPairs, { [0 ... 3]={ 1, 2 }, [1 ... 2]={ .b=3 } })
IW_CASE(18, IwBitGroups, { 1, 2, 7 })
IW_CASE(19, IwBitGroups, { { 1, 2 }, 7 })
IW_CASE(20, IwPairs4, { [3]={ 1, 2 }, [0]={ 3 }, 4, 5, 6 })
IW_CASE(21, IwPairs4, { { 1, 2 }, { 3, 4 }, { 5, 6 }, { 7, 8 }, [1]=(IwPair){ .b=9 }, [2].a=8 })
IW_CASE(22, IwWords, { "abcdefg", "hijklmn", [0]="xy", [1]={ 'q' } })
IW_CASE(23, IwNamed, { .name="abc", .id=3, .name[1]='z' })
IW_CASE(24, IwPairs4, { [0 ... 3]={ 1, 2 }, [1 ... 2]={ 3 } })
IW_CASE(25, IwTextAfter, { .s="abc", .n=4, .z=5, .s={ 'x' } })
IW_CASE(26, IwTextAfter, { { { 'a' }, 9 }, 7 })
IW_CASE(27, IwDeep, { { [0 ... 1]={ { { 8 } }, 9 } }, .o[0]={ .k=1 } })
IW_CASE(28, IwPairs4, { [1]={ 1, 2 }, [1]={ }, [2]={ 5, 6 }, 7 })

// Another member's value, or a part of it, takes back all that the union had.
IW_CASE(29, IwTagged, { 1, 2, 3, .d=4 })
IW_CASE(30, IwTagged, { .a=1, .b=2, .d=4, .z=5 })
IW_CASE(31, IwTagged, { .a=1, .z=9, .b=2 })
IW_CASE(32, IwTagged, { .a=1, .b=2, .a=3 })
IW_CASE(33, IwTagged, { .u=-1, .b=2 })
IW_CASE(34, IwTagged, { .u=-1, .z=3, .s[1]=2, .s[2]=3 })
IW_CASE(35, IwTagged, { 1, { 2, 3 }, 4, .c=5 })
IW_CASE(36, IwUnion, { { 1, 2 }, .x=3 })
IW_CASE(37, IwUnion, { .s="abcdefg", .f=1 })
IW_CASE(38, IwHolder, { 1, { { 2, 3 } }, 4, .u.s[1]=1, .u.s[2]=2 })
IW_CASE(39, IwHolder, { .u.p.a=1, .u.p.b=2, .k=3 })
IW_CASE(40, IwHolder, { .u.p.b=1, .u.x=2, .u.p.a=3 })
IW_CASE(41, IwHolders, { [0 ... 2]={ 1, { { 2, 3 } }, 4 }, [0 ... 1].u.s[5]=7 })
IW_CASE(42, IwInner, { .b=1, .x=2, .y[1]=3 })
IW_CASE(43, IwInner, { .b=1, .i=2, .y[1]=3 })
IW_CASE(44, IwTagged, { .s="abcdefg", .c=1 })
IW_CASE(45, IwHolder, { .u={ .x=-1 }, .u.p={ .b=1 } })
IW_CASE(46, IwTagged, { .d=1, .c=2, .z=3, .a=4 })

// Where values without braces go behind a union and inside nested anonymous members.
IW_CASE(47, IwElided, { 1, 1, 1 })
IW_CASE(48, IwElidedAnon, { 1, 1, 1 })
IW_CASE(49, IwElidedAnon, { { 1 }, 2, 3 })
IW_CASE(50, IwTwoGroups, { 1, 2, 3, 4 })
IW_CASE(51, IwTwoGroups, { { { 1, 2 } }, 3, 4 })
IW_CASE(52, IwThreeDeep, { 1, 2, 3 })
IW_CASE(53, IwThreeDeep, { { { { 1 }, 2 } }, 3 })
IW_CASE(54, IwThreeDeep, { .s="ab", 5, 6 })
IW_CASE(55, IwCharUnion, { 1, 1, 1, -1, .u.c=1 })
IW_CASE(56, IwSmallBit, { 2, .u.f=1 })
IW_CASE(57, IwAnonInAnon, { 1, 1, { .m7=1, .m9=3 }, 5, 6 })
IW_CASE(58, IwAnonInAnon, { { 1, 2, { 3, { 4, 5 } }, 6 }, 7 })
IW_CASE(59, IwAnonInAnon, { 1, 2, 3, { 4 }, 6, 7 })

IW_CASE(74, IwHolder, { .u={ .x=1 }, .u.p.b=2 })
IW_CASE(75, IwHolder, { .u={ .p={ 1, 2 } }, .u.p.b=3 })
IW_CASE(76, IwHolder, { .u={ .x=-1 }, .u.x=2, .k=5, { .f=1 } })
IW_CASE(77, IwHolders, { [0 ... 2]={ .u.x=-1 }, [1].u.p.b=2, [2]={ .u.f=1 }, [2].u.x=7 })
IW_CASE(78, IwTagged, { .d=4, .k=1, { 2 } })
// A compound literal between the two, with a union of its own.
IW_CASE(79, IwHolder, { .u={ .x=1 }, .k=sizeof(IwHolder){ .u.x=2 }, .u.p.b=2 })

// GNU ranges (#6113): of aggregates, of members, and nested.
IW_CASE(60, IwPairs3, { [0 ... 2]={ 1, 2 } })
IW_CASE(61, IwPairs3, { [0 ... 2].b=5 })
IW_CASE(62, IwPairs3, { [0 ... 1].a=5, 6, 7 })
IW_CASE(63, IwInts23, { [0 ... 1][0 ... 2]=9 })
IW_CASE(64, IwInts23, { [0 ... 1][0 ... 1]=9, 8 })
IW_CASE(65, IwInts222, { [0 ... 1][0 ... 1][0 ... 1]=3 })
IW_CASE(66, IwRows, { [0 ... 1].x[0 ... 1]={ 1, 2 } })
IW_CASE(67, IwRows, { [0 ... 1]={ { [1 ... 2]={ .b=4 } }, 7 } })
IW_CASE(68, IwTextNumbers, { [0 ... 2]={ "ab", 3 }, [1]={ "x" } })
IW_CASE(69, IwPairs3, { { 1, 1 }, { 2, 2 }, [0 ... 1]={ .b=3 }, 4 })
IW_CASE(70, IwInts23, { [0 ... 1]={ 1, 2 }, [1][0]=5 })
IW_CASE(71, IwRows, { [0 ... 1].x[0 ... 1].b=6 })
IW_CASE(72, IwPairs3, { [0 ... 1]={ 1, 2 }, 3 })
IW_CASE(73, IwTextNumbers, { [0 ... 1].s="ab", [1].n=2 })

// clang-format on

static uint32_t (*const iw_cases[])(uint8_t* out) = {
    iw_case_1,
    iw_case_2,
    iw_case_3,
    iw_case_4,
    iw_case_5,
    iw_case_6,
    iw_case_7,
    iw_case_8,
    iw_case_9,
    iw_case_10,
    iw_case_11,
    iw_case_12,
    iw_case_13,
    iw_case_14,
    iw_case_15,
    iw_case_16,
    iw_case_17,
    iw_case_18,
    iw_case_19,
    iw_case_20,
    iw_case_21,
    iw_case_22,
    iw_case_23,
    iw_case_24,
    iw_case_25,
    iw_case_26,
    iw_case_27,
    iw_case_28,
    iw_case_29,
    iw_case_30,
    iw_case_31,
    iw_case_32,
    iw_case_33,
    iw_case_34,
    iw_case_35,
    iw_case_36,
    iw_case_37,
    iw_case_38,
    iw_case_39,
    iw_case_40,
    iw_case_41,
    iw_case_42,
    iw_case_43,
    iw_case_44,
    iw_case_45,
    iw_case_46,
    iw_case_47,
    iw_case_48,
    iw_case_49,
    iw_case_50,
    iw_case_51,
    iw_case_52,
    iw_case_53,
    iw_case_54,
    iw_case_55,
    iw_case_56,
    iw_case_57,
    iw_case_58,
    iw_case_59,
    iw_case_60,
    iw_case_61,
    iw_case_62,
    iw_case_63,
    iw_case_64,
    iw_case_65,
    iw_case_66,
    iw_case_67,
    iw_case_68,
    iw_case_69,
    iw_case_70,
    iw_case_71,
    iw_case_72, iw_case_73, iw_case_74, iw_case_75, iw_case_76, iw_case_77, iw_case_78,
    iw_case_79,
};

uint32_t iw_count(void)
{
    return sizeof(iw_cases) / sizeof(iw_cases[0]);
}

// Writes the bytes of a case's static object, then of its automatic one; returns the size of each.
uint32_t iw_bytes(uint32_t index, uint8_t* out)
{
    return iw_cases[index](out);
}

// How long the members that designators named are remembered (#6114): element 0 has .d, then as many others as the name says
// get one, and then its .a takes its union from .d. Range copies count as well. A table that forgot would leave .d.
#define IW_16(e, n) e(n), e(n + 1), e(n + 2), e(n + 3), e(n + 4), e(n + 5), e(n + 6), e(n + 7), e(n + 8), e(n + 9), e(n + 10), \
    e(n + 11), e(n + 12), e(n + 13), e(n + 14), e(n + 15)
#define OA_R256(e, n) IW_16(e, n), IW_16(e, n + 16), IW_16(e, n + 32), IW_16(e, n + 48), IW_16(e, n + 64), IW_16(e, n + 80), \
    IW_16(e, n + 96), IW_16(e, n + 112), IW_16(e, n + 128), IW_16(e, n + 144), IW_16(e, n + 160), IW_16(e, n + 176), \
    IW_16(e, n + 192), IW_16(e, n + 208), IW_16(e, n + 224), IW_16(e, n + 240)
#define IW_240(e, n) IW_16(e, n), IW_16(e, n + 16), IW_16(e, n + 32), IW_16(e, n + 48), IW_16(e, n + 64), IW_16(e, n + 80), \
    IW_16(e, n + 96), IW_16(e, n + 112), IW_16(e, n + 128), IW_16(e, n + 144), IW_16(e, n + 160), IW_16(e, n + 176), \
    IW_16(e, n + 192), IW_16(e, n + 208), IW_16(e, n + 224)
#define OA_ELEMENT(i) [(i) + 1].d = (i)
#define IW_254 IW_240(OA_ELEMENT, 0), OA_ELEMENT(240), OA_ELEMENT(241), OA_ELEMENT(242), OA_ELEMENT(243), OA_ELEMENT(244), \
    OA_ELEMENT(245), OA_ELEMENT(246), OA_ELEMENT(247), OA_ELEMENT(248), OA_ELEMENT(249), OA_ELEMENT(250), OA_ELEMENT(251), \
    OA_ELEMENT(252), OA_ELEMENT(253)
#define IW_HISTORY_254 { [0].d = 4, IW_254, [0].a = 1 }
#define IW_HISTORY_255 { [0].d = 4, IW_254, OA_ELEMENT(254), [0].a = 1 }
#define IW_HISTORY_256 { [0].d = 4, OA_R256(OA_ELEMENT, 0), [0].a = 1 }
#define IW_HISTORY_257 { [0].d = 4, OA_R256(OA_ELEMENT, 0), OA_ELEMENT(256), [0].a = 1 }
#define IW_HISTORY_COPIES { [0].d = 4, [1 ... 300] = { .d = 6 }, [299].a = 2, [0].a = 1, [1].a = 3 }
static IwTagged iw_history_254[] = IW_HISTORY_254;
static IwTagged iw_history_255[] = IW_HISTORY_255;
static IwTagged iw_history_256[] = IW_HISTORY_256;
static IwTagged iw_history_257[] = IW_HISTORY_257;
static IwTagged iw_history_copies[] = IW_HISTORY_COPIES;
// Longer than a tile.
static IwTagged iw_history_8192[] = {
    [0].d = 4,
#include "open_array_rows.h"
    [0].a = 1
};

static uint64_t iw_hash(const IwTagged* t, uint32_t count)
{
    uint64_t hash = count;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        hash = ((hash * 31u + (uint32_t)t[i].k) * 31u + (uint32_t)t[i].a) * 31u + (uint32_t)t[i].b;
        hash = hash * 31u + (uint32_t)t[i].z;
    }
    return hash;
}

#define IW_HASH(object) iw_hash(object, sizeof(object) / sizeof(object[0]))
uint32_t iw_histories(uint64_t* out)
{
    IwTagged auto_254[] = IW_HISTORY_254;
    IwTagged auto_255[] = IW_HISTORY_255;
    IwTagged auto_256[] = IW_HISTORY_256;
    IwTagged auto_257[] = IW_HISTORY_257;
    IwTagged auto_copies[] = IW_HISTORY_COPIES;
    const uint64_t hashes[] = { IW_HASH(iw_history_254), IW_HASH(auto_254), IW_HASH(iw_history_255), IW_HASH(auto_255),
        IW_HASH(iw_history_256), IW_HASH(auto_256), IW_HASH(iw_history_257), IW_HASH(auto_257), IW_HASH(iw_history_copies),
        IW_HASH(auto_copies), IW_HASH(iw_history_8192), (uint64_t)iw_history_8192[0].d, (uint64_t)auto_257[0].d };
    memcpy(out, hashes, sizeof(hashes));
    return sizeof(hashes) / sizeof(hashes[0]);
}

// An initializer inside another one, whose 70,000 elements name members too: what the outer one named before it still counts.
uint32_t iw_inner(uint64_t* out, int32_t v)
{
    IwTagged one = { .d = v, .k = ((IwTagged[70000]){ [0 ... 69999] = { .d = 1 } })[69999].d, .a = 2 };
    IwTagged two[2] = { [1].d = v, [0].k = ((IwTagged[70000]){ [0 ... 69999] = { .d = 3 } })[5].d, [1].a = 2, [0].b = 4 };
    out[0] = (uint64_t)(one.k * 100 + one.a * 10 + one.b);
    out[1] = (uint64_t)(two[0].k * 1000 + two[1].a * 100 + two[1].b * 10 + two[0].b);
    return 2u;
}

// Ranges, unions, a static that names itself and variable length arrays in one function.
int32_t iw_mixed(int32_t n)
{
    int32_t v[n][n + 1];
    static uint64_t self[8] = { sizeof(self), [2 ... 4] = sizeof(self[0]) };
    IwTagged l[2] = { [0 ... 1] = { .d = n }, [1].a = (int32_t)(sizeof(v) / sizeof(v[0])) };
    for (int32_t i = 0; i < n; i += 1)
    {
        for (int32_t j = 0; j <= n; j += 1)
        {
            v[i][j] = i * 10 + j + l[1].a;
        }
    }
    IwTagged m = { .k = ((IwTagged[4]){ [0 ... 3] = { .d = v[n - 1][n] } })[2].d, .c = n, .b = v[0][1], .z = (int32_t)sizeof(v) };
    int32_t (*rows)[n + 1] = v;
    return (int32_t)(self[0] + self[3]) + l[0].d * 3 + l[1].a * 5 + l[1].b * 7 + m.z + m.k + m.a * 11 + m.b * 13 +
           rows[1][2] + (int32_t)sizeof(*rows);
}

uint64_t iw_shadowed = 1;

// The type of a block-scope static object in its own initializer (#6205), also where it hides another object.
uint32_t iw_sizes(uint64_t* out)
{
    static uint64_t plain[8] = { sizeof plain, sizeof plain / sizeof *plain };
    static _Thread_local uint64_t thread[4] = { sizeof thread };
    static uint64_t iw_shadowed[3] = { sizeof iw_shadowed, _Alignof(uint64_t) };
    static struct
    {
        uint64_t size;
        void* self;
    } record[2] = { { sizeof record, record }, { sizeof record[0], &record[1] } };
    out[0] = plain[0];
    out[1] = plain[1];
    out[2] = thread[0];
    out[3] = iw_shadowed[0];
    out[4] = record[0].size;
    out[5] = record[1].size;
    out[6] = record[0].self == record && record[1].self == &record[1];
    return 7u;
}
