typedef __float128 w4_wide;
w4_wide w4_a = 1;
typeof(w4_a) w4_b = 4;
int w4(int x)
{
    asm("" : "+r"(x));
    return x + __builtin_signbitf(1.0f) + __builtin_signbitl(1.0L);
}
