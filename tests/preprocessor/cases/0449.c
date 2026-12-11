#define X 1
#define D defined(X)
#define E defined
#if D
case_0
#endif
#if E X
case_1
#endif
#if defined(X)
case_2
#endif
