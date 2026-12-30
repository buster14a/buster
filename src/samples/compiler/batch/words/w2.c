__float128 w2_a = 1;
_Float128 w2_b = 2;
double __complex__ w2_c = 3;
typeof(w2_a) w2_d = 4;
int w2(double x)
{
    return (int)__real__ w2_c + (int)__imag__ w2_c + __builtin_signbit(x);
}
