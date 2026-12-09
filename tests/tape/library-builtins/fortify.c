// __builtin_memcpy past its destination is memcpy's -Wfortify-source (#4253).
void f(const char* p)
{
    char b[2];
    __builtin_memcpy(b, p, 4);
    (void)b;
}
