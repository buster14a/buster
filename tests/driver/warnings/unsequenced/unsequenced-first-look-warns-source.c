// The first look's shortcut (#4372) leaves these to the look: each modified name's identifier recurs among the
// expression's names, so each function's expression is unsequenced and clang warns of it once.
void warns_increment_and_read_through_pointer(char* p)
{
    *p++ = *p++;
}

void warns_read_beside_increment_through_pointer(char* p, const char* q)
{
    *p = *q++ + *q;
}

void warns_subscript_read_beside_increment(int* a, int i)
{
    a[i] = i++;
}
