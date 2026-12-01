int mixed_warnings(int x)
{
    [[mystery, clang::nomerge, gnu::always_inline]] { return -missing; }
    return x;
}

int separated_warnings(int x)
{
    [[clang::nomerge]] [[mystery]] if (x) return -missing; else return 0;
}

int mixed_errors(int x)
{
    [[clang::nomerge(1), deprecated("old"), mystery]] x = missing;
    return x;
}

int leading_warning(int x)
{
    [[mystery, clang::nomerge(1), deprecated("old")]] x = missing;
    return x;
}

int deferred_warnings(int x)
{
    [[clang::nomerge]] [[mystery]] [[gnu::always_inline]]
        return _Generic(x, int: x + 1);
}

int nested_warnings(int x)
{
    [[mystery]] if (x) [[clang::nomerge]] [[gnu::always_inline]] return x;
    return 0;
}

int branch_hint_order(int x)
{
    if (x) [[clang::likely]] return 1;
    else [[clang::likely, mystery, gnu::always_inline]] return 2;
}
