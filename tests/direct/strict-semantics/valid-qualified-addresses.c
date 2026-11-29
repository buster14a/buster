struct S { unsigned value; unsigned values[2][3]; };
const struct S object = { 7, { { 1, 2, 3 }, { 4, 5, 6 } } };
const unsigned *member_address = &object.value;
const unsigned *element_address = &object.values[1][2];
const unsigned *row_address = object.values[1];
const unsigned (*array_address)[2][3] = &object.values;
unsigned array[3] = { 1, 2, 3 };
unsigned (*whole_array)[3] = &array;

const unsigned *address(const struct S *p)
{
    return &p->value;
}

volatile unsigned *volatile_address(volatile struct S *p)
{
    return &p->value;
}
