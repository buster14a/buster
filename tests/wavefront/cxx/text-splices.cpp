// std: c++11 c++17 gnu++23
// Line splices inside C++'s own operators and beside digraphs: `<::` is `<` and `::` but before a `:` or a `>`.
namespace N { template <class T> struct V { }; struct G { }; const int h = 3; }
struct G { }; struct S { int m; }; int S::\
*p = &S::m; int r(S s, S *t) { return s.\
*p + t-\
>*p + t->\
*p + (t-\
>\
*p); }
N::V<\
::G> a1; N::V<\
:\
:G> a2; N::V<:\
:G> a3; N::V<::\
G> a4; N::V<\
::N::G> a5; N::V<:\
:N:\
:G> a6;
int b1<\
: 3 :\
>; int b2<:\
3:>; int b3<\
:::N::h:>; int b4<:\
::N::h:\
>; int b5<::\
:N::h:>;
int c1() <\
% return N:\
:h; %\
>
%\
: define Q 1
int c2 = Q; bool d1 = 1 <\
= 2, d2 = 1 <\
::N::h;
