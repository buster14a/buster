int check(int count)
{
    struct Record
    {
        int runtime[({ int k = count; (1, 2); })];
        int constant[({ int k = 2; (2, 2); })];
        int local[({ int data[(3, count)]; (4, sizeof(data)); })];
    };
    int following[(5, 2)];
    return sizeof(following);
}
