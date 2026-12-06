struct Inner
{
    int x;
};
struct __attribute__((packed)) Packed
{
    char c;
    struct Inner in;
    int i;
    int* q;
};
struct Packed packed;
extern int variadic(int, ...);
long run(long value)
{
    return variadic(1, &packed.in.x) + value;
}
