// A quiet comparison of two ints is clang's error; of an int and a double, a conversion the path leaves (#4253).
int f(int a, double b)
{
    return __builtin_isless(a, b);
}
