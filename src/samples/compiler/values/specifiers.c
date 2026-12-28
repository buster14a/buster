// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Specifiers around attributes, and in orders that no header has (#6202, T3): each object is what its declaration says, thread-local
// ones too. specifiers_main.c has clang's view of them.
__attribute__((unused)) _Thread_local int sp_thread = 3;
__attribute__((aligned(64))) _Thread_local long sp_thread_aligned = 4;
_Alignas(32) _Thread_local int sp_thread_alignas = 5;
int __attribute__((unused)) _Thread_local sp_thread_behind = 6;
__attribute__((unused)) static _Thread_local int sp_thread_static = 7;

long unsigned int long const sp_long_long = 0xfffffffffffffff0;
int short unsigned sp_short = 0xfff0;
char signed sp_char = -3;
long __attribute__((unused)) long sp_split = -5000000000;
double _Complex long sp_complex = 2.5L;
_Complex sp_plain_complex = 1.5; // GNU C's _Complex double
int typedef unsigned Word, *WordPointer;
Word sp_word = 0xfffffff0;
_Atomic int const volatile sp_atomic = 9;

typedef int Name;
struct SpNames
{
    unsigned Name; // a member, because `unsigned` is a type already
    Name other;
};

enum SpBefore { SP_BEFORE = 3 };
enum __attribute__((unused)) SpBefore sp_enum = SP_BEFORE;
struct SpEnumMember
{
    char before;
    enum __attribute__((packed)) SpBefore member; // the attribute says nothing here
};
const int sp_enum_member_size = sizeof(struct SpEnumMember);

int static inline sp_inline(int x)
{
    return x + 1;
}

int* sp_thread_static_address(void)
{
    return &sp_thread_static;
}

long sp_locals(int x)
{
    int long unsigned a = (unsigned)x;
    short const int unsigned b = (short)x;
    char unsigned c = (char)x;
    long signed long d = x;
    register int const e = x;
    static __attribute__((unused)) _Thread_local int f = 11;
    struct SpNames names = { 4000000000u, x };
    enum __attribute__((unused)) SpBefore g = SP_BEFORE;
    f += 1 + (int)g;
    return (long)(a / 3u) + b + c + d / 3 + e + f + (long)(names.Name / 3u) + names.other + sp_inline(x);
}

// The optimizer refuses a function with a complex type, so this isn't in sp_sizes.
const long sp_complex_size = sizeof(_Complex);

long sp_sizes(void)
{
    return sizeof(long unsigned int long) + 10 * sizeof(short unsigned) + 100 * sizeof(char const signed) + 1000 * _Alignof(double long);
}
