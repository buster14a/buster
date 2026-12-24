// std: c++11 c++17 gnu++23
// __LINE__ behind other macros, at a line's end and in front of directives, and __has_include of a macro.
#define IMPL(n) n
#define LINE IMPL(__LINE__)
#define line LINE
#define direct __LINE__
#define direct2 direct
#define CASE(n) for (state = (n);;) case (n): break; else
#define YIELD CASE(__LINE__)
#ifndef yield
#define yield YIELD
#endif
int a = LINE
;
int b = line
;
int c = direct
;
int d = direct2
;
first;
yield
{
}
            // a comment that says yield

            yield /* yield */
            {
                line;
            }
#define X 1
yield
{
}
int x
yield
{
}
#if 1
yield { } /* one line */ yield { }
line
#endif
yield
{ }
direct2 line LINE direct /*
*/ direct2
"text" line
line
#undef X
line;

#define HEADER <stddef.h>
#define QUOTED "text-lines.cpp"
#define MISSING <no/such/header.h>
#define PATH(name) <name.h>
#if __has_include(HEADER) && __has_include(QUOTED) && !__has_include(MISSING) && __has_include(PATH(stdarg)) && !__has_include(PATH(nosuch))
right;
#else
wrong;
#endif
#if !__has_include(HEADER) || (defined(HEADER) && __has_include("no/such/header.h"))
wrong;
#elif __has_include(<stddef.h>)
right;
#endif
#include HEADER
#include PATH(stdarg)
offsetof(a, b) va_arg(c, d);
