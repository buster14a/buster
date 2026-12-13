// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An object-like macro that lists 24 calls of X, Y and Z, used twice with the three redefined in between. The
// engine keeps a macro's expansion and the names it depends on; this list's dependencies do not fit that list, and
// the second use must not be given the first use's expansion. main returns 0 when every entry was expanded with
// the definitions that held where it stood.
enum { K_n0 = 100, K_n1 = 101, K_n2 = 102, K_n3 = 103, K_n4 = 104, K_n5 = 105, K_n6 = 106, K_n7 = 107, K_n8 = 108, K_n9 = 109, K_n10 = 110, K_n11 = 111, K_n12 = 112, K_n13 = 113, K_n14 = 114, K_n15 = 115, K_n16 = 116, K_n17 = 117, K_n18 = 118, K_n19 = 119, K_n20 = 120, K_n21 = 121, K_n22 = 122, K_n23 = 123 };
#define LIST \
Y(n0, rule0, "")\
X(n1) \
X(n2) \
X(n3) \
X(n4) \
Y(n5, rule5, "")\
X(n6) \
Z(n7)\
X(n8) \
X(n9) \
Y(n10, rule10, "")\
X(n11) \
X(n12) \
X(n13) \
Z(n14)\
Y(n15, rule15, "")\
X(n16) \
X(n17) \
X(n18) \
X(n19) \
Y(n20, rule20, "")\
Z(n21)\
X(n22) \
X(n23)

static int kind_of(int t)
{
    int r = 0;
#define X(name) int name = K_##name;
#define Y(name, rule, expr) int name = K_##name;
#define Z(name) int name = K_##name;
    LIST
#undef X
#undef Y
#undef Z
    if (0) {}
#define X(name) else if (t == name) { r = 10; }
#define Y(name, rule, expr) else if (t == name) { r = 20; }
#define Z(name) else if (t == name) { r = 30; }
    LIST
#undef X
#undef Y
#undef Z
    return r;
}

int main(void)
{
    static const int expected[24] = { 20, 10, 10, 10, 10, 20, 10, 30, 10, 10, 20, 10, 10, 10, 30, 20, 10, 10, 10, 10, 20, 30, 10, 10 };
    int wrong = 0;
    for (int i = 0; i < 24; i += 1)
    {
        if (kind_of(100 + i) != expected[i]) wrong += 1;
    }
    return wrong;
}
