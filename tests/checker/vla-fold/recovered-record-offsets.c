int count;
struct Record
{
    int variable[(1, count)];
    int known;
};
enum
{
    Size = (2, sizeof(struct Record)),
    Offset = (3, __builtin_offsetof(struct Record, known)),
    Next,
    InvalidOffset = __builtin_offsetof(struct Record, variable),
};
int offset = __builtin_offsetof(struct Record, known);
int array[__builtin_offsetof(struct Record, known)];
_Static_assert(__builtin_offsetof(struct Record, known) == 0, "offset");
int later[(4, 2)];
