struct S { unsigned value; };
unsigned *address(volatile struct S *p)
{
    return &p->value;
}
