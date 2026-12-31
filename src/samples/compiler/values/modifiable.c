// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What is stored to, stepped and addressed where the tokens in front of the operator look like a value or a `const` object and are none (#6496): groups in
// parentheses that go on, casts and steps under a `*`, a `const` that belongs to something else, and the shortest statements, which the walk over an
// expression doesn't see. What has to be refused is in diag/errors.txt.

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

MoNode mo_nodes[4];
int mo_ints[8];
const int mo_const = 5;

static MoNode* mo_node(int i)
{
    return &mo_nodes[i & 3];
}

static int* mo_int(int i)
{
    return &mo_ints[i & 7];
}

int mo_seven(void)
{
    return 7;
}

long mo_long(int i)
{
    return i * 4294967296 + 9;
}

// A group that goes on is the operand of neither operator around it.
int mo_groups(MoNode* p, int i)
{
    int* q = mo_ints;
    ++(++p)->x;
    --(--p)->a[1];
    (&i)[0] += 3;
    ++(&q)[0];
    *(&(&q)[0])[0] = 21;
    (*(&p))->x += 2;
    (*mo_node(i)).a[2] = 4;
    (i ? p : mo_nodes)->x += 5;
    ({ p; })->in.z = 6;
    (1, p)->a[0] = 7;
    *(1, q) += 8;
    (p = mo_nodes)->half = 65537 + 9;
    (*(MoNode*)(void*)p).byte = -3;
    return i + (int)(q - mo_ints) + p->x;
}

// Below a `*`, a step, a sum and a cast are no operand of the assignment.
int mo_below(MoNode* p, int* q, int** pp)
{
    *++q = 1;
    *q++ = 2;
    *--p->n->q = 3;
    *(int*)++q = 4;
    *(q + 1) = 5;
    *mo_int(6) = 6;
    **pp += 7;
    *(*pp)++ = 8;
    ++*(*pp)++;
    (*q)++;
    --*q;
    *&*q += 10;
    1 [q] += 11;
    return (int)(q - mo_ints) * 100 + (int)(*pp - mo_ints);
}

// The `const` in these types isn't the stored object's.
int mo_const_elsewhere(const MoNode* k, const char* s, const int* const* cc, const int count)
{
    const MoNode* const h = k;
    const int* walk = &mo_const;
    const char* names[2];
    const int limit = count + 1;
    MoNode local = { .x = limit, .n = mo_nodes, .k = h, .name = s };
    MoNode* const fixed = &local;
    int total = 0;
    names[0] = s + 1;
    names[1] = names[0];
    names[1]++;
    k++;
    s = "changed";
    h->n->x = 31;
    h->n->n->a[1] = 32;
    *h->q = 33;
    fixed->x++;
    fixed->k = k;
    fixed->k->n->x += 1;
    walk = cc[0];
    local.name++;
    for (const int* e = walk; e < walk + limit; e++)
    {
        total += *e;
    }
    return total * 1000 + names[1][0] + s[0] + local.name[0] + fixed->x;
}

// `&` behind a value is the binary one, whose right side may be a `register` variable.
unsigned mo_register(register unsigned x, unsigned y, unsigned* m)
{
    register MoNode* p = mo_nodes;
    register unsigned z = y;
    int* q = &p->a[1];
    *q = 9;
    return (y & x) + (y++ & z) + ((y) & x) + (m[0] & x) + (unsigned)(sizeof(int) & x) + (unsigned)*&p->a[1] + (mo_seven() & x);
}

// What `_Generic` selects is the object.
int mo_generic(int x, long l)
{
    _Generic(x, int: x, default: l) = 41;
    (_Generic(l, int: x, default: l))++;
    ++_Generic(0, int: mo_nodes[1], default: x).x;
    *&_Generic(0L, long: mo_ints[2], default: 0) = 42;
    return x * 100 + (int)l;
}

// Each type of the shortest statements: `x = y;`, `x->y = 5;`, `x = y->z;` and `x = f();`.
int mo_short(MoNode* p, MoNode v, int i, unsigned char c)
{
    long l = 0;
    unsigned short s = 1;
    _Bool b = 0;
    double d = 0;
    int* q;
    p->x = i;
    p->n = p;
    p->half = i;
    p->byte = 300;
    p->q = mo_ints;
    p->k = 0;
    v.x = p->x;
    v.half = p->half;
    v.byte = i;
    q = p->q;
    l = p->byte;
    s = p->x;
    b = p->half;
    d = p->byte;
    c = p->x;
    i = p->byte;
    l += i;
    i = mo_seven();
    c = mo_long(1);
    b = mo_long(1);
    q = mo_int(3);
    p->q = q;
    d = mo_seven() + d;
    s = mo_seven() - 9, l = mo_long(2);
    i = mo_seven() == 7 ? i + 1 : 0;
    if (p->x)
    {
        v.in.z = 1;
    }
    if (p->half == 3)
    {
        v.in.z += 2;
    }
    while (v.byte > p->byte)
    {
        v.byte = v.byte - 1;
    }
    return (int)(l >> 32) + s + b * 2 + (int)d + (int)(q - mo_ints) + i + c + v.x + v.half + v.byte + v.in.z;
}

void mo_reset(void)
{
    static const MoNode zero;
    for (int i = 0; i < 4; i++)
    {
        mo_nodes[i] = zero;
        mo_nodes[i].x = i * 10;
        mo_nodes[i].n = &mo_nodes[(i + 1) & 3];
        mo_nodes[i].q = &mo_ints[i + 1];
    }
    for (int i = 0; i < 8; i++)
    {
        mo_ints[i] = i * 100;
    }
}
