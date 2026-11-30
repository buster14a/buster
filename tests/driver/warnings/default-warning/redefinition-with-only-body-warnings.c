struct Incomplete;
struct Incomplete earlier(void) {}

int previous(int value)
{
    return value;
}

int previous(int unused_parameter)
{
    int unused_local;
    return 1 / 0;
}

int later(int unused_parameter)
{
    int unused_local;
    return 1;
}
