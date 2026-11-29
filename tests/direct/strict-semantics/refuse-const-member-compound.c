struct S { unsigned value; };
void set(const struct S *p)
{
    p->value += 1;
}
