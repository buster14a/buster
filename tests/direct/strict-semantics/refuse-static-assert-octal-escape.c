#define MESSAGE "\141"
int function(void)
{
    _Static_assert(1, "first " MESSAGE);
    return 0;
}
