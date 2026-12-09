// __builtin_memcpy's length as sizeof its pointer is memcpy's -Wsizeof-pointer-memaccess (#4253).
void f(char* d, const char* s)
{
    __builtin_memcpy(d, s, sizeof(d));
}
