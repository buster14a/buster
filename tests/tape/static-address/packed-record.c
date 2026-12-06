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
struct Inner* record = &packed.in;
