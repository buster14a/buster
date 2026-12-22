// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Subscripts with the index first, `E1[E2]` where E2 is the pointer (#5982): `*((E1) + (E2))` in either order (C17
// 6.5.2.1p2). A computed index was overwritten by the pointer, a call's result by a call between the brackets, and the
// operands to the left of the subscript by that call too. The index is every kind of expression, the pointer an array,
// a parameter, a member, a call, a string or another such subscript, and the element every size; the subscript is read,
// assigned, stepped, called and addressed, and its type is asked by sizeof, _Generic, __typeof__ and __auto_type.
// index_first_main.c prints each value.

void xf_report(const char* text, long value);

#define P(...) xf_report(#__VA_ARGS__, (long)(__VA_ARGS__))

typedef int VI __attribute__((vector_size(16)));
typedef unsigned char u8;
typedef struct { int k; char c; int m[3]; } S;
typedef struct { char b[24]; long v; } W;

int a[8] = {5, 6, 7, 8, 9, 10, 11, 12};
int b[8] = {0, 1, 2, 3, 4, 5, 6, 7};
long la[8] = {100, 101, 102, 103, 104};
short sa[5] = {1, 2, 3, 4, 5};
double da[4] = {.5, 1.5, 2.5, 3.5};
float fa[4] = {1, 2, 3, 4};
long double lda[4] = {1, 2, 3, 4};
__int128 ia[3] = {7, 8, 9};
int m2[3][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}};
S sa2[4] = {{1, 'a', {1, 2, 3}}, {2, 'b', {4, 5, 6}}, {3, 'c', {7, 8, 9}}, {4, 'd'}};
W wa[3] = {{"x", 1}, {"y", 2}, {"zz", 3}};
VI vi[3] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}};
struct { unsigned f : 3; signed g : 3; } bf = {2, -1};
_Bool t = 1;
u8 uc = 3;
short sn = -1;
char* words[3] = {"ab", "cd", "ef"};

int call(int x) { return x; }
int dbl(int x) { return 2 * x; }
int neg(int x) { return -x; }
int (*fns[3])(int) = {call, dbl, neg};
int* pa(void) { return a; }
int* pan(int x) { return a + x; }
__int128* pi(void) { return ia; }
VI* pv(void) { return vi; }
VI rv(int x) { return vi[x]; }

int xf_values(int i, const char* p, int* q, long l, unsigned u, int* restrict r2, char** pp)
{
    int loc[4] = {21, 22, 23, 24}; int* lp = loc; const int n = i + 1; int two[2][3] = {{1, 2, 3}, {4, 5, 6}};
    P((i + 1)[p]); P((i + 1)[q]); P((i + 1)[a]); P((i + 1)[loc]); P((i + 1)[lp]); P(b[i][a]); P(b[i][q]);
    P(b[i][loc]); P((i * 2)[a] + i[a]); P((i + 1)["xyz"]);
    P((l + 1)[q]); P((u + 1)[q]); P((u - 1)[q]); P((-i)[q + 2]); P((i + 1)[q + 1]); P((i + 1)[&a[1]]); P(q[i][a]);
    P((*q - 4)[a]); P(call(i + 1)[a]); P((i + 1)[pa()]); P(call(1)[pa()]);
    P(bf.f[a]); P(bf.g[a + 1]); P(t[a]); P(uc[a]); P(sn[a + 1]); P((char)(i + 1)[a]); P(((char)(i + 1))[a]);
    P(((short)l)[a]); P(((long)i)[a]);
    P(((i + 1)[m2])[2]); P((i + 1)[m2][2]); P((i + 1)[i[m2]]); P(1[(i + 1)[m2]]); P((i + 1)[two[i]]); P((i)[two][2]);
    P((i + 1)[sa2].k); P((i + 1)[sa2].m[1]); P((i + 1)[sa2[i].m]); P((i + 1)[wa].v); P(b[i][wa].b[0]);
    P((i + 1)[la]); P((i + 1)[sa]); P((i + 1)[da] * 4); P((i + 1)[fa] * 4);
    P(&(i + 1)[a] - a); P(*&(i + 1)[a]); P((i + 1)[fns](5)); P(b[i][fns](5)); P(sizeof((i + 1)[da]));
    P(sizeof((i + 1)[wa])); P((i + 1)[pp][1]); P(b[i][pp][0]);
    (i + 1)[loc] = 77; P(loc[2]); (i + 1)[loc] += 5; P(loc[2]); (i + 2)[loc]++; P(loc[3]); --(i - 1)[loc];
    P(loc[0]); (i + 1)[loc] = (i)[loc] = 9; P(loc[1] + loc[2]);
    P((i + 1)[a] + (i + 2)[a] * (i + 3)[a]); P(a[(i + 1)[b]]); P((i + 1)[b][a]); P((i + 1)[b][b][a]);
    P((a[i] - 4)[a] + (b[i + 1])[b]); P((i ? 2 : 0)[a]); P((i, 2)[a]); P((i && l)[a]); P((n)[a]); P((i++)[a]); P(i);
    P((++i)[a]); P((i--)[q]); P((loc[0], i)[q]);
    P(call(1) + (call(2) + (call(1) + b[2])[a]) * (i + call(1))[q]); P((l << 1)[r2]); P((i | 1)[a]); P((~i)[a + 4]);
    P((!i)[a]); P((i == 2)[a]);
      P(_Generic((i + 1)[fa], float: 1, double: 2, default: 3));
    P(_Generic((i + 1)[p], char: 1, const char: 1, default: 3));
    return (i + 1)[q];
}

int xf_types(int i, char** pp)
{
    int two[2][3] = {{1, 2, 3}, {4, 5, 6}}; S* sp = sa2; const S cs[2] = {{1}, {2}};
    P(sizeof(i[da])); P(sizeof(i[wa])); P(sizeof(1[wa])); P(sizeof((i + 1)[wa].b)); P(sizeof((i + 1)[m2]));
    P(sizeof((i + 1)[m2][1])); P(sizeof(b[i][da])); P(sizeof(b[i][wa].v)); P(sizeof(i[i[m2]]));
    P(sizeof((i + 1)["xyz"]));
    P(sizeof((i + 1)[sa] + 0)); P(sizeof(&(i + 1)[wa])); P(sizeof(*(i + 1)[pp])); P(sizeof((i + 1)[sa]));
    P(sizeof((b[i][b])[da])); P(sizeof(-(i + 1)[da])); P(sizeof((float)(i + 1)[da]));
    S s1 = (i + 1)[sa2]; P(s1.k); S s2 = b[i][sp]; P(s2.k); s1 = call(1)[sp]; P(s1.k);
    S arr[] = {(i + 1)[sa2], i[sp], {9}}; P(arr[0].k * 100 + arr[1].k * 10 + arr[2].k);
    P(sizeof arr / sizeof arr[0]);
       __typeof__((i + 1)[la]) q = 5000000000; P(q);
    __typeof__(i[da]) dd = 1.5; P(dd * 2);
    P(_Generic(i[da], double: 1, int: 2)); P(_Generic((i + 1)[la] + 1, long: 1, int: 2));
    P(_Generic(&(i + 1)[la], long*: 1, default: 2)); P(_Generic((i + 1)[m2], int*: 1, default: 2));
    P(_Generic((i + 1)[pp], char*: 1, default: 2)); P(_Generic((i+1)[fns], int(*)(int): 1, default: 2));
    double r = (i + 1)[da] + (i + 1)[fa]; P(r * 2); P((i + 1)[da] > 2.4); P((i + 1)[da] ? 3 : 4);
    if ((i + 1)[a] == 7 && b[i][a] == 6) P(1); switch ((i + 1)[a]) { case 7: P(2); break; default: P(3); }
    for (int j = 0; j < 3; j++) P((j + i)[a] - j[a]); (i + 1)[da] = i[da]; P((i + 1)[da] * 2);
    (i + 1)[sa2] = i[sa2]; P(sa2[2].k); (i + 1)[wa].b[1] = 'q'; P(wa[2].b[1]);

    P(((unsigned long)i + 1)[a]); P((-1L)[a + 3]); P(pa()[call(2)]); P(call(1)[i ? a : b]);
    P((i > 0 ? i : 0)[i ? a : b]); P((i + 1)[(call(3), a)]); P(b[call(1)][pa()]); P(b[i][i ? pa() : b]);
    P((i / 1)[pa()] % (i + 2)[a]); P((7 / (i + 1))[a]); P((i + 1)[a + b[i]]);
    P((*sp).k[a]); P(sp->m[1][pa()]); P(sp[1].m[0][b]); P(((i + 1)[sp].m[0] - 3)[la]); P((i + 1)[&sp->m[0]]);
    P(((i + 1)[(int[]){4, 5, 6}])); P(((i + 1)[(S[]){{1}, {2}, {3}}].k)); P(({ i + 1; })[a]);
    P((i + 1)[({ a + 1; })]);
    return two[1][i];
}

// 16-byte elements and vectors, and a pending operand to the left of a call between the brackets.
void xf_wide(void)
{
    int i = 1, *lp = a; VI v = {21, 22, 23, 24};
    P(1[(int*)&vi[1]]); P(1[(int*)&1[vi]]); P(((int*)&1[vi])[1]); P(((int*)&i[vi])[1]); P(((int*)&(i + 1)[vi])[1]);
    P(((int*)(1 + vi))[1]); P(((int*)&vi[i + 1])[1]); P((1[vi])[2]); P((i[vi])[2]); P(((i + 1)[vi])[i]);
    P((i + 1)[pv()][2]); P(1[pv()][2]);
    P(a[2] | (int)i[pi()]); P(a[2] | (int)pi()[i]); P(a[2] * (int)(i + 1)[pi()]); P(a[2] - (int)pi()[call(i)]);
    P(a[2] - 4[pan(1)]); P(a[2] - i[pan(1)]); P(a[2] * a[1] + a[3] * (a[i] - (i + 1)[pan(1)])); P(a[2] - v[call(1)]);
    P(a[2] - rv(1)[call(1)]); P(a[2] - rv(call(1))[i]); P(a[2] - (*pv())[call(2)]); P(sizeof(i[vi]));
    P(sizeof((i + 1)[pv()])); P(sizeof(1[vi][2]));
    P((i + 1)[lda]); P((i + 1)[ia]); P(((__int128)i)[a]);
    (i + 1)[ia] = (__int128)1 << 40; P(ia[2] >> 38);
    __auto_type d = (i + 1)[da]; P(d * 2);
    __auto_type w = (i + 1)[wa]; P(w.v); P(sizeof w);
}

void xf_run(void)
{
    P(xf_values(1, "xyz", a, 1, 1, a, words));
    P(xf_types(1, words));
    xf_wide();
}
