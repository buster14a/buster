int then_error(int x)
{
    [[mystery]] if (x) return -missing; else return 0;
}

int else_error(int x)
{
    [[clang::nomerge]] if (x) return 0; else return -missing;
}

int braced_errors(int x)
{
    [[gnu::always_inline]] if (x) { return -missing; } else { return -other; }
    return x;
}

int condition_error(int x)
{
    [[deprecated("old")]] if (missing) return x;
    return 0;
}

int for_initializer(int x)
{
    [[mystery]] for (-missing; x; --x) return x;
    return x;
}

int for_increment(int x)
{
    [[clang::nomerge]] for (; x; -missing) return x;
    return x;
}
