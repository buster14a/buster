// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C23 `__VA_OPT__` in variadic macro replacement lists (#5599): an empty variable argument removes the parenthesized
// tokens, a non-empty one substitutes them, with parameters, `#`, `##`, `__VA_ARGS__` and surrounding whitespace
// processed as in the rest of the replacement list. The rows mirror the issue's logging macro and the standard
// boundaries: empty and comma-only variable arguments, a parameter inside and beside `__VA_OPT__`, pasting to an
// empty argument's placemarker, stringizing a parameter or argument, GNU named variadic parameters, spacing seen by
// a later stringize, use in #if and static expressions, and a discarded `__COUNTER__` taking no value.

#define VO_STR(...) #__VA_ARGS__
#define VO_XSTR(...) VO_STR(__VA_ARGS__)
#define VO_A 9
#define VO_B 8
#define VO_E
#define VO_ID(x) x

int vo_sink(const char* fmt, ...);

// The issue's logging macro: the comma appears only when the variable arguments are non-empty.
#define VO_LOG(fmt, ...) vo_sink(fmt __VA_OPT__(,) __VA_ARGS__)
int vo_logs(void)
{
    return VO_LOG("a %d %d", 1, 2) * 1000 + VO_LOG("plain") * 100 + VO_LOG("b %d", 7);
}

// Basic conditional content with fixed and variable arguments.
#define VO_F1(x, ...) __VA_OPT__([x])
#define VO_F2(x, ...) __VA_OPT__([__VA_ARGS__])
#define VO_F3(...) __VA_OPT__([__VA_ARGS__])
#define VO_F4(x, ...) __VA_OPT__(x)
#define VO_F5(x, ...) __VA_OPT__(x) x
#define VO_F6(x, ...) __VA_OPT__(#x)
#define VO_F7(x, ...) __VA_OPT__(x ## x)
#define VO_F8(x, ...) __VA_OPT__(x ## y)
#define VO_F9(x, ...) __VA_OPT__(VO_A x)
#define VO_F10(x, ...) __VA_OPT__(VO_A) x
#define VO_F11(a, ...) __VA_OPT__((a) + (a))
#define VO_DUP(...) __VA_OPT__(__VA_ARGS__ __VA_ARGS__)
#define VO_PRED(...) (1 __VA_OPT__(+ 40))

const char* const vo_strings[] = {
    VO_XSTR(VO_F1(1)),
    VO_XSTR(VO_F1(1, )),
    VO_XSTR(VO_F1(1, 2)),
    VO_XSTR(VO_F2(1)),
    VO_XSTR(VO_F2(1, )),
    VO_XSTR(VO_F2(1, 2, 3)),
    VO_XSTR(VO_F3()),
    VO_XSTR(VO_F3(/* comment */)),
    VO_XSTR(VO_F3(,)),
    VO_XSTR(VO_F3(1,)),
    VO_XSTR(VO_F4(VO_A)),
    VO_XSTR(VO_F4(VO_A, )),
    VO_XSTR(VO_F4(VO_A, 1)),
    VO_XSTR(VO_F5(1)),
    VO_XSTR(VO_F5(1, 2)),
    VO_XSTR(VO_F6(VO_A)),
    VO_XSTR(VO_F6(VO_A, 1)),
    VO_XSTR(VO_F7(x)),
    VO_XSTR(VO_F7(x, 1)),
    VO_XSTR(VO_F8(x)),
    VO_XSTR(VO_F8(x, 1)),
    VO_XSTR(VO_F9(1)),
    VO_XSTR(VO_F9(1, 2)),
    VO_XSTR(VO_F10(1)),
    VO_XSTR(VO_F10(1, 2)),
    VO_XSTR(VO_F11(2)),
    VO_XSTR(VO_F11(2, 1)),
    VO_XSTR(VO_F3(VO_E)),
    VO_XSTR(VO_F3(VO_ID(VO_E))),
    VO_XSTR(VO_F3(VO_E, 1)),
    VO_XSTR(VO_DUP()),
    VO_XSTR(VO_DUP(VO_E)),
    VO_XSTR(VO_DUP(1)),
};
const int vo_string_count = (int)(sizeof(vo_strings) / sizeof(vo_strings[0]));

// Pasting at the outside and inside of `__VA_OPT__`; an empty side pastes as a placemarker.
#define VO_P1(a, b, ...) a ## __VA_OPT__(b)
#define VO_P2(a, b, ...) __VA_OPT__(a) ## b
#define VO_P3(a, b, ...) a ## __VA_OPT__(b) ## c
#define VO_P4(a, b, ...) __VA_OPT__(a ## b)
#define VO_P5(a, b, ...) a ## __VA_OPT__(b ## c)
#define VO_P6(a, b, ...) __VA_OPT__(a) b
#define VO_P7(a, b, ...) a __VA_OPT__(b)
#define VO_P8(a, ...) __VA_OPT__(a) ## __VA_OPT__(b)
#define VO_P9(a, ...) a ## __VA_OPT__(b)
#define VO_P10(...) __VA_OPT__() x

const char* const vo_paste_strings[] = {
    VO_XSTR(VO_P1(x, VO_A, 1)),
    VO_XSTR(VO_P1(VO_A, VO_B, 1)),
    VO_XSTR(VO_P1(x, VO_A)),
    VO_XSTR(VO_P2(x, VO_A, 1)),
    VO_XSTR(VO_P2(VO_A, VO_B, 1)),
    VO_XSTR(VO_P2(x, VO_A)),
    VO_XSTR(VO_P2(VO_A, VO_B)),
    VO_XSTR(VO_P3(1, x, 2)),
    VO_XSTR(VO_P3(1, x)),
    VO_XSTR(VO_P4(x, VO_A, 1)),
    VO_XSTR(VO_P5(x, VO_A, 1)),
    VO_XSTR(VO_P6(VO_A, VO_B, 1)),
    VO_XSTR(VO_P7(VO_A, VO_B, 1)),
    VO_XSTR(VO_P8(1)),
    VO_XSTR(VO_P8(1, 2)),
    VO_XSTR(VO_P9(1, 2)),
    VO_XSTR(VO_P9(1)),
    VO_XSTR(VO_P9(x, VO_E)),
    VO_XSTR(VO_P10(1)),
    VO_XSTR(VO_P10()),
};
const int vo_paste_count = (int)(sizeof(vo_paste_strings) / sizeof(vo_paste_strings[0]));

// Whitespace before `__VA_OPT__` separates the preceding token from the first surviving token, including
// through an argument or macro that expands to nothing.
#define VO_S1(...) a __VA_OPT__(b)c
#define VO_S2(...) a __VA_OPT__(b) c
#define VO_S3(...) a __VA_OPT__()c
#define VO_S4(x, ...) a __VA_OPT__(x)c
#define VO_S5(x, ...) a __VA_OPT__(x) d
#define VO_S6(...) a __VA_OPT__(VO_E)c
#define VO_S7(...) a __VA_OPT__(VO_E)+c

const char* const vo_space_strings[] = {
    VO_XSTR(VO_S1(1)),
    VO_XSTR(VO_S1()),
    VO_XSTR(VO_S2(1)),
    VO_XSTR(VO_S2()),
    VO_XSTR(VO_S3(1)),
    VO_XSTR(VO_S3()),
    VO_XSTR(VO_S4(VO_E, 1)),
    VO_XSTR(VO_S4(VO_E)),
    VO_XSTR(VO_S5(VO_E, 1)),
    VO_XSTR(VO_S5(VO_E)),
    VO_XSTR(VO_S6(1)),
    VO_XSTR(VO_S7(1)),
};
const int vo_space_count = (int)(sizeof(vo_space_strings) / sizeof(vo_space_strings[0]));

// GNU `, ## __VA_ARGS__` beside `__VA_OPT__`, named variadic parameters, and nested calls.
#define VO_GNU(a, ...) a , ## __VA_ARGS__ __VA_OPT__(, z)
#define VO_NAMED(args...) __VA_OPT__([args])
#define VO_CALL(f, ...) f(__VA_OPT__(__VA_ARGS__))
#define VO_ARGS(...) __VA_OPT__(__VA_ARGS__)
#define VO_WRAP(x, ...) __VA_OPT__(VO_ARGS(x))

const char* const vo_mix_strings[] = {
    VO_XSTR(VO_GNU(1)),
    VO_XSTR(VO_GNU(1, 2, 3)),
    VO_XSTR(VO_NAMED()),
    VO_XSTR(VO_NAMED(1, 2)),
    VO_XSTR(VO_CALL(VO_ARGS, 1, 2)),
    VO_XSTR(VO_CALL(VO_ARGS)),
    VO_XSTR(VO_WRAP(1)),
    VO_XSTR(VO_WRAP(1, 2)),
};
const int vo_mix_count = (int)(sizeof(vo_mix_strings) / sizeof(vo_mix_strings[0]));

// Values, #if, and compile-time expressions.
#define VO_ADD(a, ...) ((a) __VA_OPT__(+ __VA_ARGS__))
#define VO_SEL(x, ...) ((x) __VA_OPT__(+ 100))
#define VO_ONE(a, ...) a __VA_OPT__(, __VA_ARGS__)
#if VO_ADD(1, 2) == 3 && VO_ADD(1) == 1 && VO_SEL(1, 0) == 101 && VO_SEL(1) == 1
int vo_if_ok = 1;
#else
#error VO_ADD or VO_SEL failed in #if
#endif
int vo_values[] = {
    VO_ADD(1),
    VO_ADD(1, 2),
    VO_ADD(1, 2 + 3),
    VO_SEL(1),
    VO_SEL(1, 0),
    VO_CALL(VO_ADD, 4, 5),
    VO_CALL(VO_ADD, 4),
};
int vo_one[] = { VO_ONE(1), VO_ONE(2, 3) };
int vo_pred[] = { VO_PRED(), VO_PRED(VO_E), VO_PRED(VO_ID(VO_E)), VO_PRED(1), VO_PRED(VO_E, 1) };
int vo_pred_count = (int)(sizeof(vo_pred) / sizeof(vo_pred[0]));

// A discarded `__VA_OPT__` content is not expanded; a retained one is.
#define VO_CTR(...) __VA_OPT__(__COUNTER__)
int vo_c0 = __COUNTER__;
int vo_c1 = 0 VO_CTR();
int vo_c2 = __COUNTER__;
int vo_c3 = VO_CTR(1) + 0;
int vo_c4 = __COUNTER__;
int vo_pc0 = __COUNTER__;
int vo_pc1 = VO_PRED(__COUNTER__);
int vo_pc2 = __COUNTER__;

// A parameter used in two retained places is macro-replaced once.
#define VO_TWICE(x, ...) ((x) __VA_OPT__(+ (x)))
int vo_twice = VO_TWICE(__COUNTER__, 1);
