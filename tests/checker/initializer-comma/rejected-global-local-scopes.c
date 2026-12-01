enum { N = -1 };
int x[N];

int outside(void)
{
    {
        int x = 1;
        (void)x;
    }
    return x[0];
}

int in_bound(void)
{
    int x[sizeof x];
    return sizeof x;
}

int nested(void)
{
    int a = 1, x[] = {0, 1};
    {
        int (*x)(void) = 0;
        (void)x;
    }
    return x[0] + a + 1 / 0;
}

int sibling(void)
{
    return 3 / 0;
}
