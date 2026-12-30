// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The type of an expression that is not evaluated (#6003). The typer behind sizeof, _Alignof, _Generic, __typeof__ and
// __auto_type took int for what it did not know: `_Generic(...)`, a statement expression and every builtin. It read `++*p`
// as a product, and dropped the operands of a chain of more than 16 operators. Each expression here is reported with its
// size, its alignment and the association its type picks. et_auto gives such types to variables, which then hold a value
// that int cannot. The statement expressions' declarations hide the function's own, and are gone after them.
// Overloaded names (#6927) are clang's. expr_types_main.c prints each line.

void et_report(const char* text, long size, long align, long type);

typedef struct
{
    short h[7];
    double d;
} S;

#define TYPE(X) \
    _Generic((X), char: 1, signed char: 2, unsigned char: 3, short: 4, unsigned short: 5, int: 6, \
    unsigned: 7, long: 8, unsigned long: 9, long long: 10, unsigned long long: 11, float: 12, \
    double: 13, long double: 14, _Bool: 15, char*: 16, const char*: 17, short*: 18, int*: 19, \
    double*: 20, S*: 21, void*: 22, S: 23, double (*)(int): 24, unsigned short*: 25, unsigned*: 26, \
    _Complex double: 27, _Complex float: 28, default: 99)
#define P(...) et_report(#__VA_ARGS__, (long)sizeof(__VA_ARGS__), (long)_Alignof(__VA_ARGS__), TYPE((__VA_ARGS__)))

short sa[5] = {1, 2, 3};
double da[4];
double da2[4];
S st;
double* pp[2] = {da + 1, da};
double fr0(int x) { return x; }
S fr(int x) { st.h[0] = (short)x; return st; }
double (*fp)(int) = fr0;
long vl;
long vl2;
short vs;
const char* pc = "xyz";
double* lp2 = da;
_Bool b2;

void et_operators(int i, char c)
{
    short sa2[6] = {1, 2, 3};
    S lst = {{1, 2}}, larr[4], *lsp = larr + 1;
    double* lp = da + 1;
    double* parr[3] = {da + 1, da + 1, da + 1};
    double** ppp = parr + 1;
    P(++*lp); P(--*lp); P(++i); P(++c); P(++lp); P(++sa2[1]); P(++lsp->d); P(++lst.h[1]); P(++*&c); P((++*lp));
    P(++*lp + 1.0f); P(++*pp[0]); P(++(*lp)); P(++lp[1]); P(++*lsp->h); P((*lp)++); P(*lp++); P(*++lp); P(*--lp);
    P(**++ppp); P(-++c); P(++c + c); P(!++*lp); P((++lp)[0]); P((++lsp)->h); P(fr0(1)); P((*fr0)(1)); P((*fp)(1));
    P(fp(1)); P(fr(1)); P(fr(1).h); P(__func__); P(__func__[0]); P(__func__ + 1); P(*__func__); P(&__func__);
    P(__FUNCTION__); P("abc"); P(L"ab"); P((L"ab")); P(u"abc"); P(U"abc"); P(u8"abc"); P("ab" L"cd"); P(L"ab"[1]);
    P(u"ab"[1]); P(*L"ab"); P(L"ab" + 1); P(L"a" "bcd"); P((int[]){1, 2, 3}); P(((int[]){1, 2, 3}));
    P((int[]){1, 2, 3}[1]); P((short[]){1, 2, 3}); P((double[]){1, 2, 3}); P((S[]){{{1}}}); P((char[]){"abc"});
    P((char[]){1, 2, 3}); P((int[][2]){{1, 2}, {3, 4}}); P((int[][2]){{1, 2}, {3, 4}}[1]); P((int[3]){1});
    P(&(int[]){1, 2, 3}); P((int[]){1, 2, 3} + 1); P(*(int[]){1, 2, 3}); P('a'); P(L'a'); P(u'a'); P(U'a');
    P(u'a' + 1); P(1.0fi); P(1.0i); P(c == 1); P(c && c); P(lp == 0); P(lp - lp2); P(sizeof c); P(_Alignof(int));
    P(_Alignof(int) + 1); P((c, 1.0)); P((c = 1)); P((c += 1)); P((c = 1) + 1); P(c << 1L); P((c << 1L)); P(1u - 2L);
    P(c + 1L + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c);
    P(c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + c + 1.0 + c);
    P(((((((((((((((((((c + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1) + 1L) + 1));
    P(- - - - - -c); P(~~~~~~~c); P((i, da)); P((i, c)); P((i, "abc")); P((c ? da : lp)); P((c ? sa : 0));
    P((c ? st : st)); P(*&*&c); P(&*lp); P(&*"abc"); P(*&da); P(*&da[1]); P(&da); P(&da[1]); P(**pp); P(***&ppp);
    P(*pp[1]); P((*pp)[1]); P((&st)->h); P((&sa)[0]); P((&sa)[0][1]); P((***fr0)(1)); P((&fr0)(1));
    P((c ? fr0 : fr0)(1)); P(--**pp); P(- ++*lp); P(c - ++*lp); P(c - --c); P(c++ + ++c); P(c-- - --c);
    P((*lp)++ * c); P(lp++ [1]); P(*lp++ * 1.0f); P((char)++*lp); P((char)c++ * 1.0f); P((short)-c); P((S){{1}, 2}.h);
    P(&(S){{1}, 2}); P((char)1 + (char)2); P(sizeof(char) * -1); P((char)*lp); P((int(*)[3])da);
    P((*(int(*)[3])da)[1]); P(__real__ 1.0i); P(__imag__ 1.0fi); P(c ?: 1.0); P(c ?: c); P(b2); P(b2 + b2);
    P(U"a"[0]); P(U"a" "b"); P("a" U"b"); P(L"a"[0]); P(u"a" + 1);
}

void et_generic(int i, char c)
{
    short sa2[6] = {1, 2, 3};
    S lst = {{1, 2}}, larr[4], *lsp = larr + 1;
    double* lp = da + 1;
    double* parr[3] = {da + 1, da + 1, da + 1};
    double** ppp = parr + 1;
    P(_Generic(1, int: da)[1]); P(_Generic(1, int: da)); P(_Generic(1, int: sa, default: da)[1]);
    P(_Generic(1.0, int: sa, default: da)[1]); P(_Generic(da, double*: lsp)->h); P(_Generic(da, double*: lst).d);
    P(_Generic(c, char: c)); P(_Generic(c, char: (short)c)); P(_Generic(c, char: fr0)(1));
    P(_Generic(c, char: fr0, int: fp)(1) + 1); P(*_Generic(c, char: lp)); P(&_Generic(c, char: lst));
    P(_Generic(c, char: _Generic(i, int: da))[2]); P(_Generic(_Generic(c, char: 1L), long: da)[2]);
    P(_Generic(1, int: "abc")); P(_Generic(1, int: "abc")[1]); P((_Generic(1, int: da))[1]);
    P((_Generic(1, int: da)) + 1); P(_Generic(1, int: 1.0f) * 2); P(_Generic(1, default: c, char: da));
    P(_Generic(1, default: c) + c); P(i[_Generic(1, int: da)]); P(c ? _Generic(1, int: 2.0) : 1);
    P(_Generic(c, default: _Generic(1.0f, float: _Generic(c, char: "abc"))));
    P(_Generic((c), int: 1, char: c ? 1.0 : 2)); P(_Generic(c + c, int: 1.0, char: c));
    P(_Generic(*lp, double: 1.0f, default: c)); P(_Generic(++*lp, double: 1.0f, default: c));
    P(_Generic(&*lp, double*: 1.0f, default: c)); P(_Generic(fr0, double (*)(int): 1.0f, default: c));
    P(_Generic(*fp, double (*)(int): 1.0f, default: c)); P(_Generic("a", char*: 1.0f, default: c));
    P(_Generic(__atomic_load_n(&vl, 0), long: 1.0f, default: c));
    P(_Generic(__builtin_bswap64(1), unsigned long: 1.0f, default: c));
    P(_Generic(__builtin_inf(), double: 1.0f, default: c));
    P(_Generic(__builtin_expect(c, 1), long: 1.0f, default: c)); P(_Generic(c, char: 1, int: 2) ? 1.0 : 1);
    P(_Generic(st, S: st).h[1]); P(-_Generic(c, char: c)); P(!_Generic(c, char: 1.0)); P(++*_Generic(c, char: lp));
}

void et_statements(int i, char c)
{
    short sa2[6] = {1, 2, 3};
    S lst = {{1, 2}}, larr[4], *lsp = larr + 1;
    double* lp = da + 1;
    double* parr[3] = {da + 1, da + 1, da + 1};
    double** ppp = parr + 1;
    P(_Generic(1, int: ({ da; }))[0]); P(({ da; })[0]); P(({ da; })); P(({ sa2[1]; })); P(({ short x = 3; x; }));
    P(({ short x = 3; x; }) + 1); P(({ short x[4] = {1}; x; })); P(({ short x[4] = {1}; x; })[1]);
    P(({ S x = st; x; })); P(({ S x = st; x; }).d); P(({ S x = st; x; }).h); P(({ S* x = &st; x; })->h);
    P(({ double i = 3; i; })); P(({ double i = 3; i; }) + i); P(i + ({ double i = 3; i; }));
    P(({ double i = 3; float c = 2; c; }) * c); P(({ double i = 3; ({ float i = 1; i; }); }));
    P(({ double i = 3; ({ float x = i; i; }); })); P(({ i = 2; })); P(({ c; })); P(({ c; }) + 1); P(({ 1; 2.0; }));
    P(({ fr(1); })); P(({ fr(1); }).d); P(({ i++; lp; })[1]); P(*({ lp; })); P(-({ c; })); P((char)({ i; }));
    P(({ if (i) i = 2; da[1]; })); P(({ for (int k = 0; k < 2; k++) i++; 1.5f; }));
    P(({ typedef double T; T x = 1; x; })); P(({ struct Q { char q[3]; } x = {{1}}; x; }));
    P(({ struct Q { char q[3]; } x = {{1}}; x.q[0]; })); P(({ enum { K = 3 }; K; }));
    P(({ __auto_type x = da[1]; x; })); P(({ __auto_type x = &st; x; })->h); P(({ int x = 1; int* y = &x; *y; }));
    P(({ int x[2][3]; x[1]; })); P(({ const char* x = "a"; x; })); P(({ "abc"; })); P(i ? ({ 1.0; }) : 2);
    P((({ c; }), da)[0]); P(i[({ da; })]); P(({ short (*q)[5] = &sa; *q; })[1]); P(({ short (*q)[5] = &sa; q; }));
    P(({ typedef short T[3]; T x = {1}; x; })[1]); P(({ typedef struct { char z[7]; } T; T x; x; }));
    P(({ struct { int a; double b; } x, *y = &x; y->b; })); P(({ union { char a; double b; } x; x; }));
    P(({ short k; { double k; k = 1; } k; })); P(({ short k = 1; { double k; k = 1; } k = 2; }));
    P(({ short k = 1; while (k > 3) { k++; } k; })); P(({ short k = 1; do { k++; } while (k < 3); k; }));
    P(({ short k = 1; switch (k) { case 1: k = 2; } k; }));
    P(({ short k = 1; if (k) { k = 3; } else { k = 4; } k; })); P(({ static double k; k; }));
    P(({ extern long vl; vl; })); P(({ const short k = 3; k; }));
    P(({ short a = 1, *b = &a, c2[3] = {1, 2, 3}; c2; })[0]); P(({ short a = 1, *b = &a, c2[3] = {1, 2, 3}; b; }));
    P(({ char k[] = "abcde"; __typeof__(k)* z = 0; z; })); P(({ char k[] = "abcde"; k; }));
    P(({ int k[] = {1, 2, 3}; &k; })); P(({ int k[] = {[4] = 1}; k[1]; }));
    P(({ __auto_type a = 1.5f; __auto_type b = &a; *b; })); P(({ int fn(int); 1.5; }));
    P(({ __extension__ short k = 1; k; })); P(({ __extension__ ({ short k = 1; k; }); }));
    P(__extension__ ({ short k = 1; k; })); P(({ short c = 1; ({ double c = 2; c; }); c; }));
    P(({ short k = 1; ; k; })); P(({ long k = 1; k++; })); P(({ S x = {{1}, 2}; x.h[1] = 3; x; }).h[1]);
    P(({ __typeof__(da[0]) x = 1; x; })); P(({ enum E9 { K9 = 3 } x = K9; x; }));
    P(({ enum E9 { K9 = 3 }; sizeof K9; })); P(({ (int[]){1, 2, 3}; })); P(({ ({ ({ 1.5f; }); }); }));
    P(_Generic(({ short k = 1; k; }), short: 1.5, default: c));
    P(_Generic(({ __auto_type k = c; k; }), char: 1.5, default: c));
}

void et_builtins(int i, char c)
{
    short sa2[6] = {1, 2, 3};
    S lst = {{1, 2}}, larr[4], *lsp = larr + 1;
    double* lp = da + 1;
    double* parr[3] = {da + 1, da + 1, da + 1};
    double** ppp = parr + 1;
    P(__builtin_offsetof(S, d)); P(__builtin_offsetof(S, d) + 1); P(-__builtin_offsetof(S, d));
    P((char)__builtin_offsetof(S, d)); P(__builtin_offsetof(S, h[2]) * 2); P(c ? __builtin_offsetof(S, d) : 1);
    P(__builtin_expect(c, 1)); P(__builtin_expect(1, 1) + 1); P(__builtin_clz(1u)); P(__builtin_clzll(1ull));
    P(__builtin_ctz(1u)); P(__builtin_ctzll(1ull)); P(__builtin_bswap16(1)); P(__builtin_bswap16(1) + 1);
    P(__builtin_bswap32(1)); P(__builtin_bswap64(1)); P(__builtin_inf()); P(__builtin_inff()); P(__builtin_nanf(""));
    P(__builtin_huge_val()); P(__builtin_floor(1.5)); P(__builtin_ceil(1.5)); P(__builtin_floor(1.5) + 1);
    P(__builtin_signbit(1.5)); P(__builtin_signbitf(1.5f)); P(__builtin_signbitl(1.5L)); P(__atomic_load_n(&c, 0));
    P(__atomic_load_n(&vl, 5)); P(__atomic_exchange_n(&c, 1, 0)); P(__atomic_exchange_n(&vl, 1, 0));
    P(__atomic_add_fetch(&vl, 1, 0)); P(__atomic_sub_fetch(&vs, 1, 0)); P(__atomic_fetch_add(&vl, 1, 0));
    P(__atomic_fetch_sub(&vs, 1, 0)); P(__atomic_fetch_or(&vl, 1, 0)); P(__atomic_fetch_and(&c, 1, 0));
    P(__atomic_fetch_xor(&vs, 1, 0)); P(__atomic_compare_exchange_n(&vl, &vl2, 1, 0, 0, 0));
    P(-__atomic_load_n(&c, 0)); P(c ? __atomic_load_n(&vl, 0) : 1); P(__builtin_offsetof(S, h) ? 1 : 1.0);
}

// 36 declarations before the ones that matter: each name's qualifiers go with its scope, however many there are.
#define MANY \
    const char* v1 = 0; const char* v2 = 0; const char* v3 = 0; const char* v4 = 0; const char* v5 = 0; const \
    char* v6 = 0; const char* v7 = 0; const char* v8 = 0; const char* v9 = 0; const char* v10 = 0; const char* v11 \
    = 0; const char* v12 = 0; const char* v13 = 0; const char* v14 = 0; const char* v15 = 0; const char* v16 = 0; \
    const char* v17 = 0; const char* v18 = 0; const char* v19 = 0; const char* v20 = 0; const char* v21 = 0; const \
    char* v22 = 0; const char* v23 = 0; const char* v24 = 0; const char* v25 = 0; const char* v26 = 0; const char* \
    v27 = 0; const char* v28 = 0; const char* v29 = 0; const char* v30 = 0; const char* v31 = 0; const char* v32 = \
    0; const char* v33 = 0; const char* v34 = 0; const char* v35 = 0; const char* v36 = 0;

// Declarations in nested statement expressions hide the names outside them, qualifiers included, until their `})`.
void et_scopes(int i, char c)
{
    char* p = 0;
    const char* q = 0;
    char* v1 = 0;
    char* v36 = 0;
    P(({ const char* p = 0; p; })); P(p); P(({ char* q = 0; q; })); P(q);
    P(({ const char* p = 0; ({ char* p = 0; p; }); p; })); P(({ const char* p = 0; ({ char* p = 0; p; }); }));
    P(({ const char* p = 0; ({ short p = 0; ({ double p = 0; p; }) + p; }) + (p == 0); })); P(p);
    P(({ short p = 1; p; }) + (p == 0)); P(_Generic(({ const char* p = 0; p; }), const char*: p, default: 1)); P(p);
    P(({ const char* const p = 0; &p; })[0]); P(*({ const char* p[2] = {0}; p; })); P(__atomic_load_n(&pc, 0)); P(p);
    et_report("many", 0, 0, TYPE(({ MANY v36; })) + 100 * TYPE(({ MANY const char* p = 0; p; })) + 10000 * TYPE(v1));
    et_report("after", 0, 0, TYPE(v36) + 100 * TYPE(({ MANY ({ char* v36 = 0; v36; }); })) + 10000 * TYPE(p));
}

// The middle operand of `?:` is an expression, with its own `,`, `=` and `?:` (#6230).
void et_conditional(int i, char c)
{
    float f = 1;
    S lst = st;
    P((i ? st = lst : lst)); P((i ? 1, st : lst)); P((i ? 1, 2, da[0] : 1)); P((i ? da[0] = 1 : 1)); P((i ? vs = 1 : vs));
    P((vs = i ? da[0] : 1)); P((i ? f += 1, vs : c)); P((i ? i ? 1, f : 2 : c)); P((i ? i ? 1 : 2, da[0] : c));
    P((c = i ? 1, da[0] : f)); P((c, i ? 1, c : c)); P((i ? 1, c : 2, st)); P((i ? da[0] = 1, i ? f, c : vs : 3L));
    P((i ? c = 1 : c ? da[0] = 2, f : f)); P((i ? : (da[0], vs))); P((i ? st = lst : lst).h); P(((i ? 1, st : lst)).d);
    P((i ? fp = fr0 : fr0)(1)); P(((i ? 1, da : da2))[1]); P(*(i ? pc = "a" : pc)); P((i ? st = lst : lst).h[i ? i = 1, 2 : 3]);
}

// Operands inside one another. Each is read once, so that 40 levels take no time (#6967), and no kind has a limit of its own below them.
#define N4(M, x) M(M(M(M(x))))
#define N12(M, x) N4(M, N4(M, N4(M, x)))
#define N16(M, x) N4(M, N12(M, x))
#define N40(M, x) N4(M, N4(M, N16(M, N16(M, x))))
#define EXTENT(x) sizeof(char[(x) % 7 + 1])
#define CONSTEXPR(x) (sizeof(int) == sizeof(*(8 ? ((void*)((long)(x) * 0l)) : (int*)8)))
#define TYPEOF(x) (__typeof__(x))1
#define GENERIC(x) _Generic((x), unsigned long: 1ul, default: 2l)
#define CHOOSE(x) __builtin_choose_expr(1, x, 2.0)
#define CONDITION(x) (1 ? x : 2)
#define BLOCK(x) ({ x; })
#define CALL(x) fr0(x)
#define SUBSCRIPT(x) sa[x]
#define LITERAL(x) (int[2]){ [1] = x }[0]
#define SAME(x) __builtin_types_compatible_p(char[(x) + 1], char[2])
enum
{
    ET_CHOSEN = N12(CHOOSE, 3),
    ET_SAME = N16(SAME, 1),
};

void et_nesting(int i, char c)
{
    char* cp = &c;
    P(EXTENT(EXTENT(i))); P(TYPEOF(EXTENT(c))); P((void*)((int[]){1, i})); P(*(1 ? (void*)LITERAL(0) : cp)); P(*(1 ? (void*)0 : cp));
    P(- - - - - - - - - - - - c); P(! ! ! ! ! ! ! ! ! ! ! ! cp); P(*&*&*&*&*&*&*&*&*&*&c); P(sizeof sizeof sizeof sizeof c);
    P((char)(short)(int)(long)(char)(short)(int)(long)(char)(short)(double)c); P(1[sa][cp]);
    et_report("extent", (long)N40(EXTENT, 3), (long)sizeof(N40(EXTENT, i)), TYPE(N40(EXTENT, i)));
    et_report("constexpr", (long)N40(CONSTEXPR, 3), (long)sizeof(N40(CONSTEXPR, i)), TYPE(N40(CONSTEXPR, 3)));
    et_report("typeof", (long)N16(TYPEOF, 3l), (long)sizeof(N16(TYPEOF, 3l)), TYPE(N16(TYPEOF, 3l)));
    et_report("generic", (long)N16(GENERIC, 3), (long)sizeof(N16(GENERIC, 3)), TYPE(N16(GENERIC, 3)));
    et_report("choose", ET_CHOSEN, (long)sizeof(N12(CHOOSE, c)), TYPE(N12(CHOOSE, c))); // clang's time doubles with each
    et_report("condition", (long)N16(CONDITION, 3), (long)sizeof(N40(CONDITION, da[0])), TYPE(N40(CONDITION, da[0])));
    et_report("block", 0, (long)sizeof(N16(BLOCK, da[0])), TYPE(N16(BLOCK, da[0])));
    et_report("call", 0, (long)sizeof(N40(CALL, 1)), TYPE(N40(CALL, 1)));
    et_report("subscript", 0, (long)sizeof(N40(SUBSCRIPT, 1)), TYPE(N40(SUBSCRIPT, 1)));
    et_report("literal", 0, (long)sizeof(N16(LITERAL, i)), TYPE(N16(LITERAL, i)));
    et_report("same", ET_SAME, (long)sizeof(N16(SAME, 1)), TYPE(N16(SAME, 1)));
}

// Which of an overloaded name's functions is meant: by the arguments, also of `(xo)(...)` and `(&xo)(...)`, or by what the name goes to.
double xo(double) __attribute__((overloadable));
unsigned short xo(int) __attribute__((overloadable));
S* xo(const char*) __attribute__((overloadable));
S xo(S*) __attribute__((overloadable));
long xt(double (*)(double), int);
void et_overloads(int i)
{
    double (*to)(double);
    P(xo(i)); P(xo(1.0)); P(xo(pc)); P((xo)(pc)); P((&xo)(1.0)); P((&(xo))(i)); P(xo(pc)->h); P((xo)(pc)->d); P(xo(&st).d); P(xo(&st).h[xo(1)]);
    P(xo(xo(xo(1.0)))); P(xo(xo(xo(i)))); P(xo(xo(pc))); P((to = xo)); P((to = &xo)(1)); P(((double (*)(double))xo)(1)); P(xt(xo, 1));
    P((i ? xo(1.0) : xo(i))); P((xo(1.0), xo(i))); P(*xo(pc)); P(({ xo(pc); })); P(_Generic(xo(i), unsigned short: xo(pc), default: xo(i)));
}

// What a function designator's size and alignment are differs between clang and gcc; its type does not.
void et_functions(int i)
{
    et_report("function", 0, 0, TYPE(fr0) + 100 * TYPE(*fr0) + 10000 * TYPE(*fp) + 1000000 * TYPE((i, fr0)));
    et_report("size", (long)(sizeof(*fr0) + sizeof(*fp) + sizeof fr0), 0, 0);
}

void et_auto(int i, char c)
{
    vl = 5000000000;
    __auto_type loaded = __atomic_load_n(&vl, 5);
    __auto_type infinite = __builtin_inf();
    __auto_type swapped = __builtin_bswap64(1);
    __auto_type picked = _Generic(c, char: 2.5, default: 1);
    __auto_type stepped = ++*&da[2];
    __auto_type inner = ({ typedef double T; struct Q { T t; } q = {1.5}; q; }).t;
    __auto_type call = ({ double (*f)(int) = fr0; f(i); });
    et_report("auto", (long)(loaded / 1000), infinite > 1e300, (long)(swapped >> 50));
    et_report("auto", (long)(picked * 10), (long)(stepped * 10), (long)(inner * 10 + call));
}

void et_run(void)
{
    et_operators(1, 2);
    et_generic(1, 2);
    et_statements(1, 2);
    et_builtins(1, 2);
    et_scopes(1, 2);
    et_conditional(1, 2);
    et_nesting(1, 2);
    et_overloads(1);
    et_functions(1);
    et_auto(1, 2);
}
