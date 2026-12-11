// __builtin_addressof of an rvalue leaves (#4253): clang's "cannot take the
// address of an rvalue".
void f(int x)
{
    __builtin_addressof(x + 1);
}
