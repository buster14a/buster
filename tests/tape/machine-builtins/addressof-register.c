// __builtin_addressof of a register variable leaves (#4253): clang's
// "address of register variable requested".
void f(void)
{
    register int x;
    __builtin_addressof(x);
}
