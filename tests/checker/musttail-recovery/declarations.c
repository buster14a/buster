__attribute__((musttail(1))) int global, sibling;
[[clang::musttail(2)]] int target(int);
void parameter(int x __attribute__((musttail(3))));
struct Record
{
    int value __attribute__((musttail(4)));
};

int local(int x)
{
    [[clang::musttail(5)]] int y = x;
    __attribute__((__musttail__(6))) int z = y;
label: __attribute__((musttail(7))) return z;
}
