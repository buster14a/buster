// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What open_array.c (#5851) can't hold, since clang refuses it: compound literals with a flexible array member, whose
// own literals must lie outside them, which gcc accepts at file scope as GNU C. In a function such a literal has automatic
// storage, so C17 6.7.9p4 forbids its address in a static initializer (wf_vl_address).
// The values suite builds this program with wavefront and with gcc and compares their output.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct OgFlex
{
    int n;
    int* v[];
} OgFlex;

typedef struct OgOuter
{
    int n;
    OgFlex* v[];
} OgOuter;

OgFlex* og_flex = &(OgFlex){ 3, { &(int){ 61 }, &(int){ 62 }, &(int){ 63 } } };
OgOuter* og_outer = &(OgOuter){ 2, { &(OgFlex){ 2, { &(int){ 1 }, &(int){ 2 } } }, &(OgFlex){ 3, { &(int){ 3 }, &(int){ 4 }, &(int){ 5 } } } } };
OgFlex* og_open[] = { &(OgFlex){ 2, { &(int){ 11 }, &(int){ 12 } } }, &(OgFlex){ 1, { &(int){ 13 } } } };
_Thread_local OgFlex* og_tls[] = { &(OgFlex){ 3, { &(int){ 31 }, &(int){ 32 }, &(int){ 33 } } }, &(OgFlex){ 1, { &(int){ 34 } } } };
int og_after = 9;

// A string for a flexible array member inside a union, whose other member has room for it (gcc.c-torture's pr28865).
typedef struct OgText
{
    char n;
    char text[];
} OgText;
union
{
    OgText head;
    char room[sizeof(OgText) + 12];
} og_union = { { 5, "eleven more" } };

static void og_print(const OgFlex* f)
{
    for (int i = 0; i < f->n; i += 1)
    {
        printf("%d ", *f->v[i]);
    }
    printf("(%d)\n", f->n);
}

int main(void)
{
    og_print(og_flex);
    og_print(og_outer->v[0]);
    og_print(og_outer->v[1]);
    og_print(og_open[0]);
    og_print(og_open[1]);
    og_print(og_tls[0]);
    og_print(og_tls[1]);
    printf("%d %d\n", og_outer->n, og_after);
    printf("%d %s %zu\n", og_union.head.n, og_union.head.text, sizeof(og_union));
    return 0;
}
