struct S { unsigned value; };
unsigned *address(const struct S *p)
{
    return &p->value;
}
