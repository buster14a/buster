struct Record;
void variadic(int, ...);

void call(struct Record *p)
{
    variadic(0, *p);
}
