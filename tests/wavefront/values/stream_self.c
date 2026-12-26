// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// File-scope objects that their own initializers name, longer than a tile (#6178): of unknown and known size, with and
// without external linkage, a struct, and a list whose elements also name compound literals. ss_replaced's later
// elements replace addresses in the object and in its literals, whose relocations are looked up in their own object
// alone (#6179); ss_long_replaced does the same past a tile. The ss_size_* objects were declared without a size before, so
// `sizeof` in the initializer needs the type that the definition completes. A function between the declarations of the
// ss_late_* objects needs the type that they had there.

#include <stddef.h>
#include <stdint.h>

#define OA_R16(e, n) e(n), e(n + 1), e(n + 2), e(n + 3), e(n + 4), e(n + 5), e(n + 6), e(n + 7), \
    e(n + 8), e(n + 9), e(n + 10), e(n + 11), e(n + 12), e(n + 13), e(n + 14), e(n + 15)
#define OA_R256(e, n) OA_R16(e, n), OA_R16(e, n + 16), OA_R16(e, n + 32), OA_R16(e, n + 48), OA_R16(e, n + 64), OA_R16(e, n + 80), \
    OA_R16(e, n + 96), OA_R16(e, n + 112), OA_R16(e, n + 128), OA_R16(e, n + 144), OA_R16(e, n + 160), OA_R16(e, n + 176), \
    OA_R16(e, n + 192), OA_R16(e, n + 208), OA_R16(e, n + 224), OA_R16(e, n + 240)

// open_array_rows.h gives OA_ELEMENT(0) to OA_ELEMENT(8191).
#define OA_ELEMENT(i) &ss_open[i]
static void* ss_open[] = {
#include "open_array_rows.h"
    ss_open + 1
};
#undef OA_ELEMENT

#define OA_ELEMENT(i) &ss_sized[8191 - (i)]
void* ss_sized[8192] = {
#include "open_array_rows.h"
};
#undef OA_ELEMENT

typedef struct SsNode
{
    struct SsNode* next;
    int32_t* value;
    uint32_t size;
} SsNode;

#define OA_ELEMENT(i) { &ss_list[(i) + 1], &(int32_t){ i }, sizeof(ss_list[0]) }
SsNode ss_list[] = {
#include "open_array_rows.h"
    { NULL, &(int32_t){ 8192 }, 1 }
};
#undef OA_ELEMENT

#define OA_ELEMENT(i) &ss_struct.items[i]
struct SsStruct
{
    struct SsStruct* self;
    void* items[8192];
} ss_struct = { &ss_struct, {
#include "open_array_rows.h"
} };

int32_t ss_x = 1;
int32_t ss_y = 2;

typedef struct SsPair
{
    int32_t* a;
    int32_t* b;
} SsPair;

SsPair* ss_replaced[] = {
    &(SsPair){ &ss_x, &ss_y, .a = &ss_y },
    [2] = &(SsPair){ .b = &ss_x, .b = &(int32_t){ 7 }, .a = &ss_x, .a = 0 },
    [0] = &(SsPair){ &ss_y, &ss_x },
    [1] = &(SsPair){ &ss_x },
    [1] = 0,
};

#define OA_ELEMENT(i) &(SsPair){ &ss_x, &(int32_t){ i }, .a = &ss_y }
SsPair* ss_long_replaced[] = {
#include "open_array_rows.h"
    [1] = &(SsPair){ .b = &ss_x, .b = &(int32_t){ 7 }, .a = &ss_x, .a = 0 },
    [2] = 0,
    [8191] = &(SsPair){ &ss_y, &ss_x },
};
#undef OA_ELEMENT

typedef uint64_t SsOpen[];
extern uint64_t ss_size_short[];
extern uint64_t ss_size_rows[][3];
extern SsOpen ss_size_typedef;
extern _Thread_local uint64_t ss_size_thread[];
extern uint64_t ss_size_long[];
extern void* ss_size_pointers[];
uint64_t ss_size_short[8] = { sizeof ss_size_short, sizeof ss_size_short / sizeof *ss_size_short };
uint64_t ss_size_rows[2][3] = { { sizeof ss_size_rows }, { sizeof ss_size_rows[0], sizeof ss_size_rows } };
uint64_t ss_size_typedef[5] = { 1, sizeof ss_size_typedef };
_Thread_local uint64_t ss_size_thread[4] = { sizeof ss_size_thread };
#define OA_ELEMENT(i) sizeof ss_size_long + (i)
uint64_t ss_size_long[8193] = {
#include "open_array_rows.h"
    sizeof ss_size_long / sizeof ss_size_long[0]
};
#undef OA_ELEMENT
#define OA_ELEMENT(i) &ss_size_pointers[i]
void* ss_size_pointers[8200] = {
#include "open_array_rows.h"
    (void*)sizeof ss_size_pointers
};
#undef OA_ELEMENT

// Bodies between the declarations of a long object: they are read behind both, and have the first one's type (#6154). Only that
// matches the other operand.
extern int32_t ss_late_open[];
extern int32_t ss_late_sized[];
extern int32_t ss_late_kept[8192];
static inline uint32_t ss_late_first(void)
{
    return sizeof(*(1 ? &ss_late_open : (int32_t(*)[5])0)) * 1000 + sizeof(*(1 ? &ss_late_sized : (int32_t(*)[6])0));
}
#define OA_ELEMENT(i) (i) + 1
int32_t ss_late_open[] = {
#include "open_array_rows.h"
};
int32_t ss_late_sized[8192] = {
#include "open_array_rows.h"
};
int32_t ss_late_kept[] = {
#include "open_array_rows.h"
};
#undef OA_ELEMENT

// How many elements of the long objects are wrong, then ss_replaced's values.
uint32_t ss_values(int64_t* out)
{
    int64_t wrong[7] = { 0 };
    uint32_t count = 0u;
    for (int32_t i = 0; i < 8192; i += 1)
    {
        wrong[0] += ss_open[i] != &ss_open[i];
        wrong[1] += ss_sized[i] != &ss_sized[8191 - i];
        wrong[2] += ss_list[i].next != &ss_list[i + 1] || *ss_list[i].value != i || ss_list[i].size != sizeof(SsNode);
        wrong[3] += ss_struct.items[i] != &ss_struct.items[i];
        if (i > 2 && i < 8191)
        {
            wrong[4] += ss_long_replaced[i]->a != &ss_y || *ss_long_replaced[i]->b != i;
        }
        wrong[5] += ss_size_long[i] != sizeof(ss_size_long) + (uint32_t)i;
        wrong[6] += ss_size_pointers[i] != &ss_size_pointers[i];
    }
    for (; count < 7u; count += 1u)
    {
        out[count] = wrong[count];
    }
    out[count++] = ss_open[8192] == &ss_open[1];
    out[count++] = sizeof(ss_open) / sizeof(ss_open[0]);
    out[count++] = ss_list[8192].next == NULL && *ss_list[8192].value == 8192;
    out[count++] = ss_struct.self == &ss_struct;
    out[count++] = *ss_replaced[0]->a;
    out[count++] = *ss_replaced[0]->b;
    out[count++] = ss_replaced[1] == NULL;
    out[count++] = ss_replaced[2]->a == NULL;
    out[count++] = *ss_replaced[2]->b;
    out[count++] = ss_long_replaced[1]->a == NULL && *ss_long_replaced[1]->b == 7;
    out[count++] = ss_long_replaced[2] == NULL;
    out[count++] = ss_long_replaced[8191]->a == &ss_y && ss_long_replaced[8191]->b == &ss_x;
    out[count++] = (int64_t)ss_size_short[0];
    out[count++] = (int64_t)ss_size_short[1];
    out[count++] = (int64_t)ss_size_rows[0][0];
    out[count++] = (int64_t)ss_size_rows[1][0];
    out[count++] = (int64_t)ss_size_rows[1][1];
    out[count++] = (int64_t)ss_size_typedef[1];
    out[count++] = (int64_t)ss_size_thread[0];
    out[count++] = (int64_t)ss_size_long[8192];
    out[count++] = (int64_t)(uintptr_t)ss_size_pointers[8192];
    out[count++] = ss_late_first();
    out[count++] = (int64_t)(sizeof(ss_late_open) + sizeof(ss_late_sized) + sizeof(ss_late_kept));
    out[count++] = ss_late_open[8191] + ss_late_sized[8190] + ss_late_kept[8189];
    return count;
}
