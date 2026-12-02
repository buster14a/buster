struct Record { int field; };

#if __STDC_VERSION__ < 202311L
int target();
#else
int target(int);
#endif

int pair(int, int);
int *pointer(int);
__attribute__((always_inline)) int other(int);

int rejected_cast(int x)
{
    [[clang::nomerge]] return target((struct Record)x);
}

int rejected_inline_call(int x)
{
    [[clang::noinline]] return other((struct Record)x);
}

int retained_call(int x)
{
    [[clang::nomerge]] return pair((struct Record)x, other(x));
}

int rejected_argument_count(int x)
{
    [[clang::nomerge]] return other(x, 2);
}

int pointer_index(int *p)
{
    [[clang::nomerge]] return (pointer(missing))[p];
}

int floating_index(double x)
{
    return pointer(missing)[x];
}

int integer_index(int x)
{
    [[clang::nomerge]] return pointer(missing)[x];
}

int recovered_index(int *p)
{
    [[clang::nomerge]] return p[pointer(missing)];
}

int explicit_index(int *p)
{
    return ((int)pointer(missing))[p];
}

int comma_value(int *p)
{
    return (pointer(missing), 1)[p];
}

int later_statement(void)
{
    return also_missing;
}
