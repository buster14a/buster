// __builtin_addressof of a bit-field leaves (#4253): clang's "address of
// bit-field requested".
struct B
{
    unsigned a : 3;
};
void f(struct B *p)
{
    __builtin_addressof(p->a);
}
