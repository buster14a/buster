#define P_(a,b) a##b
#define P(a,b) P_(a,b)
#define I(n) n
#undef C
#define C(x, ...) P(x,CA) (x(A)(#x))
#undef BA
#define BA(...) A(P(B,C)) BA(, CA(A), )
#undef CA
#define CA(x) B
#undef CA
#define CA CA(BA)
A(C(, A()(C A, ), B(AB), (AB) B()))(P(C,))(A)(P(C,)) ;
A(C(, A()(C A, ), B(AB), (AB) B()))(P(C,))(A)(P(C,)) ;
;
