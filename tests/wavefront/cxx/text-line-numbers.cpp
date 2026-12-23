// std: c++11 gnu++17 c++23
// __LINE__ in macro calls over several lines. One that stands in the source has its own line, and one out of a macro's body
// the line where the call ends, as in clang.
#define ID(x) x
#define TWO(a, b) a b
#define BODY(x) TWO(x, __LINE__)
#define LINE __LINE__
#define LINE2 LINE
#define LINE3() __LINE__
#define PASTE2(a, b) a##b
#define PASTE(a, b) PASTE2(a, b)
#define NAME(a) PASTE(a, __LINE__)
#define TEXT2(a) #a
#define TEXT(a) TEXT2(a)
#define CALL LINE3
#define MANY(...) __VA_ARGS__ , __LINE__
#define EMPTY
#define KEEP(x) #x x
#define CHECK(c) ((c) ? 0 : __LINE__)

int a1 = ID(
    __LINE__);
int a2 = TWO(1 +,
    __LINE__);
int a3 = TWO(__LINE__,
    + 1);
int a4 = BODY(1 +
    );
int a5 = ID(ID(
    ID(
    __LINE__)));
int a6 = ID(
    TWO(1 +,
    __LINE__));
int a7 = ID(
    LINE +

    LINE2
    );
int a8 = ID(LINE3(

    ) + LINE3());
int a9 = ID(ID(LINE) + ID(
    LINE) + LINE3()
    + LINE3( )
    );
int NAME(
    b1_) = 1, NAME(b2_
    ) = 2;
int NAME(b3_) = 3, ID(NAME(
    b4_) = LINE
    );
const char *c1 = TEXT(LINE), *c2 = TEXT(TWO(LINE,
    LINE3()
    )), *c3 = TEXT(
    __LINE__
    LINE2);
int d1 = CALL(), d2 = CALL
    (
    ), d3 = CALL (

    );
int e1[] = { MANY(1, LINE,
    __LINE__, LINE3(),

    2), MANY(__LINE__), MANY(
    ) };
int f1 = CHECK(1), f2 = CHECK(LINE >
    0), f3 = CHECK(ID(CHECK(
    1)) > CHECK(2)
    );
int g1 = ID(/* a comment
    over lines */ __LINE__ + LINE // and another
    + LINE3(/*

    */) + __LINE__
    );
int h1 = ID(1 + \
    __LINE__ + LINE + \
    LINE3()), h2 = LINE3( \
    ), h3 = __LI\
NE__;
const char *i1 = KEEP(
    LINE; int i2 = __LINE__;
    int i3 = LINE3(
    ););
int j1 = EMPTY LINE EMPTY + EMPTY ID(EMPTY
    LINE EMPTY + __LINE__ == 0 ? 1 :
    LINE2) EMPTY + LINE;
#line 500 "other.cpp"
int k1 = ID(
    __LINE__ + LINE3(
    )), k2 = LINE;
#line 100 "conditions.cpp"
#if __LINE__ == 100 && \
    __LINE__ == 101 && LINE == 101
int l1;
#endif
#if LINE3( \
    ) == 105
int l2;
#endif
#if 1 \
    && LINE3() == 109
int l3;
#elif 1
int l4;
#endif
