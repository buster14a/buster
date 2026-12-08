// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4329: loads and stores through aligned(N) typedefs below their types' alignment, at the offsets their records give
// them and through pointers to unaligned bytes (xxHash's reads, the intrinsics headers' __m128_u). The bytes are read
// back one at a time, so that a member at the natural alignment's offset would change the result. The records read
// as bytes have no padding: struct s and struct vs have their members end to end.

typedef __attribute__((aligned(1))) unsigned long long u;
typedef unsigned int un32 __attribute__((aligned(1)));
typedef short s1 __attribute__((aligned(1)));
typedef double d4 __attribute__((aligned(4)));
typedef float v4u __attribute__((vector_size(16), aligned(1)));

struct s
{
    char c;
    u v;
    s1 h;
    char e;
    d4 d;
};

// (A record holding a vector isn't passed by value on the path: this one is a local's and a global's.)
struct vs
{
    char c;
    v4u w;
};

struct X
{
    long a;
    char b;
};

typedef struct X S1 __attribute__((aligned(1)));

_Static_assert(sizeof(struct s) == 20 && sizeof(struct vs) == 17, "struct s and struct vs have no padding");

struct holder
{
    char c;
    S1 x;
};

static struct s global = { 1, 0x0102030405060708ull, -3, 9, 2.5 };
static struct vs global_vector = { 4, { 1.0f, 2.0f, 3.0f, 4.0f } };
static u global_array[3] = { 11, 22, 33 };

static unsigned long bytes_hash(const void* p, unsigned long n)
{
    const unsigned char* b = (const unsigned char*)p;
    unsigned long h = 1469598103934665603ul;
    for (unsigned long i = 0; i < n; i += 1)
    {
        h = (h ^ b[i]) * 1099511628211ul;
    }
    return h;
}

static unsigned int read32(const void* p)
{
    return *(const un32*)p;
}

static unsigned int read32_block(const void* p)
{
    typedef unsigned int __attribute__((aligned(1))) local32;
    return *(const local32*)p;
}

static void write64(void* p, unsigned long long v)
{
    *(u*)p = v;
}

static u add_one(u value)
{
    return value + 1;
}

static long take(struct s value)
{
    return (long)value.v + value.h + (long)value.d + value.e;
}

static struct s make(long x)
{
    struct s r = { 2, (u)x * 3u, (s1)x, 5, (d4)x / 2 };
    return r;
}

long run(long x)
{
    unsigned char buffer[40];
    for (unsigned int i = 0; i < sizeof(buffer); i += 1)
    {
        buffer[i] = (unsigned char)(i * 7u + (unsigned int)x);
    }
    unsigned long h = bytes_hash(buffer, sizeof(buffer));
    h = h * 31u + read32(buffer + 1) + read32_block(buffer + 7);
    write64(buffer + 3, 0x1122334455667788ull ^ (unsigned long long)x);
    h = h * 31u + bytes_hash(buffer, sizeof(buffer));

    struct s local = make(x);
    local.v += 5;
    local.h -= 1;
    local.d *= 3;
    struct vs vector = { 6, { 0.5f, 1.5f, (float)x, 3.5f } };
    vector.w[1] += vector.w[2];
    vector.w = vector.w * vector.w;
    h = h * 31u + bytes_hash(&vector, sizeof(vector));
    u* pointer = &local.v;
    *pointer ^= 0xff;
    // (The pointers are compatible: a typedef's alignment isn't part of its type.)
    unsigned long long* plain = pointer;
    u* back = plain;
    h = h * 31u + (unsigned long)*back + add_one(local.v);
    h = h * 31u + bytes_hash(&local, sizeof(local));
    h = h * 31u + (unsigned long)take(local) + (unsigned long)take(global);

    global.v = add_one(global.v);
    global_vector.w[0] = (float)x;
    global_vector.w = global_vector.w + vector.w;
    h = h * 31u + bytes_hash(&global, sizeof(global)) + bytes_hash(&global_vector, sizeof(global_vector));

    global_array[1] += (u)x;
    h = h * 31u + bytes_hash(global_array, sizeof(global_array)) + global_array[1];

    struct holder holders[2] = { { 3, { 40, 4 } }, { 5, { 50, 6 } } };
    holders[1].x.a += x;
    S1 copy = holders[1].x;
    holders[0].x = copy;
    // (A struct X has padding after its b: only its a and b are read.)
    h = h * 31u + bytes_hash((unsigned char*)holders + 1, 9) + bytes_hash((unsigned char*)&holders[1] + 1, 9) + (unsigned long)copy.a;

    u array[4] = { 1, 2, 3, 4 };
    u total = 0;
    for (int i = 0; i < 4; i += 1)
    {
        total += array[i] * (u)x;
    }
    h = h * 31u + total;
    return (long)(h >> 1);
}
