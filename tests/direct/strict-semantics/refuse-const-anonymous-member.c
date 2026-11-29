struct S { union { unsigned value; int other; }; };
void set(const struct S *p)
{
    p->value = 1;
}
