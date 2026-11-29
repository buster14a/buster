struct S { unsigned value : 3; };
void set(struct S object)
{
    ((void)0, object).value = 1;
}
