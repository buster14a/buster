#ifndef P_ASSERT_H
#define P_ASSERT_H
int p_assert_fail(const char* expr, const char* file, int line);
#define P_ASSERT(x) ((x) ? 0 : p_assert_fail(#x, __FILE__, __LINE__))
#endif
