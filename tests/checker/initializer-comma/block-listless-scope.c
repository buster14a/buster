#pragma clang diagnostic warning "-Wunused-variable"

struct Incomplete;
struct Incomplete rejected(void) {}

int test(void)
{
    int y[] = 5;
    int unused;
    return 0;
}

int independent(void)
{
    int unused;
    return 0;
}
