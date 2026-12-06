#define PLUS +
#define MAX 9223372036854775807LL
#define COMMA(a, b) (a, b)
#if MAX PLUS 1 < 0
overflow_if
#endif
#if 0
#elif MAX + 1 < 0
overflow_elif
#endif
#if COMMA(0, 1)
comma_if
#endif
#if 0
#elif COMMA(0, 1)
comma_elif
#endif
