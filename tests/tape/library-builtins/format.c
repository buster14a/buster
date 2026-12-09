// __builtin_printf's format is printf's: a string conversion of an int is -Wformat (#4253).
void f(int x)
{
    __builtin_printf("%s\n", x);
}
