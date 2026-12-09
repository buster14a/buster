// __builtin_memset of a zero size is memset's -Wmemset-transposed-args (#4253).
void f(char* p)
{
    __builtin_memset(p, 1, 0);
}
