// std: c++17
// Not a valid program: aliases, using-declarations and bases that lead back to themselves. The index has to end. Its rows here
// are its own, not clang's.
namespace one { using T::U; using U::T; } using namespace one;
one::T::x a1(); int a2(one::T); int a3(one::U::y);

struct X; typedef X::Y A; typedef A::X B; typedef B::A C; typedef C::B D;
int b1(A::B); int b2(B::A); int b3(D);

namespace two { using T::U::V; using U::T::V; using V::T::U; using U::V::T; using T::V::U; }
int c1(two::T::U::V a), c2(two::U::T::V), c3(two::V::T::U); int two::T::f(two::U), two::V::g(two::T);

struct E : F { }; struct F : E { }; struct G : E, F { };
using H = I; using I = H; using J = H::I; using I = J::H; typedef J::I::H H;
int d1(H::x), d2(I::H::y), d3(G::z), d4(E::F::q); int H::a(I), I::b(H);
template <class T> struct Z : Z<T> { }; int d5(Z<int>::q); int Z<int>::h(Z<int>::r);
