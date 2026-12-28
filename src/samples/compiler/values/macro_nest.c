// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Function-like invocations nested in each other's arguments (#5378): each argument is fully macro-replaced before
// it is substituted (C17 6.10.3.1), so a call nested d deep needs d prescans at once. The wavefront kept 16 of them
// and copied a deeper argument unexpanded; the rescan then found it under the outer macro's hide set and left the
// inner calls unexpanded, so the object called an undefined F. Depths 17, 18 and 19 straddle that limit. The
// parenthesized macros stay below 256 nested parentheses (#5373). The nests were written by a loop, with line breaks
// inside the arguments; comments give clang's values.

#define F(x) (x + 1)
#define P(x) x + 1
#define H(x) F(x)
#define A(x, y) (y * 2 + x)
#define V(...) (__VA_ARGS__ + 1)

// A self-referential function-like macro: every inner G stays the function after its own expansion.
static int G(int v) { return v * 2; }
#define G(x) (G(x) + 1)

// A self-referential object-like macro inside the nest.
static int v = 5;
#define v (v + 1)

// __COUNTER__ in a nest deeper than the expander's first frames: an expansion that needs more is run again, and must
// take the same values, in clang's order, and leave the next ones to what follows.
#define C(x) (x * 2 + __COUNTER__)

static int mn_f17(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))));
}

static int mn_f18(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0))))))))))))))))));
}

static int mn_f19(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))))));
}

static int mn_f64(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(0))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))));
}

static int mn_f200(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    0))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))
    ))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))));
}

static int mn_p400(void)
{
    return P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(P(
    0))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))
    ))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))
    ))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))
    ))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))));
}

static int mn_h40(void)
{
    return H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(
    H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(H(
    0))))))))))))))))))))))))))))))))))))))));
}

static int mn_g20(void)
{
    return G(G(G(G(G(G(G(G(G(G(G(G(G(G(G(G(G(G(G(G(
    0))))))))))))))))))));
}

static int mn_v20(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    v))))))))))))))))))));
}

static int mn_a24(void)
{
    return A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, A(1, 
    A(1, A(1, A(1, A(1, 0))))))))))))))))))))))));
}

static int mn_va24(void)
{
    return V(V(V(V(V(V(V(V(V(V(V(V(V(V(V(V(V(V(V(V(
    V(V(V(V(0))))))))))))))))))))))));
}

static int mn_k20(void)
{
    return F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(
    __COUNTER__))))))))))))))))))));
}

static int mn_c20(void)
{
    return C(C(C(C(C(C(C(C(C(C(C(C(C(C(C(C(C(C(C(C(
    1))))))))))))))))))));
}

static int mn_cnext(void)
{
    return __COUNTER__;
}

// The same nests in #if, true and false (#5378): an #if line is expanded by the same expander, and before the fix
// gave a wrong condition from 17 levels, silently.
static int mn_if_bits(void)
{
    int r = 0;
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))) == 16
    r |= 1 << 0;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))) != 16
    r |= 1 << 1;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0))))))))))))))))) == 17
    r |= 1 << 2;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0))))))))))))))))) != 17
    r |= 1 << 3;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))))) == 18
    r |= 1 << 4;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))))) != 18
    r |= 1 << 5;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))) == 64
    r |= 1 << 6;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(0)))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))) != 64
    r |= 1 << 7;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    0))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))) \
    )))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))) \
    ) == 200
    r |= 1 << 8;
#endif
#if F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F(F( \
    0))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))) \
    )))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))) \
    ) != 200
    r |= 1 << 9;
#endif
    return r;
}

// A body whose parentheses don't match divides the call that it is handed to (#6207). It is the only such macro in this file, and the
// first one in a unit has its plans look for more, so pp_tmpl.c, which begins with a macro that is one parenthesis, can't show this.
#define SPLIT 3) + (4
#define SPLIT_CALL() 3) + (4
#define HAND(x) C2(x)
#define C2(x) (x * 2)
#define FIXED() C2(SPLIT_CALL())

int macro_nest_values(int* out)
{
    int n = 0;
    out[n++] = mn_f17();      // 17
    out[n++] = mn_f18();      // 18
    out[n++] = mn_f19();      // 19
    out[n++] = mn_f64();      // 64
    out[n++] = mn_f200();     // 200
    out[n++] = mn_p400();     // 400
    out[n++] = mn_h40();      // 40
    out[n++] = mn_g20();      // 1048575
    out[n++] = mn_v20();      // 26
    out[n++] = mn_a24();      // 16777215
    out[n++] = mn_va24();     // 24
    out[n++] = mn_k20();      // 20
    out[n++] = mn_c20();      // 3145706
    out[n++] = mn_cnext();    // 21
    out[n++] = mn_if_bits();  // 341
    out[n++] = HAND(SPLIT);   // 10
    out[n++] = FIXED();       // 11
    return n;
}
