_Static_assert(0, "first");
_Static_assert(0, "second");

void check(void)
{
    int array[2] = { 0, 0 };
    array[5] = 0;
    enum { Bound = (9, 1) };
    array[6] = 1;
}
