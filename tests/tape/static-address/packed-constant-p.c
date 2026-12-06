struct __attribute__((packed)) Packed
{
    char c;
    int i;
};
struct Packed packed;
int run(int value)
{
    return __builtin_constant_p(&packed.i) + value;
}
