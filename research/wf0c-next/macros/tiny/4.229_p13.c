#define P(a,b) a##b
#define I(n) n
#undef AB
#define AB(x) B(A##_)
#undef A_
#define A_ 
#undef B
#define B(x) I(P(x,C)(A)(B)(CA))
#undef C
#define C P(B,B)
#undef BA
#define BA 
AB(C)() ;
C(CA) ;
#undef C
#define C AB(P(BA,C))
C(CA) ;
;
