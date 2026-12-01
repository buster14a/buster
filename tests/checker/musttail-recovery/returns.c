int target(int);

int repeated(int x)
{
    [[clang::musttail(1)]] return target(x);
    [[_Clang::__musttail__(2, 3)]] return target(x);
    __attribute__((__musttail__(4))) return target(x);
    return missing;
}

int later(int x)
{
    [[clang::musttail(5)]] return target(x);
    return other;
}
