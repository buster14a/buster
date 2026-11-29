int value(void)
{
    return 1;
}

int call(void)
{
    return (&((void)0, value))();
}
