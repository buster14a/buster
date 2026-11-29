int value(void)
{
    return 7;
}

int call(void)
{
    int (*function)(void) = &value;
    return function();
}

int indirect(int (*function)(void))
{
    return (&*function)();
}

int comma(void)
{
    return ((void)0, value)();
}
