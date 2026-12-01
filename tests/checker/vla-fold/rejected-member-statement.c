void check(int count)
{
    enum { Size = 3 };
    struct Record
    {
        int constant[({ const int k = Size; (1, k); })];
        int first[({ int k = count; (2, k); })];
        int nested[({
            struct Nested { int constant[({ const int k = Size; k; })]; };
            int k = sizeof(struct Nested);
            (3, k);
        })];
        int later[(4, 2)];
    };
    int following[(5, 2)];
    (void)following;
}
