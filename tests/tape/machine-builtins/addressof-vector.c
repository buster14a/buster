// __builtin_addressof of a vector element leaves (#4253): clang's "address
// of vector element requested".
typedef int vint __attribute__((vector_size(16)));
void f(vint *p)
{
    __builtin_addressof((*p)[1]);
}
