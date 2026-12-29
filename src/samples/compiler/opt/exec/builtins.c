// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The builtins of <immintrin.h> that -O0's lowering knows, in the optimizing path (#5994): wf_gates compiles this with
// --opt-strict --opt-verify and compares what it prints with clang's code. Each part runs where the processor has its
// instructions, and says so when it hasn't.

int printf(const char* format, ...);
void* mmap(void* at, unsigned long size, int protection, int flags, int file, long offset);
int mprotect(void* at, unsigned long size, int protection);

typedef unsigned char U8;
typedef unsigned int U32;
typedef unsigned long long U64;

#define TARGET(what) __attribute__((noinline, target(what)))
#define VECTOR(name, lane, size) typedef lane name __attribute__((vector_size(size)))
VECTOR(C16, char, 16);
VECTOR(B16, unsigned char, 16);
VECTOR(H16, short, 16);
VECTOR(I16, int, 16);
VECTOR(Q16, long long, 16);
VECTOR(F16, float, 16);
VECTOR(D16, double, 16);
VECTOR(H8, short, 8);
VECTOR(I8, int, 8);
VECTOR(C4, char, 4);
VECTOR(C32, char, 32);
VECTOR(H32, short, 32);
VECTOR(I32, int, 32);
VECTOR(Q32, long long, 32);
VECTOR(D32, double, 32);
VECTOR(C64, char, 64);
VECTOR(I64, int, 64);
VECTOR(Q64, long long, 64);
typedef C64 Loose64 __attribute__((aligned(1)));

static U64 hash;

static void mix(const void* p, int size)
{
    const U8* const bytes = p;
    for (int i = 0; i < size; i++)
    {
        hash = (hash ^ bytes[i]) * 1099511628211u;
    }
}

static void line(const char* what)
{
    printf("%s %llx\n", what, hash);
    hash = 1469598103934665603u;
}

static U64 state = 88172645463325252u;

// SIZE bytes: random ones, or bytes near the ends of their range.
static void fill(void* p, int size, int edges)
{
    static const U8 ends[8] = { 0, 1, 127, 128, 129, 254, 255, 64 };
    U8* const bytes = p;
    for (int i = 0; i < size; i++)
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        bytes[i] = edges ? ends[(state >> 20) & 7] : (U8)(state >> 20);
    }
}

#define KEEP(type, value)         \
    do                            \
    {                             \
        const type kept = value;  \
        mix(&kept, sizeof(kept)); \
    } while (0)

// Shuffles of 16 bytes: copies, the ones with an instruction of baseline x86-64, and others.
#define SHUFFLE __builtin_shufflevector
static __attribute__((noinline)) void shuffles16(const void* p, const void* q)
{
    const C16 a = *(const C16*)p, b = *(const C16*)q;
    const H16 c = (H16)a, d = (H16)b;
    const I16 e = (I16)a, f = (I16)b;
    const Q16 g = (Q16)a, h = (Q16)b;
    KEEP(C16, SHUFFLE(a, b, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
    KEEP(C16, SHUFFLE(a, b, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31));
    KEEP(C16, SHUFFLE(a, b, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23));
    KEEP(C16, SHUFFLE(a, b, 24, 8, 25, 9, 26, 10, 27, 11, 28, 12, 29, 13, 30, 14, 31, 15));
    KEEP(C16, SHUFFLE(a, b, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20));
    KEEP(C16, SHUFFLE(a, b, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3));
    KEEP(C16, SHUFFLE(a, b, 31, 0, 30, 1, 29, 2, 28, 3, 27, 4, 26, 5, 25, 6, 24, 7));
    KEEP(H16, SHUFFLE(c, d, 0, 8, 1, 9, 2, 10, 3, 11));
    KEEP(H16, SHUFFLE(c, d, 4, 12, 5, 13, 6, 14, 7, 15));
    KEEP(H16, SHUFFLE(c, d, 12, 4, 13, 5, 14, 6, 15, 7));
    KEEP(H16, SHUFFLE(c, d, 3, 2, 1, 0, 4, 5, 6, 7));
    KEEP(H16, SHUFFLE(c, c, 4, 5, 0, 1, 6, 7, 2, 3));
    KEEP(H16, SHUFFLE(c, d, 0, 3, 2, 1, 4, 7, 6, 5)); // each 32-bit lane from two
    KEEP(I16, SHUFFLE(e, f, 0, 4, 1, 5));
    KEEP(I16, SHUFFLE(e, f, 2, 6, 3, 7));
    KEEP(I16, SHUFFLE(e, f, 6, 2, 7, 3));
    KEEP(I16, SHUFFLE(e, f, 3, 1, 2, 0));
    KEEP(I16, SHUFFLE(e, f, 7, 5, 6, 4));
    KEEP(I16, SHUFFLE(e, f, 3, 0, 6, 5));
    KEEP(I16, SHUFFLE(e, f, 6, 7, 2, 3));
    KEEP(I16, SHUFFLE(e, f, 0, 5, 2, 7));
    KEEP(I16, SHUFFLE(e, f, 0, 0, 0, 0));
    KEEP(F16, SHUFFLE((F16)e, (F16)f, 1, 6, 3, 4));
    KEEP(F16, SHUFFLE((F16)e, (F16)f, 1, 1, 7, 7));
    KEEP(Q16, SHUFFLE(g, h, 0, 2));
    KEEP(Q16, SHUFFLE(g, h, 1, 3));
    KEEP(Q16, SHUFFLE(g, h, 3, 0));
    KEEP(Q16, SHUFFLE(g, h, 1, 0));
    KEEP(D16, SHUFFLE((D16)g, (D16)h, 1, 2));
}

// To a vector of another size, and from one: pieces of it, two together, and lanes of both.
static __attribute__((noinline)) void shuffles_resize(const void* p, const void* q)
{
    const I16 a = *(const I16*)p, b = *(const I16*)q;
    const H16 c = (H16)b;
    const I32 d = *(const I32*)p, e = *(const I32*)q;
    const C64 f = *(const C64*)p, g = *(const C64*)q;
    const H8 h = *(const H8*)q;
    KEEP(I32, SHUFFLE(a, b, 0, 1, 2, 3, 4, 5, 6, 7));
    KEEP(I32, SHUFFLE(a, b, 4, 5, 6, 7, 3, 2, 1, 0));
    KEEP(I8, SHUFFLE(a, b, 2, 3));
    KEEP(I8, SHUFFLE(a, b, 1, 6));
    KEEP(I8, SHUFFLE(a, a, 3, 0));
    KEEP(H8, SHUFFLE(c, c, 1, 3, 5, 7));
    KEEP(I16, SHUFFLE(d, e, 0, 1, 2, 3));
    KEEP(I16, SHUFFLE(d, e, 4, 5, 6, 7));
    KEEP(I16, SHUFFLE(d, e, 11, 12, 13, 14));
    KEEP(I16, SHUFFLE(d, e, 6, 7, 8, 9));
    KEEP(I16, SHUFFLE(d, e, 6, 9, 14, 1));
    KEEP(I16, SHUFFLE(d, e, 0, 4, 1, 9)); // an unpack but for the last, which is of a third block
    KEEP(I32, SHUFFLE(d, e, 0, 8, 1, 9, 4, 12, 5, 13));
    KEEP(I32, SHUFFLE(d, e, 4, 5, 6, 7, 8, 9, 10, 11));
    KEEP(D32, SHUFFLE((D32)d, (D32)e, 3, 2, 5, 0));
    KEEP(I64, SHUFFLE(d, e, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
    KEEP(C16, SHUFFLE(f, g, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32));
    KEEP(C16, SHUFFLE(f, g, 0, 64, 9, 73, 18, 82, 27, 91, 36, 100, 45, 109, 54, 118, 63, 127));
    KEEP(C4, SHUFFLE(f, g, 126, 3, 65, 40));
    KEEP(C16, SHUFFLE(f, g, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72));
    KEEP(H16, SHUFFLE(h, h, 0, 1, 2, 3, 7, 6, 5, 4));
    KEEP(C4, SHUFFLE((C4)a[0], (C4)a[1], 1, 6, 0, 7));
}

// A lane that is any, and a whole vector that is: what the named lanes have is defined.
static __attribute__((noinline)) void shuffles_any(const void* p)
{
    const Q16 a = *(const Q16*)p;
    const I16 b = (I16)a;
    const Q32 wide = SHUFFLE(a, __builtin_nondeterministic_value(a), 0, 1, 2, 3);
    const Q64 wider = SHUFFLE(a, a, 0, 1, -1, -1, 1, 0, -1, -1);
    const I16 some = SHUFFLE(b, b, -1, 2, -1, 0);
    const I16 more = SHUFFLE(b, b, 3, -1, -1, 4);
    const Q32 any = __builtin_nondeterministic_value(wide);
    const int number = __builtin_nondeterministic_value(some[1]);
    const Q32 zero = any - any;
    KEEP(Q16, SHUFFLE(wide, wide, 0, 1));
    KEEP(Q16, SHUFFLE(wider, wider, 4, 1));
    KEEP(Q32, zero);
    printf("any %d %d %d %d %d\n", some[1] == b[2], some[3] == b[0], more[0] == b[3], more[3] == b[0], number - number);
}

static int calls;
static int count_call(void)
{
    return ++calls;
}

static I16 count_vector_call(void)
{
    calls++;
    return (I16){ 1, 2, 3, 4 };
}

// __builtin_nondeterministic_value takes its argument's type and doesn't evaluate it: what it would change stays as it was. The
// results may be anything, so none is printed.
static __attribute__((noinline)) void unevaluated(const void* p)
{
    int n = 0;
    signed char c = 1;
    unsigned short s = 2;
    U64 u = 3;
    float f = 4;
    double g = 5;
    long double h = 6;
    _Bool b = 1;
    I16 v = { 7, 8 };
    Q32 w = { 9, 10 };
    C4 small = { 11 };
    const Q32* at = &w;
    const int from_int = __builtin_nondeterministic_value(n++), from_call = __builtin_nondeterministic_value(count_call());
    const signed char from_char = __builtin_nondeterministic_value((n += 2, c));
    const unsigned short from_short = __builtin_nondeterministic_value(s++);
    const U64 from_long = __builtin_nondeterministic_value(u += 7);
    const float from_float = __builtin_nondeterministic_value(f++);
    const double from_double = __builtin_nondeterministic_value(g *= 2);
    const long double from_long_double = __builtin_nondeterministic_value(h -= 1);
    const _Bool from_bool = __builtin_nondeterministic_value(b = n > 100);
    const I16 from_vector = __builtin_nondeterministic_value((v[1]++, v)), from_vector_call = __builtin_nondeterministic_value(count_vector_call());
    const Q32 from_wide = __builtin_nondeterministic_value((w[3] = 5, w)), from_place = __builtin_nondeterministic_value(*at++);
    const C4 from_small = __builtin_nondeterministic_value(({ int inner = n++; small[0] = (char)inner; small; }));
    const I16 half = SHUFFLE(*(const I16*)p, __builtin_nondeterministic_value((n++, v)), 0, 1, -1, -1);
    (void)from_int, (void)from_call, (void)from_char, (void)from_short, (void)from_long, (void)from_float, (void)from_double, (void)from_long_double, (void)from_bool;
    (void)from_vector, (void)from_vector_call, (void)from_wide, (void)from_place, (void)from_small;
    printf("unevaluated %d %d %d %d %d %g %g %g %d %d %d %d %d %d\n", n, calls, c, s, (int)u, f, g, (double)h, b, v[1], (int)w[3], small[0], at == &w, half[1] == (*(const I16*)p)[1]);
}

// The builtins that call the library's memset, memcpy and memmove, which nothing declares here. The sizes aren't constants, and the memmove's
// objects overlap.
static __attribute__((noinline)) void memory(U8* to, const U8* from, unsigned long size)
{
    __builtin_memset(to, 0x5a, size + 9);
    __builtin_memcpy(to + 1, from, size);
    __builtin_memmove(to + 4, to + 1, size);
}

// The same with pointers, sizes and a value that have to be converted. The upper half of each size's register is no part of it.
static __attribute__((noinline)) void converted(I16* to, const int* from, int size, short more, unsigned back, double value, int unused)
{
    __builtin_memset(to, value, more);
    __builtin_memcpy(to, from, size);
    __builtin_memmove((U8*)to + 3, to, back);
    mix(&unused, 4);
}

static __attribute__((noinline)) void baseline(const void* p, const void* q, int count)
{
    const I16 a = *(const I16*)p, b = *(const I16*)q;
    const H16 c = (H16)a, d = (H16)b;
    KEEP(I16, __builtin_ia32_pshufd(a, 0));
    KEEP(I16, __builtin_ia32_pshufd(a, 27));
    KEEP(I16, __builtin_ia32_pshufd(a, (3 << 6) | (1 << 4) | 2));
    KEEP(I16, __builtin_ia32_pshufd(a, 255));
    KEEP(Q16, __builtin_ia32_pmuludq128(a, b));
    KEEP(C16, __builtin_ia32_packsswb128(c, d));
    KEEP(C16, __builtin_ia32_packsswb128(d, c));
    KEEP(C16, __builtin_ia32_packsswb128(c, c));
    KEEP(H16, __builtin_ia32_packssdw128(a, b));
    KEEP(H16, __builtin_ia32_packssdw128(b, a));
    KEEP(H16, __builtin_ia32_packssdw128(a, a));
    KEEP(C16, __builtin_ia32_packuswb128(c, d));
    KEEP(C16, __builtin_ia32_packuswb128(d, c));
    KEEP(C16, __builtin_ia32_packuswb128(c, c));
    KEEP(Q16, __builtin_ia32_psllqi128((Q16)a, count));
    KEEP(Q16, __builtin_ia32_psrlqi128((Q16)a, count));
    KEEP(Q16, __builtin_ia32_psrlqi128((Q16)b, 13));
    KEEP(int, __builtin_ia32_pmovmskb128((C16)a));
    printf("%d", __builtin_ia32_pmovmskb128((C16)(a == b)) == 0xFFFF);
}

TARGET("ssse3") static void ssse3(const void* p, const void* q)
{
    const C16 a = *(const C16*)p, b = *(const C16*)q;
    KEEP(C16, __builtin_ia32_pshufb128(a, b));
    KEEP(C16, __builtin_ia32_pshufb128(b, a));
    KEEP(C16, __builtin_ia32_pshufb128(a, a));
    KEEP(C16, __builtin_ia32_palignr128(a, b, 0));
    KEEP(C16, __builtin_ia32_palignr128(a, b, 5));
    KEEP(C16, __builtin_ia32_palignr128(b, a, 15));
    KEEP(C16, __builtin_ia32_palignr128(a, b, 16));
    KEEP(C16, __builtin_ia32_palignr128(a, b, 27));
    KEEP(C16, __builtin_ia32_palignr128(a, b, 32));
}

// Each operand in turn is the one that dies, and the state goes around as the hashes' own code has it.
TARGET("sha") static void sha(const void* p, const void* q, const void* r)
{
    const I16 a = *(const I16*)p, b = *(const I16*)q, c = *(const I16*)r;
    KEEP(I16, __builtin_ia32_sha1nexte(a, b));
    KEEP(I16, __builtin_ia32_sha1msg1(a, b));
    KEEP(I16, __builtin_ia32_sha1msg2(a, b));
    KEEP(I16, __builtin_ia32_sha1rnds4(a, b, 0));
    KEEP(I16, __builtin_ia32_sha1rnds4(a, b, 1));
    KEEP(I16, __builtin_ia32_sha1rnds4(b, a, 2));
    KEEP(I16, __builtin_ia32_sha1rnds4(a, c, 3));
    KEEP(I16, __builtin_ia32_sha256msg1(a, b));
    KEEP(I16, __builtin_ia32_sha256msg2(a, b));
    KEEP(I16, __builtin_ia32_sha256rnds2(a, b, c));
    KEEP(I16, __builtin_ia32_sha256rnds2(c, a, b));
    I16 x = a, y = b;
    for (int i = 0; i < 9; i++)
    {
        const I16 next = __builtin_ia32_sha256rnds2(x, y, c + i);
        x = y;
        y = next ^ __builtin_ia32_sha256rnds2(y, next, x);
    }
    KEEP(I16, x + y);
}

TARGET("avx2") static void avx2(const void* p, const void* q)
{
    const Q32 a = *(const Q32*)p, b = *(const Q32*)q;
    KEEP(Q32, (Q32)__builtin_ia32_insert128i256(a, *(const Q16*)q, 0));
    KEEP(Q32, (Q32)__builtin_ia32_insert128i256(a, *(const Q16*)q, 1));
    KEEP(int, __builtin_ia32_pmovmskb256((C32)a));
    // Bits that are in one or the other, but not in both, except for one: in the low half, the high half, and in neither.
    const Q32 low = { (long long)(1ULL << 63), 0, 0, 0 }, high = { 0, 0, 0, 1 }, none = { 0 };
    printf("%d%d%d%d%d ", __builtin_ia32_ptestz256(a, b), __builtin_ia32_ptestz256(a, ~a), __builtin_ia32_ptestz256(a | low, ~a | low),
           __builtin_ia32_ptestz256(a | high, ~a | high), __builtin_ia32_ptestz256(a, none));
}

#define COMPARE(k) KEEP(U64, __builtin_ia32_ucmpb512_mask(a, b, k, ~0ull)); KEEP(U64, __builtin_ia32_ucmpb512_mask(a, near, k, mask))
TARGET("avx512f,avx512bw,avx512vbmi") static void avx512(const void* p, const void* q, U64 mask)
{
    const C64 a = *(const C64*)p, b = *(const C64*)q;
    const C64 near = __builtin_ia32_selectb_512(mask >> 7, a, b); // some of its bytes are a's
    COMPARE(0);
    COMPARE(1);
    COMPARE(2);
    COMPARE(3);
    COMPARE(4);
    COMPARE(5);
    COMPARE(6);
    COMPARE(7);
    KEEP(C64, near);
    KEEP(U64, __builtin_ia32_ucmpb512_mask(a, near, 4, 0xF0F0F0F0F0ull));
    KEEP(C64, __builtin_ia32_selectb_512(0, a, b));
    KEEP(C64, __builtin_ia32_selectb_512(~mask, b, near));
    KEEP(C64, __builtin_ia32_vpermi2varqi512(a, b, near));
    KEEP(C64, __builtin_ia32_vpermi2varqi512(b, a, a));
}

// Loads whose masked bytes are on a page that can't be read.
TARGET("avx512f,avx512bw") static void masked_loads(const void* p, U8* end)
{
    const C64 other = *(const C64*)p;
    for (int n = 0; n <= 64; n += n < 60 ? 13 : 1)
    {
        const U64 mask = n == 64 ? ~0ull : (1ull << n) - 1;
        KEEP(C64, __builtin_ia32_loaddquqi512_mask((const C64*)(end - n), other, mask & 0xFFFFFFFFFFFFFFF7ull));
    }
    KEEP(C64, __builtin_ia32_loaddquqi512_mask((const C64*)(end + 8), other, 0));
    KEEP(C64, __builtin_ia32_loaddquqi512_mask((const C64*)(end - 100), other, ~0ull));
}

static void cpuid(U32 leaf, U32* a, U32* b, U32* c, U32* d)
{
    __asm__ __volatile__("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

int main(void)
{
    static const int counts[8] = { 0, 1, 31, 32, 63, 64, 1000, -1 };
    U32 a, b, c, d, low = 0, high = 0, basic;
    cpuid(1, &a, &b, &basic, &d);
    cpuid(7, &a, &b, &c, &d);
    if ((basic >> 27) & 1)
    {
        __asm__ __volatile__("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    }
    const int has_ssse3 = (basic >> 9) & 1;
    const int has_sha = (b >> 29) & 1;
    const int has_avx2 = ((b >> 5) & 1) && (low & 6) == 6;
    const int has_avx512 = ((b >> 16) & 1) && ((b >> 30) & 1) && ((c >> 1) & 1) && (low & 0xE6) == 0xE6;
    static U8 x[64] __attribute__((aligned(64))), y[64] __attribute__((aligned(64))), z[64] __attribute__((aligned(64)));
    U8* const pages = mmap(0, 8192, 3, 0x22, -1, 0);
    fill(pages, 4096, 0);
    mprotect(pages + 4096, 4096, 0);
    line("start");
    for (int i = 0; i < 40; i++)
    {
        fill(x, 64, i & 1);
        fill(y, 64, i & 2);
        fill(z, 64, 0);
        U64 mask;
        fill(&mask, 8, 0);
        shuffles16(x, y);
        shuffles_resize(x, y);
        line("shuffles");
        shuffles_any(x);
        unevaluated(y);
        baseline(x, i % 5 == 0 ? x : y, counts[i & 7]);
        line(" baseline");
        U8 copies[96];
        fill(copies, 96, 0);
        memory(copies, x, (unsigned long)i);
        mix(copies, 96);
        line("memory");
        I16 lanes[6];
        fill(lanes, 96, 0);
        const U64 junk = state | 1ull << 63;
        converted(lanes, (const int*)(const void*)x, (int)(junk << 32 | (U64)i), (short)(i + 11), (unsigned)(junk << 32 | (U64)i), 65.75 + i, i);
        mix(lanes, 96);
        line("converted");
        if (has_ssse3)
        {
            ssse3(x, y);
            line("ssse3");
        }
        if (has_sha)
        {
            sha(x, y, z);
            line("sha");
        }
        if (has_avx2)
        {
            avx2(x, y);
            line("avx2");
        }
        if (has_avx512)
        {
            avx512(x, y, mask);
            masked_loads(z, pages + 4096);
            line("avx512");
        }
    }
    printf("ran: ssse3 %d, sha %d, avx2 %d, avx512 %d\n", has_ssse3, has_sha, has_avx2, has_avx512);
    return 0;
}
