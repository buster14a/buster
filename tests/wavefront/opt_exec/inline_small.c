// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Which calls of ordinary functions take the body (#6090, c_wavefront_opt_inline.c's wf_inl_worth). The gate reads it from the object: each
// caller's name begins with four letters, and `b` says that no call of the callee f_NAME is left in it, `c` that one is:
//   1. -O1, -Os and -Oz
//   2. -O2 and -O3
//   3. -O2 -fno-inline
//   4. -O2 -fno-inline-functions
// A static function has code of its own only if a call or its address is left. frame_one and frame_eight have frames of one size. The program
// prints what clang's code does as well.
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef unsigned U;

// N steps have 5 N + 2 rows with the parameter and the return, so one step is what a call costs.
#define S1 x = (x ^ (x >> 15)) * 0x2c1b3c6du;
#define S2 S1 S1
#define S4 S2 S2
#define S8 S4 S4
#define S16 S8 S8
#define BODY(steps) (U x) { steps return x; }

// By the rows: 8 where the code may not grow, 24 anywhere. Each is called often enough not to be one of a few.
#define CALLS(f) f(f(f(f(f(f(f(f(x))))))))
static U f_one_step BODY(S1)
U bbcc_one_step(U x) { return CALLS(f_one_step); }
static U f_four_steps BODY(S4)
U cbcc_four_steps(U x) { return CALLS(f_four_steps); }
static U f_five_steps BODY(S4 S1)
U cccc_five_steps(U x) { return CALLS(f_five_steps); }
U f_external BODY(S4)
U cbcc_external(U x) { return CALLS(f_external); }

// The 17th name in 64 tokens that is called, of a function that comes later.
static __attribute__((noinline)) U far BODY(S1)
static U f_seventeenth(U x);
U bbcc_seventeenth(U x) { return far(far(far(far(far(far(far(far(far(far(far(far(far(far(far(far(f_seventeenth(x))))))))))))))))); }
static U f_seventeenth BODY(S1)

// In a loop: 56.
static U f_ten_steps BODY(S8 S2)
U cbcc_ten_steps(U x, int n) { for (int i = 0; i < n; i++) { x = CALLS(f_ten_steps); } return x; }
static U f_eleven_steps BODY(S8 S2 S1)
U cccc_eleven_steps(U x, int n) { while (n-- > 0) { x = CALLS(f_eleven_steps); } return x; }
static U f_condition BODY(S8)
U cbcc_condition(U x) { int n = 0; while (f_condition(x) > 9u && n < 5) { x = x * 7u + f_condition(x) + f_condition(x + 1u) + f_condition(x + 2u) + f_condition(x + 3u) + f_condition(x + 4u); n++; } return x; }
static U f_step BODY(S8)
U cbcc_step(U x) { for (int n = 0; n < 5; n++, x = f_step(f_step(f_step(f_step(f_step(f_step(x))))))) { x += 3u; } return x; }
static U f_do BODY(S8)
U cbcc_do(U x) { int n = 0; do { x += 5u; } while (++n < 5 && f_do(f_do(f_do(f_do(f_do(f_do(x)))))) > 3u); return x; }
// Behind a loop and in a loop's first part it isn't in one.
#define SIX(f) f(f(f(f(f(f(x))))))
static U f_before BODY(S8)
U cccc_before(U x) { for (U i = SIX(f_before) & 3u; i < 5u; i++) { x += 3u; } return x; }
static U f_behind_for BODY(S8)
U cccc_behind_for(U x) { for (int i = 0; i < 5; i++) { x += 3u; } return SIX(f_behind_for); }
static U f_behind_while BODY(S8)
U cccc_behind_while(U x) { while (x < 3u) { x++; } return SIX(f_behind_while); }
static U f_behind_do BODY(S8)
U cccc_behind_do(U x) { do { x += 9u; } while (x < 5u); return SIX(f_behind_do); }

// A call that is left in the body counts as 12 rows more. These have 13 rows with one, 12 without, and 10 with one, and so many calls that
// they aren't a few.
static U f_call_after_two(U x) { S2 return far(x); }
U cccc_call_after_two(U x) { x = CALLS(f_call_after_two); return CALLS(f_call_after_two); }
static U f_two_steps BODY(S2)
U cbcc_two_steps(U x) { x = CALLS(f_two_steps); return CALLS(f_two_steps); }
static U f_call_after_one(U x) { S1 return far(x ^ 5u); }
U cbcc_call_after_one(U x) { x = CALLS(f_call_after_one); return CALLS(f_call_after_one); }
// In a loop: 29 rows with two calls, and 34.
static U f_two_calls_inside(U x) { S4 x = far(x); S1 return far(x); }
U cbcc_two_calls_inside(U x, int n) { while (n-- > 0) { x = CALLS(f_two_calls_inside); } return x; }
static U f_two_calls_more(U x) { S4 x = far(x); S2 return far(x); }
U cccc_two_calls_more(U x, int n) { while (n-- > 0) { x = CALLS(f_two_calls_more); } return x; }

// By what all calls together add: 100 rows, less the function itself if it is static. So 27 rows fit five times, but not six.
static U f_fits_five BODY(S4 S1)
U cbcc_fits_five(U x) { return f_fits_five(f_fits_five(f_fits_five(f_fits_five(f_fits_five(x))))); }
static U f_fits_not_six BODY(S4 S1)
U cccc_fits_not_six(U x) { return f_fits_not_six(f_fits_not_six(f_fits_not_six(f_fits_not_six(f_fits_not_six(f_fits_not_six(x)))))); }
U f_external_four BODY(S4 S1)
U cbcc_external_four(U x) { return f_external_four(f_external_four(f_external_four(f_external_four(x)))); }
U f_external_five BODY(S4 S1)
U cccc_external_five(U x) { return f_external_five(f_external_five(f_external_five(f_external_five(f_external_five(x))))); }
static U f_two_large BODY(S16 S2)
U cbcc_two_large(U x) { return f_two_large(f_two_large(x)); }
static U f_two_larger BODY(S16 S2 S1)
U cccc_two_larger(U x) { return f_two_larger(f_two_larger(x)); }
// Two calls don't make the code larger if the function is small enough. Then even -O1 takes it.
static U f_two_calls BODY(S2)
U bbcc_two_calls(U x) { return f_two_calls(f_two_calls(x)); }

// A static function's only call adds nothing, up to 96 rows. An external function has its own code as well.
static U f_once BODY(S16 S2)
U bbcc_once(U x) { return f_once(x); }
static U f_once_more BODY(S16 S2 S1)
U cccc_once_more(U x) { return f_once_more(x); }
U f_external_once BODY(S16 S2)
U cbcc_external_once(U x) { return f_external_once(x); }
// So has one that a table refers to.
static U f_in_table BODY(S16)
U (*const table[1])(U) = { f_in_table };
U cbcc_in_table(U x) { return f_in_table(x); }
// Where the code gets no larger, a call that is left doesn't count: these have 89 rows and that call.
static U f_once_calling(U x) { S16 S1 return far(x); }
U bbcc_once_calling(U x) { return f_once_calling(x); }
static U f_twice_calling(U x) { S16 S1 return far(x); }
U cccc_twice_calling(U x) { return f_twice_calling(f_twice_calling(x)); }

// `inline` counts for -fno-inline-functions.
static inline U f_hinted BODY(S4)
U cbcb_hinted(U x) { return CALLS(f_hinted); }
static U f_never_mind(U x) __attribute__((noinline));
static U f_never_mind BODY(S1)
U cccc_never_mind(U x) { return f_never_mind(x); }
static U f_always(U x) __attribute__((always_inline));
static U f_always BODY(S16)
U bbbb_always(U x) { return CALLS(f_always); }

// What it calls itself is in it. A function that is called in one that others take counts with each of them.
static U f_inner BODY(S1)
static U f_outer(U x) { return f_inner(x) + 1u; }
U cbcc_outer(U x) { return CALLS(f_outer); }
static U f_inside BODY(S8)
static inline __attribute__((always_inline)) U around(U x) { return f_inside(x) + 1u; }
U cccc_inside(U x) { return CALLS(around); }

// Through a pointer, only by the rows: nobody knows how many calls there will be.
static inline __attribute__((always_inline)) U through(U (*f)(U), U x) { return f(f(f(x))); }
static U f_passed BODY(S4)
U cbcc_passed(U x) { return through(f_passed, x); }
static U f_passed_large BODY(S8)
U cccc_passed_large(U x) { return through(f_passed_large, x); }
static U f_passed_too BODY(S8)
U cccc_passed_too(U x) { return through(f_passed_too, f_passed_too(x)); }
static U f_parentheses BODY(S8)
U cccc_parentheses(U x) { return (f_parentheses)((f_parentheses)((f_parentheses)(x))); }

// What always stays a call.
__attribute__((weak)) U f_weak BODY(S1)
U cccc_weak(U x) { return f_weak(x); }
#pragma weak f_pragma
U f_pragma BODY(S1)
U cccc_pragma(U x) { return f_pragma(x); }
static U f_variable(U x, ...) { va_list a; va_start(a, x); x += va_arg(a, U); va_end(a); return x; }
U cccc_variable(U x) { return f_variable(x, 5u); }
static U f_dots(U x, ...) { return x * 3u; }
U cccc_dots(U x) { return f_dots(x); }
// itself's call of f_leaf would come with its body.
static __attribute__((noinline)) U f_leaf BODY(S1)
static U itself(U x) { return x < 2u ? f_leaf(x) : itself(x - 1u) + itself(x - 2u); }
U bbbb_leaf(U x) { return itself(x % 9u); }
// With the other one's body it calls itself.
static U other(U x);
static U f_mutual(U x) { return x < 3u ? x : other(x - 1u); }
static U other(U x) { return f_mutual(x / 2u) + 1u; }
U cccc_mutual(U x) { return f_mutual(x); }
// This one doesn't: the other one is too large. Its first call is in there, before it is known what becomes of it.
static U larger(U x);
static U f_first_call(U x) { return larger(x >> 1) ^ 5u; }
static U larger(U x) { S8 S1 return x % 4u == 0u ? x : f_first_call(x); }
U larger_ones(U x) { return larger(larger(larger(larger(x)))); }
U bbcc_first_call(U x) { return f_first_call(x); }
static U f_twice(jmp_buf b) { return (U)_setjmp(b); }
U cccc_twice(U x) { jmp_buf b; return f_twice(b) + x; }
static __attribute__((target("avx2"))) U f_target BODY(S1)
U cccc_target(U x) { return f_target(x); }
static U f_static(U x) { static U n = 3; n += x; return n; }
U cccc_static(U x) { return f_static(x); }
static U f_name(U x) { return x + (U)__func__[2]; }
U cccc_name(U x) { return f_name(x); }
static U f_label(U x) { here:; return x + (U)(&&here != 0); }
U cccc_label(U x) { return f_label(x); }
static __attribute__((noipa)) U f_noipa BODY(S1)
U cccc_noipa(U x) { return f_noipa(x); }
static __attribute__((optnone)) U f_optnone BODY(S1)
U cccc_optnone(U x) { return f_optnone(x); }
// An inline definition that isn't external: a call may mean another unit's function (C17 6.7.4p7).
#ifdef OBJECT
inline U f_elsewhere BODY(S1)
U cccc_elsewhere(U x) { return f_elsewhere(x); }
#endif
// A cold one is taken where the code gets no larger.
static __attribute__((cold)) U f_cold BODY(S4)
U cccc_cold(U x) { return CALLS(f_cold); }
static __attribute__((cold)) U f_cold_small BODY(S1)
U bbcc_cold_small(U x) { return CALLS(f_cold_small); }

// Its objects: 1,024 bytes a function, and 4 times that for a caller's bodies. A body takes an object that another one has left if it is large
// enough.
__attribute__((noinline)) U sum(const unsigned char* p, U n) { U s = 0; for (U i = 0; i < n; i++) { s = s * 31u + p[i]; } return s; }
static U f_kilobyte(U x) { unsigned char b[1024]; memset(b, (int)x, sizeof(b)); return sum(b, sizeof(b)); }
U bbcc_kilobyte(U x) { return f_kilobyte(x) + f_kilobyte(x + 1u); }
static U f_more_bytes(U x) { unsigned char b[1040]; memset(b, (int)x, sizeof(b)); return sum(b, sizeof(b)); }
U cccc_more_bytes(U x) { return f_more_bytes(x); }
// The first five have 4,000 bytes together, and a sixth would have 4,950.
#define FILLED(name, size) static U name(U x) { unsigned char b[size]; memset(b, (int)x, size); return sum(b, size); }
FILLED(up_a, 700) FILLED(up_b, 750) FILLED(up_c, 800) FILLED(up_d, 850) FILLED(up_e, 900)
FILLED(f_fifth_larger, 900)
U bbcc_fifth_larger(U x) { return up_a(x) + up_b(x) + up_c(x) + up_d(x) + f_fifth_larger(x); }
FILLED(f_sixth_larger, 950)
U cccc_sixth_larger(U x) { return up_a(x) + up_b(x) + up_c(x) + up_d(x) + up_e(x) + f_sixth_larger(x); }
// All of these are in the first one's place.
FILLED(down_a, 1000) FILLED(down_b, 990) FILLED(down_c, 980) FILLED(down_d, 970)
FILLED(f_fifth_smaller, 960)
U bbcc_fifth_smaller(U x) { return down_a(x) + down_b(x) + down_c(x) + down_d(x) + f_fifth_smaller(x); }

// All bodies together count for that. Of 256 calls here, some stay.
static U f_many BODY(S4)
#define M(n) x = f_many(x) + n;
#define M8 M(1u) M(2u) M(3u) M(4u) M(5u) M(6u) M(7u) M(8u)
#define M64 M8 M8 M8 M8 M8 M8 M8 M8
U cccc_many(U x) { M64 M64 M64 M64 return x; }
static U f_fewer BODY(S4)
#undef M
#define M(n) x = f_fewer(x) + n;
U cbcc_fewer(U x) { M64 return x; }

// Bodies use the same objects one after the other.
typedef struct { unsigned long a, b, c; } Three;
static Three three(U x) { Three t = { x, x + 1u, x + 2u }; return t; }
static U sum_of_three(Three t) { return (U)(t.a + t.b * 3u + t.c * 5u); }
U frame_one(U x) { return sum_of_three(three(x)); }
#define T x += sum_of_three(three(x));
U frame_eight(U x) { T T T T T T T T return x; }

// With PLANTED the first two say the wrong thing, and the third one is missing. The gate has to notice both.
#ifdef PLANTED
static __attribute__((noinline)) U f_planted_call BODY(S1)
U bbcc_planted_call(U x) { return f_planted_call(x); }
static U f_planted_body BODY(S1)
U cccc_planted_body(U x) { return f_planted_body(x); }
#else
static __attribute__((noinline)) U f_left_out BODY(S1)
U cccc_left_out(U x) { return f_left_out(x); }
#endif

int main(void)
{
#define SHOW(call) printf("%s %u\n", #call, call)
    U x = 12345;
    SHOW(bbcc_one_step(x)); SHOW(cbcc_four_steps(x)); SHOW(cccc_five_steps(x)); SHOW(cbcc_external(x)); SHOW(bbcc_seventeenth(x)); SHOW(cbcc_ten_steps(x, 7)); SHOW(cccc_eleven_steps(x, 7));
    SHOW(cccc_call_after_two(x)); SHOW(cbcc_two_steps(x)); SHOW(cbcc_call_after_one(x)); SHOW(cbcc_two_calls_inside(x, 3)); SHOW(cccc_two_calls_more(x, 3));
    SHOW(cbcc_condition(x)); SHOW(cbcc_step(x)); SHOW(cbcc_do(x)); SHOW(cccc_before(x)); SHOW(cccc_behind_for(x)); SHOW(cccc_behind_while(x)); SHOW(cccc_behind_do(x)); SHOW(cbcc_fits_five(x)); SHOW(cccc_fits_not_six(x)); SHOW(cbcc_external_four(x));
    SHOW(cccc_external_five(x)); SHOW(cbcc_two_large(x)); SHOW(cccc_two_larger(x)); SHOW(bbcc_two_calls(x)); SHOW(bbcc_once(x)); SHOW(cccc_once_more(x));
    SHOW(cbcc_external_once(x)); SHOW(cbcc_in_table(x)); SHOW(table[0](x)); SHOW(bbcc_once_calling(x)); SHOW(cccc_twice_calling(x)); SHOW(cbcb_hinted(x)); SHOW(cccc_never_mind(x)); SHOW(bbbb_always(x));
    SHOW(cbcc_outer(x)); SHOW(cccc_inside(x)); SHOW(cbcc_passed(x)); SHOW(cccc_passed_large(x)); SHOW(cccc_passed_too(x)); SHOW(cccc_parentheses(x)); SHOW(cccc_weak(x)); SHOW(cccc_pragma(x)); SHOW(cccc_variable(x));
    SHOW(cccc_dots(x)); SHOW(bbbb_leaf(x)); SHOW(cccc_mutual(x)); SHOW(larger_ones(x)); SHOW(bbcc_first_call(x)); SHOW(cccc_twice(x)); SHOW(cccc_target(x)); SHOW(cccc_static(x)); SHOW(cccc_static(x)); SHOW(cccc_name(x)); SHOW(cccc_label(x)); SHOW(cccc_noipa(x)); SHOW(cccc_optnone(x));
    SHOW(cccc_cold(x)); SHOW(bbcc_cold_small(x)); SHOW(bbcc_kilobyte(x)); SHOW(cccc_more_bytes(x)); SHOW(bbcc_fifth_larger(x)); SHOW(cccc_sixth_larger(x)); SHOW(bbcc_fifth_smaller(x)); SHOW(cccc_many(x)); SHOW(cbcc_fewer(x));
    SHOW(frame_one(x)); SHOW(frame_eight(x));
    return 0;
}
