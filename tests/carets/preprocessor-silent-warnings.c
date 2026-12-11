#define D defined(X)
#if D
int a;
#endif
#if true
int b;
#endif
#define X ''
#define __VA_OPT__ 1
#undef __VA_OPT__
