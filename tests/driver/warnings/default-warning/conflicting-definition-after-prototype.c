int previous(int value);

long previous(long value, int unused_parameter)
{
    int unused_local;
    if (value = 2)
        return previous(1);
    value = value;
    return undeclared_value;
}

int later(int unused_parameter)
{
    int unused_local;
    return previous(2);
}
