// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include "intel-ocl-placement.h"
#define ARGS int a,int b,int c,int d,int e,int f,int g,int h
#define WEIGHT a+2*b+3*c+5*d+7*e+11*f+13*g+17*h
OCL int packed(ARGS) { return WEIGHT; }
int ordinary(ARGS) { return WEIGHT; }
OCL long mixed(int a,int b,int c,int d,int e,long f,int g,void *p,int h,long i,int j,long k) {
    return a+2*b+3*c+5*d+7*e+11*f+13*g+17*(*(int *)p)+19*h+23*i+29*j+31*k;
}
OCL long narrow(int a,int b,int c,int d,signed char e,short f,int g,long h,_Bool i,int j) {
    return a+2*b+3*c+5*d+7*e+11*f+13*g+17*h+19*i+23*j;
}
OCL struct Big sret(int a,int b,int c,int d,int e,long f,int g,long h) {
    return (struct Big){a+2*b+3*c+5*d,7*e+11*f,13*g+17*h};
}
OCL long low(int a,int b,int c,int d,struct Low value,int z) { return a+2*b+3*c+5*d+7*value.i+11*value.l+13*z; }
OCL long high(int a,int b,int c,struct High value,int y,int z) { return a+2*b+3*c+5*value.l+7*value.i+11*y+13*z; }
OCL long parts(_Atomic long a,_Atomic long b,_Atomic long c,_Atomic long d,_Atomic long e,_Atomic long f,int x,struct Low l,struct High h,int z) {
    return a+2*b+3*c+5*d+7*e+11*f+13*x+17*l.i+19*l.l+23*h.l+29*h.i+31*z;
}
OCL long structs(int a,int b,int c,int d,int e,int f,struct Small s,struct Padded p,int z) { return a+b+c+d+e+f+2*s.a+3*s.b+5*p.i+7*z; }
OCL long coerced(int a,int b,int c,int d,_BitInt(17) e,Flags32 f,int g) {
    return a+2*b+3*c+5*d+7*e+11*f[0]+13*f[31]+17*g;
}
OCL long vector_coercion(int a,int b,int c,int d,Vector1 e,int f) { return a+b+c+d+10*e[0]+f; }
OCL long bool_coercion(long a,long b,long c,long d,long e,long f,Flags24 g,int h) { return a+b+c+d+e+f+10*g[0]+h; }
OCL long pair(int a,int b,int c,int d,int e,__int128 f,int g,long h) { return a+b+c+d+e+7*(long)f+11*(long)(f>>64)+g+h; }
OCL long bit_pair(int a,int b,int c,int d,int e,_BitInt(128) f,int g,long h) { return a+b+c+d+e+7*(long)f+11*(long)(f>>64)+g+h; }
OCL long struct_pair(int a,int b,int c,int d,int e,struct Wide f,int g,long h) {
    return a+b+c+d+e+7*(long)f.value+11*(long)(f.value>>64)+g+h;
}
OCL long context(int a,int b,int c,int d,int e,long *__attribute__((swift_async_context)) p,long f,int g) {
    return a+2*b+3*c+5*d+7*e+11*(*p)+13*f+17*g;
}
OCL long variadic(int a,int b,int c,int d,...) {
    __builtin_va_list args;
    __builtin_va_start(args,d);
    long sum = a+b+c+d;
    for (int i=0;i<4;i++) sum += __builtin_va_arg(args,long);
    __builtin_va_end(args);
    return sum;
}
OCL long copy(int a,int b,int c,int d,struct Big q,int z) { q.a += 23; return a+2*b+3*c+5*d+7*q.a+11*q.b+13*q.c+17*z; }
OCL long span(int a,int b,int c,int d,int e,int f,int g,int h,int i,int j,int k,int l,int m,int n,int o,int p,int q,int r,int s,int t,int u) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h+9*i+10*j+11*k+12*l+13*m+14*n+15*o+16*p+17*q+18*r+19*s+20*t+21*u;
}
