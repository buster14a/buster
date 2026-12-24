// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Tokens that touch (#6198): where `#` writes a blank between them (C17 6.10.3.2), and where the longest token ends (6.4p4).
// Digraphs are a byte longer than their brackets, neither a name nor an invalid number has a place, `...5` is an ellipsis and
// a 5, and `<<==` is `<<=` and `=`. operand_blanks_main.c prints every object, and the values suite compares clang's at every
// tile target from 16 to 80.

#define T(x) #x
#define X(x) T(x)
#define V(...) #__VA_ARGS__
#define N name
#define E

const char* const ob_text[] = {
    // Digraphs.
    T(<:<:), T(<: <:), T(<:a:>), T(<: a :>), T(a<:1:>), T(a <: 1 :>), T(<%x), T(<% x), T(x%>), T(x %>), T(<%%>), T(<% %>), T(<::>), T(<: :>), T(:>:>), T(%>%>),
    T(<%<:), T(%>+), T(%> +), T(+<%), T(+ <%), T(:>"s"), T(:> "s"), T(<:'c'), T(<: 'c'), T(<:u'c':>), T(<:L"w":>), T(<:07:>), T(<: 07), T(<:0x1f), T(<:4294967296),
    T(<:1.5), T(<: 1.5), T(<:.5), T(<:.5fx), T(<: .5fx), T(<:0x1g), T(<:/**/x), T(<:/**/+), T([<:), T([ <:), T({<%}%>), T(a<b:c>d), T(a%b), T(x<:N:>), X(<:N:>), X(N<%N%>),
    V(<:, z), V(:>, z), V(<%, z), V(%>, z), V(z,<:), V(z, <:), V(<: , z),
    // Splices beside them.
    T(<:\
a), T(<:\
 a), T(a\
<:), T(a \
<:), T(<\
:a), T(:\
>+),
    // Numbers that start with a dot, behind names and other tokens.
    T(a.5), T(a .5), T(a.5fx), T(a .5fx), T(a.5.5), T(a.5e+x), T(a.5i), T(a .5i), T(a.5q), T(a/**/.5fx), T(a\
.5fx), T(a\
 .5fx), T(int.5fx), T(N.5fx), X(N.5fx), T(a$.5fx), T(5 .5fx), T(0x1g .5fx), T("s".5fx), T('c'.5fx), T(+.5fx), T(+ .5fx), T(-.5i), T(@.5fx),
    T(a.5fx.b), T(a.5fx b.5fx), T(a.5fx+b.5fx), T(a.b.5fx), T(a.5fx"s"), T(a.5fx'c'), T(a.5fx@),
    // Dots.
    T(...5), T(... 5), T(a...5), T(a ...5), T(....5), T(.....5), T(......5), T(...5.5), T(..5), T(a..5), T(1...5), T(1 ...5), T(1....5), T(a....), T(. . .), T(...a), T(....a),
    // The longest operator.
    T(<<==), T(>>==), T(<<<=), T(>>>=), T(<<<), T(<<<<=), T(<<<<==), T(>>>>==), T(<<=<<=), T(<<===), T(<==), T(===), T(====), T(!==), T(+++), T(++++), T(+++=), T(--->), T(->>), T(->>=), T(->>>=),
    T(&&&), T(&&&&), T(&&=), T(|||), T(||=), T(^==), T(*==), T(/==), T(%==), T(<<= =), T(<< =), T(< <=), T(a<<==b), T(a<<<=b), T(->=), T(-=-), T(=-=), T(<=>), T(=<=), T(=>>=), T(=>>>=), T(:>>=), T(?:>>),
    // With empty macros and comments between.
    X(<:E:>), X(E<%E x), X(a E.5fx), X(+E+), X(+ E+),
};
const unsigned ob_text_count = sizeof ob_text / sizeof *ob_text;

enum
{
    A = 1,
};
#define FIVE 5
#define RANGE(low, high) low...high
int ob_ranges(int a)
{
    int result = 0;
    switch (a)
    {
        case A...5: result = 1; break;
        case 6 ...FIVE + 5: result = 2; break;
        case RANGE(A + 10, 20): result = 3; break;
        case (21)...30: result = 4; break;
        case (FIVE * 7)...0x28: result = 5; break;
        case 'A'...'Z': result = 6; break;
    }
    return result;
}

int ob_operators(int a, int b)
{
    int list<:2:> = <%a, b%>;
    a <<=b, a >>=1;
    a = a<<b|a>>b|a<<+b;
    a += a+++b;
    a -= b---a;
    a = a&&b||a>=b!=a<=b==!a;
    a ^= list<:0:>&-list<:1:>;
    a <<= +1;
    a = a <<-(-b);
    return a<b?a*=2:a>b?a%=7:b;
}
