// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3): one function for each construct of the stream sink's first slice that a probe of one construct
// a unit found the same in the tape's stream and the lowering's. Qualified and register locals, constants read through
// their objects, calls of library functions the lowering leaves as calls, inline and attributed functions, linkage and
// visibility, pointers against integers, operations whose operand is a constant the lowering doesn't fold away,
// constants at their classes' edges, assignments as values, initializers that convert, comparisons across classes,
// calls' arguments and results at narrow classes, parentheses, shadowed names, declarations inside a body, divisions by
// constants that are and aren't powers of two.
struct S { int a; int b; };
extern int ext(int a, long b);
extern void sink(void);
extern int g; extern long gl; extern unsigned char gc; extern short gs; extern int* gp; extern int array[4];
int reg(int a) { register int x = a; return x + 1; }
const int k = 3; int konst(void) { return k; }
static const int sk = 3; int sconst(void) { return sk; }
int lconst(void) { const int x = 3; return x; }
int ffs(int); int ffs_(int a) { return ffs(a); }
int isdigit(int); int isd(int a) { return isdigit(a); }
int toupper(int); int up(int a) { return toupper(a); }
void* malloc(unsigned long); void* ma(void) { return malloc(8); }
void free(void*); void fr(void* p) { free(p); }
unsigned long strlen(const char*); unsigned long sl(const char* p) { return strlen(p); }
int putchar(int); int pc(int c) { return putchar(c); }
int puts(const char*); int pu(const char* p) { return puts(p); }
int printf(const char*, ...); int pf(const char* p, int a) { return printf(p, a); }
static inline int si(int a) { return a + 1; } int csi(int a) { return si(a); }
inline int ci(int a) { return a + 1; } int cci(int a) { return ci(a); }
extern inline int ei(int a) { return a + 1; } int cei(int a) { return ei(a); }
static inline __attribute__((always_inline)) int ai(int a) { return a + 1; } int cai(int a) { return ai(a); }
__attribute__((noinline)) int ni(int a) { return a + 1; }
__attribute__((cold)) int co(int a) { return a + 1; }
__attribute__((hot)) int ho(int a) { return a + 1; }
__attribute__((weak)) int wk(int a) { return a + 1; }
__attribute__((used)) static int us(int a) { return a + 1; }
__attribute__((unused)) static int unu(int a) { return a + 1; }
__attribute__((flatten)) int fl(int a) { return ext(a, 1); }
__attribute__((no_instrument_function)) int nif(int a) { return a + 1; }
__attribute__((nothrow)) int nt(int a) { return a + 1; }
__attribute__((pure)) int pure_(int a); int cpure(int a) { return pure_(a); }
__attribute__((const)) int const_(int a); int cconst(int a) { return const_(a); }
__attribute__((malloc)) void* mal(int a); void* cmal(int a) { return mal(a); }
__attribute__((nonnull)) int nn(int* p); int cnn(int* p) { return nn(p); }
__attribute__((warn_unused_result)) int wur(int a); void cwur(int a) { wur(a); }
__attribute__((visibility("hidden"))) int hid(int a) { return a; } int chid(int a) { return hid(a); }
__attribute__((visibility("protected"))) int pro(int a) { return a; } int cpro(int a) { return pro(a); }
__attribute__((visibility("hidden"))) int hv = 1; int rhv(void) { return hv; }
__attribute__((weak)) int wv; int rwv(void) { return wv; }
__attribute__((weak)) extern int wev; int rwev(void) { return wev; }
int iv = 5; int riv(void) { return iv; }
static int sv; int rsv(void) { return sv; } void wsv(int a) { sv = a; }
int al_of(void) { return _Alignof(long); }
int off(void) { return __builtin_offsetof(struct S, b); }
int chr(void) { return 'a'; }
int wch(void) { return L'a'; }
long p2l(int* p) { return (long)p; }
char* l2p(long l) { return (char*)l; }
int p2i(int* p) { return (int)p; }
void* null(void) { return (void*)0; }
void* null2(void) { return 0; }
int pnull(int* p) { return p == 0; }
int pnot(int* p) { return !p; }
int pnull2(int* p) { return p == (void*)0; }
char* pcast(int* p) { return (char*)p; }
int plt(int* p, int* q) { return p < q; }
int id1(int a) { return a + 0; }
int id2(int a) { return a * 1; }
int id3(int a) { return 0 * a; }
int id4(int a) { return a - a; }
int id5(int a) { return a << 0; }
int id6(int a) { return -(-a); }
int id7(int a) { return ~~a; }
int id8(int a) { return !!a; }
int id9(int a) { return a == a; }
int id10(int a) { return a | 0; }
int id11(int a) { return a & -1; }
int id12(int a) { return a ^ 0; }
int id13(int a) { return a / 1 * 1; }
int id14(int a) { return 1 * a + 0; }
int ov3(void) { return 1 << 31; }
unsigned big1(void) { return 0xffffffffu; }
long big2(void) { return -1; }
unsigned long big3(void) { return 1ull << 63; }
int nch(void) { return '\377'; }
int uc300(void) { return (unsigned char)300; }
int c200(void) { return (char)200; }
short rs(int a) { return a; }
unsigned short rus(long a) { return a; }
int asv(int a) { int x; return x = a; }
int asp(int a) { a = a + 1; return a; }
int asc(int a) { char c; return c = a; }
int asg(int a) { return g = a; }
int asgc(int a) { return gc = a; }
long asgg(int a) { return g = gl = a; }
long asgg2(int a) { return gl = g = a; }
long ini1(int a) { long x = a; return x; }
int ini2(int a) { char c = a; return c; }
int ini3(void) { int x = 5; return x; }
unsigned ini4(void) { unsigned x = -1; return x; }
int cmp1(int a, int b) { return (a < b) + (a == b); }
int cmp2(int a, int b) { return !(a < b); }
int cmp3(int a, int b) { return -(a < b); }
int cmp4(unsigned long a, int b) { return a > b; }
int cmp5(long a, unsigned b) { return a >= b; }
int cmp6(char a, unsigned char b) { return a <= b; }
int cmp7(int a) { return 1 < a; }
int cmp8(int a) { return a < 1L; }
int cmp9(unsigned a) { return a < -1; }
int cargs(void) { return ext(1, 2); }
int cargs2(int a, int b) { return ext(a < b, a == b); }
int cargs3(void) { return ext(g, gl); }
int cargs4(void) { return ext(gc, gc); }
long cres(int a) { long x = ext(a, 1); return x; }
char ch(int); void cdis(int a) { ch(a); }
unsigned char uch(int); int cuch(int a) { return uch(a); }
short sh(int); int csh(int a) { return sh(a) + sh(a); }
int rec(int a) { return rec(a - 1); }
static int later(int a); int clater(int a) { return later(a); } static int later(int a) { return a; }
int paren(int a, int b, int c) { return (a + b) * c; }
int paren2(int a) { return (ext)(a, 1); }
int paren4(int a) { return ((a)); }
int shadow(int a) { int x = a; { int x = 2; a = x; } return x + a; }
int shadow2(int a) { int x = 1; { int a = x; x = a + 1; } return x + a; }
int blocks(int a) { { } ; { ; } return a; }
int late_decl(int a) { a = a + 1; int x = a; return x; }
int tdef(int a) { typedef long T; T x = a; return x; }
int sdecl(int a) { struct L { int q; }; return a; }
int edecl(int a) { enum { Q = 4 }; return a + Q; }
int extdecl(void) { extern int g2; return g2; }
int fdecl(int a) { int local_ext(int); return local_ext(a); }
int ext_kw(int a) { return __extension__ (a + 1); }
int quals(const int a, int* restrict p, register int r) { return a + r; }
long long ll(long long a, long b) { return a + b; }
unsigned long ul(unsigned long long a, unsigned long b) { return a + b; }
enum E { A, B }; int en(enum E e) { return e + B; }
int gadd(void) { gs = gs + 1; return gs; }
int* rgp(void) { return gp; }
void wgp(int* p) { gp = p; }
int deep(int a) { return ((((((((a + 1) * 2) - 3) / 4) % 5) << 6) >> 7) & 8) | 9; }
int neg1(unsigned a) { return -a; }
long neg2(unsigned a) { return -a; }
long not2(unsigned char a) { return ~a; }
unsigned long sext(int a) { return a; }
unsigned long zext(unsigned a) { return a; }
long mixs(int a, unsigned b) { return a + b; }
long mixs2(long a, unsigned b) { return a * b; }
unsigned long mixs3(long a, unsigned long b) { return a - b; }
int shc(int a) { return a << 3 >> 1; }
long shl(long a, int b) { return a << b; }
unsigned shu(unsigned char a, long b) { return a >> b; }
int divv(int a, int b) { return a / b; }
unsigned divu(unsigned a, unsigned b) { return a % b; }
long divl(long a, int b) { return a / b; }
int divc(int a) { return a / 3 + a % 7; }
int divn(int a) { return a / -8 + a % -8; }
unsigned divp(unsigned a) { return a / 1 + a % 1; }
long divbig(long a) { return a / 4294967296 + a % 4294967296; }
int divmin(int a) { return a / (-2147483647 - 1); }
char divch(char a) { return a / 2; }
int mulc(int a) { return a * 2 + a * 3 + a * -1; }
