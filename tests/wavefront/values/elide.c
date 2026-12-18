// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Brace elision into struct elements (#5375): values that leave out a struct element's braces, in globals, locals
// and static locals, from separate tokens and from the lexer's packed runs of byte values, and GNU empty structs that
// take their braces, alone and as members, in sized and unsized arrays. ev_designators gives the size and bytes of
// globals and sized locals with designators after elided values: a designator names a member of the innermost
// brace-enclosed object, and the values after a chained designator go on inside the member it chose. ev_unsized_locals
// gives them for local unsized arrays of aggregates, whose element count follows brace elision (#5376): partial final
// elements, packed byte runs, nested braces among elided ones, designators that move the index back and forward,
// multidimensional arrays, strings for character array members, values of the element's struct type and unions.
// elide_refuse.c holds the forms clang refuses: a struct with no named member, given values without its braces.

#include <stddef.h>
#include <stdint.h>

typedef struct EvEmpty
{
} EvEmpty;

typedef struct EvPair
{
    uint8_t kind;
    uint8_t width;
    int16_t value;
} EvPair;

typedef struct EvHolder2
{
    int32_t x;
    EvEmpty e;
    EvPair pairs[2];
} EvHolder2;

typedef struct EvName
{
    char s[3];
    char t;
} EvName;

typedef union EvUnion
{
    uint16_t a;
    uint8_t b[2];
} EvUnion;

typedef struct EvHolder
{
    EvEmpty empty;
    int32_t x;
    EvPair pairs[2];
    EvEmpty tail;
} EvHolder;

EvPair ev_sized[3] = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
EvPair ev_partial[4] = { 1, 2, -3, 4, 5 };
EvPair ev_unsized[] = { 1, 2, 3, 4, 5, 6, 7 };
EvPair ev_bytes[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30,
                      31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57,
                      58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80 };
EvPair ev_hex[] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xa0, 0xb0, 0xc0, 0xd0, 0xe0, 0xf0, 0xff, 0x01, 0x02,
                    0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x11, 0x12, 0x13, 0x14 };
EvEmpty ev_empties[3] = { {}, {}, {} };
EvHolder ev_holder = { {}, 7, 1, 2, 3, 4, 5, 6 };
EvHolder ev_holders[2] = { { {}, 1, { 2, 3, 4 }, {} }, { {}, 5, 6, 7, 8, 9, 10, 11 } };
EvHolder ev_holders_elided[] = { { {}, 21, 22, 23, 24, 25, 26, 27, {} }, { {}, 31, 32, 33 } };

static uint64_t ev_mix(uint64_t h, uint64_t v)
{
    return (h ^ v) * UINT64_C(1099511628211);
}

static uint64_t ev_bytes_hash(uint64_t h, const void* p, size_t n)
{
    const unsigned char* const b = (const unsigned char*)p;
    for (size_t i = 0u; i < n; i += 1u)
    {
        h = ev_mix(h, b[i]);
    }
    return ev_mix(h, n);
}

static uint64_t ev_pairs_hash(uint64_t h, const EvPair* p, size_t n)
{
    for (size_t i = 0u; i < n; i += 1u)
    {
        h = ev_mix(h, p[i].kind);
        h = ev_mix(h, p[i].width);
        h = ev_mix(h, (uint64_t)(int64_t)p[i].value);
    }
    return ev_mix(h, n);
}

static uint64_t ev_holder_hash(uint64_t h, const EvHolder* p, size_t n)
{
    for (size_t i = 0u; i < n; i += 1u)
    {
        h = ev_mix(h, (uint64_t)(int64_t)p[i].x);
        h = ev_pairs_hash(h, p[i].pairs, 2u);
    }
    return ev_mix(h, n);
}

uint64_t ev_globals(void)
{
    uint64_t h = UINT64_C(14695981039346656037);
    h = ev_bytes_hash(h, ev_sized, sizeof(ev_sized));
    h = ev_bytes_hash(h, ev_partial, sizeof(ev_partial));
    h = ev_bytes_hash(h, ev_unsized, sizeof(ev_unsized));
    h = ev_bytes_hash(h, ev_bytes, sizeof(ev_bytes));
    h = ev_bytes_hash(h, ev_hex, sizeof(ev_hex));
    h = ev_mix(h, sizeof(ev_empties));
    h = ev_bytes_hash(h, &ev_holder, sizeof(ev_holder));
    h = ev_bytes_hash(h, ev_holders, sizeof(ev_holders));
    h = ev_bytes_hash(h, ev_holders_elided, sizeof(ev_holders_elided));
    return h;
}

uint64_t ev_locals(int32_t s)
{
    EvPair sized[] = { s, 2, 3, 4, 5, 6, 7, 8, (int16_t)(s * 3) };
    EvPair partial[4] = { 1, 2, (int16_t)-s, 4, 5 };
    EvPair short_tail[] = { 1, 2, 3, 4, 5, 6, 7 };
    EvPair bytes[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30,
                     31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57,
                     58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80 };
    static const EvPair kept[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
                                   27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41 };
    static EvPair kept_sized[2] = { 9, 8, 7 };
    EvEmpty empties[2] = { {}, {} };
    EvHolder holder = { {}, s, (uint8_t)s, 2, 3, 4, 5, 6 };
    EvHolder holders[] = { { {}, 21, 22, 23, (int16_t)(s + 24), 25, 26, 27, {} }, { {}, s, 32, 33 } };
    uint64_t h = UINT64_C(14695981039346656037);
    h = ev_pairs_hash(h, sized, sizeof(sized) / sizeof(sized[0]));
    h = ev_pairs_hash(h, partial, sizeof(partial) / sizeof(partial[0]));
    h = ev_pairs_hash(h, short_tail, sizeof(short_tail) / sizeof(short_tail[0]));
    h = ev_pairs_hash(h, bytes, sizeof(bytes) / sizeof(bytes[0]));
    h = ev_pairs_hash(h, kept, sizeof(kept) / sizeof(kept[0]));
    h = ev_pairs_hash(h, kept_sized, sizeof(kept_sized) / sizeof(kept_sized[0]));
    h = ev_mix(h, sizeof(empties));
    h = ev_holder_hash(h, &holder, 1u);
    h = ev_holder_hash(h, holders, sizeof(holders) / sizeof(holders[0]));
    kept_sized[1].value = (int16_t)(kept_sized[1].value + 1);
    return h;
}

EvPair ev_des_back[6] = { [4] = 1, 2, 3, 4, [1] = 9 };
EvPair ev_des_chain[4] = { [2].width = 5, 2, 3, 4 };
EvPair ev_des_first[2] = { 1, 2, 3, 4, [0] = 9 };
EvPair ev_des_member[7] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, [1].value = 5, 30, 31, 32 };
int32_t ev_des_rows[5][3] = { 1, { 2 }, 4, [3][1] = 5, 6, 7 };

static void ev_put(uint64_t* out, uint32_t* n, const void* p, size_t size)
{
    out[*n] = size;
    out[*n + 1u] = ev_bytes_hash(UINT64_C(14695981039346656037), p, size);
    *n += 2u;
}

// Designators after elided values, in globals and sized locals: each case's size and hash of its bytes go to `out`,
// and the function returns how many values it wrote.
uint32_t ev_designators(int32_t s, uint64_t* out)
{
    uint32_t n = 0u;
    EvPair back[6] = { [4] = 1, 2, 3, 4, [1] = (int16_t)s };
    EvPair chain[4] = { [2].width = (uint8_t)s, 2, 3, 4 };
    EvPair chain_end[3] = { [2].width = 5, 2 };
    EvPair first[2] = { 1, 2, 3, 4, [0] = 9 };
    EvPair member[7] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, [1].value = (int16_t)s, 30, 31, 32 };
    EvPair forward[4] = { 1, [3] = 2, 3, [1].width = 4, 5, 6 };
    int32_t rows[5][3] = { 1, { 2 }, s, [3][1] = 5, 6, 7 };
    ev_put(out, &n, ev_des_back, sizeof(ev_des_back));
    ev_put(out, &n, ev_des_chain, sizeof(ev_des_chain));
    ev_put(out, &n, ev_des_first, sizeof(ev_des_first));
    ev_put(out, &n, ev_des_member, sizeof(ev_des_member));
    ev_put(out, &n, ev_des_rows, sizeof(ev_des_rows));
    ev_put(out, &n, back, sizeof(back));
    ev_put(out, &n, chain, sizeof(chain));
    ev_put(out, &n, chain_end, sizeof(chain_end));
    ev_put(out, &n, first, sizeof(first));
    ev_put(out, &n, member, sizeof(member));
    ev_put(out, &n, forward, sizeof(forward));
    ev_put(out, &n, rows, sizeof(rows));
    return n;
}

// Writes each case's size and hash of its bytes to `out` and returns how many values it wrote.
uint32_t ev_unsized_locals(int32_t s, uint64_t* out)
{
    uint32_t n = 0u;
    const EvPair q = { 0x11, 0x22, 0x3344 };
    EvPair tail[] = { 1, 2, 3, 4, 5, 6, 7 };
    EvPair run[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
                     32, 33, 34, 35, 36, 37, 38, 39, 40 };
    EvPair hex[] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xa0, 0xb0, 0xc0, 0xd0, 0xe0, 0xf0, 0xff, 0x01, 0x02, 0x03, 0x04 };
    EvPair scalar_brace[] = { s, 2, { 3 }, 6, 7, 8 };
    EvPair mixed[] = { { 1, 2, 3 }, 4, 5, 6, { 7 }, 8 };
    EvPair back[] = { [4] = 1, 2, 3, 4, [1] = 9 };
    EvPair member[] = { 1, 2, 3, [0].value = 9, 5, 6, 7 };
    EvPair chain[] = { [2].width = (uint8_t)s, 2, 3, 4 };
    EvPair chain_end[] = { [2].width = 5, 2 };
    EvPair braced_des[] = { [1] = { 5, 6, 7 }, 8, 9 };
    EvPair first[] = { 1, 2, 3, 4, [0] = 9 };
    EvPair range[] = { [1 ... 3].kind = 7 };
    EvPair run_des[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, [1].value = (int16_t)s, 30, 31, 32 };
    EvPair forward[] = { 1, [3] = 2, 3, [1].width = 4, 5, 6 };
    EvPair copies[] = { q, 1, 2, 3, q, 4 };
    int32_t rows[][3] = { 1, 2, s, 4 };
    int32_t cube[][2][2] = { 1, 2, 3, 4, 5 };
    int32_t rows_des[][3] = { 1, { 2 }, 4, [3][1] = 5, 6, 7 };
    EvName names[] = { "ab", 1, "cd", 2, "e" };
    EvName names_mixed[] = { { "xy", 3 }, 'a', 'b', 'c', 'd', "f" };
    EvHolder2 holders[] = { s, {}, 1, 2, 3, 4, 5, 6, 7, {}, 8 };
    EvHolder2 holders_mixed[] = { 1, {}, { 2, 3, 4 }, 5, {}, 6, 7, 8, 9, 10, 11, { 12 } };
    EvHolder holders_braced[] = { { {}, 1, 2 }, {}, { {}, 3, { 4, 5 }, {} } };
    EvUnion unions[] = { 1, 2, 3 };
    EvUnion unions_des[] = { { .b = { 1, 2 } }, 3, [3].b = { 4, 5 } };
    EvPair two_a[] = { 1, 2, 3, 4, 5, 6, 7, }, two_b[] = { 8, 9 };
    ev_put(out, &n, tail, sizeof(tail));
    ev_put(out, &n, run, sizeof(run));
    ev_put(out, &n, hex, sizeof(hex));
    ev_put(out, &n, scalar_brace, sizeof(scalar_brace));
    ev_put(out, &n, mixed, sizeof(mixed));
    ev_put(out, &n, back, sizeof(back));
    ev_put(out, &n, member, sizeof(member));
    ev_put(out, &n, chain, sizeof(chain));
    ev_put(out, &n, chain_end, sizeof(chain_end));
    ev_put(out, &n, braced_des, sizeof(braced_des));
    ev_put(out, &n, first, sizeof(first));
    ev_put(out, &n, range, sizeof(range));
    ev_put(out, &n, run_des, sizeof(run_des));
    ev_put(out, &n, forward, sizeof(forward));
    ev_put(out, &n, copies, sizeof(copies));
    ev_put(out, &n, rows, sizeof(rows));
    ev_put(out, &n, cube, sizeof(cube));
    ev_put(out, &n, rows_des, sizeof(rows_des));
    ev_put(out, &n, names, sizeof(names));
    ev_put(out, &n, names_mixed, sizeof(names_mixed));
    ev_put(out, &n, holders, sizeof(holders));
    ev_put(out, &n, holders_mixed, sizeof(holders_mixed));
    ev_put(out, &n, holders_braced, sizeof(holders_braced));
    ev_put(out, &n, unions, sizeof(unions));
    ev_put(out, &n, unions_des, sizeof(unions_des));
    ev_put(out, &n, two_a, sizeof(two_a));
    ev_put(out, &n, two_b, sizeof(two_b));
    return n;
}
