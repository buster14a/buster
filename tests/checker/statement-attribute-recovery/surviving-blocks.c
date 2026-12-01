int block(int x)
{
    [[mystery]] { return -missing; }
    return x;
}

int then_block(int x)
{
    [[clang::nomerge]] if (x) { return -missing; }
    return x;
}

int while_block(int x)
{
    [[gnu::always_inline]] while (x) { return -missing; }
    return x;
}

int nested_block(int x)
{
    [[clang::nomerge(1)]] { { return -missing; } }
    return x;
}
