int size(void)
{
    int values[] = { [3] = 5, 6 };
    _Static_assert(sizeof(values) == 5 * sizeof(int), "inferred bound");
    return sizeof(values);
}
