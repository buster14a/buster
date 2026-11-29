struct S { unsigned value : 4; };
void set(const struct S *p)
{
    p->value = 1;
}
