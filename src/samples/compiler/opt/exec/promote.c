// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unified non-escaping aggregate & scalar promotion (#6315, #5759): verifies zero-memory String8 ABI round-trips,
// #5759 block-scoped same-name locals and *(T*)&x same-size punning (compiled with -fno-strict-aliasing on both arms),
// sub-eightbyte packing/unpacking, memset zero padding preservation across memcpy vs member-wise struct assignment,
// cross-block loop swaps, nested structs, memcpy/memmove, always_inline aliasing hazards, guard-page bounds,
// partial overlaps (via well-defined memcpy), and volatile barriers. Every sub-test is checked independently against
// exact expected values/bits in addition to matching clang -fno-strict-aliasing -O1 output line-for-line.
#define _GNU_SOURCE
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define NOINLINE __attribute__((noinline))
#define ALWAYS_INLINE static inline __attribute__((always_inline))

typedef struct String8
{
    const uint8_t* str;
    uint64_t size;
} String8;

typedef struct Char3
{
    uint8_t a;
    uint8_t b;
    uint8_t c;
} Char3;

typedef struct Float2
{
    float x;
    float y;
} Float2;

typedef struct Int3
{
    int32_t a;
    int32_t b;
    int32_t c;
} Int3;

typedef struct Padded
{
    uint8_t tag;
    uint32_t val;
    uint64_t tail;
} Padded;

typedef struct Outer40
{
    String8 head;
    uint64_t tag;
    String8 tail;
} Outer40;

typedef struct S24
{
    uint64_t a;
    uint64_t b;
    uint64_t c;
} S24;

typedef struct Big48
{
    uint64_t a[6];
} Big48;

static volatile uint64_t g_sink;
static uint8_t g_buf[64] = "wavefront_aggregate_promotion_test_6315_5759_payload_data_ok!";

NOINLINE static void take_int(int* p)
{
    *p += 17;
    g_sink ^= (uint64_t)(uint32_t)*p;
}

NOINLINE static String8 make_str8(uint64_t off, uint64_t len)
{
    String8 s;
    s.str = g_buf + (off & 15u);
    s.size = len;
    return s;
}

// #6315 headline: must touch ZERO frame memory (0 (%rbp) stores).
NOINLINE static uint64_t str8_size_only(uint64_t off, uint64_t len)
{
    String8 s = make_str8(off, len);
    return s.size;
}

// #6315 register-ABI round-trip: param -> mutate -> return, 0 frame stores.
NOINLINE static String8 str8_skip(String8 s, uint64_t n)
{
    if (n > s.size)
    {
        n = s.size;
    }
    s.str += n;
    s.size -= n;
    return s;
}

// #5759 punning: float <-> u32 and double <-> u64 with 0 frame stores (both arms use -fno-strict-aliasing).
NOINLINE static uint64_t pun_fp_bits(float f, double d)
{
    uint32_t fu = *(uint32_t*)&f;
    uint64_t du = *(uint64_t*)&d;
    float f2 = *(float*)&fu;
    double d2 = *(double*)&du;
    uint32_t fu2 = *(uint32_t*)&f2;
    uint64_t du2 = *(uint64_t*)&d2;
    return du2 ^ ((uint64_t)fu2 * UINT64_C(0x9E3779B97F4A7C15));
}

// #5759 small-union punning (inf32/neg_inf32 idiom): 0 frame stores.
NOINLINE static float union_fp_bits(uint32_t bits)
{
    union
    {
        uint32_t u;
        float f;
    } x;
    x.u = bits;
    return x.f;
}

// #5759 same-IR-type signed/unsigned punning (vdbeRecordDecodeInt idiom): 0 frame stores.
NOINLINE static int64_t pun_u32_to_i32(uint32_t y)
{
    return (int64_t)*(int32_t*)&y;
}

typedef uint64_t V2U64 __attribute__((vector_size(16)));

// #5759 soundness: mixing i128 (GPR pair) with v128 (XMM) must stay in memory safely without invalid bitcast.
NOINLINE static uint64_t pun_i128_v128(uint64_t lo, uint64_t hi)
{
    unsigned __int128 x = ((unsigned __int128)hi << 64) | (unsigned __int128)lo;
    V2U64 v = *(V2U64*)&x;
    return v[0] ^ (v[1] * 17u);
}

// #5759 block-scoped same-name locals: first escapes, second must still promote cleanly.
NOINLINE static int scoped_same_name(int a, int b)
{
    int acc = 0;
    if (a > 0)
    {
        int x = a + 3;
        take_int(&x);
        acc += x;
    }
    if (b > 0)
    {
        int x = b * 5;
        int y = *(int*)&x;
        acc += y + 1;
    }
    return acc;
}

NOINLINE static Char3 char3_rot(Char3 v)
{
    Char3 r;
    r.a = v.b;
    r.b = v.c;
    r.c = (uint8_t)(v.a + 1u);
    return r;
}

NOINLINE static Float2 float2_add(Float2 a, Float2 b)
{
    Float2 r;
    r.x = a.x + b.x;
    r.y = a.y - b.y;
    return r;
}

NOINLINE static Int3 int3_step(Int3 v, int32_t d)
{
    v.a += d;
    v.b ^= d * 3;
    v.c -= d;
    return v;
}

// Cross-block loop with simultaneous swap on promoted String8 homes.
NOINLINE static uint64_t loop_swap_str8(String8 a, String8 b, uint32_t n)
{
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        String8 tmp = a;
        a = b;
        b = tmp;
        a.size += (uint64_t)(i + 1u);
        if ((i & 1u) != 0u)
        {
            b.str += 1;
        }
    }
    return (uint64_t)(a.str - g_buf) * 131u + a.size * 17u + (uint64_t)(b.str - g_buf) * 31u + b.size;
}

// Byte-preservation contract: assign members -> write explicit padding bytes via character accesses -> memcpy -> exact padding + memcmp.
NOINLINE static int test_memset_padding_memcpy(uint8_t tag, uint32_t val, uint64_t tail)
{
    _Static_assert(sizeof(Padded) == 16u && __builtin_offsetof(Padded, tag) == 0u &&
                       __builtin_offsetof(Padded, val) == 4u && __builtin_offsetof(Padded, tail) == 8u,
                   "Padded layout");
    Padded a;
    Padded b;
    a.tag = tag;
    a.val = val;
    a.tail = tail;
    ((uint8_t*)&a)[1] = 0x11u;
    ((uint8_t*)&a)[2] = 0x22u;
    ((uint8_t*)&a)[3] = 0x33u;
    b.tag = tag;
    b.val = val;
    b.tail = tail;
    ((uint8_t*)&b)[1] = 0x11u;
    ((uint8_t*)&b)[2] = 0x22u;
    ((uint8_t*)&b)[3] = 0x33u;
    Padded ext_a;
    Padded ext_b;
    memset(&ext_a, 0xAA, sizeof(ext_a));
    memset(&ext_b, 0x55, sizeof(ext_b));
    memcpy(&ext_a, &a, sizeof(Padded));
    memcpy(&ext_b, &b, sizeof(Padded));
    const uint8_t* const ra = (const uint8_t*)&ext_a;
    const uint8_t* const rb = (const uint8_t*)&ext_b;
    const int pad_ok = (ra[1] == 0x11u && ra[2] == 0x22u && ra[3] == 0x33u &&
                        rb[1] == 0x11u && rb[2] == 0x22u && rb[3] == 0x33u) ? 1 : 0;
    const int fields_ok = (ext_a.tag == tag && ext_a.val == val && ext_a.tail == tail &&
                           ext_b.tag == tag && ext_b.val == val && ext_b.tail == tail) ? 1 : 0;
    return (memcmp(&ext_a, &ext_b, sizeof(Padded)) == 0 && pad_ok && fields_ok) ? 1 : 0;
}

// Struct-assignment contract: C permits unspecified padding on struct assignment, so verify member-by-member only.
NOINLINE static int test_struct_assign_fields(uint8_t tag, uint32_t val, uint64_t tail)
{
    Padded a;
    Padded b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.tag = tag;
    a.val = val;
    a.tail = tail;
    b.tag = tag;
    b.val = val;
    b.tail = tail;
    Padded ext_a;
    Padded ext_b;
    memset(&ext_a, 0xAA, sizeof(ext_a));
    memset(&ext_b, 0x55, sizeof(ext_b));
    ext_a = a;
    ext_b = b;
    return (ext_a.tag == tag && ext_a.val == val && ext_a.tail == tail &&
            ext_b.tag == tag && ext_b.val == val && ext_b.tail == tail) ? 1 : 0;
}

// always_inline aliasing hazard: f_inline(a, &a) must snapshot a before mutating *out.
ALWAYS_INLINE uint64_t inline_alias_step(String8 by_val, String8* by_ptr)
{
    by_ptr->size = by_ptr->size * 3u + 7u;
    by_ptr->str += 2;
    return by_val.size * 1000u + (uint64_t)(by_val.str - g_buf);
}

NOINLINE static uint64_t test_inline_alias(uint64_t off, uint64_t len)
{
    String8 a = make_str8(off, len);
    uint64_t before = inline_alias_step(a, &a);
    return before ^ (a.size * 13u + (uint64_t)(a.str - g_buf));
}

// Nested 40-byte struct + memcpy + overlapping memmove.
NOINLINE static uint64_t test_nested_and_memmove(uint64_t k)
{
    Outer40 o;
    memset(&o, 0, sizeof(o));
    o.head = make_str8(k, k + 10u);
    o.tag = k * 99u;
    o.tail = str8_skip(o.head, 3u);
    Outer40 copy;
    memcpy(&copy, &o, sizeof(Outer40));
    memmove(&copy.head, &copy.tail, sizeof(String8));
    // Overlapping memmove inside a 16-byte buffer.
    uint32_t arr[4] = { (uint32_t)k, (uint32_t)(k + 1u), (uint32_t)(k + 2u), (uint32_t)(k + 3u) };
    memmove(&arr[1], &arr[0], 3u * sizeof(uint32_t));
    return copy.head.size + copy.tag + copy.tail.size + (uint64_t)arr[0] + (uint64_t)arr[1] * 7u +
           (uint64_t)arr[2] * 49u + (uint64_t)arr[3] * 343u;
}

// 24-byte MEM-class parameter promoted to 3 scalars (dead fields dropped!).
NOINLINE static uint64_t test_mem_param_24(S24 s)
{
    return s.b * 3u + s.c;
}

// Partial overlap via well-defined memcpy (must stay in memory and produce exact little-endian byte extraction).
NOINLINE static uint64_t test_partial_overlap(uint64_t x)
{
    uint64_t v = x;
    uint8_t* bytes = (uint8_t*)&v;
    bytes[2] ^= 0x5Au;
    uint16_t mid = 0u;
    memcpy(&mid, bytes + 1, sizeof(mid));
    return v ^ ((uint64_t)mid << 7);
}

static uint64_t partial_overlap_oracle(uint64_t x)
{
    const uint64_t v = x ^ (UINT64_C(0x5A) << 16);
    const uint16_t mid = (uint16_t)((v >> 8) & UINT64_C(0xFFFF));
    return v ^ ((uint64_t)mid << 7);
}

// Volatile local (must NOT be promoted away).
NOINLINE static uint64_t test_volatile_local(uint64_t x)
{
    volatile uint64_t v = x;
    v = v + 11u;
    return v * 3u;
}

// Guard-page test for odd-sized 3-byte struct at exact end of mapped page.
NOINLINE static uint64_t test_guard_page(char* page_end)
{
    Char3* p = (Char3*)(page_end - sizeof(Char3));
    Char3 src = { 0x11u, 0x22u, 0x33u };
    *p = src;
    Char3 got = *p;
    Char3 rot = char3_rot(got);
    *p = rot;
    Char3 again = *p;
    return (uint64_t)again.a + ((uint64_t)again.b << 8) + ((uint64_t)again.c << 16);
}

static Big48 big48_copy(const Big48* p)
{
    return *p;
}

// Inlined multi-chunk aggregate return copied to an overlapping destination (buf + 16 vs buf).
NOINLINE static uint64_t test_inlined_overlap_48(uint64_t seed)
{
    uint64_t buf[8];
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        buf[i] = seed + (uint64_t)(i + 1u) * UINT64_C(0x1111111111111111);
    }
    Big48* const src = (Big48*)&buf[0];
    Big48* const dst = (Big48*)&buf[2];
    *dst = big48_copy(src);
    uint64_t h = 0u;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        h = h * 31u + buf[i];
    }
    return h;
}

static uint64_t inlined_overlap_48_oracle(uint64_t seed)
{
    uint64_t buf[8];
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        buf[i] = seed + (uint64_t)(i + 1u) * UINT64_C(0x1111111111111111);
    }
    uint64_t snap[6];
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        snap[i] = buf[i];
    }
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        buf[2u + i] = snap[i];
    }
    uint64_t h = 0u;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        h = h * 31u + buf[i];
    }
    return h;
}

// Scalar tracking boundary controls: 64 late sub-allocas (LATE_SUB_OVERFLOW), 64 addr-taken standalone scalars
// (addr_scal_vids[64]), 128 standalone small scalars (small_scal_vids[128]), and repeated addr/deref transitions.
ALWAYS_INLINE uint32_t inl_bump_u32(uint32_t* p, uint32_t d)
{
    const uint32_t old = *p;
    *p = old + d;
    return old;
}

#define WF_DECL_LATE_8(base, k)                                                                       \
    uint32_t base##0 = (k) + 0u; uint32_t base##1 = (k) + 1u;                                         \
    uint32_t base##2 = (k) + 2u; uint32_t base##3 = (k) + 3u;                                         \
    uint32_t base##4 = (k) + 4u; uint32_t base##5 = (k) + 5u;                                         \
    uint32_t base##6 = (k) + 6u; uint32_t base##7 = (k) + 7u;                                         \
    acc += *(uint32_t*)&base##0 + *(uint32_t*)&base##1 + *(uint32_t*)&base##2 + *(uint32_t*)&base##3 + \
           *(uint32_t*)&base##4 + *(uint32_t*)&base##5 + *(uint32_t*)&base##6 + *(uint32_t*)&base##7;

#define WF_DECL_ADDR_8(base, k)                                                                       \
    uint32_t base##0 = (k) + 0u; uint32_t base##1 = (k) + 1u;                                         \
    uint32_t base##2 = (k) + 2u; uint32_t base##3 = (k) + 3u;                                         \
    uint32_t base##4 = (k) + 4u; uint32_t base##5 = (k) + 5u;                                         \
    uint32_t base##6 = (k) + 6u; uint32_t base##7 = (k) + 7u;                                         \
    acc += inl_bump_u32(&base##0, 1u) + inl_bump_u32(&base##1, 1u) + inl_bump_u32(&base##2, 1u) +     \
           inl_bump_u32(&base##3, 1u) + inl_bump_u32(&base##4, 1u) + inl_bump_u32(&base##5, 1u) +     \
           inl_bump_u32(&base##6, 1u) + inl_bump_u32(&base##7, 1u);                                   \
    acc += base##0 + base##1 + base##2 + base##3 + base##4 + base##5 + base##6 + base##7;

#define WF_DECL_PUN_8(base, k)                                                                        \
    float base##0 = (float)((k) + 1u); float base##1 = (float)((k) + 2u);                             \
    float base##2 = (float)((k) + 3u); float base##3 = (float)((k) + 4u);                             \
    float base##4 = (float)((k) + 5u); float base##5 = (float)((k) + 6u);                             \
    float base##6 = (float)((k) + 7u); float base##7 = (float)((k) + 8u);                             \
    acc += ((*(const uint32_t*)&base##0) >> 16) + ((*(const uint32_t*)&base##1) >> 16) +              \
           ((*(const uint32_t*)&base##2) >> 16) + ((*(const uint32_t*)&base##3) >> 16) +              \
           ((*(const uint32_t*)&base##4) >> 16) + ((*(const uint32_t*)&base##5) >> 16) +              \
           ((*(const uint32_t*)&base##6) >> 16) + ((*(const uint32_t*)&base##7) >> 16);

// 65 late sub-allocas inside a non-entry block (crosses 63/64/65 LATE_SUB_OVERFLOW) + explicit pointer writes on #0, #63, #64.
NOINLINE static uint64_t test_late_sub_boundary(uint32_t seed, int take)
{
    uint64_t acc = 0u;
    if (take != 0)
    {
        WF_DECL_LATE_8(la, seed + 0u)
        WF_DECL_LATE_8(lb, seed + 8u)
        WF_DECL_LATE_8(lc, seed + 16u)
        WF_DECL_LATE_8(ld, seed + 24u)
        WF_DECL_LATE_8(le, seed + 32u)
        WF_DECL_LATE_8(lf, seed + 40u)
        WF_DECL_LATE_8(lg, seed + 48u)
        WF_DECL_LATE_8(lh, seed + 56u)
        uint32_t l64 = seed + 64u;
        uint32_t l65 = seed + 65u;
        int esc0 = (int)la0;
        int esc63 = (int)lh7;
        int esc64 = (int)l64;
        take_int(&esc0);
        take_int(&esc63);
        take_int(&esc64);
        acc += inl_bump_u32(&la0, 10u);
        acc += la0;
        acc += inl_bump_u32(&lh7, 20u);
        acc += lh7;
        acc += inl_bump_u32(&l64, 30u);
        acc += l64;
        acc += *(uint32_t*)&l65;
        acc += (uint64_t)(uint32_t)esc0 + (uint64_t)(uint32_t)esc63 + (uint64_t)(uint32_t)esc64;
    }
    return acc;
}

// 65 address-taken standalone small scalars in entry block (crosses 63/64/65 addr_scal_vids[64] threshold).
NOINLINE static uint64_t test_addr_scal_boundary(uint32_t seed)
{
    uint64_t acc = 0u;
    WF_DECL_ADDR_8(aa, seed + 0u)
    WF_DECL_ADDR_8(ab, seed + 8u)
    WF_DECL_ADDR_8(ac, seed + 16u)
    WF_DECL_ADDR_8(ad, seed + 24u)
    WF_DECL_ADDR_8(ae, seed + 32u)
    WF_DECL_ADDR_8(af, seed + 40u)
    WF_DECL_ADDR_8(ag, seed + 48u)
    WF_DECL_ADDR_8(ah, seed + 56u)
    uint32_t a64 = seed + 64u;
    uint32_t a65 = seed + 65u;
    acc += inl_bump_u32(&a64, 5u);
    acc += a64;
    acc += inl_bump_u32(&a65, 7u);
    acc += a65;
    int esc = (int)a64;
    take_int(&esc);
    return acc + (uint64_t)(uint32_t)esc;
}

// 129 standalone small scalars in entry block (crosses 127/128/129 small_scal_vids[128] threshold), mixing punning and &x.
NOINLINE static uint64_t test_standalone_boundary(uint32_t seed)
{
    uint64_t acc = 0u;
    WF_DECL_PUN_8(sa, seed + 0u)
    WF_DECL_PUN_8(sb, seed + 8u)
    WF_DECL_PUN_8(sc, seed + 16u)
    WF_DECL_PUN_8(sd, seed + 24u)
    WF_DECL_PUN_8(se, seed + 32u)
    WF_DECL_PUN_8(sf, seed + 40u)
    WF_DECL_PUN_8(sg, seed + 48u)
    WF_DECL_PUN_8(sh, seed + 56u)
    WF_DECL_PUN_8(si, seed + 64u)
    WF_DECL_PUN_8(sj, seed + 72u)
    WF_DECL_PUN_8(sk, seed + 80u)
    WF_DECL_PUN_8(sl, seed + 88u)
    WF_DECL_PUN_8(sm, seed + 96u)
    WF_DECL_PUN_8(sn, seed + 104u)
    WF_DECL_PUN_8(so, seed + 112u)
    WF_DECL_PUN_8(sp, seed + 120u)
    float s128 = (float)(seed + 129u);
    float s129 = (float)(seed + 130u);
    int e0 = (int)((*(const uint32_t*)&sa0) >> 16);
    int e127 = (int)((*(const uint32_t*)&sp7) >> 16);
    int e128 = (int)((*(const uint32_t*)&s128) >> 16);
    take_int(&e0);
    take_int(&e127);
    take_int(&e128);
    acc += ((*(const uint32_t*)&s128) >> 16) + ((*(const uint32_t*)&s129) >> 16) +
           (uint64_t)(uint32_t)e0 + (uint64_t)(uint32_t)e127 + (uint64_t)(uint32_t)e128;
    return acc;
}

// Repeated address/deref/inliner transitions on the same scalars across entry and inner scopes.
NOINLINE static uint64_t test_repeated_addr_deref(uint32_t seed)
{
    uint32_t x = seed + 11u;
    uint32_t y = seed + 29u;
    uint64_t acc = inl_bump_u32(&x, 3u);
    acc += *(const uint32_t*)&x;
    acc += inl_bump_u32(&x, 5u);
    uint32_t* const px = &x;
    *px += 7u;
    acc += x;
    acc += inl_bump_u32(&x, 11u);
    acc += x;
    if ((seed & 1u) != 0u)
    {
        uint32_t z = x ^ y;
        acc += inl_bump_u32(&z, 2u);
        acc += inl_bump_u32(&z, 4u);
        *(uint32_t*)&z ^= 0x55u;
        acc += z;
        acc += inl_bump_u32(&y, 9u);
        acc += y;
    }
    int ex = (int)x;
    take_int(&ex);
    take_int(&ex);
    return acc + (uint64_t)(uint32_t)ex + *(const uint32_t*)&y;
}

static uint64_t standalone_boundary_oracle(uint32_t seed)
{
    uint64_t acc = 0u;
    uint32_t b0 = 0u;
    uint32_t b127 = 0u;
    uint32_t b128 = 0u;
    for (uint32_t i = 0u; i < 130u; i += 1u)
    {
        const float fv = (float)(seed + i + 1u);
        uint32_t bits = 0u;
        memcpy(&bits, &fv, sizeof(bits));
        acc += (uint64_t)(bits >> 16);
        if (i == 0u)
        {
            b0 = bits >> 16;
        }
        else if (i == 127u)
        {
            b127 = bits >> 16;
        }
        else if (i == 128u)
        {
            b128 = bits >> 16;
        }
    }
    return acc + (uint64_t)(b0 + 17u) + (uint64_t)(b127 + 17u) + (uint64_t)(b128 + 17u);
}

static uint64_t loop_swap_oracle(uint64_t a_off, uint64_t a_sz, uint64_t b_off, uint64_t b_sz, uint32_t n)
{
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const uint64_t t_off = a_off;
        const uint64_t t_sz = a_sz;
        a_off = b_off;
        a_sz = b_sz;
        b_off = t_off;
        b_sz = t_sz;
        a_sz += (uint64_t)(i + 1u);
        if ((i & 1u) != 0u)
        {
            b_off += 1u;
        }
    }
    return a_off * 131u + a_sz * 17u + b_off * 31u + b_sz;
}

static int* g_saved_ptr;

NOINLINE static int save_addr_and_ret(int* p, int v)
{
    g_saved_ptr = p;
    return v;
}

// Controls for nested-scope address-taken scan (#5759): outer local addressed in deeper block,
// bidirectional same-name shadowing, self-referential initializer, comma declarator, for-init, and &((x)).
NOINLINE static uint64_t test_scope_addr_scan(int a)
{
    uint64_t acc = 0u;
    if (a > 0)
    {
        int x = a + 1;
        if (a >= 5)
        {
            take_int(&x);
        }
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        int x = a * 3;
        {
            int x = a + 2;
            take_int(&x);
            acc += (uint64_t)(uint32_t)x;
        }
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        int x = a * 4;
        {
            int x = a + 3;
            acc += (uint64_t)(uint32_t)x;
        }
        take_int(&x);
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        int x = a * 2;
        if (a > 5)
        {
            x += 9;
        }
        else
        {
            x -= 1;
        }
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        int x = save_addr_and_ret(&x, a + 5);
        take_int(g_saved_ptr);
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        int x = a + 4, *px = &x;
        take_int(px);
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        for (int x = 0; x < 4; x += 1)
        {
            if (x == 1)
            {
                take_int(&x);
            }
            acc += (uint64_t)(uint32_t)x;
        }
    }
    if (a > 0)
    {
        int x = a + 6;
        take_int(&((x)));
        acc += (uint64_t)(uint32_t)x;
    }
    return acc;
}

#define BUMP4(v) (v) += 1u; (v) += 1u; (v) += 1u; (v) += 1u;
#define BUMP16(v) BUMP4(v) BUMP4(v) BUMP4(v) BUMP4(v)
#define BUMP64(v) BUMP16(v) BUMP16(v) BUMP16(v) BUMP16(v)

// Bounded-scan overflow control: >1024 tokens between nested decl and &x (total fn <= 2048 tokens).
NOINLINE static uint64_t test_scope_scan_bounded(int a)
{
    uint64_t acc = 0u;
    if (a < 0)
    {
        int x = 1;
        take_int(&x);
        acc += (uint64_t)(uint32_t)x;
    }
    if (a > 0)
    {
        int x = a + 3;
        BUMP64(acc)
        BUMP64(acc)
        BUMP64(acc)
        BUMP64(acc)
        BUMP16(acc)
        BUMP4(acc)
        BUMP4(acc)
        take_int(&x);
        acc += (uint64_t)(uint32_t)x;
    }
    return acc;
}

typedef struct Pair64
{
    int64_t a;
    int64_t b;
} Pair64;

typedef struct Pair32
{
    int32_t x;
    int32_t y;
} Pair32;

typedef union __attribute__((transparent_union)) TuPair32
{
    uint64_t u;
    Pair32 p;
} TuPair32;

typedef struct __attribute__((packed)) Cross8
{
    int32_t a;
    int64_t b;
} Cross8;

typedef struct VolPair
{
    volatile int32_t a;
    int32_t b;
} VolPair;

typedef struct IntDbl
{
    int64_t i;
    double d;
} IntDbl;

typedef struct DblInt
{
    double d;
    int64_t i;
} DblInt;

NOINLINE static void write_prev_int(int* end)
{
    *(end - 1) = 77;
}

// Regression: late_alloca past-the-end pointer &x + 1 colliding with adjacent candidate sub-object y.
NOINLINE static uint64_t test_late_alloca_past_end_cand(int c)
{
    int out = 0;
    if (c > 0)
    {
        int x = 10;
        int y = 20;
        write_prev_int(&x + 1);
        int px = *(int*)&x;
        int py = *(int*)&y;
        out = x + y + px + py;
    }
    return (uint64_t)(uint32_t)out;
}

// Regression: late_alloca past-the-end pointer &x + 1 colliding with adjacent escaped sub-object y.
NOINLINE static uint64_t test_late_alloca_past_end_escaped(int c)
{
    int out = 0;
    if (c > 0)
    {
        int x = 10;
        int y = 20;
        take_int(&y);
        write_prev_int(&x + 1);
        int px = *(int*)&x;
        out = x + y + px;
    }
    return (uint64_t)(uint32_t)out;
}

NOINLINE static Pair64 make_pair64(int64_t v)
{
    Pair64 p = { v, v * 10 };
    return p;
}

NOINLINE static int64_t mutate_pair64(Pair64* p)
{
    p->a = 999;
    p->b = 888;
    return 2;
}

NOINLINE static int64_t consume_pair64(Pair64 p, int64_t k)
{
    return p.a + p.b + k;
}

// Regression: chained call-return and split-struct assignment snapshot must not reload mutated *p.
NOINLINE static uint64_t test_chained_call_assign(int64_t v)
{
    Pair64 dst = { 1, 2 };
    Pair64* const p = &dst;
    const int64_t r1 = consume_pair64((*p = make_pair64(v)), mutate_pair64(p));
    Pair64 s = make_pair64(v + 1);
    const int64_t r2 = consume_pair64((*p = s), mutate_pair64(p));
    return (uint64_t)(r1 * 1000 + r2);
}

// Regression: &__extension__ s and &_Generic(0, int: s) inside nested scope with same-name &s elsewhere.
NOINLINE static uint64_t test_ext_generic_scope(int64_t a)
{
    int64_t acc = 0;
    if (a < 0)
    {
        Pair64 s = { 1, 2 };
        (void)mutate_pair64(&s);
        acc += s.a;
    }
    if (a > 0)
    {
        Pair64 s = { a, a + 1 };
        (void)mutate_pair64(&__extension__ s);
        acc += s.a + s.b;
    }
    if (a > 0)
    {
        Pair64 s = { a, a + 2 };
        (void)mutate_pair64(&_Generic(0, int: s));
        acc += s.a + s.b;
    }
    return (uint64_t)acc;
}

NOINLINE static Cross8 make_cross8(int32_t a, int64_t b)
{
    Cross8 c = { a, b };
    return c;
}

NOINLINE static Cross8 step_cross8(Cross8 c)
{
    c.a += 3;
    c.b ^= INT64_C(0x1122334455667788);
    return c;
}

// Regression: packed struct with a field straddling the 8-byte boundary must not drop upper bytes.
NOINLINE static uint64_t test_packed_cross8(int32_t a)
{
    Cross8 c = make_cross8(a, INT64_C(0x0102030405060708));
    c = step_cross8(c);
    return (uint64_t)c.b + (uint64_t)(uint32_t)c.a;
}

// Regression: struct with volatile field must preserve volatile reads/writes.
NOINLINE static uint64_t test_volatile_struct_member(int32_t a)
{
    VolPair vp = { a, a + 3 };
    vp.a = vp.a + 5;
    VolPair vp2 = vp;
    return (uint64_t)(uint32_t)(vp2.a * 10 + vp2.b);
}

// Regression: split struct overwritten twice in the same loop block across iterations.
NOINLINE static uint64_t test_split_loop_overwrite(int n)
{
    Pair64 a = { 1, 2 };
    Pair64 b = { 3, 5 };
    for (int i = 0; i < n; i += 1)
    {
        Pair64 t = a;
        a = b;
        b = make_pair64(t.a + b.b);
        a = b;
        a.b += i;
    }
    return (uint64_t)(a.a + a.b + b.a + b.b);
}

NOINLINE static uint64_t accept_tu_pair32(TuPair32 arg)
{
    return (uint64_t)(uint32_t)arg.p.x * 100u + (uint64_t)(uint32_t)arg.p.y;
}

// Regression: split small struct passed to a transparent_union parameter.
NOINLINE static uint64_t test_split_transparent_union(int32_t x, int32_t y)
{
    Pair32 s = { x, y };
    return accept_tu_pair32(s);
}

// Regression: setjmp/longjmp preserving unmodified split struct + scalar and volatile locals.
NOINLINE static uint64_t test_setjmp_promotion(int64_t a)
{
    jmp_buf jb;
    volatile int jumped = 0;
    Pair64 unmod = make_pair64(a);
    int64_t unmod_s = a + 7;
    volatile int64_t mod_v = a;
    if (setjmp(jb) == 0)
    {
        mod_v = mod_v + 100;
        jumped = 1;
        longjmp(jb, 1);
    }
    return (uint64_t)(unmod.a + unmod.b + unmod_s + mod_v + jumped);
}

// Regression: 8-byte union punning between pointer and double promotes cleanly via I64.
NOINLINE static uint64_t test_union_ptr_f64_pun(uint64_t off)
{
    union
    {
        const uint8_t* p;
        double d;
    } u1;
    u1.p = g_buf + (off & 15u);
    const double bits = u1.d;
    union
    {
        double d;
        const uint8_t* p;
    } u2;
    u2.d = bits;
    return (uint64_t)(u2.p - g_buf);
}

NOINLINE static IntDbl step_int_dbl(IntDbl v, int64_t k)
{
    v.i += k;
    v.d += 1.5;
    return v;
}

NOINLINE static DblInt step_dbl_int(DblInt v, int64_t k)
{
    v.d -= 0.25;
    v.i ^= k;
    return v;
}

NOINLINE static uint64_t spilled_agg_args(int64_t g0, int64_t g1, int64_t g2, int64_t g3, int64_t g4,
                                          Pair64 spilled_p, double x0, double x1, double x2, double x3, double x4,
                                          double x5, double x6, double x7, DblInt spilled_di)
{
    const int64_t gs = g0 + g1 + g2 + g3 + g4 + spilled_p.a + spilled_p.b + spilled_di.i;
    const int64_t xs = (int64_t)((x0 + x1 + x2 + x3 + x4 + x5 + x6 + x7 + spilled_di.d) * 4.0);
    return (uint64_t)(gs * 100 + xs);
}

// Regression: mixed INT_SSE / SSE_INT returns and stack-spilled 2-register aggregate arguments.
NOINLINE static uint64_t test_mixed_abi_and_spilled(int64_t k)
{
    IntDbl id = step_int_dbl((IntDbl){ k, 2.25 }, 5);
    DblInt di = step_dbl_int((DblInt){ id.d, id.i }, 3);
    Pair64 sp = make_pair64(k + 2);
    return spilled_agg_args(1, 2, 3, 4, 5, sp, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, di);
}

static int check_u64(const char* name, uint64_t got, uint64_t want)
{
    printf("%s=%016llx\n", name, (unsigned long long)got);
    if (got != want)
    {
        fprintf(stderr, "FAIL %s: got %016llx want %016llx\n", name, (unsigned long long)got, (unsigned long long)want);
    }
    return got == want ? 1 : 0;
}

int main(void)
{
    int rc = 1;
    char* const pages = mmap(NULL, 8192u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pages != MAP_FAILED && mprotect(pages + 4096, 4096u, PROT_NONE) == 0)
    {
        int ok = 1;
        ok &= check_u64("str8_size_only", str8_size_only(3u, 42u), 42u);

        const String8 s1 = str8_skip(make_str8(1u, 20u), 5u);
        ok &= check_u64("str8_skip_off", (uint64_t)(s1.str - g_buf), 6u);
        ok &= check_u64("str8_skip_size", s1.size, 15u);

        const String8 s2 = str8_skip(make_str8(1u, 3u), 9u);
        ok &= check_u64("str8_skip_clamp_off", (uint64_t)(s2.str - g_buf), 4u);
        ok &= check_u64("str8_skip_clamp_size", s2.size, 0u);

        // Exact IEEE-754 bits: 3.25f = 0x40500000, -12.75 = 0xC029800000000000;
        // -0.0f = 0x80000000, 1.5 = 0x3FF8000000000000.
        const uint64_t want_pun1 = UINT64_C(0xC029800000000000) ^ (UINT64_C(0x40500000) * UINT64_C(0x9E3779B97F4A7C15));
        const uint64_t want_pun2 = UINT64_C(0x3FF8000000000000) ^ (UINT64_C(0x80000000) * UINT64_C(0x9E3779B97F4A7C15));
        ok &= check_u64("pun_fp_bits_1", pun_fp_bits(3.25f, -12.75), want_pun1);
        ok &= check_u64("pun_fp_bits_2", pun_fp_bits(-0.0f, 1.5), want_pun2);

        const float uf = union_fp_bits(UINT32_C(0x7F800000));
        uint32_t uf_bits = 0u;
        memcpy(&uf_bits, &uf, sizeof(uf_bits));
        ok &= check_u64("union_fp_bits", (uint64_t)uf_bits, UINT64_C(0x7F800000));
        ok &= check_u64("pun_u32_to_i32_neg", (uint64_t)pun_u32_to_i32(UINT32_C(0xFFFFFFFE)),
                        UINT64_C(0xFFFFFFFFFFFFFFFE));
        ok &= check_u64("pun_i128_v128", pun_i128_v128(UINT64_C(0x1122334455667788), UINT64_C(0x99AABBCCDDEEFF01)),
                        UINT64_C(0x1122334455667788) ^ (UINT64_C(0x99AABBCCDDEEFF01) * 17u));

        ok &= check_u64("scoped_same_name_pos", (uint64_t)(uint32_t)scoped_same_name(7, 11), 83u);
        ok &= check_u64("scoped_same_name_neg", (uint64_t)(uint32_t)scoped_same_name(-1, 9), 46u);
        ok &= check_u64("scoped_sink", g_sink, 27u);

        const Char3 c3 = char3_rot((Char3){ 10u, 20u, 30u });
        ok &= check_u64("char3_rot", (uint64_t)c3.a + ((uint64_t)c3.b << 8) + ((uint64_t)c3.c << 16),
                        20u + (30u << 8) + (11u << 16));

        const Float2 f2 = float2_add((Float2){ 1.5f, 4.25f }, (Float2){ 2.25f, 1.75f });
        // Exact IEEE-754 bits: 3.75f = 0x40700000, 2.5 = 0x4004000000000000.
        uint32_t f2x_bits = 0u;
        uint32_t f2y_bits = 0u;
        memcpy(&f2x_bits, &f2.x, sizeof(f2x_bits));
        memcpy(&f2y_bits, &f2.y, sizeof(f2y_bits));
        ok &= check_u64("float2_add_x", (uint64_t)f2x_bits, UINT64_C(0x40700000));
        ok &= check_u64("float2_add_y", (uint64_t)f2y_bits, UINT64_C(0x40200000));
        const uint64_t want_pun_f2 = UINT64_C(0x4004000000000000) ^ (UINT64_C(0x40700000) * UINT64_C(0x9E3779B97F4A7C15));
        ok &= check_u64("float2_pun", pun_fp_bits(f2.x, (double)f2.y), want_pun_f2);

        const Int3 i3 = int3_step((Int3){ 10, 20, 30 }, 7);
        ok &= check_u64("int3_step_a", (uint64_t)(uint32_t)i3.a, 17u);
        ok &= check_u64("int3_step_b", (uint64_t)(uint32_t)i3.b, (uint64_t)(20u ^ 21u));
        ok &= check_u64("int3_step_c", (uint64_t)(uint32_t)i3.c, 23u);

        ok &= check_u64("loop_swap_str8", loop_swap_str8(make_str8(2u, 10u), make_str8(5u, 25u), 7u),
                        loop_swap_oracle(2u, 10u, 5u, 25u, 7u));
        ok &= check_u64("memset_padding_memcpy",
                        (uint64_t)(uint32_t)test_memset_padding_memcpy(0x3Cu, 0x12345678u, UINT64_C(0xCAFEBABE11223344)),
                        1u);
        ok &= check_u64("struct_assign_fields",
                        (uint64_t)(uint32_t)test_struct_assign_fields(0x3Cu, 0x12345678u, UINT64_C(0xCAFEBABE11223344)),
                        1u);
        ok &= check_u64("inline_alias", test_inline_alias(4u, 19u), (19u * 1000u + 4u) ^ (64u * 13u + 6u));
        // k = 5: head.size = tail.size = 12, tag = 495, arr = {5, 5, 6, 7} -> 12+495+12 + 5 + 35 + 294 + 2401 = 3254.
        ok &= check_u64("nested_and_memmove", test_nested_and_memmove(5u), 3254u);
        ok &= check_u64("mem_param_24", test_mem_param_24((S24){ 11u, 22u, 33u }), 99u);
        ok &= check_u64("partial_overlap", test_partial_overlap(UINT64_C(0x0123456789ABCDEF)),
                        partial_overlap_oracle(UINT64_C(0x0123456789ABCDEF)));
        ok &= check_u64("volatile_local", test_volatile_local(99u), 330u);
        ok &= check_u64("guard_page", test_guard_page(pages + 4096), 0x22u + (0x33u << 8) + (0x12u << 16));
        ok &= check_u64("inlined_overlap_48", test_inlined_overlap_48(UINT64_C(0xABCDEF0123456789)),
                        inlined_overlap_48_oracle(UINT64_C(0xABCDEF0123456789)));
        // late_sub_boundary(100, 1): sum(100..163)=8416, bumps: 914, l65: 165, esc (+17 each): 478 -> 9973.
        ok &= check_u64("late_sub_boundary", test_late_sub_boundary(100u, 1), 9973u);
        // addr_scal_boundary(10): 2*sum(10..73)+64=5376, a64: 153, a65: 157, esc (79+17): 96 -> 5782.
        ok &= check_u64("addr_scal_boundary", test_addr_scal_boundary(10u), 5782u);
        ok &= check_u64("standalone_boundary", test_standalone_boundary(7u), standalone_boundary_oracle(7u));
        // repeated_addr_deref(13): x=24->27->32->39->50 (acc=206), z=24->26->30^0x55=75, y=42->51 (+218=424), ex=50->84, +y=51 -> 559.
        ok &= check_u64("repeated_addr_deref", test_repeated_addr_deref(13u), 559u);
        // scope_addr_scan(10): 28 + (29+30) + (13+57) + 29 + 32 + 31 + 18 + 33 = 300.
        ok &= check_u64("scope_addr_scan", test_scope_addr_scan(10), 300u);
        // scope_scan_bounded(10): 280 bumps + (10 + 3 + 17) = 310.
        ok &= check_u64("scope_scan_bounded", test_scope_scan_bounded(10), 310u);
        // late_alloca_past_end_cand(1): 77 + 20 + 77 + 20 = 194.
        ok &= check_u64("late_alloca_past_end_cand", test_late_alloca_past_end_cand(1), 194u);
        // late_alloca_past_end_escaped(1): 77 + 37 + 77 = 191.
        ok &= check_u64("late_alloca_past_end_escaped", test_late_alloca_past_end_escaped(1), 191u);
        // chained_call_assign(7): 79 * 1000 + 90 = 79090.
        ok &= check_u64("chained_call_assign", test_chained_call_assign(7), 79090u);
        // ext_generic_scope(10): (999 + 888) * 2 = 3774.
        ok &= check_u64("ext_generic_scope", test_ext_generic_scope(10), 3774u);
        // packed_cross8(5): (0x0102030405060708 ^ 0x1122334455667788) + 8 = 0x1020304050607088.
        ok &= check_u64("packed_cross8", test_packed_cross8(5), UINT64_C(0x1020304050607088));
        // volatile_struct_member(12): 17 * 10 + 15 = 185.
        ok &= check_u64("volatile_struct_member", test_volatile_struct_member(12), 185u);
        // split_loop_overwrite(4): 7986 + 79863 + 7986 + 79860 = 175695.
        ok &= check_u64("split_loop_overwrite", test_split_loop_overwrite(4), 175695u);
        // split_transparent_union(11, 22): 11 * 100 + 22 = 1122.
        ok &= check_u64("split_transparent_union", test_split_transparent_union(11, 22), 1122u);
        // setjmp_promotion(10): 10 + 100 + 17 + 110 + 1 = 238.
        ok &= check_u64("setjmp_promotion", test_setjmp_promotion(10), 238u);
        // union_ptr_f64_pun(7): 7.
        ok &= check_u64("union_ptr_f64_pun", test_union_ptr_f64_pun(7u), 7u);
        // mixed_abi_and_spilled(10): id={15, 3.75}, di={3.5, 12}, sp={12, 120}, gs=159, xs=(36+3.5)*4=158 -> 16058.
        ok &= check_u64("mixed_abi_and_spilled", test_mixed_abi_and_spilled(10), 16058u);
        rc = ok ? 0 : 1;
    }
    return rc;
}
