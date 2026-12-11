#define D defined(X)
#if D
#endif
#define T true
#if T
#endif
#define X ''
#undef __VA_OPT__
#define __VA_OPT__ 1
int kept;
