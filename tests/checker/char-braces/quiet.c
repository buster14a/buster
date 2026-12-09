// #4529: a same-width constant given to a char element directly inside braces written in the source is clang's
// exemption: the conversion's context is the list's `{`, a scalar's braces and a conditional's arms included.
struct Pair { signed char a, b; };
struct Inner { signed char c; };
struct Outer { struct Inner in; };
struct Single { signed char a; };

signed char list[] = { 1, 226 };
struct Single single = { 200 };
char plain[] = { 200 };
struct Pair braced[] = { { 1, 226 } };
signed char rows[2][2] = { { 1, 226 }, { 3, 4 } };
struct Outer nested = { { 226 } };
struct Pair designated[2] = { [1] = { .b = 226 } };
struct Outer member = { .in = { 226 } };
signed char scalar = { 226 };

int g(void);

int arms(int x)
{
    signed char t[] = { x ? 226 : 1 };
    return t[0];
}

int sum(void)
{
    signed char t[] = { (g(), 226) + 0 };
    return t[0];
}
