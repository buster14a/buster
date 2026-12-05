int tested(int n)
{
    int length = (n & 7) + 2;
    int bound = length;
    int result = 0;
    {
        struct S
        {
            int k;
        } first = { bound }, a[bound++], b[bound++];
        a[length - 1].k = first.k;
        b[length].k = a[length - 1].k + bound;
        result += (int)(sizeof a + sizeof b) + b[length].k;
    }
    {
        struct
        {
            struct
            {
                int k;
            } inner;
        } a[length];
        a[length - 1].inner.k = length;
        result += (int)sizeof a + a[length - 1].inner.k;
    }
    {
        union U
        {
            int k;
            long wide;
        } a[length];
        a[length - 1].wide = result;
        result += (int)sizeof a + (int)a[length - 1].wide;
    }
    {
        struct S
        {
            int k;
        } item = { length }, *a[length];
        a[length - 1] = &item;
        result += (int)sizeof a + a[length - 1]->k;
    }
    {
        typedef struct S
        {
            int k;
        } Row[bound++];
        Row a, b;
        a[length - 1].k = bound;
        b[0].k = a[length - 1].k;
        result += (int)(sizeof a + sizeof b) + b[0].k + bound;
    }
    {
        struct S
        {
            int k;
        } (*p)[bound++] = 0;
        result += (int)sizeof p + bound;
    }
    for (struct S
         {
             int k;
         } a[length], *p = a; p < a + length; p++)
    {
        p->k = (int)(p - a);
        result += p->k;
    }
    return result;
}
