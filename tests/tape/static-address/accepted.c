struct Inner
{
    int x;
};
struct __attribute__((packed)) Packed
{
    char c;
    struct Inner in;
    int i;
    int a[2];
};
struct Packed packed = { 1, { 2 }, 3, { 4, 5 } };
void* erased = &packed.in.x;
char* bytes = (char*)&packed.in.x;
int array[3] = { 6, 7, 8 };
int* elements[2] = { array, &array[4] };

long run(long value)
{
    long result = value;
    result += packed.in.x;
    result += *(char*)&packed.i == 3;
    result += (long)&packed.i - (long)&packed == 5;
    result += packed.a[1];
    result += erased == (char*)&packed + 1;
    result += bytes == (char*)&packed + 1;
    result += (long)sizeof(array[5]);
    result += &array[3] == array + 3;
    result += elements[1] - elements[0] == 4;
    // A pointer's subscripts clang's -Warray-bounds leaves (#4461): a 64-bit ~0 wraps, a byte's element, a negative index.
    const int* const second = array + 1;
    const char* const bytes = (const char*)&array[2];
    result += second[0xffffffffffffffffUL] - array[0] + bytes[-sizeof(int)] - 7 + second[-1] - 6;
    return result;
}
