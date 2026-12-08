// The first look's shortcut (#4372): each full expression modifies only names it mentions once, so nothing warns.
void silent_pointer_assignment_increment(char* p, const char* q)
{
    *p = *q++;
}

void silent_subscript_assignment_decrement(int* a, int i, int n)
{
    a[i] = n--;
}

void silent_two_pointer_increments(char* p, const char* q)
{
    *p++ = *q++;
}

void silent_subscript_and_value_increment(int* a, int i, int n)
{
    a[i++] = n--;
}

int silent_plain_assignment_increment(int x, int y)
{
    x = y++;
    return x;
}

void silent_statement_expression_beside_increment(char* p, const char* q)
{
    *p = ({ int t = 1; t; }) + *q++;
}
