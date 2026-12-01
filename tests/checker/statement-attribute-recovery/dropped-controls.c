int no_else(int x)
{
    [[mystery]] if (x) return -missing;
    return x;
}

int both_branches(int x)
{
    [[clang::nomerge]] if (x) return -missing; else return -other;
    return x;
}

int while_body(int x)
{
    [[gnu::always_inline]] while (x) return -missing;
    return x;
}

int for_body(int x)
{
    [[clang::nomerge(1)]] for (; x; --x) return -missing;
    return x;
}

int do_body(int x)
{
    [[deprecated("old")]] do return -missing; while (x);
    return x;
}

int for_condition(int x)
{
    [[clang::nomerge(1)]] for (; -missing; --x) return x;
    return x;
}
