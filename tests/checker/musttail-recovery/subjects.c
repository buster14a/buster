int target(int);

int standard(int x)
{
    [[clang::musttail(1)]] target(x);
    [[clang::musttail(2)]];
    [[clang::musttail(3)]] if (x) return target(x);
    [[clang::musttail(4)]] { target(x); }
    return x;
}

int gnu(int x)
{
    __attribute__((musttail(1))) target(x);
    __attribute__((__musttail__(2))) if (x) return target(x);
    [[_Clang::__musttail__(3)]] target(x);
    return x;
}
