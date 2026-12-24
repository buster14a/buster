// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the inliner (#6090) does and a program's output can't show: the gate reads it from the object.
// - An intrinsic costs no code. Each function comes twice, `wrapped_` with the wrappers of emmintrin.h and `written_` with the vector
//   operators and lists that they stand for. Both must have the same size; that they do the same is inline.c's affair. Lanes that are
//   constants or one value reach the wrappers as arguments. Other always_inline functions cost no code either.
// - No wrapper `_mm` has code of its own.
// - A call that has to stay one: each function `calls_` must have a call of the one named `kept_`.
#include <immintrin.h>
#include <setjmp.h>
#include <stddef.h>

typedef __v16qi B;
typedef __v8hi H;
typedef __v4si W;
typedef __v2di Q;
typedef __m128i V;

V wrapped_same_constant(void) { return _mm_set1_epi8('x'); }
V written_same_constant(void) { return (V)(B){ 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x' }; }
V wrapped_constants(void) { return _mm_setr_epi16(1, 2, 3, 4, 5, 6, 7, -8); }
V written_constants(void) { return (V)(H){ 1, 2, 3, 4, 5, 6, 7, -8 }; }
V wrapped_same_byte(char c) { return _mm_set1_epi8(c); }
V written_same_byte(char c) { return (V)(B){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c }; }
V wrapped_same_word(int c) { return _mm_set1_epi32(c); }
V written_same_word(int c) { return (V)(W){ c, c, c, c }; }
V wrapped_same_pair(long long c) { return _mm_set1_epi64x(c); }
V written_same_pair(long long c) { return (V)(Q){ c, c }; }
V wrapped_some_constants(int a, int b) { return _mm_setr_epi32(a, b, 3, 4); }
V written_some_constants(int a, int b) { return (V)(W){ a, b, 3, 4 }; }
V wrapped_zero(void) { return _mm_setzero_si128(); }
V written_zero(void) { return (V)(Q){ 0, 0 }; }
V wrapped_add(V a, V b) { return _mm_add_epi8(a, b); }
V written_add(V a, V b) { return (V)((B)a + (B)b); }
V wrapped_equal(V a, V b) { return _mm_cmpeq_epi8(a, b); }
V written_equal(V a, V b) { return (V)((B)a == (B)b); }
V wrapped_load(const V* p) { return _mm_loadu_si128(p); }
V written_load(const V* p) { return *(const __m128i_u*)p; }
V wrapped_masked(V a) { return _mm_and_si128(a, _mm_set1_epi16(0xff)); }
V written_masked(V a) { return (V)((Q)a & (Q)(H){ 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff }); }
int wrapped_mask(V a, V b) { return _mm_movemask_epi8(_mm_cmpeq_epi8(a, b)); }
int written_mask(V a, V b) { return __builtin_ia32_pmovmskb128((B)((B)a == (B)b)); }

// Functions that aren't inline: their own code is written before their callers are looked at.
static int plain(int x) __attribute__((always_inline));
static int plain(int x) { return x * 3; }
int wrapped_plain(int x) { return plain(x) + 1; }
int written_plain(int x) { return x * 3 + 1; }
__attribute__((always_inline)) int external(int x, int y) { return x - y; }
int wrapped_external(int x) { return external(x, 5); }
int written_external(int x) { return x - 5; }

// A constant argument reaches the body's arithmetic.
static inline __attribute__((always_inline)) unsigned field(unsigned x, int at, int bits) { return (x >> at) & ((1u << bits) - 1u); }
unsigned wrapped_field(unsigned x) { return field(x, 8, 4); }
unsigned written_field(unsigned x) { return (x >> 8) & 15u; }

// No body is too large, as in clang and GCC: neither one of many operations, nor one that takes several of these.
#define STEP(k) x = (x ^ (x >> 15)) * k##u;
#define STEPS STEP(0x2c1b3c6d) STEP(0x297a2d39) STEP(0x4cf5ad43) STEP(0x1b873593) STEP(0x85ebca6b) STEP(0xc2b2ae35) STEP(0xcc9e2d51) STEP(0x7ed55d16)
static inline __attribute__((always_inline)) unsigned large(unsigned x) { STEPS STEPS return x ^ (x >> 17); }
static inline __attribute__((always_inline)) unsigned larger(unsigned x) { x = large(x) + 1u; x = large(x) + 2u; return large(x) + 3u; }
unsigned wrapped_large(unsigned x) { return large(x); }
unsigned written_large(unsigned x) { STEPS STEPS return x ^ (x >> 17); }
unsigned wrapped_larger(unsigned x) { return larger(x); }
unsigned written_larger(unsigned x)
{
    STEPS STEPS x = (x ^ (x >> 17)) + 1u;
    STEPS STEPS x = (x ^ (x >> 17)) + 2u;
    STEPS STEPS return (x ^ (x >> 17)) + 3u;
}
// The wrappers of 32-byte vectors have about 40 rows, since these vectors live in memory (#6125). None may have code of its own.
__attribute__((target("avx2"))) int wide_equal(const __m256i* a, const __m256i* b) { return _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256(a), _mm256_loadu_si256(b))); }
__attribute__((target("avx2"))) void wide_mix(__m256i* to, __m256i a, __m256i b) { _mm256_storeu_si256(to, _mm256_add_epi32(_mm256_xor_si256(a, b), _mm256_set1_epi32(3))); }

// Loops: each vector is loaded, worked on and stored without a call.
void wrapped_loop(unsigned char* to, const unsigned char* a, const unsigned char* b, size_t n)
{
    const V one = _mm_set1_epi8(1);
    for (size_t i = 0; i < n; i += 16)
    {
        const V x = _mm_loadu_si128((const __m128i_u*)(a + i));
        const V y = _mm_loadu_si128((const __m128i_u*)(b + i));
        _mm_storeu_si128((__m128i_u*)(to + i), _mm_add_epi8(_mm_xor_si128(x, y), one));
    }
}
void written_loop(unsigned char* to, const unsigned char* a, const unsigned char* b, size_t n)
{
    const V one = (V)(B){ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    for (size_t i = 0; i < n; i += 16)
    {
        const V x = *(const __m128i_u*)(a + i);
        const V y = *(const __m128i_u*)(b + i);
        *(__m128i_u*)(to + i) = (V)((B)((Q)x ^ (Q)y) + (B)one);
    }
}
int wrapped_count(const unsigned char* p, size_t n, unsigned char c)
{
    int r = 0;
    for (size_t i = 0; i < n; i += 16)
    {
        r += __builtin_popcount((unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i_u*)(p + i)), _mm_set1_epi8((char)c))));
    }
    return r;
}
int written_count(const unsigned char* p, size_t n, unsigned char c)
{
    const char k = (char)c;
    int r = 0;
    for (size_t i = 0; i < n; i += 16)
    {
        const B list = { k, k, k, k, k, k, k, k, k, k, k, k, k, k, k, k };
        r += __builtin_popcount((unsigned)__builtin_ia32_pmovmskb128((B)((B)(*(const __m128i_u*)(p + i)) == list)));
    }
    return r;
}

// A function for a processor that has less than its caller's. The other way round clang and GCC refuse the unit.
static __attribute__((always_inline, target("sse4.1"))) __m128i less_target(__m128i a, __m128i b) { return (__m128i)((__v4su)a * (__v4su)b); }
__attribute__((target("avx2,bmi"))) __m128i wrapped_target(__m128i a, __m128i b) { return less_target(a, b); }
__attribute__((target("avx2,bmi"))) __m128i written_target(__m128i a, __m128i b) { return (__m128i)((__v4su)a * (__v4su)b); }

// These stay calls: with an object or a name that there is once, that call themselves, whose stack grows, that return twice, that
// another definition may replace, with a variable number of arguments, that ask for the rounding direction, and with a loop, where
// the file has a definition to call.
#define KEPT static __attribute__((always_inline))
KEPT int kept_static(void) { static int n; n += 1; return n; }
KEPT const char* kept_name(void) { return __func__; }
KEPT int kept_recursive(int n) { return n + kept_recursive(n - 1); }
KEPT void kept_stack(char** p, int n) { *p = __builtin_alloca((unsigned)n); }
KEPT int kept_twice(jmp_buf b) { return _setjmp(b); }
extern int returns(jmp_buf b) __attribute__((returns_twice));
KEPT int kept_declared_twice(jmp_buf b) { return returns(b); }
__attribute__((always_inline, weak)) int kept_weak(int x) { return x + 1; }
KEPT int kept_variadic(int n, ...) { return n + 1; }
#pragma STDC FENV_ACCESS ON
KEPT double kept_rounding(double x) { return x / 3; }
#pragma STDC FENV_ACCESS OFF
inline __attribute__((always_inline)) int kept_loop(int n) { int s = 0; while (n > 0) { s += n * n; n -= 1; } return s; }
extern int kept_loop(int n);
int calls_static(void) { return kept_static() + kept_static(); }
int calls_name(void) { return kept_name()[0]; }
int calls_recursive(int n) { return kept_recursive(n); }
int calls_stack(char** p) { kept_stack(p, 40); return 1; }
int calls_twice(jmp_buf b) { return kept_twice(b) + 1; }
int calls_declared_twice(jmp_buf b) { return kept_declared_twice(b) + 1; }
int calls_variadic(int x) { return kept_variadic(x, 1, 2.0); }
double calls_rounding(void) { return kept_rounding(1); }
// Other units may call these two, so they have code whatever becomes of the calls here.
#ifndef PLANTED
int calls_weak(int x) { return kept_weak(x); }
int calls_loop(int n) { return kept_loop(n); }
#else
int calls_weak(int x) { return x + 1; }
int calls_loop(int n) { int s = 0; while (n > 0) { s += n * n; n -= 1; } return s; }
#endif
