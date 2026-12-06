#pragma clang diagnostic warning "-Wpedantic"
#define COMMA(a, b) (a, b)
#if COMMA(0, 1)
#endif
#if 0
#elif (0, 1)
#endif
#if 1 ? 0, 1 : 0
#endif
#if 0 && COMMA(0, 1)
#endif
#if 1 ? 1 : (0, 1)
#endif
#if (0, \
1)
#endif
