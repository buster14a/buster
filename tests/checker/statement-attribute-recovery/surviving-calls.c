int target(int);

int argument_error(int x)
{
    [[mystery]] target(missing);
    return x;
}

int return_argument_error(int x)
{
    [[clang::nomerge]] return target(missing);
}

int unary_argument_error(int x)
{
    [[gnu::always_inline]] target(-missing);
    return x;
}

int attribute_argument_error(int x)
{
    [[deprecated("old")]] target(missing);
    return x;
}

__attribute__((always_inline)) int inline_target(int);

int noinline_argument_error(void)
{
    [[clang::noinline]] return inline_target(missing);
}

int always_inline_argument_error(void)
{
    [[clang::always_inline]] return target(missing);
}

int builtin_argument_error(void)
{
    [[clang::nomerge]] return target(__builtin_expect);
}

int builtin_unary_argument(void)
{
    [[clang::nomerge]] return target(-__builtin_expect);
}
