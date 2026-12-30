// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The value of a statement expression whose last statement holds a compound literal (#6020). The lowering looked for that
// statement's start from the end, and took the literal's `}` for the end of a statement before it: the expression had no
// value. The last statements here hold literals of every kind of type, alone and in larger expressions, after statements
// that end in a `}` of their own (blocks, loops, initializers, struct bodies), and behind `__extension__`. R gives each
// one three places: alone, right of a call whose result is live, and as an argument beside another. A long double and an
// address in a saved register were wrong there too. stmt_expr_value_main.c prints each line.

typedef struct
{
    short h[7];
    double d;
} S;
typedef struct
{
    int a;
    int b;
} P;
typedef struct
{
    long a[5];
    long z;
} B;
typedef float VF __attribute__((vector_size(16)));

void sv_report(const char* text, double alone, double after_call, double beside);
int id(int x);
int id2(int x, int y);
S fs(S s);
double gs(S s);
long gb(B b);
long gp(P p, int z);
double pair(double x, double y);

S st = {{1, 2, 3}, 0.5};
long double lg = 2.5L;

// Each use starts from i == 1.
#define R(...) \
    do \
    { \
        int i = 1; \
        const double alone = (double)(__VA_ARGS__); \
        i = 1; \
        const double after_call = id(3) + (__VA_ARGS__) * 2; \
        i = 1; \
        const double beside = pair(4.5, (double)(__VA_ARGS__)); \
        sv_report(#__VA_ARGS__, alone, after_call, beside); \
    } while (0)

void sv_first(void)
{
    R(({ (int){7}; })); R(({ (S){{1}, 2.5}; }).d); R(({ S x; x = (S){{1}, 2.5}; }).d);
    R(({ S x; x = (S){{1}, 2.5}; }).h[0]); R(({ (S){{1}, 2.5}.d; })); R(({ (S){{1, 9}, 2.5}.h[1]; }));
    R(({ (int[]){7, 8}[1]; })); R(({ (int){7} + 1; })); R(({ 1 + (int){7}; })); R(({ -(int){7}; }));
    R(({ (char)(int){300}; })); R(({ (double){7.5}; })); R(({ (float){7.5f}; }) + 1);
    R(({ (long){1L << 40}; }) / 1000); R(({ *(int*)&(int){7}; })); R(({ sizeof (S){{1}, 2}; }));
    R(({ sizeof(int){1}; })); R(({ typedef int T; (T){7}; })); R(({ typedef S T; (T){{3}, 4}; }).d);
    R(({ typedef S T; T x = {{3}, 4}; x = (T){{5}, 6}; }).d); R(({ struct Q { int a, b; }; (struct Q){5, 6}; }).b);
    R(({ struct Q { int a, b; } q = {5, 6}; q; }).b);
    R(({ struct Q { int a, b; } q = {5, 6}; (struct Q){q.b, q.a}; }).b); R(({ if (i) { i = 9; } (int){i}; }));
    R(({ if (i) { i = 9; } else { i = 8; } (int){i}; })); R(({ if (i) i = 9; else i = 8; (int){i}; }));
    R(({ for (int k = 0; k < 3; k++) { i += k; } (int){i}; })); R(({ while (i < 5) { i++; } i; }));
    R(({ while (i < 5) i++; (int){i}; })); R(({ do { i++; } while (i < 5); (int){i}; }));
    R(({ switch (i) { case 1: i = 7; } (int){i}; })); R(({ switch (i) { case 1: i = 7; break; default: ; } i; }));
    R(({ { i = 4; } (int){i}; })); R(({ { i = 4; } { i = 5; } i; })); R(({ int a[3] = {4, 5, 6}; a[1]; }));
    R(({ int a[3] = {4, 5, 6}; a[(int){2}]; })); R(({ int a[] = {[1] = 5}; (int){a[1]}; }));
    R(({ int a[2] = {4, 5}, b = 6; b; })); R(({ id((int){7}); })); R(({ fs((S){{1}, 2.5}); }).d);
    R(({ (i ? (S){{1}, 2.5} : (S){{2}, 3.5}); }).d); R(({ i ? (S){{1}, 2.5} : (S){{2}, 3.5}; }).d);
    R(({ i, (S){{1}, 2.5}; }).d); R(({ (S){{1}, 2.5}, 3; })); R(({ ({ (int){7}; }); }));
    R(({ ({ (S){{1}, 2.5}; }); }).d); R(({ ({ (S){{1}, 2.5}; }).d; })); R(({ int x = ({ (int){7}; }); x; }));
    R(({ int x = ({ (int){7}; }); (int){x + 1}; })); R(({ i = (int){7}; })); R(({ i += (int){7}; i; }));
    R(({ S x = {{1}, 2.5}; x; }).d); R(({ S x = (S){{1}, 2.5}; x; }).d);
    R(({ union U { int a; float f; }; (union U){.f = 1.5f}; }).f); R(({ (P){3, 4}; }).b);
    R(({ (P){3, 4}; }).a + ({ (P){5, 6}; }).b); R(({ (B){{1, 2, 3}, 4}; }).z); R(({ (B){{1, 2, 3}, 4}; }).a[2]);
    R(({ (P){.b = 4}; }).a); R(({ (void*){0}; }) == 0); R(({ (const char*){"xyz"}; })[1]); R(({ (_Bool){5}; }));
    R(({ (unsigned char){255}; }) + 1);
}

void sv_second(void)
{
    R(id(({ (int){7}; }))); R(id2(({ (int){7}; }), ({ (int){8}; }))); R(gs(({ (S){{1}, 2.5}; })));
    R(gb(({ (B){{1, 2, 3}, 4}; }))); R(gp(({ (P){3, 4}; }), 5)); R(i + ({ (int){7}; }) * 2);
    R(i ? ({ (int){7}; }) : 2); R((i ? ({ (P){3, 4}; }) : ({ (P){5, 6}; })).b); R(({ static int q = 3; (int){q}; }));
    R(({ P p[2] = {{1, 2}, {3, 4}}; p[(int){1}]; }).b); R(({ _Generic(1, int: (int){7}); }));
    R(({ __extension__ (int){7}; })); R(({ __extension__ ({ (int){7}; }); })); R(({ (P){({ (int){3}; }), 4}; }).a);
    R(({ (P){({ if (i) { i = 6; } i; }), 4}; }).a); R(({ int k = 0; { P p = {1, 2}; k = p.b; } (P){k, 7}; }).a);
    R(({ ; (int){7}; })); R(({ (int){7};; 5; })); R(({ enum { A9 = 4 }; (int){A9}; }));
    R(({ int f[2] = {1, 2}; f[0] = (int){9}; f[0]; })); R(({ (long double){2.5L}; })); R(({ (P){3, 4}.b; }));
    R(({ (B){{1, 2, 3}, 4}.a[1]; })); R(({ __typeof__(i) t = (int){7}; t; })); R(({ long double x = 2.5L; x; }));
    R(({ (2.5L); })); R(({ 2.5L; })); R(({ lg; })); R(({ lg + 1; })); R(({ (long double){2.5L}; }) + 1.0L);
    R(({ __extension__ 7; })); R(({ __extension__ i; })); R(({ __extension__ ({ 7; }); }));
    R(({ __extension__ __extension__ i; })); R(({ P p = {3, 4}; p; }).b); R(({ P p = {3, 4}; p.b; }));
    R(({ P p[2] = {{1, 2}, {3, 4}}; p[1]; }).b); R(({ P p[2] = {{1, 2}, {3, 4}}; p[i]; }).b);
    R(({ int p[2] = {1, 2}; p[i]; })); R(({ int p[2] = {1, 2}; p[1]; })); R(({ int x = 7; x; })); R(({ ({ 7; }); }));
    R(({ ({ int x = 7; x; }); })); R(({ ({ i; }); })); R(({ ({ ({ 7; }); }); })); R(({ i ? st : st; }).d);
    R(({ (i ? st : st); }).d); R(({ i ? 7 : 8; })); R(({ int x; x = 7; })); R(({ float x = 7; x; }));
    R(({ short x = 7; x; })); R(({ int (*f)(int) = id; f; })(3)); R(({ __extension__ int x = 3; x; }));
    R(({ __extension__ (S){{1}, 2.5}; }).d); R(({ if (i) __extension__ i; __extension__ (P){3, 4}; }).b);
    R(gs(({ st; }))); R(gs(({ (S){{1}, 2.5}; })) + gs(({ (S){{2}, 3.5}; })));
    R(({ (S){{1}, 2.5}; }).d + ({ (S){{2}, 3.5}; }).d); R(({ (P){3, 4}; }).b * ({ (P){5, 6}; }).a);
    R(({ (P){3, 4}; }).b - ({ (P){5, 6}; }).a * ({ (P){7, 8}; }).b); R(({ fs(st); }).d);
    R(({ (S){{id(3)}, id(4)}; }).d); R(id(({ (P){id(3), id(4)}; }).b) + id(({ (P){id(5), id(6)}; }).a));
}

// Types that the optimizer leaves to -O0's code.
void sv_other_types(void)
{
    R(({ (__int128){7}; })); R(({ __int128 x = 7; x; })); R(({ (_Complex double){7}; }) == 7);
    R(({ (VF){1, 2, 3, 4}; })[1]); R(({ __auto_type t = (P){3, 4}; t; }).b);
}

// The compound literal's object is the block's, so its address may be used only in the block.
void sv_addresses(void)
{
    R(({ (int[]){7, 8}[1]; }));
    R(({ int* p = &(int){7}; *p; }));
    R(({ const char* s = (char[]){"xyz"}; (int){s[1]}; }));
    R(({ P* p = (P[]){{1, 2}, {3, 4}}; p[(int){1}].b; }));
}

// A statement expression as a statement, a condition and an initializer.
void sv_places(int n)
{
    P p = ({ (P){n, 4}; });
    S s = ({ (S){{n, 2}, 2.5}; });
    int a[2] = {({ (int){n + 1}; }), ({ (int){n + 2}; })};
    ({ p.a += 1; (P){0, 0}; });
    if (({ (int){n}; }))
    {
        p.b += 1;
    }
    while (({ (_Bool){p.a < 20}; }))
    {
        p.a += 5;
    }
    st = ({ s.d += 1; (S){{5}, s.d}; });
    sv_report("places", p.a * 100 + p.b, s.d, a[0] * 10 + a[1] + st.d);
}

// The types of such expressions when they are not evaluated: the typer walks the same statements. The size, the alignment
// and the _Generic association are the expression's, and the size again through __typeof__.
#define KIND(...) \
    _Generic((__VA_ARGS__), char: 1, short: 2, int: 3, long: 4, unsigned long: 5, float: 6, double: 7, S: 8, short*: 9, double*: 10, default: 0)
#define T(...) \
    sv_report("type " #__VA_ARGS__, sizeof(__VA_ARGS__) * 100 + _Alignof(__VA_ARGS__), KIND(__VA_ARGS__), \
              sizeof(__typeof__(__VA_ARGS__)))

void sv_types(int i, char c)
{
    S lst = {{1, 2}};
    S* lsp = &lst;
    double da[4] = {1, 2, 3, 4};
    double* lp = da;
    T(({ typedef short T; (T){7}; })); T(({ typedef short T; (T){7}; }) + 1); T(({ typedef double T; (T){7}; }));
    T(({ typedef S T; (T){{1}, 2}; })); T(({ typedef S T; (T){{1}, 2}; }).h); T(({ typedef S T; (T){{1}, 2}.d; }));
    T(({ typedef short T; T x = (T){7}; x; })); T(({ typedef short T; (T[]){7, 8, 9}; }));
    T(({ typedef short T[3]; (T){7, 8, 9}; })); T(({ typedef struct { char a; long b; } T; (T){1, 2}.b; }));
    T(({ typedef struct { char a; long b; } T; T x; x = (T){1, 2}; x.a; })); T(({ typedef short c; (c){7}; }));
    T(({ typedef double lp; { typedef short lp; (void)(lp){1}; } (lp){7}; }));
    T(({ short k = 0; if (c) { k = 1; } (short){k}; }));
    T(({ short k = 0; if (c) { if (i) { k = 1; } else { k = 2; } } else { k = 3; } k; }));
    T(({ short k = 0; if (c) { if (i) { k = 1; } else { k = 2; } } else { k = 3; } (S){{k}, 1}; }).h);
    T(({ short k = 0; for (int q = 0; q < 2; q++) { while (k < q) { k++; } } k; }));
    T(({ short k = 0; for (int q = 0; q < 2; q++) { while (k < q) { k++; } } (double){k}; }));
    T(({ short k = 0; do { switch (i) { case 1: k = 2; break; default: { k = 3; } } } while (0); k; }));
    T(({ short k = 0; do { switch (i) { case 1: k = 2; break; default: { k = 3; } } } while (0); (float){k}; }));
    T(({ short k = 0; { { { k = 1; } } } k; })); T(({ short k = 0; if (c) k = 1; else { k = 2; } (short){k}; }));
    T(({ short k = 0; if (c) { k = 1; } else k = 2; k; })); T(({ __extension__ c; }));
    T(({ __extension__ __extension__ c; })); T(({ __extension__ __extension__ __extension__ (short){7}; }));
    T(({ __extension__ __extension__ (S){{1}, 2}; }).h);
    T(({ __extension__ __extension__ ({ __extension__ (short){7}; }); }));
    T(({ __extension__ __extension__ short k = 1; __extension__ k; }));
    T(({ __extension__ typedef short T; __extension__ __extension__ (T){7}; }));
    T(__extension__ __extension__ ({ (short){7}; })); T(__extension__ __extension__ (short){7});
    T(sizeof ({ typedef short T; (T){7}; })); T(sizeof({ __extension__ __extension__ (S){{1}, 2}; }) + 1);
    T(_Generic(({ typedef short T; (T){7}; }), short: 1.0, default: 1));
    T(_Generic(({ if (c) { i = 1; } __extension__ __extension__ (double){1}; }), double: (short)1, default: 1L));
    T((__typeof__(({ typedef short T; (T){7}; })))1);
    T((__typeof__(({ __extension__ __extension__ (double){7}; })))1); T((__typeof__(({ if (c) { i = 1; } da; })))0);
    T(({ __typeof__(({ typedef short T; (T){7}; })) x = 1; x; })); T(({ sizeof (S){{1}, 2}; }));
    T(({ (char)(short){7}; })); T(({ -(short){7}; })); T(({ (short){7}, (char){1}; }));
    T(({ c ? (short){7} : (char){1}; })); T(({ (S){{1}, 2}; }).h[1] + ({ (char){1}; }));
    T(({ __extension__ __extension__ __extension__ st; }).d); T(({ ; ; (short){7}; }));
    sv_report("not evaluated", i, lp[0] + lsp->h[1], c);
}

// Nested statement expressions, shadowed typedefs, and void statement expressions discarded before a value (#6785).
typedef int SvOuterTypedef;
void sv_scopes(int i)
{
    R(({ int SvOuterTypedef = i + 3; SvOuterTypedef; }));
    R(({ typedef int SvLocalTypedef; SvLocalTypedef q = i + 4; q; }));
    R(({ ({ i += 1; { } }); ({ if (i) i += 2; }); i; }));
    const int pq = ({
        int q = i;
#pragma pack()
        q + 5;
#pragma pack()
    });
    sv_report("void generic", _Generic(({ i; { } }), void: 11, default: 0) + pq,
              _Generic(({ if (i) i; }), void: 22, default: 0),
              _Generic(({ i; int k = 1; }), void: 33, default: 0));
}

// `__extension__` any number of times, and statements without a value at the end.
void sv_extension(int i)
{
    R(({ __extension__ __extension__ __extension__ (int){7}; }));
    R(({ __extension__ __extension__ (S){{1}, 2.5}; }).d);
    R(({ i = 4; __extension__ __extension__ i; }));
    R(({ __extension__ typedef int N; __extension__ __extension__ (N){7}; }));
    ({ i += 1; __asm__(""); });
    ({ i += 1; _Static_assert(1, "no value"); });
    ({ __extension__ __extension__ int k = i; });
    ({ i += 1; if (i) { i += 1; } });
    sv_report("no value", i, sizeof(({ if (i) { i = 9; } })), i);
}

// Empty statements behind the last one: gcc gives the expression that one's value, and clang none. -O0 gave 0 for a number, and
// for a structure what the registers held.
#ifdef __clang__
#define EMPTY
#else
#define EMPTY ; ;
#endif
void sv_empty(int k, S s, VF v, long double l)
{
    int i = 1;
    R(({ k; EMPTY }));
    R(({ k + i; EMPTY }));
    R(({ s; EMPTY }).d);
    R(({ (S){{1}, 2.5}; EMPTY }).d);
    R(({ v + v; EMPTY })[2]);
    R(({ l * 2; EMPTY }));
    R(({ { k += 1; } k; EMPTY }));
    R(({ for (;;) { break; } EMPTY; k; EMPTY }));
    S t;
    t = ({ s; EMPTY });
    __typeof__(({ s; EMPTY })) u = ({ t; EMPTY });
    sv_report("empty", u.d, sizeof(({ s; EMPTY })), _Generic(({ l; EMPTY }), long double: 1, default: 2));
    ({ EMPTY });
    ({ i += 1; if (i) { i += 1; } EMPTY });
    sv_report("empty, no value", i, i, i);
}

void sv_run(void)
{
    sv_first();
    sv_second();
    sv_other_types();
    sv_addresses();
    sv_places(3);
    sv_types(1, 2);
    sv_scopes(2);
    sv_extension(1);
    sv_empty(6, (S){{1}, 4.5}, (VF){1, 2, 3, 4}, 1.25L);
}
