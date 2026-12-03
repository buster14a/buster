struct Record { int present; } record;

typedef int Ordinary[2];
typedef __typeof__((Ordinary){1, 2}) Checked;
_Static_assert(sizeof(Checked) == sizeof(Ordinary), "the valid compound keeps its array type");

int valid(Checked *data)
{
    return (*data)[0];
}

#ifndef VALID_ONLY
typedef int Array[record.absent];
__typeof__((Array){1, 2}) values;
__typeof__((Array *){0}) pointer;
__typeof__(((Array){1})) grouped;
__typeof__((Array){1}) initialized = 1;
extern __typeof__((Array){1}) declaration;
typedef __typeof__((Array){1}) Alias;
Alias local;

__typeof__((Array){missing_item}) rejected;
int use_rejected = rejected;
__typeof__((Array){missing_left, missing_right}) rejected_items;
__typeof__((Array){1} + 1) rejected_sum;
__typeof__(1 + (Array){1}) rejected_reverse_sum;
int use_rejected_sum = rejected_sum;
int independent = missing_after;

void block(void)
{
    __typeof__((Array){1}) block_local;
    int other = missing_in_block;
    (void)block_local;
    (void)other;
}
#endif
