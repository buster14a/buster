// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Members of structs and unions whose declarations the phrase reader takes whole (wf_fs_member, #6202), and those beside
// them that it has to leave alone: where each lies, its size, its alignment and its type. A `char` in front of each shows
// the alignment. members_values() writes them; members_main.c prints them.

typedef int number;
typedef const volatile short quiet;
typedef const char* text;
typedef void nothing;
typedef nothing* thing;
typedef int function(int);
typedef int (*call)(int);
typedef int (*row)[3];
typedef int (**rows)[3];
typedef int list[3];
typedef char********** deep;
typedef int* restrict only;
typedef int* _Atomic shared;
typedef long wide __attribute__((aligned(16)));
typedef int tight __attribute__((aligned(1)));
typedef int lanes __attribute__((vector_size(16)));
typedef __float128 quad;
typedef _Atomic long counter;
typedef enum
{
    KIND_A,
} kind;
enum big
{
    BIG_A = 1L << 40,
};
typedef struct pair
{
    int a;
    char b;
} pair;
struct unknown;
struct empty
{
};
union mixed
{
    int i;
    char c[7];
};

#define MEMBERS(M) \
    M(m0, char, char m0;) \
    M(m1, int, int m1;) \
    M(m2, unsigned short, unsigned short int m2;) \
    M(m3, long double, long double m3;) \
    M(m4, _Bool, _Bool m4;) \
    M(m5, __int128, __int128 m5;) \
    M(m6, float, float m6;) \
    M(m7, signed char, signed char m7;) \
    M(m8, unsigned long long, long long unsigned int m8;) \
    M(m9, unsigned, unsigned m9;) \
    M(m10, char*, char* m10;) \
    M(m11, const char* const*, const char* const* m11;) \
    M(m12, volatile int, volatile int m12;) \
    M(m13, void*, void* m13;) \
    M(m14, int* restrict, int* restrict m14;) \
    M(m15, char**********, char********** m15;) \
    M(m16, int, number m16;) \
    M(m17, const int, number const m17;) \
    M(m18, int*, number* m18;) \
    M(m19, volatile int* const, volatile number* const m19;) \
    M(m20, const char*, text m20;) \
    M(m21, const char**, text* m21;) \
    M(m22, const volatile short, quiet m22;) \
    M(m23, void*, thing m23;) \
    M(m24, void*, nothing* m24;) \
    M(m25, int (*)(int), function* m25;) \
    M(m26, int (*)(int), call m26;) \
    M(m27, int (*)[3], row m27;) \
    M(m28, int (**)[3], rows m28;) \
    M(m29, int (*)[3], list* m29;) \
    M(m30, char**********, deep m30;) \
    M(m31, char************, deep** m31;) \
    M(m32, int* restrict, only m32;) \
    M(m33, int* _Atomic, shared m33;) \
    M(m34, kind, kind m34;) \
    M(m35, kind*, kind* m35;) \
    M(m36, pair*, pair* m36;) \
    M(m37, struct pair*, struct pair* m37;) \
    M(m38, const struct pair*, const struct pair* m38;) \
    M(m39, struct unknown*, struct unknown* m39;) \
    M(m40, struct unknown**, struct unknown** m40;) \
    M(m41, union mixed*, union mixed* m41;) \
    M(m42, struct found*, struct found* m42;) \
    M(m43, enum big*, enum big* m43;) \
    M(m44, unsigned, unsigned number;) \
    M(m45, long, wide m45;) \
    M(m46, int, tight m46;) \
    M(m47, enum big, enum big m47;) \
    M(m48, _Atomic int, _Atomic int m48;) \
    M(m49, struct late*, struct late* m49;) \
    M(m50, unsigned long, unsigned long pair;) \
    M(m51, pair, struct pair m51;) \
    M(m52, lanes, lanes m52;) \
    M(m53, __float128, quad m53;) \
    M(m54, _Atomic long, counter m54;) \
    M(m55, struct empty, struct empty m55;) \
    M(m56, union mixed, union mixed m56;) \
    M(m57, int[3], list m57;)

#define DECLARE(name, type, declaration) \
    char name##_before; \
    declaration
struct all
{
    MEMBERS(DECLARE)
    struct
    {
        char inner;
        number* in_struct;
    };
    union
    {
        char other;
        text in_union;
    };
    int low : 3;
    number high : 5;
    number first, *second;
    __extension__ long long last;
};
struct found
{
    int x;
};
struct late
{
    int x;
};
union overlaid
{
    char a;
    number b;
    text c;
    long double d;
};
#pragma pack(push, 2)
struct packed_two
{
    char a;
    number b;
    text c;
};
#pragma pack(pop)
struct __attribute__((packed)) packed_all
{
    char a;
    number b;
    text c;
};

#define m44 number
#define m50 pair
#define PUT(e) (out[n] = (long)(e), n += 1)
#define PLACE(s, m) PUT(__builtin_offsetof(s, m) * 10000 + sizeof(((s*)0)->m) * 100 + _Alignof(__typeof__(((s*)0)->m)))
#define MEMBER(name, type, declaration) \
    PLACE(struct all, name); \
    PUT(_Generic(&((struct all*)0)->name, __typeof__(type)*: 1, default: 0));

int members_values(long* out)
{
    int n = 0;
    MEMBERS(MEMBER)
    PLACE(struct all, inner);
    PLACE(struct all, in_struct);
    PLACE(struct all, other);
    PLACE(struct all, in_union);
    PLACE(struct all, first);
    PLACE(struct all, second);
    PLACE(struct all, last);
    PUT(sizeof(struct all) * 100 + _Alignof(struct all));
    PLACE(union overlaid, b);
    PLACE(union overlaid, d);
    PUT(sizeof(union overlaid) * 100 + _Alignof(union overlaid));
    PLACE(struct packed_two, b);
    PLACE(struct packed_two, c);
    PUT(sizeof(struct packed_two) * 100 + _Alignof(struct packed_two));
    PLACE(struct packed_all, b);
    PLACE(struct packed_all, c);
    PUT(sizeof(struct packed_all) * 100 + _Alignof(struct packed_all));
    return n;
}
