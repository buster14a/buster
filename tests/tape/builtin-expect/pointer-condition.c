int f(int *x)
{
    if (__builtin_expect(x, 0))
    {
        return 1;
    }
    return 0;
}
