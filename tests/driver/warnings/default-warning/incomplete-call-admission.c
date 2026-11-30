struct Record;
void fixed(struct Record);

void call(struct Record *p)
{
    fixed(*p);
}
