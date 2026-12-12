// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: _Float16 and __bf16 objects (TAPE_CLASS_HALF): unions of their bits, copies through objects, a static one
// and a pointer, and their NaNs' and infinities' constants, with __float128's (c_check_builtin_float_test.c's,
// main_unit_check_builtins.c): __builtin_nanf16, _nansf16, _inff16, _huge_valf16, _nanf128, _nansf128 and _inff128 of
// payloads past 64 bits too. run's value is clang -O0's.

typedef union Half { unsigned short bits; _Float16 value; } Half;
typedef union Brain { unsigned short bits; __bf16 value; } Brain;
typedef union Quad { unsigned long words[2]; __float128 value; } Quad;
static _Float16 kept;
long run(long x)
{
    static const char* const unused = "";
    (void)unused;
    const _Float16 nan16[6] = { __builtin_nanf16(""), __builtin_nanf16("5"), __builtin_nanf16("0x7ffffffffffff"), __builtin_nansf16(""),
                                __builtin_nansf16("0x3"), __builtin_nansf16("0b101") };
    const __float128 nan128[4] = { __builtin_nanf128("0x123456789abcdef0123"), __builtin_nansf128(""), __builtin_nansf128("0x2000000000000000"),
                                   __builtin_nanf128("0x1fffffffffffffff") };
    const _Float16 inf16 = __builtin_inff16();
    const _Float16 huge16 = __builtin_huge_valf16();
    const __float128 inf128 = __builtin_inff128();
    long h = x;
    for (int i = 0; i < 6; i += 1)
    {
        h = h * 31 + *(const unsigned short*)&nan16[i];
    }
    for (int i = 0; i < 4; i += 1)
    {
        Quad q;
        q.value = nan128[i];
        h = h * 31 + (long)q.words[0] + (long)q.words[1] * 7;
    }
    Quad q;
    q.value = inf128;
    h = h * 31 + (long)q.words[1] + *(const unsigned short*)&inf16 + *(const unsigned short*)&huge16;
    // Copies of the halves' bits through their unions and objects.
    Half a = { .bits = (unsigned short)(0x3c00 + x) };
    Half b;
    b.value = a.value;
    kept = b.value;
    Half c;
    c.value = kept;
    Brain d = { .bits = (unsigned short)(0x7f81 - x) };
    Brain e;
    e.value = d.value;
    __bf16 local = e.value;
    Brain f;
    f.value = local;
    h = h * 31 + b.bits + c.bits * 3 + f.bits * 5 + (long)sizeof(_Float16) + (long)_Alignof(__bf16);
    // Records' layouts with them: in a union, packed, in an array beside another.
    union U { char c; _Float16 value; };
    struct __attribute__((packed)) S { char c; __bf16 value; char d; };
    struct T { char c; __bf16 v[3]; _Float16 h; };
    h = h * 31 + (long)sizeof(union U) * 10000 + (long)sizeof(struct S) * 100 + (long)sizeof(struct T) * 10 + (long)_Alignof(struct T) +
        (long)__builtin_offsetof(struct T, h) * 100000;
    return h;
}
