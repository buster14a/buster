/* A bit-field divided or reduced by a 128-bit integer in place (#4742): the quotient and remainder by libgcc's calls, as
   a plain object's, stored back truncated to the field. */
struct B
{
    int m : 9;
    unsigned u : 9;
    long l : 40;
};

static struct B global = { -200, 300, -100000000000 };

int tested(int n)
{
    __int128 w = n + 7;
    unsigned __int128 uw = (unsigned)n + 5;
    struct B b = { -200 + n, 300 + n, -100000000000 - n };
    b.m %= w;
    b.u /= uw;
    b.l /= w;
    global.m /= w;
    global.u %= uw;
    global.l %= uw;
    return b.m * 7 + (int)b.u * 11 + (int)(b.l % 1000003) + global.m * 13 + (int)global.u * 17 + (int)(global.l % 1000) + n;
}
