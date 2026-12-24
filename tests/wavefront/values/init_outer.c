// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Arrays whose initializers come back to earlier elements by outer designators (#6254). The first one has so many addresses
// that the walks go over to finding an element's by where it lies (BUSTER_WF_DATA_RELOC_LOOKS), as they do in the others,
// which have more than the 16 that are looked through one by one. The elements are set
// from the first on, from the last on, and out of order; the harness prints which address or value each one ends with.

#include <stdint.h>

int32_t io_x[64];
static int32_t io_y[64];

typedef struct
{
    int32_t* a;
    int32_t* b;
} IoPair;
typedef struct
{
    int32_t k;
    union
    {
        struct
        {
            int32_t a, b;
        };
        struct
        {
            struct
            {
                int32_t c;
            } q;
            int32_t d;
        };
    };
} IoUnion;
typedef struct __attribute__((packed))
{
    char c;
    int32_t* p;
} IoPacked;

#define IO_UP(M) M(0) M(1) M(2) M(3) M(4) M(5) M(6) M(7) M(8) M(9) M(10) M(11) M(12) M(13) M(14) M(15) M(16) M(17) M(18) M(19)
#define IO_DOWN(M) M(19) M(18) M(17) M(16) M(15) M(14) M(13) M(12) M(11) M(10) M(9) M(8) M(7) M(6) M(5) M(4) M(3) M(2) M(1) M(0)
#define IO_MIXED(M) M(7) M(14) M(1) M(8) M(15) M(2) M(9) M(16) M(3) M(10) M(17) M(4) M(11) M(18) M(5) M(12) M(19) M(6) M(13) M(0)

#define IO_X(i) [i] = &io_x[i],
#define IO_Y(i) [i] = &io_y[i],
#define IO_ZERO(i) [19 - i / 2] = 0,
#define IO_A(i) [i].a = &io_x[i],
#define IO_BOTH(i) [i] = { &io_x[i], &io_y[i] },
#define IO_B(i) [i] = { .b = &io_y[i] },
#define IO_LIT(i) [i] = (IoPair){ &io_y[i], .a = &io_x[i + 20] }, // `.a` replaces what the literal itself gave
#define IO_LIT_B(i) [i] = (IoPair){ &io_y[i], &io_y[i + 1], .a = &io_x[i + 20] },
#define IO_NO_B(i) [i / 2].b = 0,
#define IO_NEAR(i) [i].a = &io_x[i], [i] = { .b = &io_y[i] }, [i].a = &io_y[i + 1],
#define IO_WIDE(i) [2 * i ... 2 * i + 1].a = &io_x[i], [2 * i ... 2 * i + 1] = { .b = &io_y[i] },
#define IO_D(i) [i].d = i + 1,
#define IO_U(i) [i] = { .a = i + 2 },
#define IO_KEEP(i) [i].b = i + 3,
#define IO_CHANGE(i) [i / 2].q.c = i + 4,
#define IO_SAME(i) [3].d = 1, [3] = { .a = i }, [3].k = i,
#define IO_PACKED(i) [i] = { 1, &io_x[i] },
#define IO_PACKED_P(i) [i].p = &io_y[i],

#define IO_POINTERS_1 { IO_DOWN(IO_X) }
#define IO_POINTERS_2 { IO_UP(IO_X) IO_MIXED(IO_Y) IO_UP(IO_ZERO) }
#define IO_PAIRS_1 { IO_UP(IO_A) IO_MIXED(IO_B) }
#define IO_PAIRS_2 { IO_MIXED(IO_BOTH) IO_UP(IO_LIT) }
#define IO_PAIRS_3 { IO_DOWN(IO_NEAR) }
#define IO_PAIRS_4 { IO_UP(IO_WIDE) }
#define IO_PAIRS_5 { IO_UP(IO_BOTH) IO_UP(IO_LIT_B) IO_MIXED(IO_NO_B) }
#define IO_UNIONS_1 { IO_UP(IO_D) IO_MIXED(IO_U) IO_DOWN(IO_KEEP) }
#define IO_UNIONS_2 { IO_MIXED(IO_D) IO_UP(IO_KEEP) IO_DOWN(IO_CHANGE) }
#define IO_UNIONS_3 { IO_UP(IO_D) IO_UP(IO_SAME) [3].b = 5 }
#define IO_PACKS { IO_UP(IO_PACKED) IO_MIXED(IO_PACKED_P) }

// 512 elements, each set again.
#define IO_8(M, i) M(i) M((i) + 1) M((i) + 2) M((i) + 3) M((i) + 4) M((i) + 5) M((i) + 6) M((i) + 7)
#define IO_64(M, i) IO_8(M, i) IO_8(M, (i) + 8) IO_8(M, (i) + 16) IO_8(M, (i) + 24) IO_8(M, (i) + 32) IO_8(M, (i) + 40) IO_8(M, (i) + 48) IO_8(M, (i) + 56)
#define IO_512(M) IO_64(M, 0) IO_64(M, 64) IO_64(M, 128) IO_64(M, 192) IO_64(M, 256) IO_64(M, 320) IO_64(M, 384) IO_64(M, 448)
#define IO_MANY_X(i) [i] = &io_x[(i) % 64],
#define IO_MANY_Y(i) [511 - (i)] = &io_y[(i) % 63],
static int32_t* io_many[] = { IO_512(IO_MANY_X) IO_512(IO_MANY_Y) };

static int32_t* io_pointers_1[] = IO_POINTERS_1;
static int32_t* io_pointers_2[] = IO_POINTERS_2;
static IoPair io_pairs_1[] = IO_PAIRS_1;
static IoPair io_pairs_2[] = IO_PAIRS_2;
static IoPair io_pairs_3[] = IO_PAIRS_3;
static IoPair io_pairs_4[] = IO_PAIRS_4;
static IoPair io_pairs_5[] = IO_PAIRS_5;
static _Thread_local IoPair io_thread[] = IO_PAIRS_1;
static IoUnion io_unions_1[] = IO_UNIONS_1;
static IoUnion io_unions_2[] = IO_UNIONS_2;
static IoUnion io_unions_3[] = IO_UNIONS_3;
static IoPacked io_packs[] = IO_PACKS;

// Which address P is: 1 to 64 in io_x, 101 to 164 in io_y, 0 for none.
static int32_t io_which(const int32_t* p)
{
    const uint64_t x = ((uint64_t)p - (uint64_t)io_x) / 4u;
    const uint64_t y = ((uint64_t)p - (uint64_t)io_y) / 4u;
    return p == 0 ? 0 : (x < 64u ? (int32_t)x + 1 : (y < 64u ? (int32_t)y + 101 : -1));
}

static uint32_t io_put_pointers(int32_t* out, int32_t* const* p, uint32_t n)
{
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        out[i] = io_which(p[i]);
    }
    return n;
}

static uint32_t io_put_unions(int32_t* out, const IoUnion* u, uint32_t n)
{
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        out[3u * i] = u[i].k;
        out[3u * i + 1u] = u[i].a;
        out[3u * i + 2u] = u[i].b;
    }
    return 3u * n;
}

#define IO_COUNT(v) (sizeof(v) / sizeof((v)[0]))

uint32_t io_static(uint32_t which, int32_t* out)
{
    uint32_t n = 0u;
    switch (which)
    {
        case 0u: n = io_put_pointers(out, io_pointers_1, IO_COUNT(io_pointers_1)); break;
        case 1u: n = io_put_pointers(out, io_pointers_2, IO_COUNT(io_pointers_2)); break;
        case 2u: n = io_put_pointers(out, &io_pairs_1[0].a, 2u * IO_COUNT(io_pairs_1)); break;
        case 3u: n = io_put_pointers(out, &io_pairs_2[0].a, 2u * IO_COUNT(io_pairs_2)); break;
        case 4u: n = io_put_pointers(out, &io_pairs_3[0].a, 2u * IO_COUNT(io_pairs_3)); break;
        case 5u: n = io_put_pointers(out, &io_pairs_4[0].a, 2u * IO_COUNT(io_pairs_4)); break;
        case 6u: n = io_put_pointers(out, &io_thread[0].a, 2u * IO_COUNT(io_thread)); break;
        case 7u: n = io_put_unions(out, io_unions_1, IO_COUNT(io_unions_1)); break;
        case 8u: n = io_put_unions(out, io_unions_2, IO_COUNT(io_unions_2)); break;
        case 9u: n = io_put_unions(out, io_unions_3, IO_COUNT(io_unions_3)); break;
        case 10u:
            for (n = 0u; n < IO_COUNT(io_packs); n += 1u)
            {
                out[n] = 1000 * io_packs[n].c + io_which(io_packs[n].p);
            }
            break;
        case 11u: n = io_put_pointers(out, &io_pairs_5[0].a, 2u * IO_COUNT(io_pairs_5)); break;
        case 12u: n = io_put_pointers(out, io_many, IO_COUNT(io_many)); break;
        default: break;
    }
    return n;
}

uint32_t io_auto_pointers(int32_t* out)
{
    int32_t* pointers[] = IO_POINTERS_2;
    return io_put_pointers(out, pointers, IO_COUNT(pointers));
}

uint32_t io_auto_pairs(int32_t* out)
{
    IoPair pairs[] = IO_PAIRS_2;
    return io_put_pointers(out, &pairs[0].a, 2u * IO_COUNT(pairs));
}

uint32_t io_auto_unions(uint32_t which, int32_t* out)
{
    IoUnion first[] = IO_UNIONS_1;
    IoUnion second[] = IO_UNIONS_3;
    return which == 0u ? io_put_unions(out, first, IO_COUNT(first)) : io_put_unions(out, second, IO_COUNT(second));
}

uint32_t io_auto_change(int32_t* out)
{
    IoUnion unions[] = IO_UNIONS_2;
    return io_put_unions(out, unions, IO_COUNT(unions));
}
