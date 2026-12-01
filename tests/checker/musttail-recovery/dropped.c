int unary(int x)
{
    [[clang::musttail(1)]] return -missing;
}

int expression(int x)
{
    [[clang::musttail(2)]] x = missing;
    return x;
}

int conditional(int x)
{
    [[clang::musttail(3)]] if (x) return -missing;
    return x;
}
