// __builtin_clear_padding of a struct with a flexible array member leaves
// (#4253): clang's "has flexible array member, which is unsupported".
struct F
{
    int i;
    char c[];
};
void f(struct F *p)
{
    __builtin_clear_padding(p);
}
