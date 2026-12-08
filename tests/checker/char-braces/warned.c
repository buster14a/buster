// #4529: clang's -Wconstant-conversion exempts a same-width constant given to a char target only when its context is a
// `{` written in the source. An elided brace's implicit list starts at its first element, a multi-level designator's at
// the designator (an anonymous member's too), and a comma's right operand is checked at the comma.
struct Pair { signed char a, b; };
struct Inner { signed char c; };
struct Outer { struct Inner in; };
struct Anonymous { struct { signed char x; }; };

struct Pair elided[] = { 1, 226 };
signed char matrix[2][2] = { 1, 226, 3, 4 };
struct Outer nested = { 226 };
struct Anonymous anonymous = { 200 };
struct Pair designated[2] = { [1].b = 226 };
struct Outer member = { .in.c = 226 };
struct Outer member_elided = { .in = 226 };
signed char cell[2][2] = { [1][1] = 226 };
struct Anonymous anonymous_designated = { .x = 200 };
static const signed char rows[2][3] = { 200, 1, 2, 201 };
signed char scalar = 200;

int g(void);

int local(int x)
{
    struct Pair pairs[] = { x, 226 };
    return pairs[0].b;
}

int literal(void)
{
    struct Pair* p = (struct Pair[]){ 1, 226 };
    return p->b;
}

int comma(void)
{
    signed char t[] = { (g(), 226) };
    signed char u[] = { ((g(), 227)) };
    return t[0] + u[0];
}
