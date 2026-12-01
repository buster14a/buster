typedef int Vector __attribute__((vector_size(16)));

Vector check(Vector value)
{
    int array[2] = { 0, 0 };
    array[5] = 0;
    enum { Bound = (9, 1) };
    Vector result = __builtin_ia32_pshufd(value, 256);
    array[6] = 1;
    return result;
}
