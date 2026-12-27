// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unsized array compound literals of aggregates under brace elision (#5421): the element count follows the element
// type, as for a declared unsized array (#5376), both for `sizeof` of the literal and for the storage the literal
// gets. cl_locals gives, for literals in a function, `sizeof` and the hash of the literal's bytes; cl_globals gives
// `sizeof` at file scope and the hash of the bytes of literals that initialize file-scope pointers. The cases cover
// partial final elements, nested braces among elided values, designators that move the index back and forward, 2-D
// and 3-D scalar arrays and a struct type declared in the type name. Scalar element types keep their top-level count
// unless the initializer has a `[` at its top level: designators that move the index back and forward, mixed with plain
// values and ranges, are counted as a declared array's, and so is a subscript in a value.

#include <stddef.h>
#include <stdint.h>

typedef struct ClPair
{
    int32_t kind;
    int32_t value;
} ClPair;

typedef struct ClMix
{
    uint8_t kind;
    uint8_t width;
    int16_t value;
} ClMix;

typedef struct ClHolder
{
    int32_t x;
    ClMix pairs[2];
} ClHolder;

static uint64_t cl_mix(uint64_t h, uint64_t v)
{
    h ^= v + UINT64_C(0x9e3779b97f4a7c15) + (h << 6) + (h >> 2);
    return h * UINT64_C(0xff51afd7ed558ccd);
}

static uint64_t cl_bytes_hash(const void* p, size_t n)
{
    const unsigned char* const b = (const unsigned char*)p;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0u; i < n; i += 1u)
    {
        h = cl_mix(h, b[i]);
    }
    return cl_mix(h, n);
}

static void cl_put(uint64_t* out, uint32_t* n, const void* p, size_t size)
{
    out[*n] = size;
    out[*n + 1u] = cl_bytes_hash(p, size);
    *n += 2u;
}

// The literal's size and the hash of its bytes.
#define CL_CASE(T, ...)                                                    \
    do                                                                 \
    {                                                                  \
        const void* const cl_p = (T){ __VA_ARGS__ };                  \
        cl_put(out, &n, cl_p, sizeof((T){ __VA_ARGS__ }));            \
    } while (0)

typedef ClPair ClPairs[];
typedef ClMix ClMixes[];
typedef ClHolder ClHolders[];
typedef int32_t ClRows2[][2];
typedef int32_t ClRows3[][3];
typedef int32_t ClCube[][2][2];
typedef int32_t ClInts[];
typedef char ClChars[];

ClPair* cl_g_tail = (ClPair[]){ 1, 2, 3, 4, 5, 6, 7 };
const size_t cl_g_tail_size = sizeof((ClPair[]){ 1, 2, 3, 4, 5, 6, 7 });
int32_t (*cl_g_rows)[2] = (int32_t[][2]){ 1, 2, 3 };
const size_t cl_g_rows_size = sizeof((int32_t[][2]){ 1, 2, 3 });
ClPair* cl_g_mixed = (ClPair[]){ { 1, 2 }, 3, 4 };
const size_t cl_g_mixed_size = sizeof((ClPair[]){ { 1, 2 }, 3, 4 });
ClMix* cl_g_back = (ClMix[]){ [4] = 1, 2, 3, 4, [1] = 9 };
const size_t cl_g_back_size = sizeof((ClMix[]){ [4] = 1, 2, 3, 4, [1] = 9 });
ClMix* cl_g_chain = (ClMix[]){ [2].width = 5, 2 };
const size_t cl_g_chain_size = sizeof((ClMix[]){ [2].width = 5, 2 });
int32_t (*cl_g_rows_des)[3] = (int32_t[][3]){ 1, { 2 }, 4, [3][1] = 5, 6, 7 };
const size_t cl_g_rows_des_size = sizeof((int32_t[][3]){ 1, { 2 }, 4, [3][1] = 5, 6, 7 });
int32_t (*cl_g_cube)[2][2] = (int32_t[][2][2]){ 1, 2, 3, 4, 5 };
const size_t cl_g_cube_size = sizeof((int32_t[][2][2]){ 1, 2, 3, 4, 5 });
ClHolder* cl_g_holders = (ClHolder[]){ 1, 2, 3, 4, 5, 6, 7, 8, { 9 } };
const size_t cl_g_holders_size = sizeof((ClHolder[]){ 1, 2, 3, 4, 5, 6, 7, 8, { 9 } });
void* cl_g_anon = (struct { int32_t a; int32_t b; }[]){ 1, 2, 3 };
const size_t cl_g_anon_size = sizeof((struct { int32_t a; int32_t b; }[]){ 1, 2, 3 });
int32_t* cl_g_ints = (int32_t[]){ 1, 2, 3, };
const size_t cl_g_ints_size = sizeof((int32_t[]){ 1, 2, 3, });
const int32_t cl_tab[4] = { 10, 20, 30, 40 };
int32_t* cl_g_des = (int32_t[]){ [3] = 1, 2 };
const size_t cl_g_des_size = sizeof((int32_t[]){ [3] = 1, 2 });
int32_t* cl_g_des_back = (int32_t[]){ 1, [5] = 2, 3, [1] = 4, 5 };
const size_t cl_g_des_back_size = sizeof((int32_t[]){ 1, [5] = 2, 3, [1] = 4, 5 });
char* cl_g_des_chars = (char[]){ [2] = 'a', 'b', [0] = 'c' };
const size_t cl_g_des_chars_size = sizeof((char[]){ [2] = 'a', 'b', [0] = 'c' });

// Writes each file-scope case's size and hash of its bytes to `out` and returns how many values it wrote.
uint32_t cl_globals(uint64_t* out)
{
    uint32_t n = 0u;
    cl_put(out, &n, cl_g_tail, cl_g_tail_size);
    cl_put(out, &n, cl_g_rows, cl_g_rows_size);
    cl_put(out, &n, cl_g_mixed, cl_g_mixed_size);
    cl_put(out, &n, cl_g_back, cl_g_back_size);
    cl_put(out, &n, cl_g_chain, cl_g_chain_size);
    cl_put(out, &n, cl_g_rows_des, cl_g_rows_des_size);
    cl_put(out, &n, cl_g_cube, cl_g_cube_size);
    cl_put(out, &n, cl_g_holders, cl_g_holders_size);
    cl_put(out, &n, cl_g_anon, cl_g_anon_size);
    cl_put(out, &n, cl_g_ints, cl_g_ints_size);
    cl_put(out, &n, cl_g_des, cl_g_des_size);
    cl_put(out, &n, cl_g_des_back, cl_g_des_back_size);
    cl_put(out, &n, cl_g_des_chars, cl_g_des_chars_size);
    return n;
}

// Writes each local case's size and hash of its bytes to `out` and returns how many values it wrote.
uint32_t cl_locals(int32_t s, uint64_t* out)
{
    uint32_t n = 0u;
    CL_CASE(ClPairs, 1, 2, 3, 4, 5, 6, 7);
    CL_CASE(ClPairs, s, 2, 3, 4, 5, 6, 7, 8);
    CL_CASE(ClPairs, { 1, 2 }, 3, 4);
    CL_CASE(ClPairs, 1, { 2 }, 3, { s }, 5);
    CL_CASE(ClMixes, [4] = 1, 2, 3, 4, [1] = 9);
    CL_CASE(ClMixes, [2].width = (uint8_t)s, 2, 3, 4);
    CL_CASE(ClMixes, 1, 2, 3, 4, [0] = 9);
    CL_CASE(ClMixes, 1, [3] = 2, 3, [1].width = 4, 5, 6);
    CL_CASE(ClMixes, 1, 2, 3, [0].value = (int16_t)s, 5, 6, 7);
    CL_CASE(ClHolders, 1, 2, 3, 4, 5, 6, 7, 8, { 9 });
    CL_CASE(ClHolders, { 1, { 2, 3, 4 } }, s, 5);
    CL_CASE(ClRows2, 1, 2, 3);
    CL_CASE(ClRows3, 1, 2, s, 4);
    CL_CASE(ClRows3, 1, { 2 }, 4, [3][1] = 5, 6, 7);
    CL_CASE(ClCube, 1, 2, 3, 4, 5);
    CL_CASE(ClInts, 1, 2, s, );
    CL_CASE(ClInts, [3] = 1, 2);
    CL_CASE(ClInts, 1, 2, 3, [1] = s);
    CL_CASE(ClInts, [5] = s, [2] = 1, 2);
    CL_CASE(ClInts, 1, [4] = 2, 3, [1] = 4, 5, );
    CL_CASE(ClInts, [1 ... 3] = s, 9);
    CL_CASE(ClInts, cl_tab[1], cl_tab[s & 3], 7);
    CL_CASE(ClInts, { 1 }, [2] = { s }, 3);
    CL_CASE(ClChars, [2] = 'a', 'b', [0] = (char)s);
    cl_put(out, &n, (struct { int32_t a; int32_t b; }[]){ 1, 2, s }, sizeof((struct { int32_t a; int32_t b; }[]){ 1, 2, s }));
    return n;
}
