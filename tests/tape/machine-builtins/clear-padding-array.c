// __builtin_clear_padding of an array as written leaves (#4253): clang's
// argument must be a pointer, and an array isn't one.
struct S
{
    char c;
    int i;
};
void f(void)
{
    struct S b[2];
    __builtin_clear_padding(b);
}
