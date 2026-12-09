// A library builtin named but not called is clang's error (#4253).
void* f(void)
{
    return (void*)&__builtin_memset;
}
