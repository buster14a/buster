struct Incomplete;
struct Incomplete earlier(void) {}

int previous(int value)
{
    return value;
}

int previous(int value)
{
    int unused_local;
    value = value;
    return undeclared_value;
}

int later(int unused_parameter)
{
    int unused_local;
    return previous();
}
