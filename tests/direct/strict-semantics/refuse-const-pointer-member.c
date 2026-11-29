struct S { unsigned *pointer; };
void set(const struct S *p, unsigned *value)
{
    p->pointer = value;
}
