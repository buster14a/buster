struct Record;
void fixed(struct Record);
void variadic(int, ...);

void call(struct Record *p)
{
#ifdef VARIADIC
    variadic(0, *p);
#else
    fixed(*p);
#endif
}
