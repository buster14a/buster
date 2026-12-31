// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the functions of modifiable.c return and what they stored; the values suite builds this with clang.
#include <stdio.h>

typedef struct MoInner MoInner;
struct MoInner
{
    int z;
};

typedef struct MoNode MoNode;
struct MoNode
{
    int x;
    MoNode* n;
    int a[3];
    int* q;
    const MoNode* k;
    const char* name;
    unsigned short half;
    signed char byte;
    MoInner in;
};

extern MoNode mo_nodes[4];
extern int mo_ints[8];
extern const int mo_const;

int mo_groups(MoNode* p, int i);
int mo_below(MoNode* p, int* q, int** pp);
int mo_const_elsewhere(const MoNode* k, const char* s, const int* const* cc, const int count);
unsigned mo_register(register unsigned x, unsigned y, unsigned* m);
int mo_generic(int x, long l);
int mo_short(MoNode* p, MoNode v, int i, unsigned char c);
void mo_reset(void);

static void show(const char* name, int value)
{
    printf("%s %d:", name, value);
    for (int i = 0; i < 4; i++)
    {
        const MoNode* const p = &mo_nodes[i];
        printf(" {%d %d [%d %d %d] %d %d %d %d}", p->x, (int)(p->n - mo_nodes), p->a[0], p->a[1], p->a[2], (int)(p->q - mo_ints), p->half, p->byte, p->in.z);
    }
    for (int i = 0; i < 8; i++)
    {
        printf(" %d", mo_ints[i]);
    }
    printf("\n");
    mo_reset();
}

int main(void)
{
    int* at = &mo_ints[5];
    const int* const parts[1] = { &mo_ints[1] };
    unsigned bits = 12;
    mo_reset();
    show("groups", mo_groups(mo_nodes, 1));
    show("below", mo_below(mo_nodes, mo_ints, &at));
    show("const", mo_const_elsewhere(&mo_nodes[1], "text", parts, 2));
    show("register", (int)mo_register(13, 7, &bits));
    show("generic", mo_generic(1, 2));
    show("short", mo_short(&mo_nodes[2], mo_nodes[3], 3, 1));
    return 0;
}
