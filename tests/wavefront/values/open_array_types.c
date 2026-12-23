// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Types, tags and enumerators first declared inside an initializer that is read twice (#5851), and used again in it and
// after it: the second reading must leave the same types, symbols and constants. With OA_SIZED the arrays have their
// sizes, so each initializer is read once, and the object must be the same.
// ot_objects[7] keeps a function's address in a void*, and ot_values calls it from there. That isn't standard C: it is
// an extension (C17 J.5.7) that the x86-64 System V ABI and POSIX allow, as clang and gcc do.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef OA_SIZED
#define OA_COUNT(n) n
#else
#define OA_COUNT(n)
#endif

int32_t ot_function(int32_t a);

void* ot_objects[OA_COUNT(10)] = {
    &(struct OtOuter { int32_t x; struct OtInner { int32_t y[3]; } in; }){ 1, { { 2, 3, 4 } } },
    &(struct OtOuter){ .in.y[2] = 7 },
    &(struct OtInner){ { 8, 9 } },
    &(enum OtEnum { OT_A = 5, OT_B }){ OT_B },
    &(int32_t[OT_B]){ [OT_A] = 11 },
    &(union OtUnion { int32_t i; char c[8]; }){ .c = "abc" },
    &(int32_t[sizeof(struct OtOuter)]){ 1, 2 },
    (void*)ot_function,
    "text",
    &(struct { int32_t a; } []){ { 12 }, { 13 } },
};
struct OtOuter ot_after = { OT_A, { { OT_B, sizeof(struct OtOuter), sizeof(union OtUnion) } } };
struct OtInner* ot_inner = &(struct OtInner){ { 21, 22, 23 } };
enum OtEnum ot_enum = OT_B;
struct OtOuter* ot_same[OA_COUNT(3)] = { &ot_after, &(struct OtOuter){ 31 }, &(struct OtOuter){ 32 } };
_Static_assert(_Generic(&ot_after, struct OtOuter*: 1, default: 0), "the tag names one type");
_Static_assert(_Generic(ot_same[0], struct OtOuter*: 1, default: 0), "the tag names one type");
_Static_assert(_Generic(&ot_after.in, struct OtInner*: 1, default: 0), "the tag names one type");

int32_t ot_function(int32_t a)
{
    return a + ot_after.in.y[0];
}

static int32_t ot_block(void)
{
    struct OtOuter
    {
        char c;
    } inner = { 3 };
    return inner.c * 10 + (int32_t)sizeof(struct OtOuter);
}

uint32_t ot_values(int64_t* out)
{
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const struct OtOuter* const outer = ot_objects[i];
        out[n++] = outer->x;
        out[n++] = outer->in.y[2];
    }
    out[n++] = ((struct OtInner*)ot_objects[2])->y[1];
    out[n++] = *(enum OtEnum*)ot_objects[3];
    out[n++] = ((int32_t*)ot_objects[4])[5];
    out[n++] = ((union OtUnion*)ot_objects[5])->c[2];
    out[n++] = ((int32_t*)ot_objects[6])[1];
    out[n++] = ((int32_t(*)(int32_t))ot_objects[7])(1);
    out[n++] = ((char*)ot_objects[8])[3];
    // The struct has no name to read it by, so its second element's bytes are copied.
    int32_t second = 0;
    memcpy(&second, (const char*)ot_objects[9] + sizeof(second), sizeof(second));
    out[n++] = second;
    out[n++] = ot_after.x;
    out[n++] = ot_after.in.y[1];
    out[n++] = ot_after.in.y[2];
    out[n++] = ot_inner->y[2];
    out[n++] = ot_enum;
    out[n++] = ot_same[0]->x;
    out[n++] = ot_same[1]->x;
    out[n++] = ot_same[2]->x;
    out[n++] = sizeof(ot_objects) / sizeof(ot_objects[0]);
    out[n++] = ot_block();
    return n;
}
