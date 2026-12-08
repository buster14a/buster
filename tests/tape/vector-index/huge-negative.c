typedef int v4i __attribute__((vector_size(16)));

int f(const v4i* p)
{
    return (*p)[-0x4000000000000000L];
}

long run(long x)
{
    return x;
}
