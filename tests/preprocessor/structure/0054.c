#define D(x) defined(x)
#if D(X)
#endif
#define ID(x) x
#if ID(defined(X))
#endif
int kept;
