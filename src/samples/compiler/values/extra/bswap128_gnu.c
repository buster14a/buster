// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GCC's __builtin_bswap128 (#6758), which gcc accepts and clang 23 refuses: feature query, unsigned __int128 result
// type, single argument evaluation, register/stack/memory/volatile forms, signedness/extension/truncation across
// arithmetic types, file-scope and static-local constant initializers, explicit casts, shadowing, and preservation of
// __builtin_bswap16/32/64. The values suite compares wavefront's output against gcc's.

#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#if !__has_builtin(__builtin_bswap128)
#error "__has_builtin(__builtin_bswap128) must be 1"
#endif
#if __has_builtin(__builtin_bswap1280) || __has_builtin(__builtin_bswap12) || __has_builtin(__builtin_bswap256)
#error "prefix or unknown bswap query must be 0"
#endif
#if !__has_builtin(__builtin_bswap16) || !__has_builtin(__builtin_bswap32) || !__has_builtin(__builtin_bswap64)
#error "16/32/64 bswap feature queries must stay 1"
#endif

typedef unsigned __int128 u128;
typedef __int128 i128;
typedef unsigned int V4u __attribute__((vector_size(16)));

#define MK128(hi, lo) (((u128)(uint64_t)(hi) << 64) | (u128)(uint64_t)(lo))

static void print_u128(const char* tag, u128 v)
{
    printf("%s:%016llx%016llx\n", tag, (unsigned long long)(v >> 64), (unsigned long long)v);
}

static const u128 g_const_zero = __builtin_bswap128(0);
static const u128 g_const_one = __builtin_bswap128(1);
static const u128 g_const_pat = __builtin_bswap128(MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL));
static const u128 g_const_neg2 = __builtin_bswap128(-2);
static const u128 g_const_neg1_sc = __builtin_bswap128((signed char)-1);
static const u128 g_const_u8_hi = __builtin_bswap128((unsigned char)0x80u);
static const u128 g_const_nested = __builtin_bswap128(__builtin_bswap128(MK128(0xfedcba9876543210ULL, 0x0011223344556677ULL)));
static const u128 g_const_dbl = __builtin_bswap128(1.5);
static const u128 g_const_dbl_big = __builtin_bswap128(0x1.23456789abcdep+100);
static const u128 g_const_ldbl = __builtin_bswap128(0x1.23456789abcdef01p+100L);
static const u128 g_const_f128 = __builtin_bswap128(((__float128)0x123456789abcdef0ULL * 0x1p64q) + 0x0fedcba987654321ULL);
static const u128 g_const_cxd = __builtin_bswap128(__builtin_complex(0x1.23456789abcdep+100, 99.5));
static const u128 g_const_cx_lit = __builtin_bswap128(42.9 + 17.5i);
static const u128 g_const_arr[2] = {
    __builtin_bswap128(MK128(0x1122334455667788ULL, 0x99aabbccddeeff00ULL)),
    __builtin_bswap128((u128)0xab),
};
static const struct
{
    u128 a;
    u128 b;
} g_const_st = {
    __builtin_bswap128((u128)1),
    __builtin_bswap128(-1),
};
static const uint64_t g_const_hi64 = (uint64_t)(__builtin_bswap128(MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL)) >> 64);
static const uint64_t g_const_lo64 = (uint64_t)__builtin_bswap128(MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL));
static const int g_const_cp = __builtin_constant_p(__builtin_bswap128(1));

struct OffS
{
    int pad;
    int arr[8];
};
static const unsigned long g_off = __builtin_offsetof(struct OffS, arr[(int)(__builtin_bswap128((u128)3) >> 120)]);

struct Bits
{
    int s5 : 5;
    unsigned u5 : 5;
    long long s40 : 40;
    unsigned long long u40 : 40;
    unsigned long long u64 : 64;
};

struct __attribute__((packed)) PackedU128
{
    char pad;
    u128 v;
};

enum NegEnum
{
    NE_NEG = -3,
    NE_POS = 7,
};

enum BigEnum
{
    BE_BIG = 0x123456789abcdef0ULL,
};

static int eval_cnt;
static u128 data_arr[4] = {
    MK128(0x1020304050607080ULL, 0x90a0b0c0d0e0f001ULL),
    MK128(0x0123456789abcdefULL, 0xfedcba9876543210ULL),
    MK128(0x8000000000000000ULL, 0x0000000000000001ULL),
    MK128(0xffffffffffffffffULL, 0xfffffffffffffffeULL),
};

__attribute__((noinline))
static const u128* get_ptr(int idx)
{
    eval_cnt += 1;
    return &data_arr[idx];
}

__attribute__((noinline))
static u128 next_val(int* p)
{
    *p += 1;
    return MK128(0x0102030405060708ULL + (uint64_t)*p, 0x1112131415161718ULL + (uint64_t)*p);
}

__attribute__((noinline))
static u128 swap_reg_and_stack(u128 a, u128 b, u128 c, u128 d, u128 e)
{
    u128 r = __builtin_bswap128(a);
    r ^= __builtin_bswap128(b);
    r += __builtin_bswap128(c);
    r ^= __builtin_bswap128(d);
    r += __builtin_bswap128(e);
    return r;
}

__attribute__((noinline))
static u128 swap_mem_and_rax(int idx, const u128* p, const struct PackedU128* pk)
{
    u128 a = __builtin_bswap128(*get_ptr(idx));
    u128 b = __builtin_bswap128(*p);
    u128 c = __builtin_bswap128(pk->v);
    return a ^ b ^ c;
}

__attribute__((noinline))
static u128 swap_volatile(volatile u128* vp)
{
    (void)__builtin_bswap128(*vp);
    return __builtin_bswap128(*vp);
}

__attribute__((noinline))
static u128 swap_static_local(void)
{
    static const u128 loc = __builtin_bswap128(MK128(0xdeadbeefcafebabeULL, 0x0123456789abcdefULL));
    return loc;
}

__attribute__((noinline))
static u128 from_f128(__float128 x)
{
    return __builtin_bswap128(x);
}

__attribute__((noinline))
static u128 from_cxf(_Complex float x)
{
    return __builtin_bswap128(x);
}

__attribute__((noinline))
static u128 from_cxd(_Complex double x)
{
    return __builtin_bswap128(x);
}

__attribute__((noinline))
static u128 from_cxld(_Complex long double x)
{
    return __builtin_bswap128(x);
}

__attribute__((noinline))
static int test_shadowing(void)
{
    int __builtin_bswap128 = 42;
    return __builtin_bswap128;
}

__attribute__((noinline))
static void test_conversions(void)
{
    volatile _Bool b0 = 0;
    volatile _Bool b1 = 1;
    volatile signed char sc = -2;
    volatile unsigned char uc = 0x81u;
    volatile short sh = -3;
    volatile unsigned short ush = 0x8002u;
    volatile int si = -4;
    volatile int si_min = INT_MIN;
    volatile unsigned int ui = 0x80000003u;
    volatile long sl = -5L;
    volatile unsigned long ul = 0x0123456789abcdefUL;
    volatile long long sll = LLONG_MIN;
    volatile unsigned long long ull = 0xfedcba9876543210ULL;
    volatile i128 s128_neg = -((i128)1 << 100) - 7;
    volatile i128 s128_min = (i128)((u128)1 << 127);
    volatile enum NegEnum ne = NE_NEG;
    volatile enum BigEnum be = BE_BIG;
    struct Bits bf = { -3, 0x1fu, -2LL, 0x123456789aULL, 0x89abcdef01234567ULL };
    volatile float flt = 42.9f;
    volatile float flt_big = 0x1p80f;
    volatile double dbl = 0x1.23456789abcdep+100;
    volatile long double ldbl = 0x1.23456789abcdef01p+100L;
    __float128 q = ((__float128)0x0102030405060708ULL * 0x1p64q) + 0x090a0b0c0d0e0f10ULL;
    _Atomic int ai = -9;
    _Atomic unsigned long aul = 0x1122334455667788UL;

    print_u128("b0", __builtin_bswap128(b0));
    print_u128("b1", __builtin_bswap128(b1));
    print_u128("sc", __builtin_bswap128(sc));
    print_u128("uc", __builtin_bswap128(uc));
    print_u128("sh", __builtin_bswap128(sh));
    print_u128("ush", __builtin_bswap128(ush));
    print_u128("si", __builtin_bswap128(si));
    print_u128("si_min", __builtin_bswap128(si_min));
    print_u128("ui", __builtin_bswap128(ui));
    print_u128("sl", __builtin_bswap128(sl));
    print_u128("ul", __builtin_bswap128(ul));
    print_u128("sll", __builtin_bswap128(sll));
    print_u128("ull", __builtin_bswap128(ull));
    print_u128("s128_neg", __builtin_bswap128(s128_neg));
    print_u128("s128_min", __builtin_bswap128(s128_min));
    print_u128("ne", __builtin_bswap128(ne));
    print_u128("be", __builtin_bswap128(be));
    print_u128("bf_s5", __builtin_bswap128(bf.s5));
    print_u128("bf_u5", __builtin_bswap128(bf.u5));
    print_u128("bf_s40", __builtin_bswap128(bf.s40));
    print_u128("bf_u40", __builtin_bswap128(bf.u40));
    print_u128("bf_u64", __builtin_bswap128(bf.u64));
    print_u128("flt", __builtin_bswap128(flt));
    print_u128("flt_big", __builtin_bswap128(flt_big));
    print_u128("dbl", __builtin_bswap128(dbl));
    print_u128("ldbl", __builtin_bswap128(ldbl));
    print_u128("f128", from_f128(q));
    print_u128("cxf", from_cxf(42.9f + 77.5fi));
    print_u128("cxd", from_cxd(0x1.23456789abcdep+100 + 88.25i));
    print_u128("cxld", from_cxld(0x1.23456789abcdef01p+100L + 99.75Li));
    print_u128("ai", __builtin_bswap128(ai));
    print_u128("aul", __builtin_bswap128(aul));
    (void)__builtin_bswap128(ai);
}

int main(void)
{
    __auto_type at = __builtin_bswap128((u128)0x12);
    printf("type:%zu:%zu:%d:%d:%d:%d:%d\n",
           sizeof(__builtin_bswap128(0)),
           _Alignof(__typeof__(__builtin_bswap128(0))),
           _Generic(__builtin_bswap128(0), u128: 1, i128: 2, default: 3),
           _Generic(__builtin_bswap128((signed char)-1), u128: 1, default: 2),
           _Generic(__builtin_bswap128(1.5), u128: 1, default: 2),
           _Generic(at, u128: 1, default: 0),
           __builtin_bswap128((u128)0x80) > 0 && (__builtin_bswap128((u128)0x80) >> 120) == 0x80);
    printf("bswap16_32_64:%04x:%08x:%016llx\n",
           (unsigned)__builtin_bswap16(0x1234u),
           __builtin_bswap32(0x12345678u),
           (unsigned long long)__builtin_bswap64(0x0123456789abcdefULL));

    print_u128("g_zero", g_const_zero);
    print_u128("g_one", g_const_one);
    print_u128("g_pat", g_const_pat);
    print_u128("g_neg2", g_const_neg2);
    print_u128("g_neg1_sc", g_const_neg1_sc);
    print_u128("g_u8_hi", g_const_u8_hi);
    print_u128("g_nested", g_const_nested);
    print_u128("g_dbl", g_const_dbl);
    print_u128("g_dbl_big", g_const_dbl_big);
    print_u128("g_ldbl", g_const_ldbl);
    print_u128("g_f128", g_const_f128);
    print_u128("g_cxd", g_const_cxd);
    print_u128("g_cx_lit", g_const_cx_lit);
    print_u128("g_arr0", g_const_arr[0]);
    print_u128("g_arr1", g_const_arr[1]);
    print_u128("g_sta", g_const_st.a);
    print_u128("g_stb", g_const_st.b);
    printf("g_hilo:%016llx:%016llx:%d:%lu\n", (unsigned long long)g_const_hi64, (unsigned long long)g_const_lo64, g_const_cp, g_off);
    print_u128("loc", swap_static_local());

    for (int i = 0; i < 16; i += 1)
    {
        volatile u128 x = (u128)(unsigned)(0x10 + i) << (i * 8);
        u128 r = __builtin_bswap128(x);
        u128 rr = __builtin_bswap128(r);
        printf("pos%02d:%016llx%016llx:%d\n", i, (unsigned long long)(r >> 64), (unsigned long long)r, rr == x);
    }

    struct PackedU128 pk = { 0x55, MK128(0xaabbccddeeff0011ULL, 0x2233445566778899ULL) };
    eval_cnt = 0;
    print_u128("reg", swap_reg_and_stack(data_arr[0], data_arr[1], data_arr[2], data_arr[3], pk.v));
    print_u128("mem_rax", swap_mem_and_rax(1, &data_arr[2], &pk));
    printf("eval_cnt:%d\n", eval_cnt);

    int side = 0;
    print_u128("side1", __builtin_bswap128(next_val(&side)));
    u128 inc = MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL);
    print_u128("postinc", __builtin_bswap128(inc++));
    print_u128("preinc", __builtin_bswap128(++inc));
    print_u128("afterinc", inc);
    printf("side_cnt:%d\n", side);

    volatile u128 vtmp = data_arr[1];
    print_u128("vol", swap_volatile(&vtmp));
    test_conversions();

    V4u vec = { 0x01020304u, 0x05060708u, 0x090a0b0cu, 0x0d0e0f10u };
    print_u128("vec_cast", __builtin_bswap128((u128)vec));
    printf("shadow:%d\n", test_shadowing());
    return 0;
}
