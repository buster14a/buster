struct Bits { signed long long value : 40; };
void set(struct Bits *p)
{
    p->value = 0x89abcdef01ULL;
}
