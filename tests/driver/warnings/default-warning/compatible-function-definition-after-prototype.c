int previous(int value);

int previous(int unused_parameter)
{
    int unused_local;
    return 1;
}

int later(void)
{
    return previous(2);
}
