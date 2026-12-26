// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unified non-escaping aggregate & scalar promotion (#6315, #5759): verifies zero-memory String8 ABI round-trips,
// #5759 block-scoped same-name locals and *(T*)&x same-size punning, sub-eightbyte packing/unpacking, memset zero
// padding preservation, cross-block loop swaps, nested structs, memcpy/memmove, always_inline aliasing hazards,
// guard-page bounds, partial overlaps, and volatile barriers. clang's output is the oracle.
#define _GNU_SOURCE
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

typedef struct PadSecond
{
    uint64_t pad_unused;
    uint64_t second;
} PadSecond;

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

// #5759 punning: float <-> u32 and double <-> u64 with 0 frame stores.
NOINLINE static uint64_t pun_fp_bits(float f, double d)
{
    uint32_t fu = *(uint32_t*)&f;
    uint64_t du = *(uint64_t*)&d;
    float f2 = *(float*)&fu;
    double d2 = *(double*)&du;
    uint32_t fu2 = *(uint32_t*)&f2;
    uint64_t du2 = *(uint64_t*)&d2;
    return du2 ^ ((uint64_t)fu2 * 0x9E3779B97F4A7C15ULL);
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
    for (uint32_t i = 0; i < n; i += 1u)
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

// Padding preservation: memset 0 -> assign fields -> store to external memory -> memcmp.
NOINLINE static int test_memset_padding(uint8_t tag, uint32_t val, uint64_t tail)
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
    return memcmp(&ext_a, &ext_b, sizeof(Padded));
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

// Partial overlap (must stay in memory and produce exact little-endian byte extraction).
NOINLINE static uint64_t test_partial_overlap(uint64_t x)
{
    uint64_t v = x;
    uint8_t* bytes = (uint8_t*)&v;
    bytes[2] ^= 0x5Au;
    uint16_t mid = *(uint16_t*)(bytes + 1);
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

typedef struct Big48
{
    uint64_t a[6];
} Big48;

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

int main(void)
{
    int rc = 1;
    char* const pages = mmap(NULL, 8192u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pages != MAP_FAILED && mprotect(pages + 4096, 4096u, PROT_NONE) == 0)
    {
        uint64_t h = 0u;
        h = h * 31u + str8_size_only(3u, 42u);
        String8 s1 = str8_skip(make_str8(1u, 20u), 5u);
        h = h * 31u + s1.size + (uint64_t)(s1.str - g_buf);
        h = h * 31u + pun_fp_bits(3.25f, -12.75);
        h = h * 31u + (uint64_t)(uint32_t)scoped_same_name(7, 11);
        h = h * 31u + (uint64_t)(uint32_t)scoped_same_name(-1, 9);
        Char3 c3 = char3_rot((Char3){ 10u, 20u, 30u });
        h = h * 31u + (uint64_t)c3.a + ((uint64_t)c3.b << 8) + ((uint64_t)c3.c << 16);
        Float2 f2 = float2_add((Float2){ 1.5f, 4.25f }, (Float2){ 2.25f, 1.75f });
        h = h * 31u + pun_fp_bits(f2.x, (double)f2.y);
        Int3 i3 = int3_step((Int3){ 10, 20, 30 }, 7);
        h = h * 31u + (uint64_t)(uint32_t)(i3.a ^ i3.b ^ i3.c);
        h = h * 31u + loop_swap_str8(make_str8(2u, 10u), make_str8(5u, 25u), 7u);
        h = h * 31u + (uint64_t)(uint32_t)(test_memset_padding(0x3Cu, 0x12345678u, UINT64_C(0xCAFEBABE11223344)) == 0 ? 1 : 0);
        h = h * 31u + test_inline_alias(4u, 19u);
        h = h * 31u + test_nested_and_memmove(5u);
        h = h * 31u + test_mem_param_24((S24){ 11u, 22u, 33u });
        h = h * 31u + test_partial_overlap(UINT64_C(0x0123456789ABCDEF));
        h = h * 31u + test_volatile_local(99u);
        h = h * 31u + test_guard_page(pages + 4096);
        h = h * 31u + test_inlined_overlap_48(UINT64_C(0xABCDEF0123456789));
        h ^= g_sink;
        printf("promote_hash=%016llx\n", (unsigned long long)h);
        rc = 0;
    }
    return rc;
}
