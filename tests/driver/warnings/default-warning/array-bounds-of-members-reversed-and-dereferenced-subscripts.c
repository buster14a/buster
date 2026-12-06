// -Warray-bounds of a constant subscript (#4109): a record's or a union's array member, either operand order, a
// dereferenced array's address, in a static address and in a function body. One past the end is an address only
// under `&`; a last member's literal bound of 1 or 0 and a union's member of one element are clang's flexible array
// members' emulation; a brace's element isn't checked.
struct Record
{
    int a[2];
    int b;
} record;
union Union
{
    int a[2];
    long l[3];
} variant;
struct Tail
{
    int n;
    int a[1];
} tail;
union Single
{
    long l[3];
    int a[1];
} single;
int array[3];
int matrix[2][2];
int* member_past = &record.a[3];
int* union_past = &variant.a[3];
int* reversed_past = &4[array];
int* reversed_before = &(-1)[array];
int* dereferenced_past = &(*&array)[4];
int* one_past = &array[3];
int* row_past = matrix[2];
int* row_end = &matrix[2][0];
int* tail_past = &tail.a[5];
int* single_past = &single.a[3];
int* elements[2] = { array, &array[4] };

int read(int i)
{
    int local[3] = { 0 };
    int sum = i;
    sum += array[4];
    sum += 5[array];
    sum += local[3];
    sum += local[-1];
    sum += record.a[2];
    sum += (*&array)[3];
    sum += "ab"[5];
    sum += tail.a[3];
    array[5] = sum;
    return sum + *&array[2];
}
