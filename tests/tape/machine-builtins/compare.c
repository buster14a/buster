// Quiet comparisons (#4253): __builtin_isgreater, isgreaterequal, isless, islessequal, islessgreater and isunordered
// of floats and doubles, a float beside a double, zeros of both signs, infinities and quiet NaNs, as values, as
// conditions and with operands that have effects, evaluated once in order.
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
static int order;
static double next(double x)
{
    order = order * 3 + 1;
    return x;
}
static int all(double x, double y)
{
    return __builtin_isgreater(x, y) | __builtin_isgreaterequal(x, y) << 1 | __builtin_isless(x, y) << 2 | __builtin_islessequal(x, y) << 3 |
           __builtin_islessgreater(x, y) << 4 | __builtin_isunordered(x, y) << 5;
}
static int allf(float x, float y)
{
    return __builtin_isgreater(x, y) | __builtin_isgreaterequal(x, y) << 1 | __builtin_isless(x, y) << 2 | __builtin_islessequal(x, y) << 3 |
           __builtin_islessgreater(x, y) << 4 | __builtin_isunordered(x, y) << 5;
}
long run(long n)
{
    const double values[] = { 0.0, -0.0, 1.5, -2.25, 1e300, -1e-310, __builtin_inf(), -__builtin_inf(), __builtin_nan("") };
    const int count = (int)(sizeof(values) / sizeof(values[0]));
    for (int i = 0; i < count; i += 1)
    {
        for (int j = 0; j < count; j += 1)
        {
            mix(all(values[i], values[(j + n) % count]));
            mix(allf((float)values[i], (float)values[j]));
            float f = (float)values[j];
            mix(__builtin_isless(f, values[i]) * 2 + __builtin_isgreater(values[i], f));
            if (__builtin_isunordered(values[i], values[j]))
            {
                mix(i * 100 + j);
            }
            else if (__builtin_islessequal(values[i], values[j]))
            {
                mix(j);
            }
        }
    }
    mix(__builtin_isgreater(next(2.0), next(1.0)) + order);
    mix(!__builtin_isless(next((double)n), 3.0) + order * 7);
    return (long)(h >> 1);
}
