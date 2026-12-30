// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The same uses of macros again and again, while names two, three and four levels below them get a definition, another one, and none. What a macro
// becomes is kept from one use to the next, which holds only as long as all of these names are as they were. A name that is no macro is a function.

static __attribute__((noinline)) int PP_N_DEEPER(int x, int y) { return 1000 * x + y; }
static __attribute__((noinline)) int PP_N_INNER(int x) { return 100 + x; }
static __attribute__((noinline)) int PP_N_CHANGED(int x) { return 200 - x; }
static __attribute__((noinline)) int PP_N_MIDDLE(int x) { return 7 * x; }
static __attribute__((noinline)) int PP_N_OUTER(int x) { return 3 - x; }

#define PP_N_OUTER(x) (PP_N_MIDDLE(x) * 3 + PP_N_MIDDLE(1))
#define PP_N_MIDDLE(x) (5 * PP_N_INNER(x))
#define PP_N_ALIAS PP_N_OUTER
#define PP_N_PLAIN (PP_N_MIDDLE(4) - PP_N_ALIAS(6))
#define PP_N_OTHER 1

int pp_nested_change(int* out)
{
    int n = 0;
    // PP_N_INNER is no macro yet.
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#define PP_N_INNER(x) (x + 1)
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    // A name that none of them depends on, and one that only an argument names.
#define PP_N_UNRELATED 2
#undef PP_N_UNRELATED
#define PP_N_UNRELATED 3
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_OTHER
#define PP_N_OTHER 4
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_INNER
#define PP_N_INNER(x) (x - 2)
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_INNER
#define PP_N_INNER PP_N_CHANGED
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    // One level more, which is no macro at first.
#undef PP_N_INNER
#define PP_N_INNER(x) PP_N_DEEPER(x, 1)
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#define PP_N_DEEPER(x, y) (y - x)
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_DEEPER
#define PP_N_DEEPER(...) (__VA_ARGS__)
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_DEEPER
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#pragma push_macro("PP_N_INNER")
#undef PP_N_INNER
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#define PP_N_INNER(x) (x * 11)
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#pragma pop_macro("PP_N_INNER")
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    // The names in the middle and on top.
#undef PP_N_MIDDLE
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#define PP_N_MIDDLE(...) (PP_N_INNER(__VA_ARGS__) - PP_N_INNER(0))
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_OUTER
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#define PP_N_OUTER(x) (PP_N_MIDDLE(x) - PP_N_MIDDLE(1))
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
#undef PP_N_ALIAS
#define PP_N_ALIAS PP_N_MIDDLE
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    out[n++] = PP_N_OUTER(2), out[n++] = PP_N_ALIAS(PP_N_OTHER), out[n++] = PP_N_PLAIN, out[n++] = PP_N_OUTER(PP_N_MIDDLE(3));
    return n;
}
