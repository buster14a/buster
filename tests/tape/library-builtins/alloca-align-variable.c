// __builtin_alloca_with_align of an alignment that isn't a constant power of two leaves (#4253): clang's
// error (two shapes, one each: a variable alignment, and a constant that isn't a power of two).
void g(char*);
void f(long n)
{
    g(__builtin_alloca_with_align(20, (unsigned long)n));
}
