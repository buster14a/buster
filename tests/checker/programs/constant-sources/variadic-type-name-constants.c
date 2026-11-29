enum { s = sizeof(int (*)(int, ...)) };
enum { t = _Alignof(int (*)(int, ...)) };
int a[sizeof(int (*)(int, ...))];
int b[] = { [sizeof(int (*)(int, ...))] = 1 };
int c[] = { [sizeof(int (*)(int, ...)) ... sizeof(int (*)(int, ...)) + 2] = 3 };
struct S { int b : sizeof(int (*)(int, ...)); };
static int pick(int r)
{
    switch (r)
    {
        case sizeof(int (*)(int, ...)) ... sizeof(int (*)(int, ...)) + 2: return 1;
        default: return 0;
    }
}

int tested(int n)
{
    struct S v = { n & 1 };
    int known = s == 8 && t == 8 && sizeof a / sizeof a[0] == 8 && sizeof b / sizeof b[0] == 9 && b[8] == 1 &&
                sizeof c / sizeof c[0] == 11 && c[8] == 3 && c[10] == 3 && c[7] == 0;
    return known * 1000 + v.b * 100 + pick(n) * 10 + pick(n + 3);
}
