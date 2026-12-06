struct __attribute__((packed)) Record
{
    char first;
    long value;
} record;
long* pointer = &record.value;
