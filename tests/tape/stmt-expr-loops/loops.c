// Loops inside statement expressions (#4243): while, do and for, with break and continue, each local to its statement
// expression, beside values of the expression around them that live across the loop. The counters and sums are the
// function's own locals, read after the statement expression.

static long mixed;

static void mix(long v)
{
    mixed = mixed * 1000003 + v;
}

static int weigh(int a, int b, int c)
{
    return a * 7 + b * 3 - c;
}

static int sums(int n)
{
    int i = 0;
    int total = 0;
    int r = n * 3 + ({
        while (i < n)
        {
            total += i * i;
            i += 1;
        }
        total;
    }) * 2;
    mix(i);
    mix(total);
    return r;
}

static int skips(int n)
{
    int i = 0;
    int odd = 0;
    int r = ({
        do
        {
            i += 1;
            if ((i & 1) == 0)
            {
                continue;
            }
            if (i > n)
            {
                break;
            }
            odd += i;
        } while (i < n * 2);
        odd;
    });
    mix(i);
    return r - n;
}

// A do's continue goes to its condition, which can end the loop there; a while's to its condition too.
static int tested(int n)
{
    int i = 0;
    int hits = 0;
    int r = ({
        do
        {
            i += 1;
            if (i % 3 == 0)
            {
                continue;
            }
            hits += i;
        } while (i < n);
        hits;
    });
    int j = 0;
    int evens = ({
        int s = 0;
        while (j < n)
        {
            j++;
            if (j & 1)
            {
                continue;
            }
            s += j;
        }
        s;
    });
    return r * 100 + i + evens * 7 + j * 1000;
}

// A call inside the loop, while the expression around it holds a value: the loop starts with that value out of its
// register, or the call's spill of it would be made again each time around.
static long called(int n)
{
    long base = n * 13 + 1;
    long r = base * 5 + ({
        long s = 0;
        for (int k = 0; k < n + 2; k++)
        {
            s += weigh(k, n, (int)base);
        }
        int j = 0;
        while (j < 3)
        {
            s ^= weigh(j, (int)s, n);
            j++;
        }
        s;
    }) - base;
    return r + base;
}

static int counted(int n)
{
    int last = -1;
    int r = 5 - ({
        int acc = 0;
        for (int k = 0; k < n; k += 1)
        {
            if (k == 2)
            {
                continue;
            }
            if (k * k > 40)
            {
                break;
            }
            acc += k;
            last = k;
        }
        acc;
    });
    mix(last);
    return r;
}

static int forever(int n)
{
    int steps = 0;
    int r = ({
        int v = n;
        for (;;)
        {
            if (v <= 1)
            {
                break;
            }
            v = (v & 1) != 0 ? v * 3 + 1 : v / 2;
            steps += 1;
        }
        steps;
    });
    return r;
}

static int nested(int n)
{
    int pairs = 0;
    int r = ({
        int i, j;
        for (i = 0; i < n; i++)
        {
            for (j = 0; j < n; j++)
            {
                if (j > i)
                {
                    break;
                }
                pairs += i ^ j;
            }
        }
        pairs + i + j;
    });
    return r;
}

static int stepless(int n)
{
    int i = 0;
    return ({
        int seen = 0;
        for (i = 1; i < n * 4;)
        {
            seen += i;
            i += 3;
        }
        while (mix(seen), seen > 1000)
        {
            seen -= 7;
        }
        seen;
    }) + i;
}

static int conditions(int n)
{
    int found = 0;
    if (({
        int k = 0;
        while (k < n && k * 5 < 17)
        {
            k++;
        }
        k;
    }) > 2)
    {
        found = 1;
    }
    return found + weigh(n, ({
        int t = 1;
        int m = n;
        do
        {
            t *= 2;
        } while (--m > 0);
        t;
    }), n + 1);
}

static long deep(int n)
{
    long a = n * 11;
    return a + ({
        long outer = 0;
        int i = 0;
        while (i < n)
        {
            outer += ({
                long inner = 0;
                for (int j = 0; j <= i; j++)
                {
                    inner += j;
                }
                inner;
            });
            i++;
        }
        outer;
    }) * a;
}

long run(long x)
{
    mixed = 0;
    for (int n = (int)(x & 7); n < (int)(x & 7) + 6; n += 1)
    {
        mix(sums(n));
        mix(skips(n));
        mix(tested(n));
        mix(called(n));
        mix(counted(n));
        mix(forever(n + 3));
        mix(nested(n));
        mix(stepless(n));
        mix(conditions(n));
        mix(deep(n));
    }
    return mixed;
}
