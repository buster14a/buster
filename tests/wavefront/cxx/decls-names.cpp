// std: gnu++17
// Namespaces, using-declarations and qualified names, for the index of declarations (cxx_index.c).
namespace a { int x; }
namespace a { int y; namespace b { struct S; } }
namespace a::b { struct S { int m; void f(); struct T { void g(); }; }; }
namespace a::b::c { int z; } namespace a::inline v1::d { int q; }
inline namespace top { struct Shown; namespace { int hidden; struct Local { }; } }
namespace { int unnamed; namespace { int deeper; } }
namespace [[deprecated]] old { int o; }
namespace __attribute__((visibility("default"))) shown { int s; }
namespace ab = a::b; namespace top2 = ::a; namespace ab2 = ab;
using namespace a; using namespace ::a::b; using namespace ab2::c;
using a::x; using ab::S; using a::b::S, a::y; using ::a::b::c::z;
void ab::S::f() { }
void ab2::S::T::g() { }
struct Shown { int v; };
int a::b::S::*p1, a::b::S::*p2 = &a::b::S::m; void (a::b::S::*p3)() = &S::f, (S::*p4)();
namespace a { S *s1; b::S s2, *s3(b::S), &s4 = s2; const b::S *no(); }
struct E1 *e1; struct E1 { }; struct E2 *e2(struct E3 *, const struct E4 &, struct E1), *e5; struct ab::S again; union U1; class C1; class C1 { };
struct { int i; } n1, *n2; union { int i1; float f1; } n3; static union { int i2; float f2; };
typedef struct T1 { } T1, *T2; typedef struct T3 T3; typedef struct { } T4; typedef enum { t5 } T6; typedef int T7, T8[3], (*T9)(int), T10(int), (T11);
T10 t10; T9 t9; T8 t8; T1 t1(T4); T7 t1c; T7 t1b(t1c); using F1 = int(int); F1 f1; using F2 = int (*)(int); F2 f2p; using F3 = struct NewInAlias *; using F4 = struct { int z; };
enum { g1, g2 = 1 << 3, g3 = sizeof(int[4]), }; enum G { g4 = (1, 2), g5 [[maybe_unused]] = g4 }; enum H : unsigned char { h1 }; enum class I { i1 }; enum struct J : int; enum K : short; enum class [[nodiscard]] L { l1 } l2;
extern "C" int c1(int); extern "C" { int c2; extern "C++" { int c3(); } struct C4 { int m; } c4; } extern "C" int c5; extern "C" struct C6 c6; extern "C" typedef int C7; extern "C++" template <class T> T c8(T);
;;; asm("nop"); static_assert(true, "yes"); static_assert(sizeof(int) == 4); __extension__ typedef long long C9; __extension__ extern "C" long c10;
#pragma pack(1)
struct Packed { char c; int i; };
#pragma pack()
int last;
