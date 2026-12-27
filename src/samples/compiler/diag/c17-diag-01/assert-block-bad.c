int f(int x)
{
    _Static_assert(-7 / 2 == -4, "integer division truncates toward zero");
    return x;
}
