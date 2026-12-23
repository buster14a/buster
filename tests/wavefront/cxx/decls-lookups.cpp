// std: gnu++17
// Declarations that can only be read by looking a name up, in a namespace, a class, its bases or a header, for the index
// (cxx_index.c). Most forms stood in a library: libstdc++, Boost, abseil, range-v3, oneTBB, LLVM, Imath or libtorrent.
namespace base { struct Kinds { enum Kind { k1, k2 }; typedef int Number; using Other = long; static constexpr int limit = 3; struct Inner; template <class T, int N> struct List { }; }; }
struct Derived : base::Kinds { class __attribute__((visibility("default"))) Part; struct alignas(8) Wide { }; typedef struct { int m; } Named; using base::Kinds::Number; int size(int Local); static const int count = 2; struct Hidden { typedef int Deep; static int deep; }; };

// A parameter's type in a class or in its base, against a value there.
int f1(Derived::Kind, int); int f2(Derived::Part &); int f3(Derived::Named *, Derived::Number); int f4(Derived::Wide);
int v1(Derived::limit); int v2(Derived::count); int v3(Derived::k1); int f5(base::Kinds::Kind); int v4(base::Kinds::limit);
int f6(struct Derived::Hidden); int v5(Derived::Hidden::deep); int f7(Derived::Hidden::Deep);
template <class T> struct Dependent { enum { e = 1 }; }; int v6(Dependent<Derived>::e);

// A function's attributes in front of its body.
struct Info { void held() const; void released(); int m; }; inline void Info::held() const __attribute__((noinline)) { } inline void Info::released() __attribute__((cold, noinline)) { m = 1; }

// Templates that clang declares by itself.
template <class... Ts> struct Pack { }; template <class L, unsigned long N, class = void> struct At; template <class... Ts, unsigned long N> struct At<Pack<Ts...>, N, Pack<__type_pack_element<N, Ts...>>> { using type = __type_pack_element<N, Ts...>; };
template <class T, T... Is> struct Sequence { }; template <int N> using Make = __make_integer_seq<Sequence, int, N>; Make<3> made;

// A list behind a class's or an alias's member, and a comparison behind a parameter's.
template <class T> struct Abis { template <class U, int N> using Best = T; template <class U> static constexpr int size = 1; static constexpr int value = 4; };
using All = Abis<int>; template <class T, int N, class U = Abis<T>::template Best<T, N>, int R = N - int(sizeof(U))> struct Builder; template <class T, class V = All::Best<T, 3>, int R = 3> struct Builder2; template <class T, bool B = T::value < 3, class U = int> struct Compared { };
template <int N, bool = All::value < N, int M = 5> struct Compared2; template <class T> using Hidden = decltype(Abis<T>()); template <class T, int N> inline constexpr bool compared3 = N == 1 || Hidden<T>::value < int(N); Pack<All::Best<int, 2>, int> p1; Pack<Abis<int>::Best<int, 2>> p2; template <class T> using Listed = base::Kinds::List<T, 2>; base::Kinds::List<int, 3> l1; Pack<base::Kinds::List<int, 3>, base::Kinds::List<int, 4>> l2;

// A parameter hides a template behind its own default argument, not in it.
template <class T> struct Policy { }; template <class Output, class Policy = Policy<void>> class Node : public Policy { }; template <int Policy, bool B = Policy < 3> struct Node2 { }; template <template <class> class Policy, class U = Policy<int>> struct Node3 { };

// The innermost declaration of a name.
struct Same { }; namespace inner { int Same = 1; int v7(Same); namespace deeper { struct Same { }; int f8(Same); } } int f9(Same);

// Classes that a list or a base names first.
template <class T> struct Tagged { }; struct First : Tagged<struct Late> { }; struct Late { }; typedef Tagged<struct Tag1> tag1; using tag2 = Tagged<struct Tag2>; Tagged<struct Tag3> t3; Tagged<struct Tag4> f10(Tagged<struct Tag5>); struct Tag4 { };

// Definitions from outside of an inline namespace.
namespace lib { inline namespace v1 { void sleep(int); struct Clock { static int now(); static int zero; }; template <class T> struct Box; extern int shared; template <class T> T twice(T); } } void lib::sleep(int) { } int lib::Clock::now() { return 0; } int lib::Clock::zero = 0; template <class T> struct lib::Box { }; template <> struct lib::Box<int> { }; int lib::shared = 1; template <class T> T lib::twice(T t) { return t; } template <> int lib::twice(int i) { return i; } template int lib::twice<int>(int);

// A class's specialized member, whose parameter is a member type behind an attribute.
struct Graph { class __attribute__((visibility("default"))) Component; class Edge; }; template <class T, class... Extra> struct Passes { int run(T &, Extra &...); }; template <> __attribute__((visibility("default"))) int Passes<Graph::Component, Graph &>::run(Graph::Component &c, Graph &); template <> int Passes<Graph::Edge>::run(Graph::Edge &) { return 1; }

// Through using-declarations, one of which names itself, and behind the parameters of pointers to functions.
namespace net { namespace ip { struct address { address(int); static int any; int size() const; }; typedef int handler(int); } using ip::address; using ip::handler; } using net::address; using net::handler; int f11(address const &); int v8(address::any); handler f12; namespace again { using net::address; using again::address; int f13(address); }
net::address::address(int) { } int net::address::size() const { return 0; } typedef int (net::address::*getter)() const; int (net::address::*v9)() const = &net::address::size; void (*v10)(int) noexcept(false), (*v11)() = nullptr; int f14(int); int (&v12)(int) = f14; __attribute__((unused)) typedef int unused_type; template <class T> struct Whole { int m() const; }; template <> int Whole<int>::m() const = delete;

// A name sees what was declared before it: in valid programs these lookups would go in circles.
namespace circle { struct S { S(int); static int any; struct T { }; }; } using circle::S; namespace circle { using ::S; S f15(S); int v13(S::any); int f16(S::T); } S f17(S); int f18(S::T), v14(S::any);
struct Early { struct T { }; static int any; }; namespace late { typedef Early B; struct Early { static int T; struct any { }; }; int f19(B::T), v15(B::any), v16(Early::T), f20(Early::any); int late::Early::T = 0; }
namespace same { struct Base { struct T { }; static int any; }; namespace inner { struct Base : same::Base { struct U { }; }; int f21(Base::T), v17(Base::any), f22(Base::U); typedef same::Base Again; struct Third : Again { }; namespace deep { struct Again : Third { }; struct Third : Again { }; int f23(Third::T), v18(Third::any); } } }
