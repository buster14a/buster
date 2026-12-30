#define P(a,b) a##b
#define A(x) P(A,x)
#define C(y) A(y(z))
C(A) ;
