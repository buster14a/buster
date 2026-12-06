struct Record
{
    char first;
    int value;
} __attribute__((packed)) record;
int* pointer = &record.value;
