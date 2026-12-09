// __builtin_alloca isn't a call of alloca: the frame makes its room (#4253).
void g(char*);
void f(unsigned long n)
{
    g(__builtin_alloca(n));
}
