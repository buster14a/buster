int array[3];
int* first = &array[0];
int* last = &array[2];
int* end = &array[3];
int* reverse = &3[array];
int matrix[2][2];
int* inner_end = &matrix[0][2];
int (*outer_end)[2] = &matrix[2];
struct Record
{
    int array[2];
    int after;
} record;
int* member_end = &record.array[2];
struct __attribute__((packed)) Packed
{
    char first;
    int value;
} packed;
char* byte = &packed.first;
void* erased = &packed.value;
int* selected = 1 ? array : &array[4];
int* other = 0 ? &array[-1] : array;

long run(long value)
{
    long result = value;
    result += first == array;
    result += last == array + 2;
    result += end == array + 3;
    result += reverse == end;
    result += inner_end == &matrix[1][0];
    result += outer_end == matrix + 2;
    result += member_end == record.array + 2;
    result += byte == (char*)&packed;
    result += erased == (char*)&packed + 1;
    result += selected == array;
    result += other == array;
    return result;
}
