#define D(x) defined(x)
#if D(NOPE)
yes
#else
no
#endif
#define ID(x) x
#if D(ID)
also
#endif
