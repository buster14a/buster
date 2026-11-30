void check(int count)
{
    static int (*pointer)[(1, 2)];
    static int (*array[(1, 2)])[(3, 4)];
    static int (*fixed[2])[(3, 4)];
    static int (*runtime_inner[(1, 2)])[(3, count)];
    static int (*runtime_outer[(1, count)])[(3, 4)];
    (void)pointer;
    (void)array;
    (void)fixed;
    (void)runtime_inner;
    (void)runtime_outer;
}
