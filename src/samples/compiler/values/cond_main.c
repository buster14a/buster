// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of cond.c for c = 0, 1 and 2; the values suite builds this with clang.

#include <stdio.h>
typedef struct { int a; long b; } S;
typedef __int128 i128;
unsigned long r1(int); unsigned r2(int); long r3(int,int); long r4(int,int,int,long); double r5(int,int,float,double); double r6(int);
long r7(int,int,unsigned,long); double r8(int,int); long r9(int,int*,long*); double r10(int,int); int r11(int,long,int);
long r12(int,int,int,int,int,int,long); long r13(int,int,int,int,int,int,long); void* r14(int,void*); const char* r15(int,const char*,const char*);
long r16(int,S*,S*); long r17(int,i128,int); long r18(int,int,i128); long r19(long,int); long r20(int,long); double r21(double,int);
float r22(float,float); const char* r23(const char*,const char*); long r24(int,int,long); int r25(int,int); double r26(int,long double);
long double r27(int,double,long double); long double r28(int,long double); double r29(int,int); long r30(int,char,unsigned char,short,unsigned short);
int r31(int,_Bool,int); long r32(int,_Bool,long); unsigned long long r33(int,int,unsigned long long); double r34(int,unsigned long long,double);
float r35(int,long,float); double r36(int,unsigned,double); int r37(int,int,int); long r38(int,int,long); double r39(int,float,double); long r40(int,int,long);
#define RUN(name, expr, fmt) printf("%-4s c=%d " fmt "\n", name, c, expr)
int main(void)
{
    static const char hello[] = "hello", world[] = "world";
    S s1 = { 3, -40 }, s2 = { -9, 1L << 33 };
    for (int c = 0; c < 3; c++)
    {
        int pi = 41; long ql = -77;
        RUN("r1", r1(c), "%lu"); RUN("r2", r2(c), "%u"); RUN("r3", r3(c, -3), "%ld"); RUN("r4", r4(c, 5, -6, 1L << 35), "%ld");
        RUN("r5", r5(c, -4, 0.5f, 8.25), "%a"); RUN("r6", r6(c), "%a"); RUN("r7", r7(c, -2, 4000000000u, -(1L << 50)), "%ld");
        RUN("r8", r8(c, c & 1), "%a"); RUN("r8b", r8(c, 1 - (c & 1)), "%a"); const long r9v = r9(c, &pi, &ql); RUN("r9", r9v + pi * 1000 + ql, "%ld");
        RUN("r10", r10(c, -9), "%a"); RUN("r11", r11(c, -(1L << 40), 5), "%d"); RUN("r12", r12(c, -1, 2, -3, 4, -5, 1L << 41), "%ld");
        RUN("r13", r13(c, -1, 2, -3, 4, -5, 1L << 41), "%ld"); RUN("r14", r14(c, (void*)hello) == (c ? (void*)hello : 0), "%d");
        RUN("r15", r15(c, hello, world), "%s"); RUN("r16", r16(c, &s1, &s2), "%ld");
        RUN("r17", r17(c, ((i128)5 << 64) | 7, -2), "%ld"); RUN("r18", r18(c, -2, ((i128)5 << 64) | 7), "%ld");
        RUN("r19", r19(c ? (1L << 40) : 0, -3), "%ld"); RUN("r20", r20(c ? -7 : 0, 1L << 40), "%ld"); RUN("r21", r21(c ? -0.5 : 0.0, 3), "%a");
        RUN("r21n", r21(c ? -0.0 : 0.0, 3), "%a"); RUN("r22", r22(c ? 1.25f : -0.0f, 9.5f), "%a"); RUN("r23", r23(c ? hello : 0, world), "%s");
        RUN("r24", r24(c == 1 ? 6 : 0, c == 2 ? -8 : 0, 1L << 42), "%ld"); RUN("r25", r25(c, 10), "%d"); RUN("r26", r26(c, 0.125L), "%a");
        RUN("r27", r27(c, 0.375, 1e30L), "%La"); RUN("r28", r28(c, -3.75L), "%La"); RUN("r29", r29(c, -12), "%a");
        RUN("r30", r30(c, -3, 200, -30000, 60000), "%ld"); RUN("r31", r31(c, 1, -6), "%d"); RUN("r32", r32(c, 1, -(1L << 45)), "%ld");
        RUN("r33", r33(c, -1, 5ull), "%llu"); RUN("r34", r34(c, 18446744073709551615ull, -1.5), "%a"); RUN("r35", r35(c, -(1L << 62), 0.5f), "%a");
        RUN("r36", r36(c, 4294967295u, 0.5), "%a"); RUN("r37", r37(c, -11, 12), "%d"); RUN("r38", r38(c, -11, 1L << 50), "%ld");
        RUN("r39", r39(c, 0.25f, 1e300), "%a"); RUN("r40", r40(c, -4, 1L << 36), "%ld");
    }
    return 0;
}
