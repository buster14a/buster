typedef unsigned __int128 U;
typedef __int128 S;

// A bit for each group of comparisons. The volatile objects supply runtime values with unequal high or low halves.
int direct_strictness_run(void)
{
    volatile U a = (U)1 << 64;
    volatile U b = (U)1 << 32;
    volatile U c = ((U)1 << 64) + 1;
    volatile S min = (S)((U)1 << 127);
    volatile U zero = (U)0;
    int bits = 0;
    if (a != b && a == ((U)1 << 64) && zero != a)
    {
        bits |= 1;
    }
    if (a > b && b < a && a >= b && b <= a)
    {
        bits |= 2;
    }
    if (a < c && !(a >= c) && c > a && !(c <= a))
    {
        bits |= 4;
    }
    if (min < -1 && min < (S)a && (U)min > a)
    {
        bits |= 8;
    }
    if (a && !zero && (_Bool)b && !(zero || !a))
    {
        bits |= 16;
    }
    if (a > 0 && 0 < b && zero <= 0 && 0 >= zero)
    {
        bits |= 32;
    }
    return bits;
}
