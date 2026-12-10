// Type names' variable length arrays and pointers to them (#4244): `sizeof(T[n])` evaluates its length,
// `sizeof(T (*)[n])` and `_Alignof(T[n])` do not, a cast to a pointer to a variable array evaluates its length
// where it stands, walking such a pointer (`p + i`, `p - q`, `p[i]`, `++`) strides by the length's slot, and
// `sizeof(*p)` reads that slot. Its result is clang's at -O0 (the harness's expected value).
struct Pair
{
    long first;
    long second;
};

static long type_names(long x)
{
    long total = 0;
    long n = x + 2;
    total += (long)sizeof(int[n]);
    total += (long)sizeof(int[n++]);
    total += n;
    total += (long)sizeof(int (*)[n++]);
    total += n;
    total += (long)_Alignof(int[n++]);
    total += (long)_Alignof(long (*)[n]);
    total += n;
    long a[32];
    for (long i = 0; i < 32; i++)
    {
        a[i] = i * 3;
    }
    long (*p)[n] = (void *)a;
    total += (long)sizeof(*p);
    total += (long)sizeof(p[1]);
    total += p[1][0];
    total += (*p)[2];
    long (*q)[n] = p + 2;
    total += (long)(q - p);
    total += (long)(p - q);
    p++;
    total += (*p)[0];
    p += 1;
    total += (*p)[1];
    p -= 2;
    total += (*p)[0];
    typedef long Row[n];
    Row *r = (void *)a;
    total += (long)sizeof(*r);
    total += r[1][2];
    total += ((long (*)[n])a)[1][1];
    total += (long)(((long (*)[n])a + 1) - ((long (*)[n])a));
    long m = n;
    total += ((long (*)[m++])a)[0][0];
    total += m;
    struct Pair pairs[16];
    for (long i = 0; i < 16; i++)
    {
        pairs[i].first = i;
        pairs[i].second = i * 2;
    }
    struct Pair (*pp)[n] = (void *)pairs;
    total += pp[1][0].second;
    total += (long)sizeof(*pp);
    total += (long)(pp + 1 - pp);
    return total;
}

long run(long x)
{
    return type_names(x);
}
