// __builtin_clear_padding of a pointer to a const type leaves (#4253):
// clang's "read-only variable is not assignable".
struct S
{
    char c;
    int i;
};
void f(const struct S *p)
{
    __builtin_clear_padding(p);
}
