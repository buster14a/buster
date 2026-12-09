// The unused value of a const builtin, __builtin_isgreater, is -Wunused-value (#4253).
void f(double a, double b)
{
    __builtin_isgreater(a, b);
}
