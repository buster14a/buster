#pragma clang diagnostic warning "-Wself-assign"
#pragma clang diagnostic warning "-Wparentheses"

enum { N = -1 };
int x[N];

int body(int condition)
{
    int x = 0;
    int y[] = 5;
    x = x;
    if (condition = 2)
        return sizeof y;
    return 1 / 0;
}
