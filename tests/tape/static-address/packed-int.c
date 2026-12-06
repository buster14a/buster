struct __attribute__((packed)) Record
{
    char first;
    int value;
} record;
int* pointer = &record.value;
