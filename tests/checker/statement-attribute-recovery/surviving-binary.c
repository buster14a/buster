int add(int x)
{
    [[mystery]] x + missing;
    return x;
}

int assign(int x)
{
    [[clang::nomerge]] x = missing;
    return x;
}

int return_add(int x)
{
    [[gnu::always_inline]] return x + missing;
}

int invalid_attribute(int x)
{
    [[clang::nomerge(1)]] x = missing;
    return x;
}
