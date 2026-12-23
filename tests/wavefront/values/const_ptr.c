// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `->`, `[]`, `*` and `&` on constant pointers (#5590). One that fits a signed 32-bit immediate has no register, and
// `->` and `[]` read rax in its place. cp_run accesses a page that const_ptr_main.c maps at each constant address: a
// positive 32-bit one, one with bit 31 set and a 64-bit one. cp_addresses only computes addresses, from 0, negative and
// unmapped constants, as a hand-written offsetof does. const_ptr_main.c prints each value.

void cp_report(const char* text, long value);

#define P(...) cp_report(#__VA_ARGS__, (long)(__VA_ARGS__))

typedef int VI __attribute__((vector_size(16)));
typedef struct { short x; char y; long z; } In;
typedef struct S S;
struct S
{
    int a;
    int f;
    unsigned b1 : 3;
    signed b2 : 5;
    unsigned long b3 : 40;
    int i[6];
    In in;
    In ins[3];
    int m[2][3];
    char c;
    double d;
    float fl;
    _Bool t;
    S* next;
    int (*fn)(int);
    __int128 w;
    long double ld;
    VI v;
};
typedef struct { char b[24]; long v; } W;
typedef struct { int k; int big[500000000]; int last; } Big;

long cp_id(long x) { return x; }
int cp_dbl(int x) { return 2 * x; }

#define OFF(T, m) ((unsigned long)&((T*)0)->m)
#define OF(p, T, m) ((T*)((char*)(p) - (unsigned long)&((T*)0)->m))

// Every access through the constant address A, which holds a zeroed page.
#define ACCESS(NAME, A)                                                                                                \
    void NAME(int n, long v)                                                                                           \
    {                                                                                                                  \
        S* q = (S*)(A); int k = 3;                                                                                     \
        q->f = 5; q->i[3] = 33; q->in.z = 44; q->ins[2].x = -7; q->m[1][2] = 12; q->c = 'c'; q->d = 2.5; q->fl = 1.5f;  \
        P(((S*)(A))->f); P(((S*)(A))->i[3]); P(((S*)(A))->i[n]); P(((S*)(A))->in.z); P(((S*)(A))->ins[2].x);            \
        P(((S*)(A))->ins[n - 1].x); P(((S*)(A))->m[1][2]); P(((S*)(A))->m[n - 2][k - 1]); P(((S*)(A))->c);              \
        P(((S*)(A))->d * 2); P(((S*)(A))->fl * 2); P((*(S*)(A)).f); P((*(S*)(A)).i[n]); P(((S*)(A))[0].f);              \
        P(((int*)(A))[1]); P(((int*)(A))[n - 2]); P(1[(int*)(A)]); P((n - 2)[(int*)(A)]); P(cp_id(1)[(int*)(A)]);       \
        P(*(int*)(A)); P(*((int*)(A) + 1)); P(*((int*)(A) + n - 2)); P(((const volatile S*)(A))->f);                    \
        ((S*)(A))->a = 9; P(q->a); ((S*)(A))->i[1] = v; P(q->i[1]); ((S*)(A))->i[n] = v + 1; P(q->i[3]);                \
        ((S*)(A))->in.y = v; P(q->in.y); ((S*)(A))->ins[1].z = v << 33; P(q->ins[1].z); ((S*)(A))->m[n - 3][1] = 8;     \
        P(q->m[0][1]); ((S*)(A))->d = v; P(q->d); ((S*)(A))->fl = v; P(q->fl); ((S*)(A))->t = v; P(q->t);               \
        ((int*)(A))[1] = 21; P(q->f); ((int*)(A))[n - 2] = 22; P(q->f); 1[(int*)(A)] = 23; P(q->f);                     \
        (n - 2)[(int*)(A)] = 24; P(q->f); *(int*)(A) = 25; P(q->a); *((int*)(A) + 1) = 26; P(q->f);                    \
        ((S*)(A))->f += 4; P(q->f); ((S*)(A))->f -= v; P(q->f); ((S*)(A))->i[1] *= 3; P(q->i[1]);                      \
        ((S*)(A))->i[n] <<= n; P(q->i[3]); ((S*)(A))->f %= 7; P(q->f); ((S*)(A))->in.z /= 3; P(q->in.z);                \
        ((S*)(A))->d += .5; P(q->d * 2); ((int*)(A))[1] ^= 0x55; P(q->f); ((int*)(A))[n] |= v; P(((int*)(A))[3]);       \
        *(int*)(A) += v; P(q->a); (n - 2)[(int*)(A)] += 2; P(q->f);                                                    \
        P(((S*)(A))->f++); P(++((S*)(A))->f); P(((S*)(A))->i[n]--); P(--((S*)(A))->i[n]); P(((int*)(A))[1]++);          \
        P(--((int*)(A))[n - 2]); P(q->f); P(q->i[3]);                                                                  \
        ((S*)(A))->b1 = 5; ((S*)(A))->b2 = -9; ((S*)(A))->b3 = v << 30; P(((S*)(A))->b1); P(((S*)(A))->b2);             \
        P(((S*)(A))->b3); ((S*)(A))->b1 += 6; P(q->b1); ((S*)(A))->b2 -= 3; P(q->b2); ((S*)(A))->b3 |= 1; P(q->b3);     \
        P(((S*)(A))->b1++); P(--((S*)(A))->b2); P(q->b1); P((*(S*)(A)).b3);                                            \
        ((S*)(A))->next = (S*)(A); P(((S*)(A))->next->next->f); P(((S*)(A))->next->i[n]);                              \
        ((S*)(A))->fn = cp_dbl; P(((S*)(A))->fn(21)); P(((S*)(A))->fn(((S*)(A))->f));                                  \
        ((S*)(A))->w = (__int128)v << 70; P(((S*)(A))->w >> 68); ((S*)(A))->ld = v; P(((S*)(A))->ld * 2);               \
        ((S*)(A))->v = (VI){1, 2, 3, 4}; P(((S*)(A))->v[2]); P(((S*)(A))->v[n]); P(((VI*)&((S*)(A))->v)[0][1]);         \
        In c = ((S*)(A))->ins[1]; P(c.z); ((S*)(A))->in = c; P(q->in.z); S s = *(S*)(A); P(s.f); s = ((S*)(A))[0];       \
        P(s.i[3]); W u = {"wx", 4}; ((W*)(A))[20] = u; P(((W*)(A))[n + 17].v); P(((W*)(A))[20].b[1]);                   \
        ((__int128*)(A))[60] = 6; P(((__int128*)(A))[n + 57]); ((long double*)(A))[61] = 7; P(((long double*)(A))[n + 58]); \
        ((char**)(A))[130] = "xyz"; P(((char**)(A))[130][1]); P(((char**)(A))[n + 127][n - 1]);                         \
        P(v + ((S*)(A))->f * (v - ((S*)(A))->i[n]) - ((int*)(A))[n - 2]);                                               \
        P(v + ((S*)(A))->i[cp_id(3)] + cp_id(((S*)(A))->f)); P(((int*)(A))[cp_id(1)] - v); P(v - cp_id(1)[(int*)(A)]);   \
        P(((S*)(A))->i[((int*)(A))[1] - ((S*)(A))->f + 1]); P((n ? (S*)(A) : q)->f); P((v, (S*)(A))->f);                \
        P(((S*)(A))->f ? 1 : 2); P(((S*)(A))->f && ((int*)(A))[1]); if (((S*)(A))->t) P(3);                            \
        P(&((S*)(A))->f == &q->f); P(&((S*)(A))->i[n] == q->i + 3); P(((S*)(A))->i == q->i); P(*&((S*)(A))->f);         \
        P(*((S*)(A))->i); P(*(((S*)(A))->i + n)); P(((S*)(A) + 1)->f); P(((S*)(A) + n - 3)->f); P(OF(&q->in, S, in)->f); \
    }

ACCESS(cp_low, 0x10000000)
ACCESS(cp_high, 0x90000000)
ACCESS(cp_wide, 0x123400000000)

// Addresses alone, from the constant A.
#define ADDRESS(A)                                                                                                     \
    P(&((S*)(A))->a); P(&((S*)(A))->f); P(((S*)(A))->i); P(&((S*)(A))->i); P(&((S*)(A))->i[3]); P(&((S*)(A))->i[n]);     \
    P(&((S*)(A))->in.z); P(&((S*)(A))->ins[2].z); P(&((S*)(A))->ins[n - 1].z); P(&((S*)(A))->m[1][2]);                  \
    P(&((S*)(A))->m[n - 2]); P(&(*(S*)(A)).f); P(&*(S*)(A)); P(&((S*)(A))[2]); P(&((S*)(A))[n].f); P(&((S*)(A))[-1].f);   \
    P(&((int*)(A))[3]); P(&((int*)(A))[n]); P(&((int*)(A))[-n]); P(&3[(int*)(A)]); P(&n[(int*)(A)]);                    \
    P(&cp_id(3)[(int*)(A)]); P(&((W*)(A))[n].v); P(&((__int128*)(A))[n]); P(&((char**)(A))[n]); P(&((VI*)(A))[n]);    \
    P(&((S*)(A) + 1)->f); P(&((S*)(A) + n)->f); P(&((int*)(A))[0x7fffffff]); P(&((char*)(A))[0x123456789a]);            \
    P(&((Big*)(A))->last); P(&((Big*)(A))->big[n]); P(v + (long)&((S*)(A))->f * (v - (long)&((S*)(A))->i[n]));            \
    P(cp_id((long)&((S*)(A))->in)); P((unsigned)(unsigned long)&((S*)(A))->d); P(&((S*)(A))->f + n);                    \
    P(&((S*)(A))->i[3] - &((S*)(A))->i[1]); P((char*)&((S*)(A))->d - (char*)(S*)(A)); P(&((S*)(A))->f != 0)

void cp_addresses(int n, long v)
{
    ADDRESS(0);
    ADDRESS(16);
    ADDRESS(0x10000000);
    ADDRESS(0x7ffffff0);
    ADDRESS(0x80000000);
    ADDRESS(0xfffffff0u);
    ADDRESS(-4096);
    ADDRESS(-4096L);
    ADDRESS(-0x7fffffffL - 1);
    ADDRESS(0x123456789000);
    ADDRESS(0xffff800000000000);
    ADDRESS((void*)0);
    ADDRESS((unsigned short)-16);
    ADDRESS(sizeof(S));
    P(OFF(S, f)); P(OFF(S, ins[1].y)); P(OFF(Big, last)); P(sizeof(((S*)0)->i)); P(sizeof ((S*)0)->ins[1]);
    P(sizeof(((S*)0)[1])); P(_Generic(&((S*)0)->in, In*: 1, default: 2)); P(_Generic(((S*)16)->i[0], int: 1, default: 2));
}

void cp_run(int n, long v)
{
    cp_low(n, v);
    cp_high(n, v);
    cp_wide(n, v);
    cp_addresses(n, v);
}
