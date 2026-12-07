int f(int *x)
{
    return __builtin_expect(1, x);
}
