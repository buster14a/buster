struct S { unsigned values[2][3]; };
void set(const struct S *p)
{
    p->values[0][1] = 1;
}
