// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Supported ordinary builtins (#5565): every call the wavefront engine implements keeps compiling and producing
// clang's values. unknown_builtin refusals in check.sh cover the unimplemented names.
struct bi_pair
{
    int a;
    int b;
};

int bi_atom;

int bi_expect(int x)
{
    return __builtin_expect(x + 1, 1);
}

int bi_clz(unsigned x)
{
    return (int)__builtin_clz(x);
}

int bi_clzll(unsigned long long x)
{
    return (int)__builtin_clzll(x);
}

int bi_ctz(unsigned x)
{
    return (int)__builtin_ctz(x);
}

int bi_ctzll(unsigned long long x)
{
    return (int)__builtin_ctzll(x);
}

int bi_popcount(unsigned x)
{
    return (int)__builtin_popcount(x);
}

int bi_popcountl(unsigned long x)
{
    return (int)__builtin_popcountl(x);
}

int bi_popcountll(unsigned long long x)
{
    return (int)__builtin_popcountll(x);
}

int bi_bswap16(unsigned short x)
{
    return (int)__builtin_bswap16(x);
}

unsigned bi_bswap32(unsigned x)
{
    return __builtin_bswap32(x);
}

unsigned long long bi_bswap64(unsigned long long x)
{
    return __builtin_bswap64(x);
}

unsigned bi_rotl32(unsigned x, int n)
{
    return __builtin_rotateleft32(x, n);
}

unsigned long long bi_rotl64(unsigned long long x, int n)
{
    return __builtin_rotateleft64(x, n);
}

unsigned bi_rotr32(unsigned x, int n)
{
    return __builtin_rotateright32(x, n);
}

unsigned long long bi_rotr64(unsigned long long x, int n)
{
    return __builtin_rotateright64(x, n);
}

int bi_floor_ceil(void)
{
    return (int)__builtin_floor(2.75) * 10 + (int)__builtin_ceil(2.25);
}

int bi_infs(void)
{
    double a = __builtin_inf();
    double b = __builtin_huge_val();
    float c = __builtin_inff();
    float d = __builtin_nanf("");
    return (a > 1e300) + (b > 1e300) + (c > 1e30f) + (d != d);
}

int bi_offsetof(void)
{
    return (int)__builtin_offsetof(struct bi_pair, b);
}

int bi_va_list_size(void)
{
    return (int)sizeof(__builtin_va_list);
}

int bi_va(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    int a = __builtin_va_arg(ap, int);
    __builtin_va_list aq;
    __builtin_va_copy(aq, ap);
    int b = __builtin_va_arg(aq, int);
    __builtin_va_end(ap);
    __builtin_va_end(aq);
    return n + a + b;
}

int bi_atomic(void)
{
    __atomic_store_n(&bi_atom, 10, __ATOMIC_RELAXED);
    int a = __atomic_load_n(&bi_atom, __ATOMIC_RELAXED);
    int b = __atomic_exchange_n(&bi_atom, 20, __ATOMIC_RELAXED);
    int expect = 20;
    int c = __atomic_compare_exchange_n(&bi_atom, &expect, 30, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    int d = __atomic_fetch_add(&bi_atom, 2, __ATOMIC_RELAXED);
    int e = __atomic_add_fetch(&bi_atom, 3, __ATOMIC_RELAXED);
    int f = __atomic_fetch_sub(&bi_atom, 1, __ATOMIC_RELAXED);
    int g = __atomic_sub_fetch(&bi_atom, 4, __ATOMIC_RELAXED);
    int h = __atomic_fetch_or(&bi_atom, 8, __ATOMIC_RELAXED);
    int i = __atomic_fetch_and(&bi_atom, 15, __ATOMIC_RELAXED);
    int j = __atomic_fetch_xor(&bi_atom, 3, __ATOMIC_RELAXED);
    __sync_synchronize();
    int k = __atomic_load_n(&bi_atom, __ATOMIC_RELAXED);
    return a + b + c + d + e + f + g + h + i + j + k;
}

int bi_trap_unreachable(int x)
{
    if (x < 0)
    {
        __builtin_trap();
    }
    if (x > 100)
    {
        __builtin_unreachable();
    }
    __builtin_assume(x >= 0);
    int y = x + 1;
    __builtin_prefetch(&y);
    return y;
}

int bi_typeof(int x)
{
    __typeof__(x) y = x + 2;
    return y;
}
