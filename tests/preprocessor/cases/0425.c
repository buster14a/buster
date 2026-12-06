#define MAX 9223372036854775807LL
#define MIN (-MAX - 1)
#define UMAX 18446744073709551615ULL
#if MAX + 0 == MAX && MIN - 0 == MIN && MAX - 1 == 9223372036854775806LL
add_subtract_boundaries
#endif
#if MAX * 1 == MAX && MIN * 1 == MIN && MIN * 0 == 0 && -MAX == -9223372036854775807LL
multiply_negate_boundaries
#endif
#if MIN / 1 == MIN && MAX / -1 == -MAX && MIN % -1 == 0
divide_remainder_boundaries
#endif
#if (-1 << 63) == MIN && (1 << 62) == 4611686018427387904LL && (MIN >> 63) == -1
signed_shift_boundaries
#endif
#if (1U << 63) == 9223372036854775808ULL && (1 >> 4294967296) == 1
other_shift_boundaries
#endif
#if UMAX + 1 == 0 && 0U - 1 == UMAX && UMAX * 2 == 18446744073709551614ULL && -1U == UMAX
unsigned_wrap
#endif
#if 0 && (MAX + 1)
#error dead_and
#endif
#if 1 || (MIN - 1)
dead_or
#endif
#if 1 ? 1 : (MIN / -1)
dead_false_arm
#endif
#if 0 ? -MIN : 1
dead_true_arm
#endif
#if 0 && (1 << 64) || 1 || (4611686018427387904LL * 2)
dead_shifts_and_multiply
#endif
#if 0 && (0, 1)
#error dead_comma_and
#endif
#if 1 || (0, 1)
dead_comma_or
#endif
#if 1 ? 1 : (0, 1)
dead_comma_false_arm
#endif
#if 0 ? 0, 1 : 1
dead_comma_true_arm
#endif
#if 1
skipped_elif
#elif MAX + 1
#elif (0, 1)
#endif
