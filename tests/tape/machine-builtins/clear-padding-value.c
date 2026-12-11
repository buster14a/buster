// __builtin_clear_padding of a value that isn't a pointer leaves (#4253).
void f(int x)
{
    __builtin_clear_padding(x + 1);
}
