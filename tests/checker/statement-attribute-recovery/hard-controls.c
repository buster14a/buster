int target(int);

int argument_attribute(int x)
{
    [[clang::nomerge(1)]] return x;
}

int deprecated_attribute(int x)
{
    [[deprecated]] return x;
}

int deprecated_call(int x)
{
    [[deprecated("old")]] return target(x);
}
