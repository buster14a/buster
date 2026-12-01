#pragma clang diagnostic warning "-Wself-assign"

struct incomplete;
struct incomplete x;

int shadow(void)
{
    int x = 0;
    x = x;
    return x / 0;
}
