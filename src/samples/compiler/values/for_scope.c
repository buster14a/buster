// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loop body block scope (#5596): a declaration in the body of a `for` or `while` statement with the loop variable's
// name is a distinct object. The loop variable still drives the condition and step, and is visible again after the
// body block ends; nested blocks and empty or non-braced bodies keep their own scope.
// The condition of a `do` stands behind the body and sees none of its names (#6202).
// for_scope_main.c prints every result; the values suite compares it with clang.

long fs_for_body_shadow(void)
{
    long n = 0;
    long rounds = 0;
    for (int i = 0; i < 3; i++)
    {
        int i = 50;
        n += i;
        if (++rounds > 10)
        {
            break;
        }
    }
    return n * 100 + rounds;
}

long fs_nested_blocks(void)
{
    long k = 0;
    for (int j = 0; j < 3; j++)
    {
        {
            int j = 7;
            k += j;
        }
    }
    return k;
}

long fs_while_body(void)
{
    long w = 0;
    int m = 0;
    while (m < 3)
    {
        int m2 = m;
        {
            int m = 9;
            w += m;
        }
        m = m2 + 1;
    }
    return w;
}

long fs_non_braced(void)
{
    long sum = 0;
    for (int i = 0; i < 4; i++)
    {
        sum += i;
    }
    for (int i = 0; i < 4; i++)
        sum += i * 10;
    for (int i = 0; i < 2; i++)
        ;
    return sum;
}

long fs_multiple_init(void)
{
    long sum = 0;
    for (int i = 0, j = 10; i < 4; i++, j--)
    {
        int i = 5;
        int j = 6;
        sum += i + j;
    }
    return sum;
}

long fs_break_continue(void)
{
    long total = 0;
    for (int i = 0; i < 5; i++)
    {
        int i = 100;
        if (i != 100)
        {
            continue;
        }
        if (total == 3)
        {
            break;
        }
        total += 1;
    }
    long k = 0;
    for (int i = 0; i < 4; i++)
    {
        if (i == 1)
        {
            continue;
        }
        int i = 9;
        k += i;
    }
    return total * 100 + k;
}

long fs_pointer_loop(void)
{
    char buf[4] = { 1, 2, 3, 0 };
    long sum = 0;
    for (char* p = buf; p < buf + 3; p++)
    {
        char* p = buf + 2;
        sum += *p;
    }
    return sum;
}

long fs_nested_for(void)
{
    long t = 0;
    for (int i = 0; i < 2; i++)
    {
        for (int i = 0; i < 3; i++)
        {
            int i = 4;
            t += i;
            if (i == 4)
            {
                break;
            }
        }
        t += i;
    }
    return t;
}

long fs_long_and_unsigned(void)
{
    unsigned long long total = 0;
    for (unsigned int u = 0; u < 3; u++)
    {
        unsigned int u = 100u;
        total += u;
    }
    for (long j = 0; j < 2; j++)
    {
        long j = 7;
        total += (unsigned long long)j;
    }
    return (long)total;
}

long fs_after_loop_scope(void)
{
    int i = 30;
    for (int i = 0; i < 2; i++)
    {
        int i = 4;
        (void)i;
    }
    return i;
}

// `__extension__` in front of the first part of a `for` can start an expression as well as a declaration.
long fs_extension(void)
{
    struct { int a, b; } pair = { 3, 4 };
    long n = 0;
    int i;
    int calls = 0;
    for (__extension__ (i = 0); i < 3; __extension__ i++)
    {
        n += i;
    }
    for (__extension__ __extension__ calls++; n < 5; n++)
        ;
    for (__extension__ pair, i = 7; i < 9; i++)
        for (__extension__({ calls += 10; }); calls < 13; calls++)
            if (n)
                for (__extension__ n += 5, i++; n < 40; n += pair.b)
                    ;
    return n * 10000 + i * 100 + calls;
}

enum
{
    FS_KIND = 95
};

struct fs_size
{
    char bytes[93];
};

// A variable of the body, which the condition reads and writes by the outer one's name.
long fs_do_variable(int n)
{
    long sum = 0;
    int x = 5;
    int i = 0;
    do
    {
        int x = 9;
        sum += x;
    } while (i++ < n && (sum += x));
    i = 0;
    do
    {
        int i = 40;
        sum += i;
    } while (++i < n);
    return sum * 10 + x;
}

long fs_do_enumerator_and_tag(int n)
{
    long sum = 0;
    int i = 0;
    do
    {
        enum
        {
            FS_KIND = 79
        };
        struct fs_size
        {
            char bytes[3];
        };
        sum += FS_KIND + (long)sizeof(struct fs_size);
    } while (i++ < n && (sum = sum * 3 + FS_KIND + (long)sizeof(struct fs_size)));
    return sum;
}

// `continue` jumps to the condition from inside of the body's scope, and an unbraced body has blocks of its own.
long fs_do_continue(int n)
{
    long sum = 0;
    int step = 1;
    int i = 0;
    do
    {
        const int step = 100;
        if (i == 1)
        {
            int i = 7;
            sum += i;
            continue;
        }
        sum += step;
    } while ((i += step) < n);
    do
        if (i)
        {
            int i = 3;
            sum += i;
        }
    while (i-- > 0);
    return sum * 10 + i;
}

long fs_do_nested(int n)
{
    long sum = 0;
    int a = 2;
    int b = 0;
    do
    {
        int b = 0;
        do
        {
            int a = 30;
            sum += a;
        } while ((b += a) < 5);
        sum += b * 1000;
    } while ((b += a) < n);
    return sum;
}
