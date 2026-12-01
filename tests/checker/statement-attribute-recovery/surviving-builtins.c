int unknown_attribute(void)
{
    [[mystery]] return __builtin_expect;
}

int nomerge_attribute(void)
{
    [[clang::nomerge]] return __builtin_expect;
}

int inline_attribute(void)
{
    [[gnu::always_inline]] return __builtin_expect;
}

int argument_attribute(void)
{
    [[clang::nomerge(1)]] return __builtin_expect;
}

int deprecated_attribute(void)
{
    [[deprecated("old")]] return __builtin_expect;
}
