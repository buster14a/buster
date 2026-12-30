#define P(a,b) a##b
#define X(n) n
#define W_ X
#define A X(P(W,_))(1)
A;
;
