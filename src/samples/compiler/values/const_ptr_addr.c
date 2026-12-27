// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Member and element addresses computed from constants that point at no object: 0, as in a hand-written offsetof, small,
// 32-bit, negative and 64-bit ones (#5590). This is not defined C: C17 6.5.3.2 and 6.5.6 need an object. It pins what
// clang and gcc give for the idiom and code relies on: the constant plus the offset, modulo 2^64. No address is
// dereferenced. const_ptr.c has the defined accesses. const_ptr_addr_main.c prints each value.

void cp_report(const char* text, long value);

#define P(...) cp_report(#__VA_ARGS__, (long)(__VA_ARGS__))

typedef int VI __attribute__((vector_size(16)));
typedef struct { short x; char y; long z; } In;
typedef struct S S;
struct S
{
    int a;
    int f;
    unsigned b1 : 3;
    signed b2 : 5;
    unsigned long b3 : 40;
    int i[6];
    In in;
    In ins[3];
    int m[2][3];
    char c;
    double d;
    float fl;
    _Bool t;
    S* next;
    int (*fn)(int);
    __int128 w;
    long double ld;
    VI v;
};
typedef struct { char b[24]; long v; } W;
typedef struct { int k; int big[500000000]; int last; } Big;

long cp_id(long x) { return x; }

#define OFF(T, m) ((unsigned long)&((T*)0)->m)

#define ADDRESS(A)                                                                                                     \
    P(&((S*)(A))->a); P(&((S*)(A))->f); P(((S*)(A))->i); P(&((S*)(A))->i); P(&((S*)(A))->i[3]); P(&((S*)(A))->i[n]);     \
    P(&((S*)(A))->in.z); P(&((S*)(A))->ins[2].z); P(&((S*)(A))->ins[n - 1].z); P(&((S*)(A))->m[1][2]);                  \
    P(&((S*)(A))->m[n - 2]); P(&(*(S*)(A)).f); P(&*(S*)(A)); P(&((S*)(A))[2]); P(&((S*)(A))[n].f); P(&((S*)(A))[-1].f);   \
    P(&((int*)(A))[3]); P(&((int*)(A))[n]); P(&((int*)(A))[-n]); P(&3[(int*)(A)]); P(&n[(int*)(A)]);                    \
    P(&cp_id(3)[(int*)(A)]); P(&((W*)(A))[n].v); P(&((__int128*)(A))[n]); P(&((char**)(A))[n]); P(&((VI*)(A))[n]);    \
    P(&((S*)(A) + 1)->f); P(&((S*)(A) + n)->f); P(&((int*)(A))[0x7fffffff]); P(&((char*)(A))[0x123456789a]);            \
    P(&((Big*)(A))->last); P(&((Big*)(A))->big[n]); P(v + (long)&((S*)(A))->f * (v - (long)&((S*)(A))->i[n]));            \
    P(cp_id((long)&((S*)(A))->in)); P((unsigned)(unsigned long)&((S*)(A))->d); P(&((S*)(A))->f + n);                    \
    P(&((S*)(A))->i[3] - &((S*)(A))->i[1]); P((char*)&((S*)(A))->d - (char*)(S*)(A)); P(&((S*)(A))->f != 0)

void cp_addresses(int n, long v)
{
    ADDRESS(0);
    ADDRESS(16);
    ADDRESS(0x10000000);
    ADDRESS(0x7ffffff0);
    ADDRESS(0x80000000);
    ADDRESS(0xfffffff0u);
    ADDRESS(-4096);
    ADDRESS(-4096L);
    ADDRESS(-0x7fffffffL - 1);
    ADDRESS(0x123456789000);
    ADDRESS(0xffff800000000000);
    ADDRESS((void*)0);
    ADDRESS((unsigned short)-16);
    ADDRESS(sizeof(S));
    P(OFF(S, f)); P(OFF(S, ins[1].y)); P(OFF(Big, last)); P(sizeof(((S*)0)->i)); P(sizeof ((S*)0)->ins[1]);
    P(sizeof(((S*)0)[1])); P(_Generic(&((S*)0)->in, In*: 1, default: 2)); P(_Generic(((S*)16)->i[0], int: 1, default: 2));
}
