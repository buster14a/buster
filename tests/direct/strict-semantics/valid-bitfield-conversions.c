struct Bits { unsigned first : 4; unsigned second : 4; signed long long wide : 40; };
struct Bits negative = { -1, (-2), -549755813888LL };
struct Bits complemented = { ~0u, (~1u), 0x7fffffffffULL };
struct Bits arithmetic = { 7 + 8, 12, 0x12345678ULL };
struct Full { signed int first : 32; unsigned int second : 32; unsigned long long wide : 64; };
struct Full full = { 0xffffffffU, -1, -1LL };

void set(struct Bits *p)
{
    p->first = (-1);
    p->second = ~1u;
    p->wide = 0x7fffffffffULL;
}

void set_full(struct Full *p)
{
    p->first = 0xffffffffU;
    p->second = -1;
    p->wide = -1LL;
}
