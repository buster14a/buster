#define MAX 9223372036854775807LL
#define MIN (-MAX - 1)
#if MAX + 1 == MIN
add
#endif
#if MIN - 1 == MAX
subtract
#endif
#if 4611686018427387904LL * 2 == MIN
multiply
#endif
#if -MIN == MIN
negate
#endif
#if MIN / -1 == MIN
divide
#endif
#if (1 << 63) == MIN
signed_shift
#endif
#if (1 << 64) == 0
large_shift
#endif
#if (0 << 64) == 0
zero_shift
#endif
#if (-2 << 63) == 0
negative_shift
#endif
#if (2U << 63) == 0
unsigned_shift
#endif
#if (1U << 64) == 0
unsigned_large_shift
#endif
#if (0U << 64) == 0
unsigned_zero_shift
#endif
#if (1 << -1) == 0
negative_count
#endif
#if (1 >> -1) == 0
negative_right_count
#endif
#if (1 >> 64) == 0
large_right_count
#endif
#if (1U >> 64) == 0
unsigned_right_count
#endif
#if (1 << 4294967296) == 0
wide_count
#endif
#if (1U << 4294967296) == 0
unsigned_wide_count
#endif
