// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What a call's arguments are read for and in which order: lines, counters, strings beside `##`, and what a call drops. clang and gcc agree on
// each of them.

#define PP_O_BOTH(a, b) a, b
#define PP_O_LAST(a, b) b
#define PP_O_SWAP(a, b) b, a
#define PP_O_TURN(a, b, c) c, a, b
#define PP_O_ONE(a) a
#define PP_O_COUNTED(a, b) PP_O_TURN(b, a, __COUNTER__)

// Macros that lead to a __LINE__, one after another, in front of it.
#define PP_O_COMMA_LINE , __LINE__
#define PP_O_ALIAS PP_O_COMMA_LINE
#define PP_O_LINE __LINE__
#define PP_O_LINE_AGAIN PP_O_LINE

const int pp_order_lines[] = {
    PP_O_BOTH(__LINE__,
              __LINE__),
    PP_O_LAST(,
              __LINE__)
    PP_O_ALIAS,
    PP_O_LINE_AGAIN,
    PP_O_ONE(PP_O_LINE_AGAIN), PP_O_BOTH(PP_O_LINE_AGAIN, PP_O_ONE(PP_O_LINE)),
    __LINE__,
};
const unsigned pp_order_line_count = sizeof(pp_order_lines) / sizeof(pp_order_lines[0]);

const int pp_order_counts[] = {
    PP_O_SWAP(__COUNTER__, __COUNTER__),
    PP_O_TURN(__COUNTER__, __COUNTER__, __COUNTER__),
    PP_O_COUNTED(__COUNTER__, __COUNTER__),
    PP_O_SWAP(PP_O_ONE(__COUNTER__), PP_O_SWAP(__COUNTER__, __COUNTER__)),
};
const unsigned pp_order_count_count = sizeof(pp_order_counts) / sizeof(pp_order_counts[0]);

// `#` comes before `##`, so what is joined is a string.
#define PP_O_WIDE(x) L ## #x
#define PP_O_AFTER(a, b) #a ## b
#define PP_O_BEFORE(a, b) b ## #a
#define PP_O_STRINGS(a, b) #a ## b #b ## a
#define PP_O_VALUE(x) x

const int pp_order_wide[] = PP_O_WIDE(abc);
const int pp_order_wide_inside[] = PP_O_VALUE(PP_O_WIDE(PP_O_VALUE(1)));
const unsigned pp_order_long[] = PP_O_BEFORE(ab, U);
const char pp_order_after[] = PP_O_AFTER(abc, );
const char pp_order_before[] = PP_O_BEFORE(abcd, );
const char pp_order_utf8[] = PP_O_BEFORE(abcde, u8);
// glibc's __ASMNAME: a string of a parameter that an empty macro is given for, in a plan and at a call.
#define PP_O_NOTHING
#define PP_O_NOTHING_TOO PP_O_NOTHING
#define PP_O_STRING(x) #x
#define PP_O_NAMED(prefix, name) PP_O_STRING (prefix) name
#define PP_O_NAME(name) PP_O_NAMED (PP_O_NOTHING, name)
#define PP_O_NAME_TOO(name) PP_O_NAMED (PP_O_NOTHING_TOO, name) PP_O_STRING(PP_O_NOTHING)
const char pp_order_name[] = PP_O_NAME("abc") PP_O_NAMED(PP_O_NOTHING, "d") PP_O_NAME_TOO("e") PP_O_NAMED(PP_O_NOTHING 1, "f");
const unsigned pp_order_sizes[] = {
    sizeof(PP_O_WIDE(abc)), sizeof(PP_O_BEFORE(ab, U)), sizeof(PP_O_BEFORE(ab, u)), sizeof(PP_O_STRINGS(, )), sizeof(PP_O_VALUE(PP_O_STRINGS(, ))),
};

// An argument that the inner call drops stands in the text of the outer one, so its macros are replaced before the inner call is read: a
// `)` that one of them brings ends it.
#define PP_O_DROP(a) 7
#define PP_O_CLOSE )
#define PP_O_CLOSE_PLUS ) + (5
#define PP_O_HAND(x) (PP_O_DROP(x)
#define PP_O_HAND_ON(x) PP_O_HAND(x)
#define PP_O_HAND_BOTH(x, y) PP_O_DROP(x) + (PP_O_DROP(y)

const int pp_order_dropped[] = {
    PP_O_HAND(PP_O_CLOSE),
    PP_O_HAND_ON(PP_O_CLOSE),
    PP_O_HAND(1 PP_O_CLOSE + 2),
    PP_O_HAND(PP_O_CLOSE_PLUS)) + PP_O_HAND_BOTH(PP_O_CLOSE_PLUS, 3)),
    PP_O_ONE(PP_O_HAND(PP_O_CLOSE)),
};
const unsigned pp_order_dropped_count = sizeof(pp_order_dropped) / sizeof(pp_order_dropped[0]);

// The plan for PP_O_SUM's use by itself has replaced pp_o_open's call. Where pp_o_open's own text names PP_O_SUM, that call stays.
static int pp_o_twice(int x) { return 2 * x; }
static int pp_o_given(int x) { return x + 100; }
static int pp_o_open(int a, int (*f)(int)) { return f(a) * 10; }
#define PP_O_SUM 1 + PP_O_REST
#define PP_O_REST pp_o_open(2, pp_o_given))
#define pp_o_open(b, f) f(PP_O_SUM
#define pp_o_given(x) 4

int pp_order_inside(void)
{
    int alone = PP_O_SUM;
    int inside = pp_o_open(3, pp_o_twice);
    return alone * 10000 + inside;
}

// Macros that are the name of another one, each used for the first time and then again: the names on the way are hidden in what they lead to.
int pp_order_names(int pp_n_a, int pp_n_c)
{
#define pp_n_a pp_n_b
#define pp_n_b pp_n_a + 1
#define pp_n_c PP_N_D
#define PP_N_D PP_N_E
#define PP_N_E pp_n_c * 10
#define PP_N_CALL PP_N_MADE
#define PP_N_MADE(x) (x + 1000)
    int first = pp_n_a;
    int second = pp_n_a;
    int far = pp_n_c;
    int call = PP_N_CALL (far);
#undef pp_n_b
#define pp_n_b pp_n_a + 5
    return first * 100000 + second * 1000 + pp_n_a + PP_N_CALL(pp_n_c) + call;
#undef pp_n_a
#undef pp_n_b
#undef pp_n_c
}

// An argument that ends with the name of the macro that it comes from, behind a `##`: nothing replaces that name again.
#define PP_O_JOIN_(x, y) x##y
#define PP_O_JOIN(x, y) PP_O_JOIN_(x, y)
#define PP_O_TEXT_(x) #x
#define PP_O_TEXT(x) PP_O_TEXT_(x)
#define pp_o_own one pp_o_own
#define pp_o_ends(x) x pp_o_ends
const char pp_order_own[] = PP_O_TEXT(PP_O_JOIN(pp_o_own, pp_o_own) / PP_O_JOIN(to, pp_o_own) / PP_O_JOIN(to, pp_o_ends(2)) (3) / PP_O_JOIN(pp_o_own, ));

// __LINE__ through an argument's macro, in front of an #if that asks for its own line first.
#define PP_O_LINE __LINE__
#define PP_O_EACH(m) m(1) + m(2)
#define PP_O_WITH(x) x * PP_O_LINE
#line 100
const int pp_order_far[] = { PP_O_EACH(PP_O_WITH),
    PP_O_EACH(PP_O_WITH) };


#if PP_O_LINE != 104
#error "the line of an #if"
#endif
