// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The operand of sizeof is a whole unary expression (C17 6.5.3p1, #5989): `sizeof (a)[i]` is the size of an element, not
// the size of a, subscripted. The operands here start with a parenthesized name, expression, type name or compound literal,
// or with operators and casts, and go on with every postfix operator; some are followed by a binary operator, which is no
// part of them. The same operands are read in a function, in a static initializer, as an array size and as an enumerator,
// and _Alignof takes some too. so_shadow hides typedef names behind objects. sizeof_operand_main.c prints each value.

void so_report(const char* text, long value);

#define P(...) so_report(#__VA_ARGS__, (long)(sizeof __VA_ARGS__))
#define A(...) so_report("align " #__VA_ARGS__, (long)(_Alignof __VA_ARGS__))

typedef struct
{
    short h[7];
    double d;
} S;
typedef struct
{
} Empty;
typedef long td;
typedef float VF __attribute__((vector_size(16)));

short sa[5] = {1, 2, 3};
double da[4];
S st;
S* sp = &st;
int m2[3][5];
short* pp[2];
long la[2];
char arr3[2][3][4];
struct { char c; int f : 3; } bf;
enum { E1 = 3, E2 } e;
unsigned u;
_Bool b;
VF vf;
_Complex double cx;
long double ll[2];

double fr0(int x) { return x; }
double (*fp)(int) = fr0;
S fr(int x) { st.d = x; return st; }
S* fp2(int x) { return sp + x * 0; }

unsigned long so_static[] = {
    sizeof (sa)[1], sizeof (sp)->h, sizeof (sp)->h[1], sizeof (st).h, sizeof (1)[sa], sizeof (m2)[1] + sizeof (m2)[1][1],
    sizeof (sa), sizeof (sa) + 1, sizeof (sa) * 2, sizeof (sa) - 1, sizeof (sa) & 6, sizeof (*sp).h,
    sizeof (*sp).h[1], sizeof *(sa), sizeof *(da + 1), sizeof &(sa)[1], sizeof !(da)[1], sizeof (S){1},
    sizeof (S){1}.d, sizeof (S){1}.h[1], sizeof (S){1}.h, sizeof (int[]){1, 2, 3}, sizeof (int[3]){1, 2, 3}[1],
    sizeof ((S){1}).d, sizeof "ab" "cd", sizeof "abc", sizeof ("abc"), sizeof ("ab" "cd"), sizeof "abc"[1],
    sizeof ("abc")[1], sizeof ("abc") + 1, sizeof "ab" "cd"[1], sizeof L"ab", sizeof (L"ab"), sizeof u"abc",
    sizeof sizeof (sa)[1], sizeof sizeof(sa), sizeof (sizeof (sa)[1]), sizeof _Alignof(double), sizeof (int),
    sizeof (int) + 1, sizeof (int) * 2, sizeof (int*), sizeof (char*) + 1, sizeof (int[4]), sizeof (S), sizeof (S*),
    sizeof (Empty), sizeof (Empty) + 3, sizeof (short), sizeof (unsigned char) + 1, sizeof (long long), sizeof (td),
    sizeof (td*), sizeof (td[3]), sizeof (sa)[(int)sizeof(char)], sizeof (sa, da)[0], sizeof (vf)[1], sizeof (vf),
    sizeof __extension__ (sa)[1], sizeof __real__ (cx), sizeof (cx), sizeof (e), sizeof (E1), sizeof E1,
    sizeof (la)[0], sizeof (u), sizeof (b), sizeof **(pp), sizeof (sp + 1)->h, sizeof (&st)->d, sizeof (&st)[0],
    sizeof (ll)[1], sizeof (st.h)[1], sizeof (sp)[1].h, sizeof (char){1}, sizeof (arr3)[1][2], sizeof (arr3)[1],
    sizeof (arr3), sizeof *(short*)sp, sizeof *(short*)sp + 1, sizeof *(S*)sp, sizeof &*(S*)sp,
    sizeof *(short(*)[3])sp, sizeof ((short*)sp)[1], sizeof *(short*)(void*)sp, sizeof -(S){1}.d, sizeof &(S){1},
    sizeof *(int[]){1, 2, 3}, sizeof *&(sa), sizeof **&pp[1], sizeof -sizeof(char), sizeof sizeof sizeof(char),
    sizeof sizeof (char) + 1, sizeof _Generic(1, int: 'a', default: 2), sizeof sa[1] ? 3 : 4, sizeof (sa)[1] ? 3 : 4,
    sizeof (pp)[0][1] * 3, sizeof __alignof__(double),
};
unsigned long so_static_count = sizeof so_static / sizeof (so_static)[0];
char so_dim[sizeof (sa)[1] * 100 + sizeof (st).h];
enum { SO_ENUM = sizeof (sp)->h + sizeof *(short*)sp * 100 };
float so_float[] = {sizeof (da)[1], 0.5 + sizeof (st).h};

void so_values(int i, char c)
{
    short lsa[6]; S lst; S* lsp = &lst; double* lp = da;
    P((sa)[i]); P((sa)[1]); P((da)[i] + 1); P((da)[i] * 2); P((sp)->h); P((sp)->h[1]); P((st).h); P((st).h[i]);
    P((i)[sa]); P((i + 1)[sa]); P((1)[sa]); P((m2)[i]); P((m2)[i][1]); P((m2)[1] + (m2)[1][1]); P((lp)[i]);
    P((lsa)[i]); P((lsa)[1]); P((lst).h); P((lsp)->h); P((lsp)->d); P(((sa))[i]); P(((sa)[i])); P((sa)); P((sa) + 1);
    P((sa) * 2); P((sa) - 1); P((sa) & 6); P((i)); P((i)++); P((i)--); P((c)); P((fp)(1)); P((fr)(1)); P((fr)(1).d);
    P((fp2)(1)->h); P((*sp).h); P((*sp).h[1]); P(*(sa)); P(*(da + 1)); P(&(sa)[1]); P(-(c)); P(!(da)[1]); P(~(c));
    P((S){1}); P((S){1}.d); P((S){1}.h[1]); P((S){1}.h); P((int[]){1, 2, 3}); P((int[3]){1, 2, 3}[1]);
    P((int[]){1, 2, 3}[i]); P(((S){1}).d); P("ab" "cd"); P("abc"); P(("abc")); P(("ab" "cd")); P("abc"[1]);
    P(("abc")[1]); P(("abc") + 1); P("ab" "cd"[1]); P(L"ab"); P((L"ab")); P(u"abc"); P(sizeof (sa)[1]); P(sizeof(sa));
    P((sizeof (sa)[1])); P(_Alignof(double)); P((int)); P((int) + 1); P((int) * 2); P((int*)); P((char*) + 1);
    P((int[4])); P((S)); P((S*)); P((Empty)); P((Empty) + 3); P((short)); P((unsigned char) + 1); P((long long));
    P((td)); P((td*)); P((td[3])); P((sa)[(int)sizeof(char)]); P((sa)[i] == 2); P((da)[i] > 4 ? 1 : 2);
    P((i ? sa : sa)[0]); P((sa, da)[0]); P(__extension__ (sa)[1]); P((bf).c); P((e)); P((E1)); P(E1); P((la)[0]);
    P((u)); P((b)); P((pp)[i]); P((pp)[i][0]); P(*(pp)[i]); P(**(pp)); P((sp + 1)->h); P((&st)->d); P((&st)[0]);
    P((st.h)[1]); P((sp)[1].h); P(i[(sa)]); P(sa[i]); P((char){1}); P((arr3)[1][2]); P((arr3)[1]); P((arr3));
    P(*(short*)sp); P(*(short*)sp + 1); P(-(char)i); P(!(char)i + 1); P(*(S*)sp); P(&*(S*)sp); P(*(short(*)[3])sp);
    P(((short*)sp)[1]); P(*(short*)(void*)sp); P(-(S){1}.d); P(&(S){1}); P(*(int[]){1, 2, 3}); P(*&(sa)); P(**&pp[1]);
    P(-sizeof(char)); P(sizeof sizeof(char)); P(sizeof (char) + 1); P(-(-(char)i)); P((lst.h)); P(((lsa)[1]));
    P((lp + 1)[0]); P(*(lp + i)); P((*lsp).h[2]); P(_Generic(1, int: 'a', default: 2)); P(fr(1).h); P(fr(1).h[1]);
    P((fr(1)).h[1]); P((*fp)(2)); P(sa[1] ? 3 : 4); P((sa)[1] ? 3 : 4); P((pp)[0][1] * 3); P(((char)i)); P((~(c)));
    P(__alignof__(double)); P(~(char)i | 1);
    P((i)++); // which is not evaluated
    so_report("i", i);
    P((lsa)[i] + sizeof (lsp)->h); P((sa) / sizeof (sa)[0]);
}

void so_wide(int i)
{
    P((vf)[1]); P((vf)); P(__real__ (cx)); P((cx)); P((ll)[1]);
}

void so_align(int i, char c)
{
    short lsa[6]; S lst; S* lsp = &lst; double* lp = da;
    A((sa)[i]); A((st).h); A((i)[sa]); A((i + 1)[sa]); A((sp)->d); A((fp)(1)); A(*(sa)); A(*(da + 1)); A(-(c));
    A((double)); A((S)); A((lsp)->d); A((S){1}.h); A((la)[0] + 1);
}

void so_shadow(void)
{
    P((td)); P(-(td)1);
    char td[3] = {1};
    S* S = &st;
    P((td)); P((td)[0]); P(-(td)[1]); P((S)->h); P(*(S)); P((td) * 2);
}

static int so_steps;

static int so_step(void)
{
    so_steps += 1;
    return so_steps;
}

// Subscripts, shift counts and the operands of `&&` and `||` that aren't evaluated are read for their types, and have no effect (#6498, #6499).
void so_unread(void)
{
    int a[5] = {10, 11, 12, 13, 14};
    int* p = a;
    int x = 1;
    P(a[so_step()]); P(p[x++]); P(a[({ int i = so_step(); i; })]); P((1 << so_step())); P((x++ << 2L)); P((so_step() && x++)); P((so_step() || so_step()));
    so_report("generic", _Generic(p[({ so_step(); })] << x++, int: 1, default: 2) + _Generic(a[x++], int: 10, default: 20));
    __typeof__(a[so_step()] || so_step()) y = 5;
    so_report("steps", so_steps * 100 + x * 10 + y);
}

// The same in an array of variable size. One call is evaluated, in the operand whose type is such an array (C17 6.5.3.4p2), and so is a bound.
void so_unread_rows(int k)
{
    int rows[k][k + 1];
    int x = 1;
    rows[1][2] = 7;
    P(rows[so_step()]); P(rows[1][x++]); P((rows[1][so_step()] << so_step()));
    __typeof__(rows[1][so_step()]) z = rows[1][2];
    so_report("steps", so_steps * 100 + x * 10 + z);
    so_report("bound", (long)sizeof(int[++k]));
    so_report("k", k);
}

void so_run(void)
{
    for (unsigned long k = 0; k < so_static_count; k += 1)
    {
        so_report("static", (long)so_static[k]);
    }
    so_report("dim", sizeof so_dim);
    so_report("enum", SO_ENUM);
    so_report("float", (long)(so_float[0] * 100 + so_float[1] * 2));
    so_values(1, 2);
    so_wide(1);
    so_align(1, 2);
    so_shadow();
    so_unread();
    so_unread_rows(3);
}
