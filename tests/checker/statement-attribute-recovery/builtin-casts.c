typedef void Void;
typedef int Integer;
typedef void* Pointer;

void expression_cast(void)
{
    [[clang::nomerge(1)]] (void)__builtin_expect;
}

void expression_typedef(void)
{
    [[clang::nomerge(1)]] (Void)__builtin_expect;
}

void return_cast(void)
{
    [[clang::nomerge(1)]] return (void)__builtin_expect;
}

Void return_typedef(void)
{
    [[clang::nomerge(1)]] return (Void)__builtin_expect;
}

void scalar_expression(void)
{
    [[clang::nomerge(1)]] (Integer)__builtin_expect;
}

Integer scalar_return(void)
{
    [[clang::nomerge(1)]] return (int)__builtin_expect;
}

void pointer_expression(void)
{
    [[clang::nomerge(1)]] (void*)__builtin_expect;
}

Pointer pointer_return(void)
{
    [[clang::nomerge(1)]] return (Pointer)__builtin_expect;
}

void nested_void(void)
{
    [[mystery]] ((Void)(void)__builtin_expect);
}

void nested_scalar(void)
{
    [[clang::nomerge(1)]] (Void)(int)__builtin_expect;
}

void missing_operand(void)
{
    [[clang::nomerge(1)]] (Void)missing;
}

int following_attributes(int value)
{
    [[deprecated(1)]] [[maybe_unused(missing)]] return value;
}
