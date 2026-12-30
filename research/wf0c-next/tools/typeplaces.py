#!/usr/bin/env python3
# typeplaces.py NEW BASE [JOBS] [RANDOM] [OUT]: valid programs with a type in every place where an operand can stand. NEW and BASE are directories with a buster-cc and a
# buster-opt. A program that clang -std=gnu17 and BASE compile has to be compiled by NEW, at -O0 with buster-cc and at -O2 with buster-opt, and its -O0 object
# has to be BASE's. Types are crossed with places and those with contexts; RANDOM more programs put places into each other's operands. A name that hides a typedef
# has a list of its own. EVERY=n takes each n-th program, SEED and CONTEXTS (2) choose others. Prints the counts of each answer, and the programs that fail by place.
import sys,os,random,subprocess,itertools,collections,tempfile,multiprocessing as mp
PRE='''typedef int T; typedef T* TP; typedef T TA[3]; typedef T TF(T); typedef const T CT; typedef struct S { int m; T t; struct S* n; T v[2]; } S; union U { int m; char c; }; enum E { E0, E1 = 2 };
typedef int V __attribute__((vector_size(16))); typedef T (*TG)(T, S*); int h(int, int); int g(T); T* w(T*); extern S gs; extern T gi;
'''
FN='int f(int a, int b, int n, T* q, S* p, TF* fp, ...)\n{ __builtin_va_list ap; __builtin_va_start(ap, fp); %s }\n'
TYPES='''int|T|TP|TA|CT|V|S|TG|TF|char|short|unsigned|unsigned long|long long|_Bool|float|double|long double|__int128|unsigned __int128|_Complex double|float _Complex|void|signed char|T unsigned
T *|T **|T * const|T * restrict|T * const *|const T|T const|const T *|T const * const|volatile T|const volatile T *|T[3]|T[2][3]|T *[2]|T (*)[3]|T (*[2])[3]|TA *|TA[2]|TP *|TP const|CT *|const TA|const TP
T (T)|T (void)|T ()|T *(T)|T (*)(T)|T (*)(T, S *)|T (*)(T x, ...)|T (*[2])(T)|T (**)(T)|T (*(*)(T))(int)|T (*)(T (*)(T))|T (*)(T[2])|T (*)(T[static 2])|T *(*)(T *)|void (*)(void)|TF *|TF **|TF *[2]|T (*)(const T *, unsigned long)|T (T, T)|T (TA)|S (*)(S)
struct S|struct S *|const struct S|S *|S const *|S[2]|S (*)[2]|union U|union U *|enum E|enum E *|const enum E|struct { int m; }|struct { T m; T t; } *|union { T m; float r; }|enum { L1, L2 }|struct Q { T m; }|struct Q2 { struct S m; T* t; }|struct S (*)(struct S *)
_Atomic T|_Atomic(T)|_Atomic(T) *|_Atomic(int *)|T * _Atomic|_Atomic T *|const _Atomic(T)|_Atomic(S)
__typeof__(a)|__typeof__(T)|__typeof__(__typeof__(T))|__typeof__(__typeof__(a) *)|__typeof__(T *)|__typeof__(p->m)|__typeof__(*p)|__typeof__(p) *|__typeof__(T[2])|__typeof__(&a)|__typeof__(q[0]) *|__typeof__((T)a)|__typeof__(int)[2]|const __typeof__(a)|__typeof__(T (*)(T))|__typeof__(sizeof(T))|__typeof__(g) *|__typeof__(({ T x = 1; x; }))|__typeof__(p->n->t) const *
T[n]|T (*)[n]|T[n][2]|int[p->m]|T *[n + 1]|T[sizeof(T)]|char[sizeof(T *)]|T[sizeof(S) / sizeof(T)]|T (*)[sizeof(T) * 2]|T[_Alignof(T)]|T[E1]|T[(T)2]|T[1 ? 2 : 3]|T[sizeof(T[2]) / sizeof(T)]|int (*(*)(int))[p->m]|T[n + (T)1]
T __attribute__((aligned(8)))|__attribute__((aligned(8))) T|struct __attribute__((packed)) P { char c; T m; }|T * __attribute__((aligned(16)))|int __attribute__((aligned(sizeof(T))))|__attribute__((aligned(_Alignof(T)))) int|int __attribute__((vector_size(4 * sizeof(T))))|_Alignas(8) T|__extension__ T|T __attribute__((mode(DI)))'''.replace('\n','|').split('|')
# places: an expression with a type @ in it and operands $ (any expression) and # (an integer constant expression)
PLACES='''sizeof(@)|(int)sizeof(@)|sizeof (@) * a|a + sizeof(@)|-(int)sizeof(@)|sizeof(@) - $|sizeof(@[2])|sizeof(__typeof__(@))|sizeof(__typeof__(@) *)|sizeof(sizeof(@))|sizeof sizeof(@)|_Alignof(@)|(int)_Alignof(@) + $|__alignof__(@)|__alignof(@) * b
(@)a|(@)0|(@)$|(@)(a)|(@)-a|(@)~a|(@)!a|(@)*q|(@)&a|(@)+a|(@)q|(@)p|(@)1.5|(@)'c'|(@)"s"|(@)(@)a|(int)(@)a|(@)a + (@)b|a + (@)b|a * (@)b|a & (@)b|a - (@)$|(@)a * b|!(@)a|-(@)a|~(@)a|(@)sizeof(@)|(@)g(a)|(@)p->m|(@)q[1]|(@)a++|(@)++a|(void)(@)a|*(__typeof__(@) *)q|*(@)q|((@)a)|((@)(a))|(@)({ a; })|(@)(a, b)|(@)(a ? a : b)|(@)gi|((@)p)->m|((@)q)[0]|(@)fp|(@)g|(@)__builtin_expect(a, 1)
a ? (@)a : (@)b|a ? b : (@)a|a ? (@)a : b|(@)a ? a : b|(a, (@)b)|((@)a, b)|(@)a == b|a < (@)b|(@)a && b|a || (@)b|a << (@)b|(@)a / (@)3|a = (@)b|a += (@)b|q[(@)a]|q + (@)a|*(q + (@)a)|h((@)a, (@)b)|h(a, sizeof(@))|h(sizeof(@), a)|g((@)$)|fp((@)a)|(*fp)(sizeof(@))|p->v[(@)0]
(@){ 0 }|((@){ 0 })|&(@){ 0 } != 0|(@){ 1 }.m|(@){ .m = 1 }.m|((@){ .m = a }).m|(@){ 1, 2 }[1]|sizeof((@){ 0 })|(int)sizeof (@){ 0 }|*(@){ &a }|(@){ a }|(@){ (@)0 }|(&(@){ .m = 3 })->m|(@){ 0 }, a|g((@){ 1 })|h((@){ a }, (@){ b })|(@){ }|sizeof((@){ 1, 2 }[0])
__builtin_va_arg(ap, @)|a + __builtin_va_arg(ap, @)|(int)__builtin_va_arg(ap, @)|(void)__builtin_va_arg(ap, @)|__builtin_va_arg(ap, @).m|sizeof(__builtin_va_arg(ap, @))|*__builtin_va_arg(ap, @)
__builtin_offsetof(@, m)|(int)__builtin_offsetof(@, m) + a|__builtin_offsetof(@, m) + sizeof(@)|sizeof(__builtin_offsetof(@, m))
__builtin_types_compatible_p(@, int)|__builtin_types_compatible_p(int, @)|__builtin_types_compatible_p(@, @)|__builtin_types_compatible_p(@, T *) + a|!__builtin_types_compatible_p(__typeof__(@), T)|__builtin_types_compatible_p(__typeof__(a), @)|a ? __builtin_types_compatible_p(@, S) : b
__builtin_choose_expr(1, sizeof(@), 2)|__builtin_choose_expr(0, a, (@)b)|__builtin_choose_expr(sizeof(@) > 2, a, b)|__builtin_choose_expr(1, (@)a, "s")|__builtin_choose_expr(__builtin_types_compatible_p(@, T), a, b)|__builtin_choose_expr(1, ((@){ 0 }), a)|__builtin_constant_p((@)3)|__builtin_constant_p(sizeof(@))|__builtin_expect((@)a, 0)|__builtin_expect(sizeof(@) == 4, 1)
_Generic(a, @: 1, default: 2)|_Generic(a, default: 1, @: 2)|_Generic((@)a, T: 1, default: 2)|_Generic((@)0, @: 1, default: 2)|_Generic(@, int: 1, default: 2)|_Generic(@, default: 2)|_Generic(@, @: 3, default: 2)|_Generic(a, char *: 1, @: a, default: b)|_Generic(a, @: (@)a, default: (T)b)|_Generic(a, @: sizeof(@), default: sizeof(@))|_Generic((__typeof__(@) *)0, __typeof__(@) *: 1, default: 2)|_Generic(&(@){ 0 }, @ *: 1, default: 2)|_Generic(p, S *: p->m, @: 1)|a + _Generic((@)a, @: a, default: b)|_Generic(q, @: *q, T *: q[1])|_Generic($, @: a, default: b)|_Generic(a, T: (int)sizeof(@), default: 0)|_Generic(sizeof(@), unsigned long: 1, default: 2)|_Generic(g, @: 1, default: 2)|_Generic(fp, @: fp, default: g)(a)|_Generic((a, (@)b), default: 1)|_Generic(gs, @: gs, default: gs).m
({ __typeof__(@) *x = 0; x == 0; })|({ __typeof__(@) x; sizeof x; })|({ typedef __typeof__(@) X; sizeof(X); })|({ typedef __typeof__(@) X; X *x = 0; x == 0; })|({ @ x = 0; x; })|({ @ x; (int)sizeof x; })|({ @ x = 0, y = 1; x + y; })|({ @ *x = 0; !x; })|({ (@)a; })|({ sizeof(@); })|({ T x = sizeof(@); x + (T)$; })|({ static @ x; sizeof x; })|({ extern __typeof__(@) gx; sizeof gx; })|({ struct { T c; __typeof__(@) m; } x; sizeof x; })|({ __typeof__(@) k(int); k(1); a; })|({ __typeof__((@)a) x = 0; (int)x; })|({ T T = 1; T + a; })
({ int x __attribute__((aligned(sizeof(@)))) = 1; x; })|({ int x __attribute__((aligned(_Alignof(@)))) = a; x; })|({ _Alignas(@) char c = 1; c; })|({ _Alignas(_Alignof(@)) char c = 1; c; })|({ _Alignas(sizeof(@) * 0 + 16) int c = 1; c; })|({ __attribute__((unused)) __typeof__(@) *x; a; })|({ __typeof__(@) x __attribute__((unused)); a; })|({ struct { char c; T m __attribute__((aligned(sizeof(@)))); } x; sizeof x; })
({ _Static_assert(sizeof(@) > 0, "x"); 1; })|({ _Static_assert(_Alignof(@) >= 1, "x"); a; })|({ _Static_assert(__builtin_types_compatible_p(@, @), "x"); a; })|({ _Static_assert((@)1 == 1, "x"); a; })
({ char x[sizeof(@)]; sizeof x; })|({ char x[sizeof(@) * 2 + 1]; x[0] = 1; x[0]; })|({ T x[(@)2]; sizeof x; })|({ T x[] = { [sizeof(@) - 1] = 1 }; sizeof x; })|({ T x[] = { [(@)1] = 5 }; x[1]; })|({ struct { int x : sizeof(@); } y = { 0 }; y.x; })|({ enum { X = sizeof(@) }; X; })|({ enum { X = (@)3 }; X + a; })|({ int r = 0; switch (a) { case sizeof(@): r = 1; break; case (T)-1: r = 2; } r; })|({ int r = 0; switch ((@)a) { case (@)1: r = 1; break; default: r = 2; } r; })|({ char (*x)[sizeof(@)] = 0; x == 0; })|({ int x[sizeof(@) > 4 ? 1 : 2] = { sizeof(@) }; x[0]; })
({ for (@ x = 0; x < 3; x++) a++; a; })|({ while ((@)a > 1) a--; a; })|({ if (sizeof(@) > 4) a = 1; else a = (@)b; a; })|({ do a--; while ((@)a > 0); a; })|({ return (@)a; 1; })|({ T k(@); a; })|({ T k(T, @), y = 1; y; })|({ T (*k)(@) = 0; k == 0; })|({ T (*k)(@, T *) = 0; k == 0; })|({ __typeof__(@) *k(void); a; })
__atomic_load_n((@ *)q, 0)|__atomic_load_n((@)q, __ATOMIC_SEQ_CST)|__atomic_fetch_add((@ *)q, (T)1, 5)|(__atomic_store_n((@ *)q, (@)1, 0), a)|__atomic_exchange_n((@ *)q, (@)a, 5)|__sync_fetch_and_add((@ *)q, (@)1)|__c11_atomic_load((_Atomic(@) *)q, 5)|__atomic_is_lock_free(sizeof(@), 0)|__atomic_always_lock_free(sizeof(@), 0)|sizeof(__atomic_load_n((@ *)q, 0))
__builtin_add_overflow((@)a, (@)b, (@ *)q)|__builtin_mul_overflow(a, (@)b, q)|__builtin_memcpy(q, &(@){ 0 }, sizeof(@)) == q|(__builtin_memset(q, 0, sizeof(@)), a)|__builtin_object_size((@ *)q, 0)|__builtin_object_size(&(@){ 0 }, 1)|__builtin_alloca(sizeof(@)) != 0|__builtin_classify_type((@)a)|(__builtin_prefetch((@ *)q), a)|__builtin_assume_aligned((@ *)q, _Alignof(@)) == q|__builtin_abs((@)a)|__builtin_bswap32((@)a)|__builtin_popcount(sizeof(@))|__builtin_clz((@)1)|(int)__builtin_shufflevector((V){ (@)1 }, (V){ 0 }, 0, 1, 2, 3)[0]|(int)__builtin_convertvector((V){ 0 }, V)[1]|__builtin_strlen((@)"abc")
__real__ (@)a|(int)__imag__ (@)a|(@)a ?: b|a ?: (@)b|((@)a, sizeof(@))|p->v[sizeof(@) - sizeof(@)]|__builtin_offsetof(S, v[sizeof(@) - sizeof(@)])|(@)__builtin_offsetof(S, t)|(@)__builtin_va_arg(ap, int)|(@)_Generic(a, @: a, default: b)|_Generic((@)_Generic(a, T: a, default: b), @: 1, default: 2)|sizeof(_Generic(a, @: (@)a, default: b))|_Generic(sizeof(_Generic(@, default: a)), default: 3)|_Generic(_Generic(@, default: a), T: 1, default: 2)|sizeof(_Generic(@, default: (@)a))|_Generic(@, default: _Generic(@, default: 4))|_Generic(@, S: 1, T *: 2, default: 3) + a|a * _Generic(@, default: b)|_Generic(@, default: g)(a)|_Generic(@, default: p)->m|_Generic(@, default: q)[0]|(_Generic(@, default: a))|sizeof(p->v[_Generic(@, default: 1)])|(T)_Generic(@, default: a)|__builtin_choose_expr(_Generic(@, default: 1), a, b)
({ __auto_type x = (@)a; (int)x; })|({ T x, *y = &x, z[sizeof(@)]; x = 1; *y + sizeof z; })|({ @ *x = (@ *)q; *x; })|({ @ x[2] = { (@)1, 2 }; x[0]; })|({ @ x[] = { [0 ... (T)1] = (@)2 }; x[1]; })|({ int r = 0; switch (a) { case (@)1 ... (@)3: r = 1; } r; })|({ S x = { .m = (@)a, .v = { [(@)1] = sizeof(@) } }; x.v[1]; })|({ S x = { (@)1, (T)2 }; x.t; })|({ @ x = (@){ 0 }; sizeof x; })|({ T x = ({ @ y = 1; y; }); x; })|({ const @ x = { 0 }; sizeof x; })|({ register __typeof__(@) *x = 0; !x; })|({ __typeof__(@) x[2]; __typeof__(x[0]) *y = x; y == x; })
({ T x = (T)a; __asm__("" : "+r"(x) : "i"(sizeof(@))); x; })|({ T x; __asm__("mov %1, %0" : "=r"(x) : "r"((@)a)); x; })|({ __asm__ volatile("" : : "m"(*(@ *)q)); a; })|({ struct { __typeof__(@) x; T T; } y; sizeof y.T + sizeof(y.x); })|({ union { char c[sizeof(@)]; T m; } y = { { 0 } }; y.m; })|({ struct { T T : 3, : 0, m; } y = { 0 }; y.T; })|({ __typeof__(({ @ y; &y; })) x = 0; x == 0; })|({ T k(T, T T); T k2(T (@)); a; })|({ T *x = (T[sizeof(@)]){ 1 }; x[0]; })|({ static const T x[sizeof(@)] = { sizeof(@) }; x[0]; })|({ extern T k3[sizeof(@)]; sizeof k3; })|({ L1: ; __typeof__(@) *x = 0; if (x) goto L1; a; })'''.replace('\n','|')
PLACES=[x for x in PLACES.replace('a || (@)b','a OROR (@)b').split('|') if x]; PLACES=[x.replace('OROR','||') for x in PLACES]
CTX={'value':'int r = %s; return r;','return':'return %s;','stmt':'%s; return a;','arg1':'return h(%s, 1);','arg2':'return h(1, %s);','sizeof':'return (int)sizeof(%s);','typeof':'__typeof__(%s) *x = 0; return x == 0;','generic':'return _Generic((%s), int: 1, default: 2);','generic_bare':'return _Generic(%s, int: 1, default: 2);','if':'if (%s) return 1; return 2;','sizeof_add':'return (int)sizeof(a + %s);','index':'return q[%s];','cond':'return a ? %s : 1;','enum':'enum { X = (int)(%s) }; return X;','assert':'_Static_assert((%s) || 1, "x"); return 1;','assign':'a = %s; return a;','init':'int x[2] = { %s, 1 }; return x[0];','paren':'return (%s);','addr':'return &(%s) != 0;','for':'for (int i = %s; i < 3; i++) a++; return a;','typed_assoc':'return _Generic(a, int: %s, default: 2);'}
FILE_CTX=['int x0 = %s; int after = 1;','static const T x0[] = { 1, %s, 2 }; int k(int i) { return x0[i]; }','_Static_assert((%s) || 1, "x"); int after = 1;','char x0[(%s) ? 2 : 1]; int after = 1;','struct Z { int z : (%s) ? 2 : 1; } x0; int after = 1;','enum { X0 = %s }; int after = X0;','int x0 __attribute__((aligned((%s) ? 16 : 8))); int after = 1;']
OPS=['a','b','1','q[0]','p->m','p->t','gs.t','(a)','a + b','g(a)','*q','-a','(T)a','sizeof(T)','E1','({ T x = a; x; })','sizeof a','a++','p->n->v[1]','(T){ 2 }','a == b','!a','(a, b)','fp(a)','__builtin_expect(a, 1)']
# names that hide a typedef: a scope, and what may be done with T there
SCOPES=['{ int T = a; %s }','{ int T = a, y = T; %s }','{ T T = a; %s }','{ long T[3] = { 1, 2, 3 }; %s }','{ int* T = q; %s }','{ S T = *p; %s }','{ S* T = p; %s }','{ int (*T)(int) = g; %s }','{ enum { T = 3 }; %s }','for (int T = 0; T < 2; T++) { %s }','{ extern int T; %s }','{ static int T; %s }','{ int g(int T); T x = a; { int T = x; %s } }','{ T y = a; int T = y; { %s } }','{ int T(int); %s }','{ T x = a; %s }','{ const int T = 2; %s }','{ typedef long T; %s }','{ struct T { int m; }; %s }','T: ; { int T = a; %s }','T: ; { if (a > 9) goto T; %s }','{ int n0 = 2; int T[n0]; T[0] = 1; %s }','{ double T = 1; %s }','{ _Atomic int T = 1; %s }','{ register int T = a; %s }','{ int T = sizeof(T); %s }','{ T* y = q; int T = *y; %s }','{ union U T = { 1 }; %s }','{ V T = { 1, 2, 3, 4 }; %s }']
USES='''return T;|return T + 1;|return a * T;|return a + T;|return T * a;|T * a; return 1;|T = 1; return a;|return (T) + a;|return (T) - a;|return (T) * a;|return (T) & a;|return (T)(a);|return (T);|return -T;|return !T;|return ~T;|return *T;|return &T != 0;|return T[1];|return T->m;|return T.m;|return T(1);|return (*T)(1);|return h(T, a);|return h(a, T);|return g(T);|return sizeof(T);|return sizeof T;|return sizeof(T + 1);|return sizeof(a * T);|return sizeof(a + T);|return sizeof(T * a);|return sizeof(T[1]);|return sizeof(T(1));|return sizeof(T, a);|return sizeof(a, T);|return sizeof(-T);|return sizeof((T));|return sizeof((T) + 1);|return sizeof(*T);|return sizeof(&T);|return sizeof(T.m);|return sizeof(T->m);|return sizeof(T ? a : 1);|return sizeof(a ? T : T);|return _Generic(T, int: 1, default: 2);|return _Generic(T + 1, int: 1, default: 2);|return _Generic(a + T, int: 1, default: 2);|return _Generic((T), int: 1, default: 2);|return _Generic(a, int: T, default: 2);|return _Generic(&T, int *: 1, default: 2);|return _Generic(T[0], long: 1, default: 2);|return _Generic(T(1), int: 1, default: 2);|__typeof__(T) y; return sizeof y;|__typeof__(T) *y = &T; return y == 0;|__typeof__(T + 1) y = 1; return y;|__typeof__(a * T) y = 1; return y;|__typeof__(T)* y = 0; return !y;|return T ? 1 : 2;|return a ? T : 2;|return a ? 2 : T;|return T && a;|return a || T;|return T == a;|return T, a;|return (a, T);|if (T) return 1; return 2;|while (T) break; return 1;|switch (T) { case 1: return 1; } return 2;|switch (a) { case T: return 1; } return 2;|int y = T; return y;|int y[] = { T, 1 }; return y[0];|int y[2] = { [1] = T }; return y[1];|int y[T]; y[0] = 1; return y[0];|S y = { .t = T }; return y.t;|S y = { T }; return y.m;|return ({ T; });|return ({ int z = T; z; });|T++; return a;|++T; return a;|T += a; return a;|a += T; return a;|a = T; return a;|a = b = T; return a;|q[T] = 1; return a;|return q[T];|return (int)T;|return (long)T + a;|return (int)sizeof(int) * T;|__typeof__(a) y = T; return y;|return __builtin_expect(T, 1);|return __builtin_constant_p(T);|return __builtin_choose_expr(1, T, a);|return p->t + T;|{ int T = 2; a = T; } return a;|{ typedef long T; T y = 1; a = y; } return a;|T y = 1; return y;|T y = (T)a; return y + sizeof(T);|T *y = 0; return !y;|goto L; L: return T;|for (T = 0; a < 3; a++) ; return a;|do a++; while (T > a); return a;|return (T){ 1 };|return (T)a;|return sizeof(T *);|return sizeof(struct T);|struct T y = { 1 }; return y.m;|return T >> 1;|return T % 3;|_Static_assert(sizeof(T) > 0, "x"); return a;|_Static_assert(T == 3, "x"); return a;|enum { Y = T }; return Y;'''
USES=[u for u in USES.replace('a || T','a OROR T').split('|')]; USES=[u.replace('OROR','||') for u in USES]
# whole programs in which a member, a label, a parameter or a tag has the typedef's name, or it is back behind the scope
WHOLE='''typedef int T; struct Q { T T; T* n; }; int f(struct Q* p) { return p->T + sizeof(p->T) + *p->n; }
typedef int T; struct Q { int T; }; int f(struct Q* p, int a) { struct Q s = { .T = a }; return s.T * a + sizeof(a * p->T) + __builtin_offsetof(struct Q, T); }
typedef int T; struct Q { int T; int m; }; int f(struct Q* p, int a) { return a * p->T + (p->T) + sizeof(struct Q) + sizeof((p->T)) + _Generic(p->T, T: 1, default: 2); }
typedef int T; union Q { T T; float r; }; int f(union Q q) { T x = q.T; return x + (T)q.r; }
typedef int T; int f(T T) { return T; } T g(T a) { return a; }
typedef int T; int f(int T, int a) { return a * T + sizeof(T) + (T) + a; } T g(T a) { return (T)a; }
typedef int T; int f(T, T); int f(T a, T T) { return a + T; } T g(void) { return sizeof(T); }
typedef int T; int f(T (*T)(int)) { return T(1); } T g(T* a) { return *a; }
typedef int T; int f(int n, int T[n]) { return T[0] + sizeof(T); }
typedef int T; int f(int a) { goto T; a = 1; T: return a + (T)1; }
typedef int T; int f(int a) { T: a++; if (a < 5) goto T; T b = a; return b; }
typedef int T; int f(int a) { void* t = &&T; goto *t; T: return a * (T)2; }
typedef int T; struct T { int m; T t; }; int f(struct T* p, T a) { return p->m + p->t + a + sizeof(struct T) + sizeof(T); }
typedef int T; enum T { A, B }; int f(enum T e, T a) { return e == B ? a : sizeof(enum T); }
typedef struct T T; struct T { T* n; int T; }; int f(T* p) { return p->n->T + sizeof(T) + sizeof(p->T); }
typedef struct T { int m; } T; int f(void) { T T = { 1 }; return T.m + sizeof(T) + sizeof(struct T); }
typedef int T; T a, b = (T)1, *c = &a; static T d[sizeof(T)] = { (T)1, sizeof(T), [2] = (T)3 }; int f(void) { return a + b + *c + d[1]; }
typedef int T; int T1 = sizeof(T); extern T x; int f(void) { return sizeof(x) + sizeof x + sizeof(T); }
typedef int T; int f(void) { { int T = 1; T++; } T x = 2; { T T = x; x = T; } return x + (T)1; }
typedef int T; int f(int a) { if (a) { int T = 2; return T * a; } else { T x = a; return (T)x; } }
typedef int T; int f(int a) { for (T T = 0; T < 3; T++) a += T; for (T i = 0; i < 2; i++) a += (T)i; return a; }
typedef int T; int f(int a) { switch (a) { case (T)1: { int T = 1; return T; } default: return sizeof(T); } }
typedef int T; int f(int a) { int b = ({ int T = a; T * 2; }) + ({ T x = a; x; }); return b + (T)a; }
typedef int T; int f(void) { extern int T; return T; }
typedef int T; T f(T a), g(T), *h(T* a); T f(T a) { return a; }
typedef int T; void f(T a[static sizeof(T)], T b[const 3], T c[*]); int g(void) { return 1; }
typedef int T; int f(int a, __typeof__(a) b, __typeof__(T) c, T d[sizeof(T)]) { return a + b + c + d[0]; }
typedef int T; typedef T U; typedef U* W; int f(W w) { U T = *w; return T + (U)1; }
typedef int T; typedef int T; typedef T T; int f(T a) { return a; }
typedef int F(int); F f; int f(int a) { return a; } int g(F* F) { return F(1); }
typedef int T; int f(int a) { __label__ T; goto T; T: return a; }
typedef int T; int f(int a) { int (*T)(int) = 0; return T ? (T)(a) : (T == 0); }
typedef int T; int f(int a) { enum { X = sizeof(T) }; enum { T = X }; return a * T + X; }
typedef int T; int f(T a) { return ({ __typeof__(a) T = a; T; }) + ({ __typeof__(T) x = a; x; }); }
typedef int T; int k(int a, int T) { return a ? T : -T; } struct K { T a : 3; T : 2; T b; T c[2]; }; int f(struct K* k) { return k->a + k->b; }
typedef int T; int f(a, T) int a; int T; { return a + T; }
typedef int T; __attribute__((aligned(sizeof(T)))) T x; T y __attribute__((aligned(_Alignof(T)), section(".data"))) = (T)1; int f(void) { return x + y; }
typedef int T; int f(int a) { __asm__("" : "+r"(a) : "r"((T)a), "i"(sizeof(T))); return a; }
typedef int T; int f(int a) { int T; __asm__("mov %1, %0" : "=r"(T) : "r"(a)); return T; }
typedef float T; int f(void) { T a = (T)1.5; { T T = a; return (int)T + (int)sizeof(T); } }
typedef int (*T)(int); int g(int); int f(T a) { T b = a; { int T = 1; T++; } return ((T)g)(1) + b(2) + sizeof(T); }
typedef int T[3]; int f(T a) { T b = { 1, 2, 3 }; return a[0] + b[1] + sizeof(T) + sizeof(T[2]) + (*(T*)a)[2]; }
typedef int T; int f(int a) { return sizeof(T) * a + sizeof (T) + sizeof(T)*2 - (T)a - (T)-1 + (T)+1 + (T)!a + (T)~a + (T)(a); }'''.split('\n')
D=None
def start(new,base):
    global D,NB; NB=(new,base); D=tempfile.mkdtemp(prefix='typeplaces.',dir='/dev/shm'); os.chdir(D)
def ask(c,obj=True):
    if obj and os.path.exists('t.o'): os.unlink('t.o')
    r=subprocess.run(c,capture_output=True); o=open('t.o','rb').read() if obj and r.returncode==0 and os.path.exists('t.o') else b''
    return r.returncode,r.stderr.decode('latin-1').split('\n')[0][:120],o
def one(x):
    name,text=x; open('t.c','w').write(text); new,base=NB
    n=ask([new+'/buster-cc','-w','-c','t.c','-o','t.o']); m=ask([base+'/buster-cc','-w','-c','t.c','-o','t.o']); c=ask(['clang','-w','-std=gnu17','-fsyntax-only','t.c'],False)[0]
    no=ask([new+'/buster-opt','-O2','-c','t.c','-o','t.o']); mo=ask([base+'/buster-opt','-O2','-c','t.c','-o','t.o'])
    w=lambda a:'yes' if a==0 else 'no' if a in(1,2) else 'end %d'%a
    return name,(w(n[0]),w(m[0]),w(no[0]),w(mo[0]),w(c)),n[0]==0 and m[0]==0 and n[2]!=m[2],n[1] or no[1],text
def crossed():
    for t,pl in itertools.product(TYPES,PLACES):
        e=pl.replace('T (@)','T (__typeof__('+t+') *)').replace('_Atomic(@)','_Atomic(__typeof__('+t+'))').replace('@[2]','__typeof__('+t+')[2]').replace('@ *',('__typeof__('+t+') *') if any(c in t for c in '[(') else t+' *').replace('@',t).replace('$','a')
        yield t,pl,e
def programs(count,seed=int(os.environ.get('SEED','1')),contexts=int(os.environ.get('CONTEXTS','2'))):
    r=random.Random(seed); K=sorted(CTX)
    for t,pl,e in crossed():
        # each pair of a type and a place in a few of the contexts, others for each
        for k in r.sample(K,contexts): yield 'cross|'+pl+'|'+k+'|'+t,PRE+FN%(CTX[k]%e)
        if r.random()<.25 and '$' not in pl and not any(x in e for x in ('a','q','p','n')): yield 'file|'+pl+'|'+t,PRE+r.choice(FILE_CTX)%e+'\n'
    for t,pl in itertools.product(TYPES,['sizeof(@)','(int)sizeof(@)','_Alignof(@)','(@)1','sizeof(@) + (T)1','__builtin_types_compatible_p(@, T)','_Generic((T)1, @: 1, default: 2)','_Generic(@, T: 1, default: 2)','_Generic((@)0, T: 1, default: 2)','__builtin_choose_expr(sizeof(@) > 4, 1, 2)','(int)__builtin_offsetof(@, m)','(T)(@)3','sizeof((@)1)','sizeof(T[sizeof(@)])','__builtin_constant_p((@)1)','-(T)sizeof(@)']):
        for c in FILE_CTX: yield 'file|'+pl+'|'+t,PRE+c%pl.replace('@',t)+'\n'
    for s,u in itertools.product(SCOPES,USES): yield 'hidden|'+s+'|'+u,PRE+FN%(s%u+' return 0;')
    for i,w in enumerate(WHOLE): yield 'whole|%d'%i,w+'\n'
    good=[t for t in TYPES if '{' not in t]; simple=[x for x in PLACES if not x.startswith('({')]
    def expr(depth):
        if depth==0: return r.choice(OPS)
        t=r.choice(good); e=r.choice(simple if r.random()<.8 else PLACES)
        for v in 'ab':
            # an operand that stands alone behind a type, an operator, a comma or a bracket becomes an expression
            for lead in ('(@)','+ ','* ','? ',', ',': ','(','= '):
                at=e.find(lead+v)
                if at>=0 and r.random()<.35 and not (at+len(lead)+1<len(e) and (e[at+len(lead)+1].isalnum() or e[at+len(lead)+1] in '_+')): e=e[:at+len(lead)]+'('+expr(depth-1)+')'+e[at+len(lead)+1:]; break
        return e.replace('@ *','__typeof__('+t+') *').replace('@[2]','__typeof__('+t+')[2]').replace('@',t).replace('$','('+expr(depth-1)+')')
    for i in range(count):
        k=r.choice(K); yield 'random|%d|%s'%(i,k),PRE+FN%(CTX[k]%expr(r.choice([2,2,3,4])))
if __name__=='__main__':
    new,base=[os.path.abspath(x) for x in sys.argv[1:3]]; jobs=int(sys.argv[3]) if len(sys.argv)>3 else 4; count=int(sys.argv[4]) if len(sys.argv)>4 else 20000; out=os.path.abspath(sys.argv[5]) if len(sys.argv)>5 else None
    every=int(os.environ.get('EVERY','1')); C=collections.Counter(); S=collections.defaultdict(collections.Counter); bad=[]; other=[]; L=list(dict.fromkeys(programs(count)))[::every]; print(len(L),'programs,',len(TYPES),'types,',len(PLACES),'places',flush=True)
    with mp.Pool(jobs,start,(new,base)) as pool:
        for name,a,differs,said,text in pool.imap_unordered(one,L,chunksize=32):
            C[a]+=1; g=name.split('|')[0]; S[g][a]+=1; n,m,no,mo,c=a
            if c=='yes' and ((m=='yes' and n!='yes') or (mo=='yes' and no!='yes')) or 'end' in n+no: bad.append((name,a,said,text))
            elif n!=m or no!=mo or differs: other.append((name,a,said,text))
    print('NEW -O0, BASE -O0, NEW -O2, BASE -O2, clang'); [print('%7d'%v,' '.join(k)) for k,v in C.most_common()]
    for g in S: print(g,sum(S[g].values()),'programs, valid for clang and BASE',sum(v for k,v in S[g].items() if k[4]=='yes' and k[1]=='yes'))
    print('valid, and refused by NEW alone:',len(bad)); [print('  ',x[0],x[1],x[2]) for x in bad[:60]]
    print('other differences:',len(other)); Q=collections.Counter((x[0].split('|')[0],x[1],x[2].split('error: ')[-1]) for x in other); [print('%6d'%v,k) for k,v in Q.most_common(40)]
    if out:
        os.makedirs(out,exist_ok=True)
        for n,x in enumerate(bad): open('%s/bad.%d.c'%(out,n),'w').write('// %s %s %s\n%s'%(x[0],x[1],x[2],x[3]))
        for n,x in enumerate(other): open('%s/other.%d.c'%(out,n),'w').write('// %s %s %s\n%s'%(x[0],x[1],x[2],x[3]))
