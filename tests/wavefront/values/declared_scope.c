// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Variables that only their declaration defines, which the optimizer keeps as one value in every block (#5601): but not where
// a label lets control into their scope behind it. There the program reads them only when they have a value, which the
// compiler can't tell. Also names that hide others, and declarations in loops, whose value is another in each turn.
// declared_scope_main.c prints the results; the values suite builds it with clang.
long ds_seen(long x);

// A case enters the scope, and the read behind it is reached with a value from the declaration alone.
long ds_case(long n, long x)
{
    long total = 1;
    switch (n)
    {
        case 0:
        case 3:
        {
            const long kept = ds_seen(x) * 3;
            total += kept;
            if (n == 3)
            {
                break;
            }
        case 1:
            total = total * 7 + ds_seen(n);
            if (n == 0)
            {
                total += kept;
            }
            break;
        }
        default: total = ds_seen(total + x);
    }
    return total;
}

double ds_goto(long n, double x)
{
    double total = 0.5;
    if (n > 2)
    {
        goto inside;
    }
    {
        double kept = x * 1.25;
        long* const none = 0;
        total += kept;
    inside:
        total = total * 2 + (double)ds_seen(n);
        if (n <= 2)
        {
            total -= kept;
            total += none == 0 ? 1 : 2;
        }
    }
    return total;
}

// A label that only the scope's own rows jump to.
long ds_again(long n, long x)
{
    long total = 0;
    for (long i = 0; i < 3; i += 1)
    {
        const long step = ds_seen(x + i);
        long left = n;
    again:
        total = total * 5 + step;
        left -= 1;
        if (left > 0)
        {
            goto again;
        }
    }
    return total;
}

// A copy loop entered in the middle, with a declaration that each turn runs and one that only a turn from the top does.
long ds_device(const long* from, long count)
{
    long total = 0;
    long turn = 0;
    long at = 0;
    switch (count % 4)
    {
        case 0:
            do
            {
                const long first = from[at];
                total += first;
                at += 1;
                turn += 1;
        case 3:
                total = total * 3 + from[at];
                at += 1;
        case 2:;
                const long second = from[at] + 1;
                total = total * 3 + second;
                at += 1;
        case 1:
                total = total * 3 + from[at];
                at += 1;
                if (turn != 0 && at > 3)
                {
                    total += first;
                }
            } while (at < count);
    }
    return total;
}

// Names that hide others, in blocks that conditions and loops reach.
long ds_hidden(long n, long x)
{
    const long name = ds_seen(x);
    long total = name;
    for (long i = 0; i < n; i += 1)
    {
        const long name = i > 1 ? ds_seen(i) : x + i;
        if (name > 2)
        {
            const char name = (char)(i + 60);
            total = total * 2 + name;
        }
        total += name;
        while (total > 1000)
        {
            const long half = total / 2;
            total = half - (half > 700 ? name : 1);
        }
    }
    return total * 3 + name;
}

// Declarations whose first value comes from a choice, and whose addresses, constants and conversions the rows behind use.
double ds_first(const double* p, long n, float f)
{
    static const double table[4] = { 0.5, 1.5, 2.5, 3.5 };
    double total = 0;
    for (long i = 0; i < n; i += 1)
    {
        const double* const at = (i & 1) != 0 ? &p[i] : &table[i & 3];
        const long eight = 8;
        const float narrow = f > 1 ? f * 2 : (float)*at;
        const _Bool odd = (i & 1) != 0 && *at > 1;
        if (i != 2)
        {
            total += *at * (double)eight;
        }
        for (long j = 0; j < 2; j += 1)
        {
            total += odd ? narrow : at[0] + (double)(eight * j);
        }
    }
    return total;
}
