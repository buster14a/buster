void g(char*);
void f(void)
{
    g(__builtin_alloca_with_align(20, 24));
}
