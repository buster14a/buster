// A library builtin whose function is declared after its call (#4253): two symbols would spell memset.
void f(char* p)
{
    __builtin_memset(p, 0, 4);
}
void* memset(void* d, int c, unsigned long n);
