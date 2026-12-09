// A block's array whose size `1 || g` only folds is variable, as clang's is: one with an initializer leaves (#4671).
int g;
long run(long x)
{
    long a[1 || g] = { 0 };
    return x + a[0];
}
