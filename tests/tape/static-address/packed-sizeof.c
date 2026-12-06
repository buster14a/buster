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
long run(long value)
{
    return (long)sizeof(&packed.i) + value;
}
