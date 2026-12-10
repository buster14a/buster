// cabs of a double and cabsf of a double _Complex: clang's -Wabsolute-value, a complex absolute value function's
// argument of the other kind or wider than its parameter (#4730).
double cabs(double _Complex);
float cabsf(float _Complex);
double f(double x)
{
    return cabs(x);
}
float g(double _Complex z)
{
    return cabsf(z);
}
