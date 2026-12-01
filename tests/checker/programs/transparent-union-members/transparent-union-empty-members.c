// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Transparent unions aligned past their first member, an empty struct (which clang ignores, even one holding an array of
// no elements aligned to 32) or a struct of a flexible array alone (byval while a general register is left), between
// arguments in registers and on the stack (#1844).
struct external_tempty{};
struct external_tflex{int a[];};
struct external_ta32{char c;}__attribute__((aligned(32)));
struct external_tend{struct external_ta32 a[0];};
typedef union __attribute__((transparent_union,aligned(16))){struct external_tempty e;}ExternalTEmpty16;
typedef union __attribute__((transparent_union,aligned(64))){struct external_tend e;}ExternalTEnd64;
typedef union __attribute__((transparent_union,aligned(16))){struct external_tflex f;}ExternalTFlex16;

unsigned long external_transparent_empty(long,ExternalTEmpty16,long,ExternalTFlex16,long,ExternalTEnd64,double,long,long,long,long);
unsigned long external_transparent_empty_stack(long,long,long,long,long,long,double,double,double,double,double,double,double,double,ExternalTEmpty16,
                                               ExternalTEnd64,double,long);
unsigned long external_transparent_empty_named(ExternalTEmpty16,ExternalTFlex16,long,...);
unsigned long external_transparent_empty_apply(unsigned long(*)(long,ExternalTEmpty16,long,ExternalTFlex16,long,ExternalTEnd64,double,long,long,long,long),
                                               unsigned long(*)(long,long,long,long,long,long,double,double,double,double,double,double,double,double,
                                                                ExternalTEmpty16,ExternalTEnd64,double,long),
                                               unsigned long(*)(ExternalTEmpty16,ExternalTFlex16,long,...),int);

static unsigned long mine(long a,ExternalTEmpty16 u,long b,ExternalTFlex16 f,long c,ExternalTEnd64 v,double d,long e,long g,long h,long i)
{
    return external_transparent_empty(a+1,u,b*2,f,c,v,d+1,e,g,h,i*3);
}

static unsigned long mine_stack(long l0,long l1,long l2,long l3,long l4,long l5,double d0,double d1,double d2,double d3,double d4,double d5,double d6,
                                double d7,ExternalTEmpty16 u,ExternalTEnd64 v,double d8,long z)
{
    return external_transparent_empty_stack(l0,l1,l2,l3,l4,l5*2,d0,d1,d2,d3,d4,d5,d6,d7,u,v,d8+1,z*5);
}

static unsigned long mine_named(ExternalTEmpty16 u,ExternalTFlex16 f,long z,...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap,z);
    long x=__builtin_va_arg(ap,long);
    double y=__builtin_va_arg(ap,double);
    __builtin_va_end(ap);
    return external_transparent_empty_named(u,f,z*3,x,y+2);
}

int tested(int n)
{
    struct external_tempty e;
    struct external_tend t;
    static int store[4];
    struct external_tflex* p=(struct external_tflex*)store;
    ExternalTEmpty16 u={.e=e};
    ExternalTEnd64 w={.e=t};
    ExternalTFlex16 x={.f=*p};
    unsigned long h=external_transparent_empty(1,e,n,*p,3,t,n*0.5,4,5,6,n*7L)^external_transparent_empty(2,u,3,x,n,w,0.25,n,6,7,8);
    h^=external_transparent_empty_stack(1,2,3,4,5,n,0.5,1,2,3,4,5,6,n*0.5,e,w,n*0.25,n*9L)+external_transparent_empty_stack(n,2,3,4,5,6,1,1,2,3,4,5,6,7,u,t,2,n);
    h^=external_transparent_empty_named(u,*p,n*11L,n*13L,n*0.75)+external_transparent_empty_named(e,x,n,3L,0.5);
    h^=mine(1,e,n,*p,3,t,n*0.5,4,5,6,n*7L)+mine_stack(1,2,3,4,5,n,0.5,1,2,3,4,5,6,n*0.5,u,w,n*0.25,n*9L)+mine_named(u,x,n,4L,1.5);
    h^=external_transparent_empty_apply(mine,mine_stack,mine_named,n);
    return (int)(h%1000003);
}
