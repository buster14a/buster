struct Bits { unsigned value : 4; };
void set(struct Bits *p)
{
    p->value = 1 ? -1 : 2;
}
