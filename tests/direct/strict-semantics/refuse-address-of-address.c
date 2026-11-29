// #3601 m45262: an address is already a pointer value, not an lvalue.
int object;
int **address(void)
{
    return & &object;
}
