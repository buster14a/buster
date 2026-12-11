// __builtin_alloca in a variable length array's scope leaves (#4253): the array's block-end restore of the
// stack pointer would give the alloca's room back with the array's.
void g(char*);
void f(long n)
{
    int v[n];
    g(__builtin_alloca(20));
    v[0] = 0;
}
