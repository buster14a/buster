// __builtin_abs of an unsigned value is abs's -Wabsolute-value (#4253).
int f(unsigned x)
{
    return __builtin_abs(x);
}
