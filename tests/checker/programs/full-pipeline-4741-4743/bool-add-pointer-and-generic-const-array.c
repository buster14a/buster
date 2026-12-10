/* A _Bool's `x += p` adds the pointer and stores the sum's truth, as clang takes it (#4743): of a pointer, an array, a
   function, a member and a pointer to a variable length array. And a const array in a _Generic's controlling expression
   decays to a pointer to const (#4743). */
static int table[4];
static struct S { _Bool b; } s;

static int choose_char(void) { const char cs[] = "x"; return _Generic((cs), char *: 1, const char *: 2, default: 3); }
static int choose_int(void) { const int ci[2] = { 1, 2 }; return _Generic((ci), int *: 4, const int *: 5, default: 6); }
static int choose_plain(void) { char m[] = "z"; return _Generic((m), char *: 7, const char *: 8, default: 9); }

int tested(int n)
{
    int *none = 0;
    int *some = table + n;
    _Bool a = 0;
    a += none;
    _Bool b = 0;
    b += some;
    _Bool c = 1;
    c += none;
    _Bool d = 0;
    d += table;
    s.b += tested;
    char (*rows)[n + 1] = 0;
    _Bool e = 0;
    e += rows;
    return a + 2 * b + 4 * c + 8 * d + 16 * s.b + 32 * e + 64 * (choose_char() + 10 * choose_int() + 100 * choose_plain());
}
