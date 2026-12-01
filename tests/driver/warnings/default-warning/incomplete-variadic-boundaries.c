struct Record;
struct Complete { int value; };
void incomplete_fixed(struct Record, ...);
void incompatible_fixed(struct Complete, ...);
void variadic(int, ...);
void unprototyped();

void calls(struct Record *p)
{
    incomplete_fixed(*p, *p, *p);
    incompatible_fixed(1, *p, *p);
    unprototyped(*p, *p);
    variadic(0, *p, undeclared, *p);
}
