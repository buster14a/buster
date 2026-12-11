// __builtin_clear_padding of a void pointer leaves (#4253): clang's
// "variable has incomplete type 'void'".
struct S
{
    char c;
    int i;
};
void f(void *p)
{
    __builtin_clear_padding(p);
}
