struct S { unsigned value; };
static const struct S object = { 0 };
void set(void)
{
    object.value = 1;
}
