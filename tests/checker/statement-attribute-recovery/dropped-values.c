struct S { int member; };

int unary(int x)
{
    [[mystery]] return -missing;
    return x;
}

int aggregate_cast(int x)
{
    [[clang::nomerge]] return (struct S)x;
    return x;
}

int unknown_call(int x)
{
    [[gnu::always_inline]] missing_call();
    return x;
}

int builtin_value(int x)
{
    [[clang::nomerge(1)]] __builtin_expect;
    return x;
}

int deprecated_unary(int x)
{
    [[deprecated("old")]] return -missing;
    return x;
}
