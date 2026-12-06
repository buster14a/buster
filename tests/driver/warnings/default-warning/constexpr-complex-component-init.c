constexpr double _Complex parts = { 1, 2 };

int check_parts(void)
{
    return __real__ parts == 1 && __imag__ parts == 2;
}
