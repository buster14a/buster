// std: gnu++17
// Declarators, functions and initializers, for the index of declarations.
#include <initializer_list>
struct A { A(); A(int); explicit A(const char *) noexcept; ~A(); operator int() const; operator const char *() const; template <class T> operator T *(); A &operator=(const A &); int m, n; static int s; static const int t; struct B { B(); int k; }; int f(int) const &; int f(int) &&; };
A::A() : m(1), n{2} { } A::A(int i) try : m(i), n(i) { } catch (int) { } catch (...) { } A::A(const char *) noexcept { } A::~A() { }
A::operator int() const { return m; } A::operator const char *() const { return ""; } template <class T> A::operator T *() { return nullptr; } A &A::operator=(const A &) = default;
int A::s = 3; const int A::t(4); A::B::B() : k{} { } int A::f(int) const & { return 1; } int A::f(int) && { return 2; }
int i1, *i2 = &i1, **i3, &i4 = i1, &&i5 = 3, i6[2], i7[] = { 1, 2 }, i8{ 3 }, i9(4), (i10), *(i11), (*i12)[3];
int (*f1)(int), *(*f2)(char, int), (*f3(int))(char), (*(*f4)(int))(char), (f5)(int), (*f6[3])(int), (&f7)(int) = f5; int (*const f8)(int) = nullptr; int *const *volatile f9;
int g1(), g2(void), g3(int, ...), g4(int (*)(int), int[3]), g5(int = 3, const char * = ")"); static inline int g6() { return 0; } constexpr int g7(int a) { return a < 3 ? 1 : 2; }
auto h1() -> int; auto h2(int a) -> decltype(a + 1) { return a; } auto h3() -> int (*)(int); auto h4() -> struct A; auto h5() -> A { return 1; } decltype(auto) h6() { return (i1); } decltype(i1) h7; decltype(h1()) h8 = 1; __typeof__(i1) h9; __typeof(g1) h10;
[[nodiscard]] int j1(); int j2 [[maybe_unused]] = 1; int j3() __attribute__((noinline)); __attribute__((noinline)) int j4() { return 1; } int __attribute__((aligned(16))) j5; int j6 __attribute__((aligned(16))) = 2; alignas(32) int j7; [[gnu::noinline, nodiscard]] static int j8 [[gnu::cold]] (int) { return 1; } int j9 asm("other"); int j10() asm("another"); int j11(int) noexcept __attribute__((const));
void k1() noexcept; void k2() noexcept(true); void k3() throw(); void k4() noexcept(false) { } int k5() try { return 1; } catch (...) { return 2; }
A l1(1); A l2(i1); A l3(A); A l4(A()); A l5(A(1)); A l6((A())); A l7(i1 * 2); A l8(A *); A l9(A *a); A l10(int(i1)); A l11(*i2); A l12(sizeof(A)); A l13("x"); A l14(A::t); A l15(struct A); A l16{ 1 }; A l17 = 1, l18(2), l19(A), l20;
bool operator==(const A &, const A &); bool operator!=(const A &, const A &) { return false; } A operator+(A, A); A operator-(A); A operator*(A, int); A &operator+=(A &, int); A &operator<<=(A &, int); A operator<<(A, int); A operator>>(A, int); bool operator<(A, A); bool operator>(A, A); bool operator<=(A, A); bool operator>=(A, A); A &operator++(A &); A operator++(A &, int); A operator--(A &, int); bool operator!(A); A operator~(A); A operator,(A, int); int operator->*(A, int); bool operator&&(A, A); bool operator||(A, A); A operator&(A); A operator|(A, A); A operator^(A, A); A operator%(A, int); A operator/(A, int);
void *operator new(__SIZE_TYPE__, A *); void *operator new[](__SIZE_TYPE__, A *) { return nullptr; } void operator delete(void *, A *); void operator delete[](void *, A *) { }
long operator""_a(unsigned long long); long operator"" _b(long double) { return 1; } const char *operator""_c(const char *, __SIZE_TYPE__); template <char...> int operator""_d();
auto m1 = [](int a, int b) { return a < b; }; auto m2 = [](auto a) -> A { return 1; }; auto m4 = [k = 1]() mutable noexcept { return k; }; int m5 = [] { return 1; }(), m6 = i7[1] < 2, m7 = (1, 2), m8 = i1 ? i1 : 2; const char m9[] = "a,b;" "c", m10 = ',';
int n1 = 1 < 2, n2 = 3 > 2, n3 = i1 < i1, n4 = 1 << 2 >> 1, n5 = i1 > i1; bool n6 = 1 < 2 && 3 > 2, n7 = i1 < 3 == i1 > 2;
struct P2 { int a, b; } p2; auto [o1, o2] = p2;
const auto &[q1] = A::B(); static auto [q2] = A::B(); extern int r1; extern int r2 = 2; extern "C" int r3 = 3; thread_local int r4; static thread_local int r5 = 5; inline int r6 = 6; constexpr int r7 = 7; volatile int r8; int const r9 = 9; unsigned long long int r10; long unsigned r11 = 1; signed r12; int static r13; extern int r14, r15 = 1;
