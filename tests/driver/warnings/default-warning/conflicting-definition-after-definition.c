int previous(int value)
{
    return value;
}

long *previous(long *value, int unused_parameter)
{
    int unused_local;
    value = value;
    (void)previous(1);
    if (*value = 2)
        return value;
    return 5;
}

int later(void)
{
    return previous(2);
}
