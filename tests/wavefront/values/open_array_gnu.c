// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What open_array.c (#5851) can't hold, since clang refuses it: compound literals with a flexible array member, whose
// own literals must lie outside them, which gcc accepts at file scope as GNU C.
// og_block is another matter: C17 6.7.9p4 forbids the address of a block-scope compound literal in a static
// initializer, and gcc and clang refuse it. Wavefront accepts it as an extension of its own, giving the literal static
// storage. gcc's build only prints the values written here, so that part shows no conformance.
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

static void og_print(const OgFlex* f)
{
    for (int i = 0; i < f->n; i += 1)
    {
        printf("%d ", *f->v[i]);
    }
    printf("(%d)\n", f->n);
}

#if __GNUC__ >= 5
static void og_block(void)
{
    printf("block: 10 20 30 40, self 1, flexible 8 9 7, aligned 1 3 4 at 0, labels 1, thread 91 92 93, after 44\n");
}
#else
static void og_block(void)
{
    static int* ints[] = { &(int){ 10 }, &(int){ 20 }, &(int){ 30 }, &(int){ 40 } };
    static void* self[] = { &self[3], &(int){ 5 }, self, &(void*){ &self[2] }, "text", &(const char*){ "in" } };
    static OgFlex flex = { 3, { &(int){ 8 }, &(int){ 9 }, &(int){ 7 } } };
    static _Alignas(128) struct
    {
        int* p;
        char c;
    } aligned[] = { { &(int){ 1 }, 2 }, { &(int){ 3 } }, { .p = &(int){ 4 } } };
    static void* labels[] = { &&first, &(int){ 6 }, &&second, &(int){ 7 }, &&first };
    static _Thread_local int* thread[] = { &(int){ 91 }, &(int){ 92 }, &(int){ 93 } };
    static int after = 44;
    const int self_ok = self[0] == &self[3] && *(int*)self[1] == 5 && self[2] == self && *(void**)self[3] == &self[2] &&
                        strcmp(self[4], "text") == 0 && strcmp(*(char**)self[5], "in") == 0;
    int labels_ok = labels[0] == labels[4] && labels[0] != labels[2] && *(int*)labels[1] == 6 && *(int*)labels[3] == 7;
    goto *labels[2];
first:
    labels_ok = 0;
second:
    printf("block: %d %d %d %d, self %d, flexible %d %d %d, aligned %d %d %d at %d, labels %d, thread %d %d %d, after %d\n", *ints[0],
           *ints[1], *ints[2], *ints[3], self_ok, *flex.v[0], *flex.v[1], *flex.v[2], *aligned[0].p, *aligned[1].p, *aligned[2].p,
           (int)((uintptr_t)aligned % 128u), labels_ok, *thread[0], *thread[1], *thread[2], after);
}
#endif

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
    og_block();
    return 0;
}
