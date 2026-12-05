// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef long double Three __attribute__((ext_vector_type(3)));
typedef long double Six __attribute__((ext_vector_type(6)));
struct Record { int tag; Three v[2]; int end; };
#define SWIFT __attribute__((swiftcall,noinline))
#define A 0x1.0000000000000002p0L
#define B 0x1.0000000000000004p0L
#define C 0x1.0000000000000006p0L

extern Three table[3];
extern struct Record record;
Three *element(Three *, int);
Three *row(Three (*)[2], int, int);
Three *variable(int n, Three (*)[n], int, int);
Six *six(Six *, int);
SWIFT struct Record change(struct Record, struct Record);

#ifdef CALLER
int main(void)
{
    if (sizeof(Three) != 64 || sizeof(Six) != 128 || sizeof(table) != 192 ||
        __builtin_offsetof(struct Record,end) != 192)
    {
        return 1;
    }
    Three *middle = element(table,1);
    if ((char *)middle - (char *)table != 32 || (*middle)[0] != B ||
        table[0][2] != B || table[2][0] != C || table[2][2] != A)
    {
        return 2;
    }
    Three initialized[2] = {[1]=*middle,[0]=*element(table,2)};
    if (initialized[0][0] != C || initialized[1][0] != B)
    {
        return 6;
    }
    Three matrix[2][2] = {{{1,2,3},{4,5,6}},{{7,8,9},{A,B,C}}};
    Three *last = row(matrix,1,1);
    Three *dynamic = variable(2,matrix,1,1);
    if ((char *)last - (char *)matrix != 96 || (*last)[2] != C ||
        dynamic != last || (*dynamic)[1] != B)
    {
        return 3;
    }
    Six pairs[2] = {{0},{1,2,3,4,5,6}};
    Six *second = six(pairs,1);
    if ((char *)second - (char *)pairs != 64 || (*second)[5] != 6)
    {
        return 4;
    }
    struct Record result = change(record,(struct Record){13,{{17,19,23},{29,31,37}},41});
    return result.tag != 7 || result.end != 52 || result.v[0][1] != 33 ||
           result.v[1][1] != 17 || record.v[1][1] != B;
}
#else
// Out-of-order initialization makes an overwide write to the preceding vector observable.
Three table[3] = {[2]={C,B,A},[1]={B,C,A},[0]={A,C,B}};
struct Record record = {7,{{1,2,3},{A,B,C}},11};
Three *element(Three *p, int i) { return p+i; }
Three *row(Three (*p)[2], int i, int j) { return &p[i][j]; }
Three *variable(int n, Three (*p)[n], int i, int j) { return &p[i][j]; }
Six *six(Six *p, int i) { return p+i; }
SWIFT struct Record change(struct Record x, struct Record y)
{
    x.v[0][1] += y.v[1][1];
    x.v[1][1] = y.v[0][0];
    x.end += y.end;
    return x;
}
#endif
