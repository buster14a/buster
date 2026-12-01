int target(int);

int invalid_value(int x)
{
    [[clang::musttail(1), clang::musttail]] return x;
}

int valid_value(int x)
{
    [[clang::musttail(2), clang::musttail]] return target(x);
}

int other_attribute(int x)
{
    [[clang::musttail(3), clang::nomerge(4)]] return target(x);
}

int separated(int x)
{
    [[clang::musttail(5)]] [[clang::musttail]] return target(x);
}
