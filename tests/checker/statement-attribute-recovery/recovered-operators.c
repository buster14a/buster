struct incomplete;
int value(int);
int effect(void);

int assigned_leading(int x)
{
    [[clang::nomerge(1)]] x = missing + 1;
    return x;
}

int assigned_name(int x)
{
    [[clang::nomerge(2)]] x = missing;
    return x;
}

int assigned_chain(int x)
{
    [[clang::nomerge(3)]] x = 1 + missing + 2;
    return x;
}

int returned_chain(int x)
{
    [[clang::nomerge(4)]] return 1 + missing + 2;
}

int assigned_shift(int x)
{
    [[clang::nomerge(5)]] x = 1 << missing + 2;
    return x;
}

int leading_product(int x)
{
    [[clang::nomerge(6)]] x + missing * 2;
    return x;
}

int comma_left(int x)
{
    [[clang::nomerge]] missing, x;
    return x;
}

int comma_right(int x)
{
    [[clang::nomerge]] x, missing;
    return x;
}

int kept_call(int x)
{
    [[clang::nomerge]] x = value(1) + missing;
    return x;
}

int lost_call(int x)
{
    [[clang::nomerge]] x = value(1) + missing + 2;
    return x;
}

int lost_inline_call(int x)
{
    [[clang::noinline]] x = -(effect() + missing);
    return x;
}

int incomplete_size(int x)
{
    [[clang::nomerge(7)]] return sizeof(struct incomplete);
}

int unmatched_selection(int x)
{
    [[clang::nomerge]] _Generic(x, float: 1);
    return x;
}

int implicit_call(int x)
{
    [[clang::nomerge]] declared_nowhere();
    return x;
}
