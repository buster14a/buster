// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// GNU's `, ## __VA_ARGS__` and `, ##a` with a non-empty argument take the white space before the argument from the
// argument's first token, as clang, gcc and --no-tape do (#4352): the body's space before __VA_ARGS__ does not reach it.

#define S(...) #__VA_ARGS__
#define XS(...) S(__VA_ARGS__)
#define E
#define G(f, ...) f(0, ## __VA_ARGS__)
#define G2(f, a...) f(0, ##a)
#define G4(x, ...) S(x, ## __VA_ARGS__ !)
#define G5(...) S(< , ## __VA_ARGS__ >)

static long same(const char* a, const char* b)
{
    long i = 0;
    while (a[i] != '\0' && a[i] == b[i])
    {
        i += 1;
    }
    return a[i] != b[i];
}

long run(long x)
{
    long bad = 0;
    bad += same(XS(G(f,E)), "f(0,)");
    bad += same(XS(G2(f, a b)), "f(0, a b)");
    bad += same(XS(G2(f,  a ,  b )), "f(0, a , b)");
    bad += same(G4(1,E), "1,E !");
    bad += same(G5(a), "< ,a >");
    bad += same(G5(a,b), "< ,a,b >");
    bad += same(G5(E), "< ,E >");
    return x + bad;
}
