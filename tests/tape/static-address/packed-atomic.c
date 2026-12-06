struct __attribute__((packed)) Packed
{
    char c;
    int i;
};
struct Packed packed;
int object;
int run(int value)
{
    return __atomic_compare_exchange_n(&object, &packed.i, value, 0, 5, 5);
}
