#define P_(a,b) a##b
#define P(a,b) P_(a,b)
#define AB P(B,BA)
#define BA A() BA
BA(B(AB)) ;
