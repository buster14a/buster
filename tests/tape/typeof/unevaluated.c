// typeof's operand is not evaluated, nor __auto_type's initializer twice (#4249).
static long calls;

static long counted(long v)
{
    calls += 1;
    return v;
}

long run(long x)
{
    long i = x;
    __typeof__(counted(x)) a = 3;
    __typeof__(({ long t = counted(x); t; })) b = 4;
    long sized = (long)sizeof(__typeof__(counted(1) + 2));
    long cast = (__typeof__(counted(x)))x;
    __typeof__(i++) not_incremented = 7;        // an effect there, which clang doesn't question
    __typeof__(({ i += 50; i; })) nor_added = 8;
    long by_cast = (__typeof__(i--))2;
    __auto_type once = counted(x) + 1;
    long in_expression = ({ __auto_type again = counted(i) * 2; again; });
    return a + b + sized + cast + once + in_expression + calls * 1000 + i + not_incremented + nor_added + by_cast;
}
