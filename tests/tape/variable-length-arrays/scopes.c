// Variable length arrays on the tape path (#4244): a block's objects in loops, given back at each block's end, at
// break and continue (also out of a switch inside one), beside calls with stack arguments; a function's own; sizeof of
// objects and of a typedef's type; a typedef evaluated once; parameters' sizes that their pointers don't keep; and gotos
// whose labels have the same arrays in scope.
static long sum(long n, long a[n])
{
    long s = 0;
    for (long i = 0; i < n; i++)
    {
        s += a[i];
    }
    return s;
}

static long first(int n, int a[static n])
{
    return a[0] + n;
}

static long many(long a, long b, long c, long d, long e, long f, long g, long h)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

static long loops(long x)
{
    long total = 0;
    for (long k = 1; k < x + 3; k++)
    {
        long a[k + 1];
        char c[k * 3];
        for (long i = 0; i <= k; i++)
        {
            a[i] = i * k;
        }
        c[0] = (char)k;
        total += sum(k + 1, a) + (long)sizeof a + (long)sizeof c + c[0];
        total += many(k, 1, 2, 3, 4, 5, a[0], a[k]);
        switch (k & 3)
        {
            case 1:
                total += 1;
                break;
            default:
                total += 2;
                break;
        }
        if (k == 4)
        {
            continue;
        }
        {
            int b[x];
            b[0] = 7;
            total += b[0] + (long)sizeof b;
            if (k == 6)
            {
                break;
            }
        }
    }
    return total;
}

static long typedefs(long x)
{
    long total = 0;
    long n = x + 2;
    typedef long Row[n++];
    Row r;
    for (long i = 0; i < x + 2; i++)
    {
        r[i] = i * 3;
    }
    total += sum(x + 2, r) + (long)sizeof(Row) + (long)sizeof r + n;
    int k[x];
    k[0] = 11;
    total += first((int)x, k);
    long count = 0;
again:
    count += 1;
    if (count < 5)
    {
        goto again;
    }
    for (long j = 0; j < 3; j++)
    {
        if (j == 2)
        {
            goto done;
        }
        char buffer[j + 5];
        buffer[0] = (char)j;
        total += buffer[0] + (long)sizeof buffer;
    }
done:
    return total + count;
}

// The stack pointer comes back: a thousand turns of a large array in a loop would pass the stack's 8 MB otherwise.
static long released(long x)
{
    long total = 0;
    for (long i = 0; i < 1000; i++)
    {
        char big[65536 + x];
        big[0] = (char)i;
        big[65535 + x] = (char)(i * 3);
        total += big[0] + big[65535 + x];
        if (i % 7 == 0)
        {
            continue;
        }
        total += 1;
    }
    return total;
}

// A floating sum cast to int is no integer constant: the array is variable, its size 3 at run time.
static long floating(long x)
{
    long a[(int)(1.0 + 2.0)];
    a[2] = x;
    return a[2] + (long)sizeof a;
}

long run(long x)
{
    return loops(x) * 1000003 + typedefs(x) * 1009 + released(x) + floating(x) * 7;
}
