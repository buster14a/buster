long run(long x)
{
    long y = x - 2;
    long a = (x + !y) ? x : y;
    long b = x ^ !y ? x : y;
    long c = x * -(y == 1) ? x : y;
    long d = x + (long)!y ? x : y;
    long e = x && y + !y ? x : y;
    long f = (x | (y < 2)) ? 7 : 11;
    return a + 10 * b + 100 * c + 1000 * d + 10000 * e + 100000 * f;
}
