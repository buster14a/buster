// rint, rintf and __builtin_rint are const (clang's 'g', const but under strict floating-point exceptions): a call
// discarded is -Wunused-value (#4728).
double rint(double);
float rintf(float);
void f(double c, float d)
{
    rint(c);
    rintf(d);
    __builtin_rint(c);
}
