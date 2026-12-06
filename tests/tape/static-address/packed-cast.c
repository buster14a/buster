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
long* wide = (long*)&packed.i;
