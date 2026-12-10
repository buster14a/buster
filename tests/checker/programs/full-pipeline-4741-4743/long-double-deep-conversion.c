/* A double converted to long double where 16 or more long doubles are pending below it (#4741): the conversion's
   operand is in an XMM register, so the integer depths' table isn't read past its 15 entries. */
static long double deep(const double* d)
{
    return ((long double)d[19] * ((long double)d[19] + ((long double)d[18] * ((long double)d[18] + ((long double)d[17] * ((long double)d[17] + ((long double)d[16] * ((long double)d[16] + ((long double)d[15] * ((long double)d[15] + ((long double)d[14] * ((long double)d[14] + ((long double)d[13] * ((long double)d[13] + ((long double)d[12] * ((long double)d[12] + ((long double)d[11] * ((long double)d[11] + ((long double)d[10] * ((long double)d[10] + ((long double)d[9] * ((long double)d[9] + ((long double)d[8] * ((long double)d[8] + ((long double)d[7] * ((long double)d[7] + ((long double)d[6] * ((long double)d[6] + ((long double)d[5] * ((long double)d[5] + ((long double)d[4] * ((long double)d[4] + ((long double)d[3] * ((long double)d[3] + ((long double)d[2] * ((long double)d[2] + ((long double)d[1] * ((long double)d[1] + (long double)d[0]))))))))))))))))))))))))))))))))))))));
}

int tested(int n)
{
    double d[20];
    for (int i = 0; i < 20; i += 1)
    {
        d[i] = 1.0 + (double)((n + i) % 7) / 64.0;
    }
    const long double r = deep(d);
    return (int)(r / (r > 1e30L ? r / 1e6L : 1.0L)) + (int)(r != r);
}
