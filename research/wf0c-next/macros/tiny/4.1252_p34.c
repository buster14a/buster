#define P(a,b) a##b
#define I(n) n
#undef AB
#define AB 
#undef C
#define C(x) CA(P(AB,x))
#undef A
#define A(x) C(x() P(x,A))(I(z)(BA C))
#undef BA
#define BA P(BA,AB)
I(BA) ;
#undef B_
#define B_(x) A x(C())
I(BA) ;
P(B,C) ;
P(B,C) ;
#undef AB
#define AB I(A(z))
P(B,C) ;
A(C) ;
A(C) ;
;
