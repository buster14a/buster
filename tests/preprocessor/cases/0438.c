#define S(...) #__VA_ARGS__
#define XS(...) S(__VA_ARGS__)
#define E
#define G(f, ...) f(0, ## __VA_ARGS__)
#define G2(f, a...) f(0, ##a)
#define G4(x, ...) S(x, ## __VA_ARGS__ !)
#define G5(...) S(< , ## __VA_ARGS__ >)
XS(G(f,E))
XS(G2(f, a b))
XS(G2(f,  a ,  b ))
G4(1,E)
G5(a)
G5(a,b)
G5(E)
