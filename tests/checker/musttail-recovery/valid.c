int target(int);

int standard(int x)
{
    [[clang::musttail()]] return target(x);
}

int gnu(int x)
{
    __attribute__((__musttail__())) return target(x);
}

int aliases(int x)
{
    [[_Clang::__musttail__]] return target(x);
}
