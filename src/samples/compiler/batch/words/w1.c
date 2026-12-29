#define __float128 int
#define _Float128 int
#define __complex__
#define __real__
#define __imag__ -
#define typeof(x) long
#define __builtin_signbit(x) 1
__float128 w1_a = 1;
_Float128 w1_b = 2;
double __complex__ w1_c = 3;
typeof(w1_a) w1_d = 4;
int w1(double x)
{
    return __real__ w1_a + (__imag__ w1_b) + __builtin_signbit(x);
}
