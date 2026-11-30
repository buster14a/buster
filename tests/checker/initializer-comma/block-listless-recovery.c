#pragma clang diagnostic warning "-Wself-assign"
#pragma clang diagnostic warning "-Wparentheses"

void rejected(void)
{
    goto nowhere;
}

int test(int n)
{
    int value = 0;
    int y[] = 5;
    value = value;
    if (n = 2)
        return sizeof y;
    return 1 / 0;
}
