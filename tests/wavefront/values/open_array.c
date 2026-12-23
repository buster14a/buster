// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static objects without a size until their initializer ends, arrays of unknown size and flexible array members, that
// name compound literals (#5851, #5758): each literal lies outside the object. Every check reads the object's own
// members and what its literals hold, and the plain objects around them. The oa_long_* objects are longer than a tile,
// so their initializers are read across tiles.

#include <stdint.h>

typedef struct OaRow
{
    int32_t key;
    int32_t* value;
} OaRow;

typedef struct OaWide
{
    _Alignas(64) int32_t x;
    int32_t* p;
} OaWide;

typedef struct OaFlex
{
    int32_t n;
    int32_t* v[];
} OaFlex;

typedef int32_t* OaOpen[];

int32_t oa_before = 1234;
int32_t* oa_ptrs[] = { &(int32_t){ 10 }, &(int32_t){ 20 }, &(int32_t){ 30 }, &(int32_t){ 40 }, &(int32_t){ 50 }, &(int32_t){ 60 } };
int32_t oa_after = 4321;
OaRow oa_rows[] = { { 1, &(int32_t){ 21 } }, { 2, &(int32_t){ 22 } }, { .value = &(int32_t){ 23 } } };
int32_t* oa_elided[][2] = { &(int32_t){ 1 }, &(int32_t){ 2 }, { &(int32_t){ 3 }, &(int32_t){ 4 } }, &(int32_t){ 5 } };
int32_t* oa_designated[] = { [5] = &(int32_t){ 5 }, [0 ... 2] = &(int32_t){ 7 }, [3] = &(int32_t){ 3 }, [1] = &oa_after };
int32_t** oa_nested[] = { (int32_t*[]){ &(int32_t){ 1 }, &(int32_t){ 2 } }, (int32_t*[]){ &(int32_t){ 3 }, &(int32_t){ 4 }, &(int32_t){ 5 } } };
int32_t (*oa_arrays[])[2] = { &(int32_t[2]){ 1, 2 }, &(int32_t[]){ 3, 4 }, &(int32_t[2]){ 5 } };
const char* oa_strings[] = { (char[]){ "ab" }, "in .rodata", (char[]){ "a longer one, past eight bytes" }, (char[]){ "ij" } };
const char** oa_string_ptrs[] = { &(const char*){ "one" }, &(const char*){ "two" }, &(const char*){ "three" } };
_Alignas(128) int32_t* oa_aligned[] = { &(int32_t){ 71 }, &(int32_t){ 72 }, &(int32_t){ 73 } };
OaWide* oa_wide[] = { &(OaWide){ 81, &(int32_t){ 84 } }, &(OaWide){ 82, &oa_before }, &(OaWide){ 83, &(int32_t){ 85 } } };
void* oa_self[] = { &oa_self[3], &(void*){ &oa_self[2] }, oa_self, &(int32_t){ 9 } };
OaOpen oa_typedef = { &(int32_t){ 1 }, &(int32_t){ 2 }, &(int32_t){ 3 } }, oa_typedef_next = { &(int32_t){ 4 }, &(int32_t){ 5 } };
OaFlex oa_flex = { 3, { &(int32_t){ 31 }, &(int32_t){ 32 }, &(int32_t){ 33 } } };

struct
{
    int32_t* p;
    int32_t v[];
} oa_flex_ints = { &(int32_t){ 41 }, { 42, 43, 44, 45, 46, 47, 48, 49 } };

struct
{
    int32_t* p;
    char s[];
} oa_flex_str = { &(int32_t){ 51 }, "a string that covers what comes after the struct" };

static _Thread_local int32_t* oa_tls[] = { &(int32_t){ 91 }, &(int32_t){ 92 }, &(int32_t){ 93 } };
static _Thread_local OaFlex oa_tls_flex = { 3, { &(int32_t){ 94 }, &(int32_t){ 95 }, &(int32_t){ 96 } } };

#define OA_R16(e, n) e(n), e(n + 1), e(n + 2), e(n + 3), e(n + 4), e(n + 5), e(n + 6), e(n + 7), \
    e(n + 8), e(n + 9), e(n + 10), e(n + 11), e(n + 12), e(n + 13), e(n + 14), e(n + 15)
#define OA_R256(e, n) OA_R16(e, n), OA_R16(e, n + 16), OA_R16(e, n + 32), OA_R16(e, n + 48), OA_R16(e, n + 64), OA_R16(e, n + 80), \
    OA_R16(e, n + 96), OA_R16(e, n + 112), OA_R16(e, n + 128), OA_R16(e, n + 144), OA_R16(e, n + 160), OA_R16(e, n + 176), \
    OA_R16(e, n + 192), OA_R16(e, n + 208), OA_R16(e, n + 224), OA_R16(e, n + 240)

// open_array_rows.h gives OA_ELEMENT(0) to OA_ELEMENT(8191).
#define OA_ELEMENT(i) &(int32_t){ i }
int32_t* oa_long_ptrs[] = {
#include "open_array_rows.h"
    [8194] = &oa_before, [1] = &(int32_t){ 17 }
};
OaFlex oa_long_flex = { 8192, {
#include "open_array_rows.h"
} };
#undef OA_ELEMENT
int32_t oa_long_after = 77;

// The first tile with a literal is not the first one.
#define OA_ELEMENT(i) (void*)(i)
#define OA_LITERAL(i) &(int32_t){ i }
extern void* oa_long_mixed[];
void* oa_long_mixed[] = {
#include "open_array_rows.h"
    &oa_long_mixed[1], OA_R256(OA_LITERAL, 0)
};
#undef OA_ELEMENT

#define OA_ELEMENT(i) { i, &(int32_t){ (i) * 3 } }
_Alignas(256) OaRow oa_long_rows[] = {
#include "open_array_rows.h"
};
#undef OA_ELEMENT

#define OA_ELEMENT(i) &(OaWide){ i, &(int32_t){ (i) * 5 } }
OaWide* oa_long_wide[] = {
#include "open_array_rows.h"
};
#undef OA_ELEMENT

// No literal: the tile that ends it holds the next object's.
#define OA_ELEMENT(i) i
int32_t oa_long_plain[][3] = {
#include "open_array_rows.h"
#include "open_array_rows.h"
};
int32_t* oa_last[] = { &(int32_t){ 61 }, &(int32_t){ 62 } };

static uint32_t oa_ints(int32_t* const* p, uint32_t count, int64_t* out)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        out[i] = p[i] != 0 ? *p[i] : -1;
    }
    return count;
}

static int64_t oa_text(const char* s)
{
    int64_t hash = 7;
    for (; *s != 0; s += 1)
    {
        hash = (hash * 31 + *s) % 1000003;
    }
    return hash;
}

uint32_t oa_small(int64_t* out)
{
    uint32_t n = 0u;
    out[n++] = oa_before;
    out[n++] = oa_after;
    n += oa_ints(oa_ptrs, 6u, out + n);
    for (uint32_t i = 0u; i < sizeof(oa_elided) / sizeof(oa_elided[0]); i += 1u)
    {
        n += oa_ints(oa_elided[i], 2u, out + n);
    }
    n += oa_ints(oa_designated, sizeof(oa_designated) / sizeof(oa_designated[0]), out + n);
    n += oa_ints(oa_nested[0], 2u, out + n);
    n += oa_ints(oa_nested[1], 3u, out + n);
    n += oa_ints(oa_aligned, 3u, out + n);
    n += oa_ints(oa_typedef, 3u, out + n);
    n += oa_ints(oa_typedef_next, 2u, out + n);
    n += oa_ints(oa_flex.v, (uint32_t)oa_flex.n, out + n);
    n += oa_ints(oa_tls, 3u, out + n);
    n += oa_ints(oa_tls_flex.v, (uint32_t)oa_tls_flex.n, out + n);
    n += oa_ints(oa_last, 2u, out + n);
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        out[n++] = oa_rows[i].key;
        out[n++] = *oa_rows[i].value;
        out[n++] = (*oa_arrays[i])[0];
        out[n++] = (*oa_arrays[i])[1];
        out[n++] = oa_text(*oa_string_ptrs[i]);
        out[n++] = oa_wide[i]->x;
        out[n++] = *oa_wide[i]->p;
        out[n++] = (int64_t)((uintptr_t)oa_wide[i] % 64u);
    }
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        out[n++] = oa_text(oa_strings[i]);
    }
    out[n++] = (int64_t)((uintptr_t)oa_aligned % 128u);
    out[n++] = oa_self[0] == &oa_self[3] && *(void**)oa_self[1] == &oa_self[2] && oa_self[2] == oa_self && *(int32_t*)oa_self[3] == 9;
    out[n++] = *oa_flex_ints.p;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        out[n++] = oa_flex_ints.v[i];
    }
    out[n++] = *oa_flex_str.p;
    out[n++] = oa_text(oa_flex_str.s);
    return n;
}

// How many elements of the long objects are wrong, then what is around them.
uint32_t oa_long(int64_t* out)
{
    int64_t wrong[6] = { 0 };
    for (int32_t i = 0; i < 8192; i += 1)
    {
        wrong[0] += *oa_long_ptrs[i] != (i == 1 ? 17 : i);
        wrong[1] += oa_long_mixed[i] != (void*)(uintptr_t)i;
        wrong[2] += oa_long_rows[i].key != i || *oa_long_rows[i].value != i * 3;
        wrong[3] += oa_long_wide[i]->x != i || *oa_long_wide[i]->p != i * 5 || (uintptr_t)oa_long_wide[i] % 64u != 0u;
        wrong[4] += *oa_long_flex.v[i] != i;
        wrong[5] += oa_long_plain[i / 3][i % 3] != i || oa_long_plain[(i + 8192) / 3][(i + 8192) % 3] != i;
    }
    for (int32_t i = 0; i < 256; i += 1)
    {
        wrong[1] += *(int32_t*)oa_long_mixed[8193 + i] != i;
    }
    uint32_t n = 0u;
    for (; n < 6u; n += 1u)
    {
        out[n] = wrong[n];
    }
    out[n++] = oa_long_ptrs[8192] == 0 && oa_long_ptrs[8193] == 0 && oa_long_ptrs[8194] == &oa_before;
    out[n++] = sizeof(oa_long_ptrs) / sizeof(oa_long_ptrs[0]);
    out[n++] = oa_long_after;
    out[n++] = oa_long_mixed[8192] == &oa_long_mixed[1];
    out[n++] = (int64_t)((uintptr_t)oa_long_rows % 256u);
    out[n++] = oa_long_flex.n;
    out[n++] = sizeof(oa_long_plain);
    out[n++] = oa_long_plain[5461][1];
    return n;
}
