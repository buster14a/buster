// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What volatile_unused.c and volatile_unused_main.c share (#6230).
typedef void Nothing;
typedef volatile int VInt;
typedef int Vec __attribute__((vector_size(16)));
enum Small
{
    SMALL_A,
    SMALL_B,
};

typedef struct In In;
struct In
{
    int a;
    int b;
};

typedef struct One One;
struct One
{
    char c;
};

typedef struct Odd Odd;
struct Odd
{
    char c[7];
};

typedef struct Big Big;
struct Big
{
    long part[4];
};

typedef struct S S;
struct S
{
    int plain;
    volatile int m;
    volatile int bits : 5;
    volatile unsigned long wide : 40;
    volatile int list[3];
    volatile In in;
    volatile struct
    {
        int q;
    } own, owns[2];
    struct
    {
        int q;
    } volatile behind;
    struct
    {
        struct
        {
            volatile short deep;
        } b;
    } a;
};

typedef struct Link Link;
struct Link
{
    int* _Atomic next;
};

typedef union U U;
union U
{
    volatile int i;
    long l;
};

typedef struct VuForm VuForm;
struct VuForm
{
    const char* name;
    long (*run)(int);
};

extern const VuForm vu_forms[];
extern const unsigned vu_form_count;

// The objects on closed pages.
extern volatile int v;
extern volatile char c;
extern volatile unsigned short h;
extern volatile long l;
extern volatile _Bool b;
extern volatile enum Small e;
extern volatile float f;
extern volatile double d;
extern volatile long double ld;
extern volatile __int128 w128;
extern volatile Vec vec;
extern volatile _Complex double z;
extern volatile In in;
extern volatile One one;
extern volatile Odd odd;
extern volatile Big big;
extern int* volatile vp;
extern int (*volatile fp)(int);
extern VInt td;
extern VInt tds[2];
extern _Atomic int at;
extern int* _Atomic atp;
extern Link chain;
extern S s;
extern U u;
extern volatile int numbers[4];
extern int plain;

// Others.
extern int* volatile* vpp;
extern volatile int* p;
extern S* ps;
extern volatile S* pvs;
extern volatile In* pin;
extern _Atomic int* pat;
extern Link* atps;
extern int* pplain;
extern void* at4;
extern In in2;
extern In pin2;
extern Big big2;
extern S* (*pgive)(void);
S* give(void);
In give_in(void);
int one_more(int);
