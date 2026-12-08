// #4347: an object-like macro whose whole body is one string literal is expanded in the argument of a macro that
// stringizes it through another macro (X -> S_ -> #x), as clang does. The predefines __VERSION__, __clang_version__,
// __clang_literal_encoding__ and __clang_wide_literal_encoding__ are this case too; the test-tape path compiles with
// no predefines, so these fixtures give them the same shape under their own names (the real ones are checked against
// --no-tape on the driver).
#define S_(x) #x
#define X(x) S_(x)
#define F "s"
#define G u8"s"
#define H L"w"
#define A F(1)
#define F2 F
#define VERSION_FIXTURE "Clang 23.1.5"
#define CLANG_VERSION_FIXTURE "23.1.5 "
#define LITERAL_ENCODING_FIXTURE "UTF-8"
#define WIDE_LITERAL_ENCODING_FIXTURE "UTF-32"

static int same(const char* a, const char* b)
{
    while (*a != 0 && *a == *b)
    {
        a += 1;
        b += 1;
    }
    return *a == *b;
}

static const char plain[] = X(F);
static const char twice[] = X(F F);
static const char nested[] = X(F2);
static const char mixed[] = X(A F);

_Static_assert(sizeof(X(F)) == sizeof("\"s\""), "a string macro's expansion is stringized");
_Static_assert(sizeof(X(G)) == sizeof("u8\"s\""), "a u8 string macro's expansion is stringized");
_Static_assert(sizeof(X(H)) == sizeof("L\"w\""), "an L string macro's expansion is stringized");

long run(long x)
{
    long n = 0;
    n += same(plain, "\"s\"");
    n += same(twice, "\"s\" \"s\"");
    n += same(nested, "\"s\"");
    n += same(mixed, "\"s\"(1) \"s\"");
    n += same(X(G), "u8\"s\"");
    n += same(X(H), "L\"w\"");
    n += same(X(VERSION_FIXTURE), "\"Clang 23.1.5\"");
    n += same(X(CLANG_VERSION_FIXTURE), "\"23.1.5 \"");
    n += same(X(LITERAL_ENCODING_FIXTURE), "\"UTF-8\"");
    n += same(X(WIDE_LITERAL_ENCODING_FIXTURE), "\"UTF-32\"");
    return x + n;
}
