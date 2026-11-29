struct S { struct { unsigned value; } nested; };
void set(const struct S *p)
{
    p->nested.value = 1;
}
