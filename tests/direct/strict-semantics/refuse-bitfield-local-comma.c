struct Bits { unsigned value : 4; };
void set(struct Bits *p)
{
    p->value = ((void)0, -1);
}
