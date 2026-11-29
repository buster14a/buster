enum { s = sizeof(int (*)(int, ...)) };
enum { t = _Alignof(int (*)(int, ...)) };
int a[sizeof(int (*)(int, ...))];
int b[] = { [sizeof(int (*)(int, ...))] = 1 };
struct S { int b : sizeof(int (*)(int, ...)); };
_Static_assert(s == 8 && t == 8, "variadic type names in enumerators");
_Static_assert(sizeof a == 8 * sizeof(int) && sizeof b == 9 * sizeof(int), "variadic type names in bounds and designators");
