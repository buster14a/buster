int count;
struct Record { int variable[(1, count)]; int field; };
int discarded = (__builtin_offsetof(struct Record, field), 2);
int following[(3, 4)];
